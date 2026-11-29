/**
 * @file    bsp_jpeg.c
 * @brief   ESP32-S31 JPEG 硬件解码器封装: MJPEG → RGB565
 *          参考: jpeg_decode 示例工程
 *          屏幕显示已移至拍照路径 (UvcCamera::Capture → LVGL 预览气泡),
 *          本文件只负责解码, 不再直接刷 LCD (与 LVGL 显示引擎冲突)。
 */

#include "bsp_jpeg.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "bsp_jpeg";

/* JPEG 解码器句柄(全局复用) */
static jpeg_decoder_handle_t g_jpeg_dec = NULL;

/* 解码输出常驻缓冲 (PSRAM, 按需增长): 拍照时复用, bsp_jpeg_deinit 释放 */
static uint8_t *s_dec_buf = NULL;
static size_t s_dec_buf_alloc = 0;
static jpeg_decode_memory_alloc_cfg_t s_dec_alloc_cfg = {
    .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER,
};

/* ==================== 并发锁 ==================== */

/* 解码器与输出缓冲为全局单例: 拍照预览 (uvc_camera) 与 MP3 专辑封面
 * (mp3_player) 可能跨任务并发使用, 用互斥锁把整个 init→decode→deinit
 * 事务串行化。惰性建立: 首个调用方创建; 极端并发下最坏多建一个信号量
 * (字节级泄漏, 功能不受影响)。 */
static SemaphoreHandle_t s_jpeg_mutex = NULL;

bool bsp_jpeg_lock(TickType_t timeout)
{
    if (s_jpeg_mutex == NULL) {
        s_jpeg_mutex = xSemaphoreCreateMutex();
        if (s_jpeg_mutex == NULL) {
            return false;
        }
    }
    return xSemaphoreTake(s_jpeg_mutex, timeout) == pdTRUE;
}

void bsp_jpeg_unlock(void)
{
    if (s_jpeg_mutex != NULL) {
        xSemaphoreGive(s_jpeg_mutex);
    }
}

/* ==================== JPEG 解码器初始化 ==================== */

esp_err_t bsp_jpeg_init(void)
{
    /* 防重入: 摄像头挂起/恢复切换时会多次调用 */
    if (g_jpeg_dec != NULL) {
        return ESP_OK;
    }

    jpeg_decode_engine_cfg_t dec_cfg = {
        .timeout_ms = 160,  /* 720p 解码: 高负载下 80ms 偶发 ESP_ERR_TIMEOUT(263),
                               对话/TTS 时 PSRAM 带宽竞争, 留 2 倍余量 */
    };

    esp_err_t ret = jpeg_new_decoder_engine(&dec_cfg, &g_jpeg_dec);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "JPEG 解码器创建失败: %d", ret);
        return ret;
    }

    ESP_LOGI(TAG, "JPEG 硬件解码器初始化完成");
    return ESP_OK;
}

/* ==================== JPEG 解码 ==================== */

esp_err_t bsp_jpeg_decode(const uint8_t *jpeg_data, size_t jpeg_size,
                          uint8_t **out_buf, uint32_t *out_width,
                          uint32_t *out_height, uint32_t *out_size)
{
    if (!g_jpeg_dec || !jpeg_data || !jpeg_size) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 1. 获取图像尺寸 */
    jpeg_decode_picture_info_t pic_info;
    esp_err_t ret = jpeg_decoder_get_info(jpeg_data, jpeg_size, &pic_info);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "获取 JPEG 头信息失败: %d", ret);
        return ret;
    }

    uint32_t width  = pic_info.width;
    uint32_t height = pic_info.height;

    ESP_LOGD(TAG, "JPEG: %" PRIu32 "x%" PRIu32 ", 采样=%d",
             width, height, pic_info.sample_method);

    /* 2. 分配输出缓冲区 (RGB565 = 2字节/像素); 复用常驻缓冲, 按需增长 */
    /* 解码器输出尺寸需按 16 对齐, 多分配一些 */
    uint32_t aligned_w = (width + 15) & ~15;
    uint32_t aligned_h = (height + 15) & ~15;
    size_t alloc_size = aligned_w * aligned_h * 2 + 64;

    if (s_dec_buf == NULL || alloc_size > s_dec_buf_alloc) {
        if (s_dec_buf != NULL) {
            free(s_dec_buf);
            s_dec_buf = NULL;
        }
        s_dec_buf = (uint8_t *)jpeg_alloc_decoder_mem(alloc_size, &s_dec_alloc_cfg,
                                                       &s_dec_buf_alloc);
        if (!s_dec_buf) {
            s_dec_buf_alloc = 0;
            ESP_LOGE(TAG, "JPEG 输出缓冲区分配失败 (%u bytes)", (unsigned)alloc_size);
            return ESP_ERR_NO_MEM;
        }
        ESP_LOGI(TAG, "JPEG 输出常驻缓冲: %u bytes", (unsigned)s_dec_buf_alloc);
    }

    uint8_t *rx_buf = s_dec_buf;
    size_t outbuf_alloc_size = s_dec_buf_alloc;

    /* 3. 硬件解码: MJPEG → RGB565 (小端字节序)
     *
     * rgb_order 只控制输出的字节排列 (jpeg_decode.c: DMA2D scramble order),
     * 不涉及颜色通道调换:
     *   RGB = big endian, BGR = small endian (见 jpeg_types.h 注释)。
     * LVGL 的 LV_COLOR_FORMAT_RGB565 要求小端数据, 必须用 BGR(小端) 输出,
     * 否则屏幕显示字节序颠倒的花屏 (每个像素高低字节互换, 呈现噪点状)。 */
    jpeg_decode_cfg_t dec_cfg = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,  /* small endian: 匹配 LVGL */
    };

    uint32_t actual_out_size = 0;
    ret = jpeg_decoder_process(g_jpeg_dec, &dec_cfg,
                               jpeg_data, jpeg_size,
                               rx_buf, outbuf_alloc_size,
                               &actual_out_size);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "JPEG 解码失败: %d", ret);
        return ret;
    }

    *out_buf    = rx_buf;
    *out_width  = width;
    *out_height = height;
    *out_size   = actual_out_size;

    return ESP_OK;
}

/* ==================== 资源释放 ==================== */

void bsp_jpeg_deinit(void)
{
    if (s_dec_buf) {
        free(s_dec_buf);
        s_dec_buf = NULL;
        s_dec_buf_alloc = 0;
    }
    if (g_jpeg_dec) {
        jpeg_del_decoder_engine(g_jpeg_dec);
        g_jpeg_dec = NULL;
        ESP_LOGI(TAG, "JPEG 解码器已释放");
    }
}
