#ifndef __BSP_PWM_MOTOR_H
#define __BSP_PWM_MOTOR_H

#include "esp_err.h"
#include "driver/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 引脚定义 ==================== */
#define DC_MOTOR_PWM_GPIO   GPIO_NUM_60     /* 电机驱动 PWM 输入引脚 —— 按实际接线修改! */

/* PWM 参数: 1MHz 时基, 1000 tick 周期 => 1kHz PWM 频率 */
#define DC_MOTOR_TIMEBASE_RESOLUTION_HZ 1000000
#define DC_MOTOR_TIMEBASE_PERIOD        1000

/* 函数声明 */
esp_err_t motor_init(void);             /* 初始化 MCPWM 外设 (重复调用安全) */
esp_err_t motor_set_duty(int percent);  /* 设置占空比 0~100 (%) 控制转速 */
esp_err_t motor_stop(void);             /* 停止电机 (占空比归零) */

#ifdef __cplusplus
}
#endif

#endif /* __BSP_PWM_MOTOR_H */
