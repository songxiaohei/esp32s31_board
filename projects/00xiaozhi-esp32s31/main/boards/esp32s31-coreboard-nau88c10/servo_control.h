#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// === 舵机控制 (MCPWM) ===

// 初始化舵机: gpio 为 PWM 信号脚 (50Hz, 500~2500us 对应 -90°~+90°)
esp_err_t servo_init(int gpio);

// 设置舵机角度 (-90 ~ +90 度)
esp_err_t servo_set_angle(int angle);

#ifdef __cplusplus
}
#endif
