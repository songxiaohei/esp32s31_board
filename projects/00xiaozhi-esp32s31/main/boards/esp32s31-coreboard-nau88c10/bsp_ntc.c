/*
 * NTC3950 热敏电阻温度采集 (B 值法)
 * 移植自用户 STC8H 工程的实测程序 —— 测温公式与参数保持原样:
 *   - 分压接法: VCC - NTC - [采样点 GPIO57] - RN(10k) - GND
 *   - ADC: ESP32-S31 ADC2 通道7 (GPIO57), 0dB 衰减, 16 次采样平均
 * 平台适配点:
 *   - adc_read() 由 bsp_adc.c 提供 (esp_adc oneshot)
 *   - printf -> ESP_LOGI (日志走 UART0, 与小智日志统一)
 *   - 外加 ntc_init/ntc_read_temperature_c 兼容接口供小智调用
 */
#include "bsp_ntc.h"
#include "math.h"
#include "esp_log.h"

static const char *TAG = "NTC";

static bool s_inited = false;
static bool s_init_failed = false;   /* 失败后不再重试, 避免周期任务刷错误日志 */

/*****
 * VCC - NTC - RN(10k) - GND   (用户实测算法, 参数见 bsp_ntc.h)
 */
void get_ntc_temperature(float *tmp, uint8_t Channel)
{
    (void)Channel;   /* 单路 NTC, 固定读 NTC_ADC_CHANNEL */
    int Voltage = 0;
    double res = 0;
    int adc = 0;

    if (tmp == NULL) {
        return;
    }

    adc = adc_read(NTC_ADC_CHANNEL);
    if (adc < 0) {                    /* ADC 读取失败 (含未初始化) */
        *tmp = -273.15f;
        return;
    }
    Voltage = (uint16_t)(FULL_VOL * adc / 4096.0);   /* 采样点电压 (mV) */
    if (Voltage < FULL_VOL)
        res = ((FULL_VOL - Voltage) / (Voltage / RN));

    /* B 值法: T = 1/(1/TN + ln(res/RN)/B) - 273.15 */
    *tmp = 1 / (1 / TN + (log(res / RN) / B)) - 273.15;

    /* 实测标定: 公式输出为实际温度的 10 倍, 除以 NTC_CAL_DIV 校准
     * (在日志前除, 保证串口日志直接显示校准后的温度) */
    *tmp = *tmp / NTC_CAL_DIV;

    ESP_LOGI(TAG, "Voltage:%d adc:%d res:%f tmp= %f", Voltage, adc, res, *tmp);
}

esp_err_t ntc_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    if (s_init_failed) {
        return ESP_ERR_INVALID_STATE;
    }

   adc_init(NTC_ADC_CHANNEL);
 

    s_inited = true;
    ESP_LOGI(TAG, "NTC ready: ADC2 ch%d (GPIO%d), B=%.0f, RN=%.0fk",
             (int)NTC_ADC_CHANNEL, NTC_GPIO_NUM, B, RN);
    return ESP_OK;
}

float ntc_read_temperature_c(void)
{
    if (!s_inited && ntc_init() != ESP_OK) {
        return NTC_READ_FAILED;
    }

    float tmp = 0.0f;
    get_ntc_temperature(&tmp, 0);

    /* 物理范围保护: 开路/短路时 B 值法输出 -273.15 附近的异常值,
     * 据此上报 NTC_READ_FAILED, 供周期任务/MCP 工具容错 */
    if (tmp < -100.0f || tmp > 150.0f) {
        ESP_LOGW(TAG, "NTC abnormal reading: %.1f C (GPIO%d 开路/短路? "
                      "正确接法: 3.3V - NTC - GPIO57 - 10k - GND)",
                 tmp, NTC_GPIO_NUM);
        return NTC_READ_FAILED;
    }
    return tmp;
}
