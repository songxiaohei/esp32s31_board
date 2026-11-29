/*
 * SPDX-FileCopyrightText: 2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <inttypes.h>

#include "sdkconfig.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "usb/usb_host.h"
#include "usb/uvc_host.h"
#include "bsp_uvc.h"

#define EXAMPLE_USB_HOST_PRIORITY   (15)

// Private function prototypes
static bool frame_callback(const uvc_host_frame_t *frame, void *user_ctx);
static void stream_callback(const uvc_host_stream_event_data_t *event, void *user_ctx);

// Private variables
static QueueHandle_t rx_frames_queue;
static bool dev_connected = false;
static const char *TAG = "UVC example";

/* 视觉快照 (self.camera.take_photo): frame_handling_task 每帧更新,
 * bsp_uvc_jpeg_snapshot_get 读取。spinlock 保护, 拷帧极短 (~200us/64KB)。 */
static uint8_t *s_jpeg_snapshot = NULL;   /* PSRAM, uvc_task_create 分配 */
static size_t s_jpeg_snapshot_len = 0;
static portMUX_TYPE s_snapshot_lock = portMUX_INITIALIZER_UNLOCKED;

/* === 摄像头/蓝牙内存互斥 (问题 45) ===
 * 挂起后: frame_handling_task 关闭 UVC 流 (释放 URB+USB 传输运行时内部 DMA)
 * 并释放 JPEG 解码引擎 (GDMA 描述符 + 1.8MB PSRAM 输出缓冲)。
 * 拍照或 BT 停用时自动恢复。volatile 单标志, 读写均为 32 位对齐原子操作。 */
static volatile bool s_uvc_suspend = false;

void bsp_uvc_suspend_request(void)
{
    s_uvc_suspend = true;
}

void bsp_uvc_resume_request(void)
{
    s_uvc_suspend = false;
}

bool bsp_uvc_is_suspended(void)
{
    return s_uvc_suspend;
}

bool bsp_uvc_stream_active(void)
{
    return dev_connected && !s_uvc_suspend;
}

/**
 * @brief Configuration of the UVC stream
 *
 * Update the vs_format to match your camera's capabilities.
 * The example will try to open the camera with the specified resolution and FPS.
 */
static const uvc_host_stream_config_t stream_config = {
    .event_cb = stream_callback,
    .frame_cb = frame_callback,
    .user_ctx = &rx_frames_queue,
    .usb = {
        .vid = UVC_HOST_ANY_VID, // Set to 0 to match any VID
        .pid = UVC_HOST_ANY_PID, // Set to 0 to match any PID
        .uvc_stream_index = 0,   /* Index of UVC function you want to use. Set to 0 to use first available UVC function.
                                    Setting this to >= 1 will only work if the camera has multiple UVC functions (eg. multiple image sensors in one USB device) */
    },
    .vs_format = {
        // Note: For Full-Speed targets, only limited set of formats might be supported by the camera.
        // Check the camera's Configuration descriptor for supported formats and resolutions.
        // 1280x720 = 摄像头原始默认分辨率 (日志: Default format from camera: 1280x720@25.0FPS);
        // 上传给服务器 (self.camera.take_photo) 的照片就是流分辨率, 720p 才能看清;
        // 屏幕预览不受影响 (拍照时解码后居中裁剪 240x240 显示)。
        .h_res = 1280,
        .v_res = 720,
        .fps = 10,          // 原始支持 25fps; 10fps 降 PSRAM 流量(帧 300KB 级), 避免与 esp-sr 模型并发访问冲突
        .format = UVC_VS_FORMAT_MJPEG,
    },
    .advanced = {
        .frame_size = 400 * 1024,  /* 720p MJPEG 帧一般 50-300KB, 400KB 上限留足余量;
                                      0 会用 dwMaxVideoFrameSize (可能过大浪费 PSRAM) */
#if CONFIG_SPIRAM
        .number_of_frame_buffers = 2, // 双缓冲: 省 400KB PSRAM; 10fps 下处理 30-40ms 足够, underflow 仅掉显示帧
        .number_of_urbs = 2,          // S31 内部 DMA RAM 有限: 3x12288B=36KB 分配失败过; 2x6144B=12KB
        .urb_size = 6 * 1024,        // 6KB 向上取整为 2x3072B MPS; USB HS 480Mbps 下 720p@10fps 余量充足
        .frame_heap_caps = MALLOC_CAP_SPIRAM, // Use SPIRAM for frame buffers (400KB x 2 = 0.8MB)
#else
        .number_of_frame_buffers = 2, // Use double buffering scheme if SPIRAM is not available
        .number_of_urbs = 2,          // 2x 2kB URBs for memory constrained applications
        .urb_size = 2 * 1024,         // Larger values result in less frequent interrupts at the cost of memory consumption
#endif
    },
};

