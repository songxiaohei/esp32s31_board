/*
 * ADC 采集基础层 (ESP32-S31, esp_adc oneshot 驱动)
 * 移植自用户实测通过的测试工程, 平台适配点:
 *   - S31 硬件衰减固定, 仅支持 ADC_ATTEN_DB_0 (SOC_ADC_ATTEN_NUM=1)
 *   - 用 ADC_UNIT_2: 板上 NTC 接在 GPIO57 = ADC2_CH7
 *   - ESP_ERROR_CHECK -> 返回错误码: 小智运行中 ADC 出错不能整机重启
 */
#include "bsp_adc.h"
#include "esp_log.h"

// static const char *TAG = "bsp_adc";

// static adc_oneshot_unit_handle_t s_adc_handle = NULL;

// esp_err_t adc_init(adc_channel_t channel)
// {
//     if (s_adc_handle != NULL) {
//         return ESP_OK;   /* 防止重复初始化 */
//     }

//     adc_oneshot_unit_init_cfg_t init_config = {
//         .unit_id = ADC_UNIT_2,
//         .ulp_mode = ADC_ULP_MODE_DISABLE,
//     };
//     esp_err_t err = adc_oneshot_new_unit(&init_config, &s_adc_handle);
//     if (err != ESP_OK) {
//         ESP_LOGE(TAG, "ADC2 unit init failed: %s (若与 WiFi 冲突可改用 ADC1 脚 GPIO46~49)",
//                  esp_err_to_name(err));
//         return err;
//     }

//     adc_oneshot_chan_cfg_t config = {
//         .bitwidth = ADC_BITWIDTH_DEFAULT,
//         .atten = ADC_ATTEN_DB_0,   /* S31 仅支持 0dB 衰减 */
//     };
//     err = adc_oneshot_config_channel(s_adc_handle, channel, &config);
//     if (err != ESP_OK) {
//         ESP_LOGE(TAG, "ADC2 ch%d config failed: %s", (int)channel, esp_err_to_name(err));
//         return err;
//     }

//     ESP_LOGI(TAG, "ADC2 ready: ch%d, atten=0dB, 16-sample avg", (int)channel);
//     return ESP_OK;
// }

// int adc_read(adc_channel_t channel)
// {
//     if (s_adc_handle == NULL) {
//         return -1;
//     }

//     int raw = 0;
//     int sum = 0;
//     int valid = 0;
//     for (int i = 0; i < 16; i++) {          /* 16 次采样平均, 抑制 S31 ADC 噪声 */
//         if (adc_oneshot_read(s_adc_handle, channel, &raw) == ESP_OK) {
//             sum += raw;
//             valid++;
//         }
//     }
//     if (valid == 0) {
//         return -1;
//     }
//     return sum / valid;
// }
#include "bsp_adc.h"

static const char *TAG = "adc";
adc_oneshot_unit_handle_t adc2_handle;
adc_cali_handle_t adc2_cali_handle = NULL;
void adc_init(adc_channel_t channel)
{

    adc_oneshot_unit_init_cfg_t init_config1 = {
        .unit_id = ADC_UNIT_2,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config1, &adc2_handle));

    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_0,        // ESP32-S31 硬件衰减固定，仅支持 ADC_ATTEN_DB_0（SOC_ADC_ATTEN_NUM=1）
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc2_handle, channel, &config));
   
  
}
int adc_read(adc_channel_t channel)
{
    int out_raw = 0;
    int sum = 0;
    for (int i = 0; i < 16; i++)              // 16 次采样平均，抑制 S31 ADC 噪声
    {
        ESP_ERROR_CHECK(adc_oneshot_read(adc2_handle, channel, &out_raw));
        sum += out_raw;
    }
    return sum / 16;
}