#include "uvc_camera.h"

#include <esp_heap_caps.h>
#include <esp_log.h>

#include <cstring>

#include "board.h"
#include "bsp_jpeg.h"
#include "bsp_uvc.h"
#include "config.h"
#include "display.h"
#include "lvgl_display.h"
#include "system_info.h"

#define TAG "UvcCamera"

UvcCamera::~UvcCamera() {
    if (upload_buf_ != nullptr) {
        heap_caps_free(upload_buf_);
        upload_buf_ = nullptr;
    }
}

void UvcCamera::SetExplainUrl(const std::string& url, const std::string& token) {
    explain_url_ = url;
    explain_token_ = token;
    ESP_LOGI(TAG, "Explain URL set: %s", url.c_str());
}

bool UvcCamera::SetHMirror(bool enabled) {
    // UVC 摄像头的翻转/镜像需要图像后处理, 暂不支持
    (void)enabled;
    return false;
}

bool UvcCamera::SetVFlip(bool enabled) {
    (void)enabled;
    return false;
}

bool UvcCamera::Capture() {
    // 惰性分配上传缓冲 (PSRAM): 与 UVC 帧上限 (400KB) 对齐, 只分配一次
    if (upload_buf_ == nullptr) {
        upload_buf_ = (uint8_t*)heap_caps_malloc(kUploadBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (upload_buf_ == nullptr) {
            ESP_LOGE(TAG, "Failed to allocate upload buffer (%d bytes)", (int)kUploadBufSize);
            return false;
        }
    }

    // 取最新 MJPEG 快照 (驱动内部自动恢复挂起的流; 若刚恢复可能是旧帧)
    jpeg_len_ = 0;
    if (!bsp_uvc_jpeg_snapshot_get(upload_buf_, kUploadBufSize, &jpeg_len_)) {
        ESP_LOGE(TAG, "No frame available (camera not connected or stream not started)");
        return false;
    }
    ESP_LOGI(TAG, "Captured MJPEG frame: %d bytes", (int)jpeg_len_);

    // 屏幕预览: 解码一帧居中裁剪显示 (拍照后预览 5 秒方案)
    ShowPreview();
    return true;
}

void UvcCamera::ShowPreview() {
    auto display = Board::GetInstance().GetDisplay();
    if (display == nullptr) {
        return;
    }

    // JPEG 解码引擎即用即释放: 只在拍照瞬间占用 (引擎 + 1.8MB 输出缓冲);
    // 解码器为全局单例 (与 MP3 专辑封面解码共用), 整段事务持锁串行化,
    // 拿不到锁直接放弃本次预览 (仅拍照后的气泡展示, 可略过)
    if (!bsp_jpeg_lock(pdMS_TO_TICKS(2000))) {
        ESP_LOGW(TAG, "JPEG decoder busy, skip preview");
        return;
    }
    if (bsp_jpeg_init() != ESP_OK) {
        ESP_LOGW(TAG, "JPEG decoder init failed, skip preview");
        bsp_jpeg_unlock();
        return;
    }

    uint8_t* decoded = nullptr;
    uint32_t img_w = 0, img_h = 0, out_size = 0;
    esp_err_t ret = bsp_jpeg_decode(upload_buf_, jpeg_len_, &decoded, &img_w, &img_h, &out_size);
    if (ret != ESP_OK || decoded == nullptr) {
        ESP_LOGW(TAG, "JPEG decode failed (err=%d), skip preview", ret);
        bsp_jpeg_deinit();
        bsp_jpeg_unlock();
        return;
    }

    // 解码输出行按 16 像素对齐 (esp_driver_jpeg: output padded to 16-pixel
    // boundaries), 逐行寻址时源步长必须用对齐宽度
    const uint32_t aligned_w = (img_w + 15) & ~15;

    // 全屏预览: 取源中最大居中方形 (cover 裁剪), 再 box 平均缩放到屏幕尺寸:
    // 1280x720 → 裁剪 720x720 (宽 56% / 全高, 视野为原 240x240 裁剪的 9 倍)
    // → 3x3 box 缩至 240x240。box 平均天然抗混叠, 无摩尔纹。
    const uint32_t dst_w = DISPLAY_WIDTH;
    const uint32_t dst_h = DISPLAY_HEIGHT;
    const uint32_t span = (img_w < img_h) ? img_w : img_h;
    if (span < dst_w || span < dst_h) {
        ESP_LOGW(TAG, "Decoded image too small (%ux%u), skip preview", img_w, img_h);
        bsp_jpeg_deinit();
        bsp_jpeg_unlock();
        return;
    }
    const uint32_t crop_x = (img_w - span) / 2;
    const uint32_t crop_y = (img_h - span) / 2;

    // 预览缓冲所有权转移给 LvglAllocatedImage (预览层删除时自动释放)
    uint8_t* preview_data =
        (uint8_t*)heap_caps_malloc((size_t)dst_w * dst_h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (preview_data != nullptr) {
        // bsp_jpeg 输出小端 RGB565 (BGR order), 与 LVGL LV_COLOR_FORMAT_RGB565 一致。
        // 每目标像素取源块 [n*span/dst, (n+1)*span/dst) 的均值 (1280x720 时为 3x3)。
        for (uint32_t dy = 0; dy < dst_h; dy++) {
            const uint32_t sy0 = crop_y + (dy * span) / dst_h;
            const uint32_t sy1 = crop_y + ((dy + 1) * span) / dst_h;  // 独占上界
            uint16_t* drow = (uint16_t*)(preview_data + (size_t)dy * dst_w * 2);
            for (uint32_t dx = 0; dx < dst_w; dx++) {
                const uint32_t sx0 = crop_x + (dx * span) / dst_w;
                const uint32_t sx1 = crop_x + ((dx + 1) * span) / dst_w;  // 独占上界
                uint32_t r = 0, g = 0, b = 0, n = 0;
                for (uint32_t sy = sy0; sy < sy1; sy++) {
                    const uint16_t* srow = (const uint16_t*)(decoded + (size_t)sy * aligned_w * 2);
                    for (uint32_t sx = sx0; sx < sx1; sx++) {
                        const uint16_t px = srow[sx];
                        r += (px >> 11) & 0x1F;
                        g += (px >> 5) & 0x3F;
                        b += px & 0x1F;
                        n++;
                    }
                }
                drow[dx] = (uint16_t)(((r / n) << 11) | ((g / n) << 5) | (b / n));
            }
        }
        display->SetPreviewImage(std::make_unique<LvglAllocatedImage>(
            preview_data, (size_t)dst_w * dst_h * 2, (int)dst_w, (int)dst_h, (int)(dst_w * 2),
            LV_COLOR_FORMAT_RGB565));
    } else {
        ESP_LOGW(TAG, "Failed to allocate preview buffer (%d bytes), skip preview",
                 (int)((size_t)dst_w * dst_h * 2));
    }

    // 解码器与 1.8MB 输出缓冲立即还给系统
    bsp_jpeg_deinit();
    bsp_jpeg_unlock();
}

std::expected<std::string, std::string> UvcCamera::Explain(const std::string& question) {
    if (explain_url_.empty()) {
        return std::unexpected("Image explain URL or token is not set");
    }
    if (upload_buf_ == nullptr || jpeg_len_ == 0) {
        return std::unexpected("No camera frame captured");
    }

    auto network = Board::GetInstance().GetNetwork();
    auto http = network->CreateHttp(3);
    std::string boundary = "----ESP32_CAMERA_BOUNDARY";

    http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
    http->SetHeader("Client-Id", Board::GetInstance().GetUuid().c_str());
    if (!explain_token_.empty()) {
        http->SetHeader("Authorization", "Bearer " + explain_token_);
    }
    http->SetHeader("Content-Type", "multipart/form-data; boundary=" + boundary);
    http->SetHeader("Transfer-Encoding", "chunked");
    if (auto opened = http->Open("POST", explain_url_); !opened) {
        ESP_LOGE(TAG, "Failed to connect to explain URL: %s", opened.error().ToString().c_str());
        return std::unexpected("Failed to connect to explain URL");
    }

    {
        std::string question_field;
        question_field += "--" + boundary + "\r\n";
        question_field += "Content-Disposition: form-data; name=\"question\"\r\n";
        question_field += "\r\n";
        question_field += question + "\r\n";
        http->Write(question_field.c_str(), question_field.size());
    }
    {
        std::string file_header;
        file_header += "--" + boundary + "\r\n";
        file_header += "Content-Disposition: form-data; name=\"file\"; filename=\"camera.jpg\"\r\n";
        file_header += "Content-Type: image/jpeg\r\n";
        file_header += "\r\n";
        http->Write(file_header.c_str(), file_header.size());
    }

    // UVC 流本身输出 MJPEG: 免编码, 整帧直接上传
    http->Write((const char*)upload_buf_, jpeg_len_);

    {
        std::string multipart_footer;
        multipart_footer += "\r\n--" + boundary + "--\r\n";
        http->Write(multipart_footer.c_str(), multipart_footer.size());
    }
    http->Write("", 0);

    auto status_code = http->GetStatusCode();
    if (!status_code) {
        ESP_LOGE(TAG, "Failed to read HTTP status: %s", status_code.error().ToString().c_str());
        http->Close();
        return std::unexpected("Failed to upload photo");
    }
    if (*status_code != 200) {
        ESP_LOGE(TAG, "Failed to upload photo, status code: %d", *status_code);
        http->Close();
        return std::unexpected("Failed to upload photo");
    }

    std::string result = http->ReadAll();
    http->Close();

    ESP_LOGI(TAG, "Explain image %d bytes, question=%s\n%s", (int)jpeg_len_, question.c_str(),
             result.c_str());
    return result;
}