static bool frame_callback(const uvc_host_frame_t *frame, void *user_ctx)
{
    assert(frame);
    assert(user_ctx);
    QueueHandle_t frame_q = *((QueueHandle_t *)user_ctx);

    // Send the received frame to queue for further processing
    ESP_LOGD(TAG, "Frame callback! data len: %d", frame->data_len);
    BaseType_t result = xQueueSendToBack(frame_q, &frame, 0);
    if (pdPASS != result) {
        ESP_LOGW(TAG, "Queue full, losing frame"); // This should never happen
        return true; // We will not process this frame, return it immediately
    }
    return false; // We only passed the frame to Queue, so we must return false and call uvc_host_frame_return() later
}

static void stream_callback(const uvc_host_stream_event_data_t *event, void *user_ctx)
{
    switch (event->type) {
    case UVC_HOST_TRANSFER_ERROR:
        ESP_LOGE(TAG, "USB error has occurred, err_no = %i", event->transfer_error.error);
        break;
    case UVC_HOST_DEVICE_DISCONNECTED:
        ESP_LOGI(TAG, "Device suddenly disconnected");
        dev_connected = false;
        ESP_ERROR_CHECK(uvc_host_stream_close(event->device_disconnected.stream_hdl));
        break;
    case UVC_HOST_FRAME_BUFFER_OVERFLOW:
        // The Frame was discarded because it exceeded the available frame buffer size.
        // To resolve this, increase the `frame_size` parameter in `uvc_host_stream_config_t.advanced` to allocate a larger buffer.
        ESP_LOGW(TAG, "Frame buffer overflow");
        break;
    case UVC_HOST_FRAME_BUFFER_UNDERFLOW:
        // The Frame was discarded because no available buffer was free for storage.
        // To resolve this, either optimize your processing speed or increase the `number_of_frame_buffers` parameter in
        // `uvc_host_stream_config_t.advanced` to allocate additional buffers.
        ESP_LOGW(TAG, "Frame buffer underflow");
        break;
    default:
        ESP_LOGW(TAG, "Unsupported UVC event: %d (possibly suspend/resume)", event->type);
        break;
    }
}

static void usb_lib_task(void *arg)
{
    while (1) {
        // Start handling system events
        uint32_t event_flags;
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE) {
            ESP_LOGI(TAG, "USB: All devices freed");
            // Continue handling USB events to allow device reconnection
        }
    }
}

