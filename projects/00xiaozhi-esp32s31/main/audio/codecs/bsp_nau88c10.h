#ifndef _BSP_NAU88C10_H
#define _BSP_NAU88C10_H
#include "bsp_common.h"

#ifdef __cplusplus
extern "C" {
#endif
  
#define NAU8810_I2C_MASTER_NUM              I2C_NUM_0                   /*!< I2C port number for master dev */
#define NAU8810_I2C_MASTER_FREQ_HZ          400000 /*!< I2C master clock frequency */
#define NAU8810_I2C_MASTER_TX_BUF_DISABLE   0                           /*!< I2C master doesn't need buffer */
#define NAU8810_I2C_MASTER_RX_BUF_DISABLE   0                           /*!< I2C master doesn't need buffer */
#define NAU8810_I2C_MASTER_TIMEOUT_MS       1000
 

// I2S 定义 (根据你的硬件连接)
#define NAU8810_I2S_NUM                     I2S_NUM_0    // I2S port number
#define NAU8810_I2S_CHANNEL_FORMAT          I2S_CHANNEL_FMT_RIGHT_LEFT
#define NAU8810_I2S_BCLK_IO_NUM             GPIO_NUM_11   // BCLK from/to CODEC
#define NAU8810_I2S_WS_IO_NUM               GPIO_NUM_12   // LRCLK/FS from/to CODEC
#define NAU8810_I2S_DOUT_IO_NUM             GPIO_NUM_13   // ESP32 TX to CODEC DACIN
#define NAU8810_I2S_DIN_IO_NUM              GPIO_NUM_14   // ESP32 RX from CODEC ADCOUT
#define NAU8810_I2S_MCLK_IO_NUM             GPIO_NUM_10   // ESP32 MCLK output to Codec MCLK Pin (If ESP32 is I2S Master)

// #define NAU8810_I2S_CHANNEL_FORMAT          I2S_CHANNEL_FMT_RIGHT_LEFT
// #define NAU8810_I2S_BCLK_IO_NUM             GPIO_NUM_43   // BCLK from/to CODEC
// #define NAU8810_I2S_WS_IO_NUM               GPIO_NUM_45   // LRCLK/FS from/to CODEC
// #define NAU8810_I2S_DOUT_IO_NUM             GPIO_NUM_47   // ESP32 TX to CODEC DACIN
// #define NAU8810_I2S_DIN_IO_NUM              GPIO_NUM_49   // ESP32 RX from CODEC ADCOUT
// #define NAU8810_I2S_MCLK_IO_NUM             GPIO_NUM_40   // ESP32 MCLK output to Codec MCLK Pin (If ESP32 is I2S Master)


/* ================================================================
 * 音频路径模式选择 (编译时切换)
 *   0: I2S环回 - MIC→ADC→I2S→ESP32→I2S→DAC→混音器→功放→喇叭
 *   1: 内部直通 - MIC→PGA→Boost→模拟旁路→混音器→功放→喇叭
 * ================================================================ */
#define NAU88C10_AUDIO_PATH_MODE  0

/* ================================================================
 * 输出模式选择 (编译时切换)
 *   0: 内部功放 - SPKP/SPKN 驱动喇叭
 *   1: MOUT     - MONO 线路输出 (接外部功放/耳机)
 * ================================================================ */
#define NAU88C10_OUTPUT_MODE  0


// ==============================================================================
// 1. NAU88C10 I2C 设备地址
// 7-bit I2C Slave Address: 00011010 (0x1A)
// 注意: 有些文档可能标注为0x34，那是8-bit地址表示法(0x1A<<1)
#define NAU88C10_I2C_ADDR_7BIT      0x1A
  

#ifndef NAU88C10_DRIVER_H
#define NAU88C10_DRIVER_H

#include "bsp_common.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h" // For I2S configuration
#include "bsp_i2c.h" // 包含你的I2C总线初始化和句柄

/* --- NAU88C10 I2C 地址和寄存器定义 --- */

// NAU88C10的7位I2C从机地址 (根据数据手册 Figure 23，Device Address = 0011010b = 0x1A)
#define NAU88C10_I2C_ADDR_7BIT          0x1A

/* --- 常用寄存器地址定义 (根据数据手册 Table of Content -> 6.12 Register Description) --- */

#define NAU88C10_REG_SOFTWARE_RESET     0x00    // Software Reset
#define NAU88C10_REG_PWR_MGMT_1         0x01    // Power Management 1
#define NAU88C10_REG_PWR_MGMT_2         0x02    // Power Management 2
#define NAU88C10_REG_PWR_MGMT_3         0x03    // Power Management 3
#define NAU88C10_REG_AUDIO_IF_CTRL      0x04    // Audio Interface Control
#define NAU88C10_REG_COMPANDING         0x05    // Companding Control
#define NAU88C10_REG_CLK_CTRL_1         0x06    // Clock Control 1
#define NAU88C10_REG_CLK_CTRL_2         0x07    // Clock Control 2
#define NAU88C10_REG_DAC_CTRL           0x0A    // DAC Control
#define NAU88C10_REG_DAC_VOLUME         0x0B    // DAC Volume
#define NAU88C10_REG_ADC_CTRL           0x0E    // ADC Control
#define NAU88C10_REG_ADC_VOLUME         0x0F    // ADC Volume
#define NAU88C10_REG_IN_CTRL            0x2C    // Input Control (PGA, MICBIASV)
#define NAU88C10_REG_PGA_GAIN           0x2D    // PGA Gain Control
#define NAU88C10_REG_ADC_BOOST          0x2F    // ADC Boost Control
#define NAU88C10_REG_OUTPUT_CTRL        0x31    // Output Control (MOUTBST, SPKBST, TSEN, AOUTIMP)
#define NAU88C10_REG_SPK_MIXER_CTRL     0x32    // Speaker Mixer Control
#define NAU88C10_REG_SPK_GAIN_CTRL      0x36    // Speaker Gain Control
#define NAU88C10_REG_MONO_MIXER_CTRL    0x38    // MONO Mixer Control
#define NAU88C10_REG_OUTPUT_DRV_CTRL    0x45    // OUTPUT Driver Control (OVOP, MOUTMT, SPKMOUT)

/* --- NAU88C10 配置结构体 --- */
typedef struct {
    uint32_t sample_rate_hz;        // 采样率，例如 48000, 44100, 16000
    uint8_t bit_depth;              // 位深，例如 16, 24, 32
    bool master_mode;               // true: NAU88C10 作为 Master, false: NAU88C10 作为 Slave (推荐)
    bool use_pll;                   // 是否使用内部PLL生成时钟，true: 使用，false: 外部MCLK直连
    uint32_t mclk_freq_hz;          // 主时钟频率 (MCLK)，如果use_pll为true，此为PLL输入
    
    // 音频增益/音量
    int8_t  mic_pga_gain_db;        // 麦克风PGA增益 (-12.00 to +35.25 dB)
    int8_t  adc_digital_vol_db;     // ADC数字增益 (-127 to 0 dB in 0.5dB steps)
    int8_t  dac_volume_db;          // DAC输出音量 (-127 to 0 dB in 0.5dB steps)
    int8_t  speaker_gain_db;        // 扬声器增益 (-57 to +6 dB in 1dB steps)
 

} nau88c10_config_t;

/* --- 全局设备句柄 --- */
extern i2c_master_dev_handle_t g_nau88c10_i2c_dev_handle;
extern i2s_chan_handle_t g_i2s_tx_channel;
extern i2s_chan_handle_t g_i2s_rx_channel;


/* --- 函数声明 --- */

/**
 * @brief 初始化NAU88C10 I2C设备句柄
 * @return esp_err_t
 */
esp_err_t nau88c10_i2c_driver_init(void);

/**
 * @brief 向NAU88C10寄存器写入数据
 * @param reg_addr 寄存器地址 (0x00 - 0x7F)
 * @param value 写入的9位数据 (0x000 - 0x1FF)
 * @return esp_err_t
 */
esp_err_t nau88c10_write_reg(uint8_t reg_addr, uint16_t value);

/**
 * @brief 从NAU88C10寄存器读取数据
 * @param reg_addr 寄存器地址 (0x00 - 0x7F)
 * @param value 读取到的9位数据指针
 * @return esp_err_t
 */
esp_err_t nau88c10_read_reg(uint8_t reg_addr, uint16_t *value);

/**
 * @brief 初始化NAU88C10 CODEC所有功能
 *        包括其I2C配置和ESP32的I2S驱动配置
 * @param config NAU88C10配置结构体
 * @return esp_err_t
 */
esp_err_t nau88c10_init(const nau88c10_config_t *config);

/**
 * @brief 启用或禁用ADC路径
 * @param enable true为启用，false为禁用
 * @return esp_err_t
 */
esp_err_t nau88c10_enable_adc_path(bool enable);

/**
 * @brief 启用或禁用DAC路径
 * @param enable true为启用，false为禁用
 * @return esp_err_t
 */
esp_err_t nau88c10_enable_dac_path(bool enable);

/**
 * @brief 设置麦克风PGA增益
 * @param gain_db 增益值，范围 -12.00dB 至 +35.25dB (0.75dB步长)
 * @return esp_err_t
 */
esp_err_t nau88c10_set_mic_pga_gain(int8_t gain_db);

/**
 * @brief 设置ADC数字增益
 * @param gain_db 增益值，范围 -127dB 至 0dB (0.5dB步长)
 * @return esp_err_t
 */
esp_err_t nau88c10_set_adc_digital_gain(int8_t gain_db);

/**
 * @brief 设置DAC音量
 * @param volume_db 音量值，范围 -127dB 至 0dB (0.5dB步长)
 * @return esp_err_t
 */
esp_err_t nau88c10_set_dac_volume(int8_t volume_db);

/**
 * @brief 设置扬声器输出增益
 * @param gain_db 增益值，范围 -57dB 至 +6dB (1dB步长)
 * @return esp_err_t
 */
esp_err_t nau88c10_set_speaker_gain(int8_t gain_db);

/**
 * @brief 动态切换采样率 (支持MP3等常见格式)
 * @param sample_rate_hz 采样率 (8000/11025/12000/16000/22050/24000/32000/44100/48000)
 * @return esp_err_t
 */
esp_err_t nau88c10_set_sample_rate(uint32_t sample_rate_hz);

/**
 * @brief 初始化I2S双工通道 (TX+RX, 支持播放+录音)
 * @param sample_rate 初始采样率
 * @return esp_err_t
 */
esp_err_t nau88c10_i2s_init(uint32_t sample_rate);

/**
 * @brief 初始化I2S TX通道 (仅发送, 播放器用)
 * @param sample_rate 初始采样率
 * @return esp_err_t
 */
esp_err_t nau88c10_i2s_tx_init(uint32_t sample_rate);

/**
 * @brief 动态切换TX通道采样率 (更新NAU88C10寄存器 + 重建I2S时钟)
 * @param sample_rate 采样率
 * @param ch_count 声道数 (1=单声道, 2=立体声)
 * @return esp_err_t
 */
esp_err_t nau88c10_i2s_tx_set_sample_rate(int sample_rate, int ch_count);


#endif // NAU88C10_DRIVER_H


void nau88c10_task_create(void) ; 

#ifdef __cplusplus
}
#endif

#endif
