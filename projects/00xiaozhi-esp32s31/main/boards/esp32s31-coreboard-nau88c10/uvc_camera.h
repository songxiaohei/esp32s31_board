#ifndef UVC_CAMERA_H
#define UVC_CAMERA_H

#include "camera.h"

#include <cstddef>
#include <cstdint>
#include <string>

/**
 * @brief USB (UVC) 摄像头的 Camera 接口实现
 *
 * 数据通路: bsp_uvc.c 的帧任务持续把最新 MJPEG 帧存入视觉快照;
 * Capture() 取快照到上传缓冲并解码一帧做屏幕预览 (拍照后显示 5 秒);
 * Explain() 把 MJPEG 帧以 multipart/form-data 直传服务器识别 (免编码)。
 *
 * 识别 URL/Token 由服务器通过 MCP capabilities 的 vision 字段自动下发
 * (McpServer::ParseCapabilities → SetExplainUrl)。
 */
class UvcCamera : public Camera {
public:
    UvcCamera() = default;
    ~UvcCamera() override;

    void SetExplainUrl(const std::string& url, const std::string& token) override;
    bool Capture() override;
    bool SetHMirror(bool enabled) override;
    bool SetVFlip(bool enabled) override;
    std::expected<std::string, std::string> Explain(const std::string& question) override;

private:
    void ShowPreview();

    std::string explain_url_;
    std::string explain_token_;

    /* MJPEG 快照上传缓冲 (PSRAM, 惰性分配, 400KB 与 UVC 帧上限对齐) */
    uint8_t* upload_buf_ = nullptr;
    size_t jpeg_len_ = 0;

    static constexpr size_t kUploadBufSize = 400 * 1024;
};

#endif  // UVC_CAMERA_H
