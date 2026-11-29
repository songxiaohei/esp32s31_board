#ifndef _BSP_NTC_H_
#define _BSP_NTC_H_

#include <stdint.h>
#include "esp_err.h"
#include "bsp_adc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============ 测温参数 (用户实测通过的标定值, 勿随意改动) ============ */
#define B         3950.0   /* NTC B 值 */
#define TN        298.15   /* 标称温度 25C (开尔文) */
#define RN        10.0     /* 标称阻值 10k (单位: kΩ, res 同单位) */
#define FULL_VOL  3300.0   /* ADC 满量程电压 (mV) */

/* 实测标定系数: B 值公式输出为实际温度的 NTC_CAL_DIV 倍
 * (用户温度计比对: 公式读 121.6 时实际 12.2), 除以本系数校准 */
#define NTC_CAL_DIV  10.0f

/* ============ 接线: 3.3V - NTC - [采样点 GPIO57] - 10k - GND ============ */
/* GPIO57 = ADC2 通道7 (注意: ADC1 的通道7 才是 GPIO49, 两者不是同一个脚!) */
#define NTC_ADC_CHANNEL   ADC_CHANNEL_7
#define NTC_GPIO_NUM      57

/* 读取失败返回值 (小智周期任务 / MCP 工具用它判断传感器异常) */
#define NTC_READ_FAILED   (-1000.0f)

/* 原始测温接口 (移植自 STC8H 工程的实测程序) */
void get_ntc_temperature(float *tmp, uint8_t Channel);

/* 小智集成接口 */
esp_err_t ntc_init(void);            /* 初始化 ADC (容错, 失败不阻塞启动) */
float ntc_read_temperature_c(void);  /* 读温度 (℃), 失败返回 NTC_READ_FAILED */

#ifdef __cplusplus
}
#endif

#endif /* _BSP_NTC_H_ */
