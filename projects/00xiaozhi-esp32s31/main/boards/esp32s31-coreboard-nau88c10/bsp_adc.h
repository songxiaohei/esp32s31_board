#ifndef __BSP_ADC_H__
#define __BSP_ADC_H__

#include "esp_err.h"
#include "esp_adc/adc_oneshot.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化 ADC2 指定通道 (S31 硬件衰减固定, 仅支持 ADC_ATTEN_DB_0) */
void adc_init(adc_channel_t channel);

/* 读取指定通道: 16 次采样平均抑制 S31 ADC 噪声.
 * 返回 12bit 原始值 0~4095; 读取失败返回 -1 (不重启, 交上层容错) */
int adc_read(adc_channel_t channel);

#ifdef __cplusplus
}
#endif

#endif /* __BSP_ADC_H__ */
 