static void frame_handling_task(void *arg)
{
    const uvc_host_stream_config_t *stream_config = (const uvc_host_stream_config_t *)arg;
    QueueHandle_t frame_q = *((QueueHandle_t *)(stream_config->user_ctx));

    /* 内存诊断: USB 传输需要内部 DMA RAM, 不够会开流失败 */
    ESP_LOGI(TAG, "Heap: total=%u, internal=%u, dma_cap=%u, largest_int=%u, psram_free=%u",
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    // Main loop: open device and stream continuously
    while (true) {
        /* 挂起态: 不开流不占 URB, 等 resume (拍照/self.camera.enable 时触发) */
        if (s_uvc_suspend) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        uvc_host_stream_hdl_t uvc_stream = NULL;

        ESP_LOGI(TAG, "Opening UVC device 0x%04X:0x%04X %dx%d@%2.1fFPS...",
                 stream_config->usb.vid, stream_config->usb.pid,
                 stream_config->vs_format.h_res, stream_config->vs_format.v_res,
                 stream_config->vs_format.fps);
        esp_err_t err = uvc_host_stream_open(stream_config, pdMS_TO_TICKS(5000), &uvc_stream);
        if (ESP_OK != err) {
            ESP_LOGI(TAG, "Failed to open device, retrying...");
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        dev_connected = true;
        ESP_LOGI(TAG, "UVC Device OPENED!");

        /* 启动连续流 */
        uvc_host_stream_start(uvc_stream);

        /* 持续接收帧更新视觉快照; 挂起请求置位时退出释放资源。
         * 解码与屏幕显示已移到拍照路径 (UvcCamera::Capture): 帧循环只做快照,
         * 平时不解码, PSRAM 带宽留给音频/语音识别。 */
        while (dev_connected && !s_uvc_suspend) {
            uvc_host_frame_t *frame;
            if (xQueueReceive(frame_q, &frame, pdMS_TO_TICKS(1000)) == pdPASS) {
                /* 更新视觉快照: UVC MJPEG 帧免编码直接保存, 供 self.camera.take_photo 上传 */
                portENTER_CRITICAL(&s_snapshot_lock);
                if (s_jpeg_snapshot != NULL && frame->data_len <= BSP_UVC_JPEG_SNAPSHOT_MAX) {
                    memcpy(s_jpeg_snapshot, frame->data, frame->data_len);
                    s_jpeg_snapshot_len = frame->data_len;
                }
                portEXIT_CRITICAL(&s_snapshot_lock);

                uvc_host_frame_return(uvc_stream, frame);
            }
            /* 1s 内无帧也不退出, 继续等待 */
        }

        if (s_uvc_suspend) {
            ESP_LOGI(TAG, "Camera suspended, closing stream to free internal DMA heap");
        } else {
            ESP_LOGI(TAG, "Device disconnected, closing stream");
        }
        uvc_host_stream_stop(uvc_stream);
        uvc_host_stream_close(uvc_stream);
        dev_connected = false;
    }
}

/**
 * @brief Main application
 */
void uvc_task_create(void)
{
    rx_frames_queue = xQueueCreate(3, sizeof(uvc_host_frame_t *));
    assert(rx_frames_queue);

    /* 视觉快照缓冲 (PSRAM): 只在 uvc_task_create 分配一次 */
    if (s_jpeg_snapshot == NULL) {
        s_jpeg_snapshot = heap_caps_malloc(BSP_UVC_JPEG_SNAPSHOT_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        assert(s_jpeg_snapshot != NULL);
    }

    // Install USB Host driver. Should only be called once in entire application
    ESP_LOGI(TAG, "Installing USB Host");
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LOWMED,
    };
    ESP_ERROR_CHECK(usb_host_install(&host_config));

    // Create a task that will handle USB library events
    BaseType_t task_created = xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, NULL, EXAMPLE_USB_HOST_PRIORITY, NULL, tskNO_AFFINITY);
    assert(task_created == pdTRUE);

    ESP_LOGI(TAG, "Installing UVC driver");
    const uvc_host_driver_config_t uvc_driver_config = {
        .driver_task_stack_size = 4 * 1024,
        .driver_task_priority = EXAMPLE_USB_HOST_PRIORITY + 1,
        .xCoreID = tskNO_AFFINITY,
        .create_background_task = true,
    };
    ESP_ERROR_CHECK(uvc_host_install(&uvc_driver_config));

    task_created = xTaskCreatePinnedToCore(frame_handling_task, "frame_hdl", 6 * 1024, (void *)&stream_config, EXAMPLE_USB_HOST_PRIORITY - 2, NULL, tskNO_AFFINITY);
    assert(task_created == pdTRUE);
}

bool bsp_uvc_jpeg_snapshot_get(uint8_t *dst, size_t dst_cap, size_t *out_len)
{
    /* 拍照即恢复摄像头: 若处于挂起态, 流会自动重开 (本帧可能是挂起前旧帧) */
    bsp_uvc_resume_request();

    if (dst == NULL || out_len == NULL) {
        return false;
    }

    bool ok = false;
    portENTER_CRITICAL(&s_snapshot_lock);
    if (s_jpeg_snapshot != NULL && s_jpeg_snapshot_len > 0 && s_jpeg_snapshot_len <= dst_cap) {
        memcpy(dst, s_jpeg_snapshot, s_jpeg_snapshot_len);
        *out_len = s_jpeg_snapshot_len;
        ok = true;
    }
    portEXIT_CRITICAL(&s_snapshot_lock);
    return ok;
}
