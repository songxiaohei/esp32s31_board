#ifndef __BSP_JPEG_H
#define __BSP_JPEG_H

#include <stdbool.h>

#include "driver/jpeg_decode.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化 ESP32-S31 JPEG 硬件解码器
 * @return ESP_OK 成功, 其他失败
 */
esp_err_t bsp_jpeg_init(void);

/**
 * @brief 硬件解码一帧 MJPEG → RGB565
 * @param[in]  jpeg_data   JPEG 压缩数据
 * @param[in]  jpeg_size   JPEG 数据字节数
 * @param[out] out_buf     解码后的 RGB565 像素缓冲区(由调用方释放)
 * @param[out] out_width   图像宽度
 * @param[out] out_height  图像高度
 * @param[out] out_size    输出数据字节数
 * @return ESP_OK 成功
 */
esp_err_t bsp_jpeg_decode(const uint8_t *jpeg_data, size_t jpeg_size,
                          uint8_t **out_buf, uint32_t *out_width,
                          uint32_t *out_height, uint32_t *out_size);

/**
 * @brief 释放 JPEG 解码器和资源 (解码引擎与输出缓冲均不再常驻,
 *          由拍照方即用即释放)
 */
void bsp_jpeg_deinit(void);

/**
 * @brief 获取 JPEG 解码独占锁
 *
 * 解码器与输出缓冲是全局单例 (拍照预览与 MP3 专辑封面解码共用),
 * 必须用本锁把整个 init → decode → deinit 事务串行化。
 *
 * @param[in] timeout 等待节拍 (portMAX_DELAY 表示不限时)
 * @return true 获取成功 (必须配对 bsp_jpeg_unlock), false 超时/创建失败
 */
bool bsp_jpeg_lock(TickType_t timeout);

/**
 * @brief 释放 JPEG 解码独占锁 (与 bsp_jpeg_lock 配对)
 */
void bsp_jpeg_unlock(void);

#ifdef __cplusplus
}
#endif

#endif /* __BSP_JPEG_H */
