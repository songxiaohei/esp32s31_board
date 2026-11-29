#ifndef __BSP_WS2812_H
#define __BSP_WS2812_H

#include <stdint.h>
#include "esp_err.h"
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 配置 ==================== */
#define WS2812_GPIO     GPIO_NUM_55     /* WS2812 数据输入引脚 —— 按实际接线修改! */
#define WS2812_NUM      3               /* 灯珠数量 */

/* 函数声明 */
esp_err_t ws2812_init(void);                                            /* 初始化 (重复调用安全), 上电全灭 */
esp_err_t ws2812_set_pixel(int index, uint8_t r, uint8_t g, uint8_t b); /* 设置单颗灯颜色并刷新 */
esp_err_t ws2812_set_all(uint8_t r, uint8_t g, uint8_t b);              /* 设置全部灯颜色并刷新 */
esp_err_t ws2812_clear(void);                                           /* 全部熄灭 */

#ifdef __cplusplus
}
#endif

#endif /* __BSP_WS2812_H */
