#ifndef __BSP_EC11_H
#define __BSP_EC11_H

#include <stdint.h>
#include "esp_err.h"
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * EC11 旋转编码器驱动 (PCNT 四倍频计数)
 *
 * 每个物理棘轮刻度约产生 4 个计数 (四倍频), 顺时针为正。
 * 按键 (SW 引脚) 不在此驱动管理, 由板级 Button 类处理。
 *
 * 使用方式: ec11_init() 后周期调用 ec11_read_delta() 获取增量并清零。
 */

/* 初始化 PCNT 四倍频计数 (重复调用安全) */
esp_err_t ec11_init(gpio_num_t gpio_a, gpio_num_t gpio_b);

/*
 * 读取自上次调用以来的计数增量并清零。
 * 顺时针为正, 逆时针为负; 未初始化或读取出错返回 0。
 */
int ec11_read_delta(void);

#ifdef __cplusplus
}
#endif

#endif /* __BSP_EC11_H */
