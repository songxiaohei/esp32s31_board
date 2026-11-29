#include "bsp_nau88c10.h"
#include "bsp_i2c.h"
// i2c_master_dev_handle_t g_nau88c10_i2c_dev_handle;
 /*
 
 NAU88C10 不是普通的：寄存器地址(8bit)+数据
而是：
    寄存器地址(7bit)+数据高位 + 数据低8位

    uint8_t buf[2];

buf[0] = ((reg << 1) & 0xFE) | ((val >> 8) & 0x01);
buf[1] = val & 0xFF;

这个是很多 Wolfson/NAU 系列 Codec 的特殊格式。
*/
static const char *TAG = "NAU88C10";

// // I2C 硬件抽象层配置实例
// static nau88c10_i2c_hal_config_t s_i2c_hal_config;
// static bool s_i2c_hal_initialized = false;

 

// NAU88C10 I2C 设备句柄
i2c_master_dev_handle_t g_nau88c10_i2c_dev_handle = NULL;

i2s_chan_handle_t g_i2s_tx_channel = NULL;
i2s_chan_handle_t g_i2s_rx_channel = NULL;

/* --- 内部辅助函数：dB值到寄存器值的转换 --- */

static uint16_t _nau88c10_pga_gain_to_reg_val(int8_t gain_db) {
    int val = (int)((float)(gain_db + 12) / 0.75f);
    if (val < 0) return 0x00;
    if (val > 0x3F) return 0x3F;
    return (uint16_t)val;
}

static uint16_t _nau88c10_adc_digital_gain_to_reg_val(int8_t gain_db) {
    // ADC Gain Range -127dB to 0dB @ 0.5dB increments
    // Register ADCGAIN[7:0] (0x0F)
    // 0x01 (-127dB) to 0xFF (0dB)
    // 0x00 is Unused/Muted (effectively -Infinity dB)
    if (gain_db == -127) return 0x01;
    if (gain_db >= 0) return 0xFF; // Max gain
    int val = 0xFF + (int)((float)gain_db * 2.0f); // 0.5dB steps: 0xFF(0dB) → 0x01(-127dB)
    if (val > 0xFF) return 0xFF;
    if (val < 0x01) return 0x01;
    return (uint16_t)val;
}

static uint16_t _nau88c10_dac_volume_to_reg_val(int8_t volume_db) {
    // DAC Volume Range: -127dB to 0dB (0.5dB increment)
    // Register DACGAIN[7:0] (0x0B)
    // 0x01 (-127dB) to 0xFF (0dB)
    // 0x00 is Digital Mute
    if (volume_db == -127) return 0x01;
    if (volume_db >= 0) return 0xFF;
    int val = 0xFF + (int)((float)volume_db * 2.0f); // 0.5dB steps: 0xFF(0dB) → 0x01(-127dB)
    if (val > 0xFF) return 0xFF;
    if (val < 0x01) return 0x01;
    return (uint16_t)val;
}

static uint16_t _nau88c10_speaker_gain_to_reg_val(int8_t gain_db) {
    // Speaker Gain Range: -57dB to +6dB (1dB increment)
    // Register SPKGAIN[5:0] (0x36)
    // 0x00 (-57dB) to 0x3F (+6dB)
    int val = (int)(gain_db + 57);
    if (val < 0) return 0x00;
    if (val > 0x3F) return 0x3F;
    return (uint16_t)val;
}

/* --- I2C 通信函数实现 --- */

esp_err_t nau88c10_i2c_driver_init(void) {
    if (g_i2c_bus_handle == NULL) {
        ESP_LOGE(TAG, "I2C master bus handle is NULL. Please initialize I2C bus first.");
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t nau88c10_i2c_dev_conf = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .scl_speed_hz    = I2C_MASTER_FREQ_HZ,
        .device_address  = NAU88C10_I2C_ADDR_7BIT,
    };

    ESP_LOGI(TAG, "Adding NAU88C10 device (0x%X) to I2C bus", NAU88C10_I2C_ADDR_7BIT);
    esp_err_t err = i2c_master_bus_add_device(g_i2c_bus_handle, &nau88c10_i2c_dev_conf, &g_nau88c10_i2c_dev_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add NAU88C10 device to I2C bus: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "NAU88C10 I2C device added successfully.");
    return ESP_OK;
}

esp_err_t nau88c10_write_reg(uint8_t reg_addr, uint16_t value) {
    if (g_nau88c10_i2c_dev_handle == NULL) {
        ESP_LOGE(TAG, "NAU88C10 I2C device not initialized.");
        return ESP_ERR_INVALID_STATE;
    }

    // According to Nuvoton CODEC I2C protocol (e.g., NAU88L25, similar to WM8731):
    // 16-bit word transfer: Bits [15:9] = 7-bit Register Address, Bits [8:0] = 9-bit Register Data
    // This 16-bit word is split into two 8-bit bytes for I2C transfer:
    // Byte 0: ((Reg_Addr & 0x7F) << 1) | ((Value >> 8) & 0x01)
    // Byte 1: (Value & 0xFF)
    uint8_t write_buf[2];
    write_buf[0] = ((reg_addr & 0x7F) << 1) | ((value >> 8) & 0x01);
    write_buf[1] = (uint8_t)(value & 0xFF);

    esp_err_t err = i2c_master_transmit(g_nau88c10_i2c_dev_handle, write_buf, sizeof(write_buf), I2C_MASTER_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NAU88C10 write_reg (0x%02X, 0x%03X) failed: %s", reg_addr, value, esp_err_to_name(err));
    } else {
        ESP_LOGD(TAG, "NAU88C10 write_reg (0x%02X, 0x%03X) OK", reg_addr, value);
    }
    return err;
}

esp_err_t nau88c10_read_reg(uint8_t reg_addr, uint16_t *value) {
    if (g_nau88c10_i2c_dev_handle == NULL) {
        ESP_LOGE(TAG, "NAU88C10 I2C device not initialized.");
        return ESP_ERR_INVALID_STATE;
    }
    if (value == NULL) {
        ESP_LOGE(TAG, "NULL pointer for value in read_reg");
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t write_buf[1]; // Only send the register address
    uint8_t read_buf[2];  // Will read two bytes
    
    // For read operations with NAU88C10, it's a bit more nuanced.
    // The datasheet's Figure 25 "2-Wire Read Sequence" implies a two-step process:
    // 1. Master transmits Slave Address (write mode) + Reg_Addr in a single byte (0x1A + 0xXX)
    // 2. Master sends REPEATED START, then Slave Address (read mode)
    // 3. Master reads two bytes (16-bit data)
    // The i2c_master_transmit_receive handles this sequence automatically for (addr_len=1, data_len=2)
    // For 9-bit registers, the value will typically be in the lower 9 bits of the 16-bit read.
    write_buf[0] = (reg_addr & 0x7F) << 1; // Send 7-bit register address left-shifted (packed format: bit[0] reserved for data bit[8])

    esp_err_t err = i2c_master_transmit_receive(g_nau88c10_i2c_dev_handle, write_buf, sizeof(write_buf), read_buf, sizeof(read_buf), I2C_MASTER_TIMEOUT_MS);
    
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NAU88C10 read_reg (0x%02X) failed: %s", reg_addr, esp_err_to_name(err));
        *value = 0xFFFF; // Indicate error
    } else {
        *value = ((uint16_t)read_buf[0] << 8) | read_buf[1];
        // For 9-bit registers, specifically mask out the unused bits (top 7) if needed, otherwise treat as 16-bit.
        // For simplicity, we assume the relevant 9 bits are already aligned to 0x0XXX in the 16-bit word.
        *value &= 0x1FF; // Mask to 9 bits
        ESP_LOGD(TAG, "NAU88C10 read_reg (0x%02X) = 0x%03X", reg_addr, *value);
    }
    return err;
}
 

esp_err_t nau88c10_init(const nau88c10_config_t *config) {
    esp_err_t ret;

    // 1. 初始化NAU88C10 I2C设备句柄
    if (!g_nau88c10_i2c_dev_handle) {
        ret = nau88c10_i2c_driver_init();
        if (ret != ESP_OK) return ret;
    }

    ESP_LOGI(TAG, "Initializing NAU88C10 with Sample Rate: %ld Hz, Bit Depth: %d", config->sample_rate_hz, config->bit_depth);

    // 2. 软件复位 (Software Reset)
    // Register 0x00, 任何写入都会将所有寄存器复位到默认值
    ret = nau88c10_write_reg(NAU88C10_REG_SOFTWARE_RESET, 0x000);
    if (ret != ESP_OK) return ret;
    vTaskDelay(pdMS_TO_TICKS(100)); // 留出足够时间给芯片复位

    // 3. 电源管理 (Power Management - 根据数据手册 Table 27/28 & 6.11.4 Power Up/Down Sequencing)
    // Power Management 1 (0x01): DCBUFEN, PLLEN, MICBIASEN, ABIASEN, IOBUFEN, REFIMP
    // 默认值: 0x000 (所有禁用)
    // 建议的设置: 启用模拟偏置 (ABIASEN[3]), I/O缓冲 (IOBUFEN[2]), 麦克风偏置 (MICBIASEN[4])
    // REFIMP[1:0] 控制 VREF 偏置电阻。0x03 (3kΩ) 提供更好的 PSRR，但启动会慢一点
    uint16_t pwr_mgmt1_val = (1 << 8) | (1 << 3) | (1 << 2) | (1 << 4) | 0x03; // DCBUFEN, ABIASEN, IOBUFEN, MICBIASEN, REFIMP = 11 (3kΩ)
    if (config->use_pll) {
        pwr_mgmt1_val |= (1 << 5); // PLLEN, 如果使用PLL则启用
    }
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_1, pwr_mgmt1_val);
    if (ret != ESP_OK) return ret;
    vTaskDelay(pdMS_TO_TICKS(50));  // 等待 VREF/MICBIAS 稳定

    // Power Management 2 (0x02): BSTEN, PGAEN, ADCEN
    // 默认值: 0x000 (所有禁用)
#if NAU88C10_AUDIO_PATH_MODE == 0
    // I2S环回模式: 需要 ADC (用于采集麦克风)
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_2, (1 << 4) | (1 << 2) | (1 << 0));
    // BSTEN, PGAEN, ADCEN
#else
    // 内部直通模式: 只需 PGA + Boost (信号走模拟旁路, 不经 ADC)
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_2, (1 << 4) | (1 << 2));
    // BSTEN, PGAEN (ADCEN=0, 不经过 ADC)
#endif
    if (ret != ESP_OK) return ret;
    vTaskDelay(pdMS_TO_TICKS(10));  // 等待 PGA/Boost 启动

    // Power Management 3 (0x03): MOUTEN, NSPKEN, PSPKEN, MOUTMXEN, SPKMXEN, DACEN
    // 默认值: 0x000 (所有禁用)
#if NAU88C10_OUTPUT_MODE == 0
    // 内部功放模式: SPKP/SPKN → 喇叭
    // ⚠️ 安全上电: 先不启用 DAC (DACEN=0), 等所有寄存器配完再启用,
    //    避免配置期间的瞬态冲击 (pop) 直接打到喇叭
#if NAU88C10_AUDIO_PATH_MODE == 0
    // I2S环回: DAC 最后启用 (此处只开 SPK 缓冲和混音器)
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3,
        (1 << 6) | (1 << 5) | (1 << 2));
    // NSPKEN, PSPKEN, SPKMXEN (DACEN=0, 稍后启用)
#else
    // 内部直通: 禁用 DAC (模拟旁路不经过DAC, 避免DAC空闲输出引入直流)
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3,
        (1 << 6) | (1 << 5) | (1 << 2));
    // NSPKEN, PSPKEN, SPKMXEN (DACEN=0)
#endif
#else
    // MOUT 模式: MONO 线路输出
#if NAU88C10_AUDIO_PATH_MODE == 0
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3,
        (1 << 7) | (1 << 3) | (1 << 0));
    // MOUTEN, MOUTMXEN, DACEN
#else
    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3,
        (1 << 7) | (1 << 3));
    // MOUTEN, MOUTMXEN (DACEN=0)
#endif
#endif
    if (ret != ESP_OK) return ret;
    vTaskDelay(pdMS_TO_TICKS(10));  // 等待功放/输出启动

    // 4. 时钟控制 (Clock Control - 0x06, 0x07)
    // 配置 MCLKSEL, BCLKSEL, CLKIOEN
    // 这里我们假设 ESP32-S3 作为 I2S Master，NAU88C10 作为 I2S Slave
    // CLKIOEN[0] = 0b0 (Slave Mode in Table 6.15.3, but 6.9.1 Master/Slave logic says 0 for Slave Mode)
    // MCLKSEL[2:0] (0x06) - 内部主时钟源选择。Slave模式下通常 PLL Bypassed (0b000)
    // BCLKSEL[2:0] (0x06) - BCLK 分频比。Slave模式下由外部 BCLK 信号提供，此设置通常不影响外部接口。
    uint16_t clk_ctrl1_val = (0 << 0); // CLKIOEN = 0 (Slave Mode)
    // MCLKSEL[2:0] = 0b000 (MCLK bypassed)
    // BCLKSEL[2:0] = 0b000 (BCLK=MCLK/1, if master. For slave, it is ignored here, master provides BCLK)
    ret = nau88c10_write_reg(NAU88C10_REG_CLK_CTRL_1, (0 << 5) | (0 << 2) | clk_ctrl1_val);
    if (ret != ESP_OK) return ret;

    // SMPLR[3:1] (0x07) - ADC/DAC数字滤波器分频比: Fs = MCLK / divider
    // SCLKEN[0] (0x07) - 慢时钟使能
    // ⚠️ 此表基于 MCLK = 4.096 MHz (256×16kHz), 不是手册默认的12.288MHz!
    uint16_t smplr_val = 0x000;
    uint8_t smplr_bits = 0x00;
    // SMPLR映射: 000=÷256, 001=÷384, 010=÷512, 011=÷768, 100=÷1024, 101=÷1536
    if      (config->sample_rate_hz == 16000) smplr_bits = 0x00; // MCLK/256 = 16kHz ✓
    else if (config->sample_rate_hz == 8000)  smplr_bits = 0x02; // MCLK/512 = 8kHz ✓
    else if (config->sample_rate_hz == 48000) smplr_bits = 0x00; // 约16kHz(非精确, MCLK=4.096M不支持48k)
    else if (config->sample_rate_hz == 32000) smplr_bits = 0x01; // 约10.7kHz
    else if (config->sample_rate_hz == 24000) smplr_bits = 0x02; // 8kHz
    else {
        ESP_LOGW(TAG, "Unsupported SR %ld Hz for MCLK=4.096M, using SMPLR=000", config->sample_rate_hz);
    }
    smplr_val |= (smplr_bits << 1) | (1 << 0); // SMPLR[2:0] (bits 2-0 are SMPLR[2:0], not 3-1) + SCLKEN[0] = 1 (Enable Slow Clock)
    // Note: Datasheet Table 6.15.4 indicates SMPLR[3:1] but Table 20 and 0x07 register map shows SMPLR[2:0].
    // Assuming SMPLR is 3 bits in total, SMPLR[2:0] from register map (0x07, D3-D1)
    ret = nau88c10_write_reg(NAU88C10_REG_CLK_CTRL_2, smplr_val);
    if (ret != ESP_OK) return ret;

    // 5. 音频接口控制 (Audio Interface Control - 0x04)
    // 配置 I2S 模式, 位深 WLEN[6:5], BCLK极性 BCLKP[8], FS极性 FSP[7], 数据相位 DACPHS[2]/ADCPHS[1]
    uint16_t audio_if_ctrl_val = 0x000; // Default 0x050
    // AIFMT[4:3] (0x04): 00=RJ, 01=LJ, 10=I2S, 11=PCM. 这里选择 I2S -> 10b
    audio_if_ctrl_val |= (1 << 4); // AIFMT[4]=1, AIFMT[3]=0 (默认)

    // 位深 WLEN[6:5] (0x04): 00=16bit, 01=20bit, 10=24bit, 11=32bit
    uint8_t wlen_bits = 0x00;
    if (config->bit_depth == 16) wlen_bits = 0x00;
    else if (config->bit_depth == 20) wlen_bits = 0x01;
    else if (config->bit_depth == 24) wlen_bits = 0x02;
    else if (config->bit_depth == 32) wlen_bits = 0x03;
    else {
        ESP_LOGW(TAG, "Unsupported bit depth: %d, defaulting to 16-bit", config->bit_depth);
    }
    audio_if_ctrl_val |= (wlen_bits << 5); // WLEN[6:5]

    // BCLKP[8] (0x04) 和 FSP[7] (0x04) 极性。通常为 Normal 0。
    audio_if_ctrl_val |= (0 << 8) | (0 << 7); // BCLKP=0, FSP=0 (Normal)
    
    // DACPHS[2], ADCPHS[1] = 0 (Left phase) for standard I2S
    audio_if_ctrl_val |= (0 << 2) | (0 << 1);

    ret = nau88c10_write_reg(NAU88C10_REG_AUDIO_IF_CTRL, audio_if_ctrl_val);
    if (ret != ESP_OK) return ret;

    // 回读验证: 确认音频接口寄存器写入正确
    uint16_t if_readback = 0;
    nau88c10_read_reg(NAU88C10_REG_AUDIO_IF_CTRL, &if_readback);
    uint16_t adc_readback = 0;
    nau88c10_read_reg(NAU88C10_REG_PWR_MGMT_2, &adc_readback);
    ESP_LOGI(TAG, "Reg check: AUDIO_IF=0x%03X (expect 0x%03X), PWR2=0x%03X (ADCEN=%d)",
             if_readback, audio_if_ctrl_val, adc_readback, (adc_readback >> 0) & 1);

    // 6. 麦克风输入配置 (Input Control - 0x2C)
    // MICBIASV[8:7]: 00=0.9*VDDA, 01=0.65*VDDA, 10=0.75*VDDA, 11=0.50*VDDA
    // NMICPGA[1]: 0=MICN断开(PGA负端接VREF, 单端模式), 1=MICN连接到PGA负端(差分模式)
    // PMICPGA[0]: 0=PGA正端接VREF(静音), 1=PGA正端接MICP
    //
    // ⚠️ 麦克风类型选择 (请根据实际硬件修改):
    //    - 单端驻极体麦克风 → NMICPGA=0, PMICPGA=1 (推荐, 避免MICN浮空引入直流)
    //    - 差分MEMS麦克风   → NMICPGA=1, PMICPGA=1
#if 1  // 改为 0 使用差分输入
    // 单端模式: PGA正端=MICP, PGA负端=VREF (减少直流偏移)
    ret = nau88c10_write_reg(NAU88C10_REG_IN_CTRL, (0x00 << 7) | (0 << 1) | (1 << 0));
    ESP_LOGI(TAG, "Input mode: Single-ended (NMICPGA=0, PMICPGA=1)");
#else
    // 差分模式: PGA正端=MICP, PGA负端=MICN
    ret = nau88c10_write_reg(NAU88C10_REG_IN_CTRL, (0x00 << 7) | (1 << 1) | (1 << 0));
    ESP_LOGI(TAG, "Input mode: Differential (NMICPGA=1, PMICPGA=1)");
#endif
    if (ret != ESP_OK) return ret;

    // PGA 增益 (0x2D)
    ret = nau88c10_set_mic_pga_gain(config->mic_pga_gain_db);
    if (ret != ESP_OK) return ret;

#if NAU88C10_AUDIO_PATH_MODE == 0
    // --- I2S环回模式: 需要 ADC 通路配置 ---
    // ADC Boost (0x2F): PGABST, PMICBSTGAIN
    // PGABST[8]: 0=+0dB, 1=+20dB ← 之前为 0, 麦克风信号幅度太低 (峰值仅 373~756,
    //   服务器端 silero VAD 检测勉强、说话轻一点就漏检)。开启 +20dB 后峰值约 3000~8000。
    ret = nau88c10_write_reg(NAU88C10_REG_ADC_BOOST, (1 << 8) | (0x06 << 4));
    if (ret != ESP_OK) return ret;

    // ADC Digital Gain (0x0F)
    ret = nau88c10_set_adc_digital_gain(config->adc_digital_vol_db);
    if (ret != ESP_OK) return ret;
    
    // ADC Control (0x0E): HPFEN, HPFAM, HPF, ADCOS, ADCPL
    // HPFEN=0 关闭高通滤波, 保留完整频谱给WakeNet
    ret = nau88c10_write_reg(NAU88C10_REG_ADC_CTRL,
        (0 << 8) | (0 << 7) | (0x00 << 4) | (1 << 3) | (0 << 0));
    if (ret != ESP_OK) return ret;
#else
    // --- 内部直通模式: 模拟旁路不经过ADC, 跳过ADC相关寄存器 ---
    // PGA Boost (0x2F): PGABST 仍可用于模拟旁路增益
    // PGABST[8]: 0=+0dB, 1=+20dB ← 开启, 提升麦克风信号幅度 (与 I2S 环回模式一致)
    ret = nau88c10_write_reg(NAU88C10_REG_ADC_BOOST, (1 << 8) | (0x06 << 4));
    if (ret != ESP_OK) return ret;
    ESP_LOGI(TAG, "Bypass mode: ADC path skipped, PGA Boost configured for analog bypass");
#endif

#if NAU88C10_AUDIO_PATH_MODE == 0
    // 7. DAC 输出和音量配置 (仅I2S环回模式需要)
    // DAC Control (0x0A): DACMT, DEEMP, DACOS, AUTOMT, DACPL
    // DACOS[3]: 0=64x, 1=128x oversampling (best performance)
    // AUTOMT[2]: 1=Auto Mute (无信号时自动静音, 防止空闲时DAC输出直流)
    ret = nau88c10_write_reg(NAU88C10_REG_DAC_CTRL, (0 << 6) | (0 << 4) | (1 << 3) | (1 << 2) | (0 << 0));
    // DACMT=0, DEEMP=0, DACOS=1(128x), AUTOMT=1(自动静音), DACPL=0
    if (ret != ESP_OK) return ret;

    // DAC 音量 (0x0B)
    ret = nau88c10_set_dac_volume(config->dac_volume_db);
    if (ret != ESP_OK) return ret;
#else
    // 内部直通模式: DAC已断电, 跳过DAC寄存器配置
    ESP_LOGI(TAG, "Bypass mode: DAC registers skipped (DAC powered off)");
#endif

    // 8. 扬声器和单端输出 (MOUT/SPKOUT) 配置
    // Output Control (0x31): MOUTBST, SPKBST, TSEN, AOUTIMP
    // 默认值 0x002
    // MOUTBST[3]/SPKBST[2]: 0=1.0xVREF, 1=1.5xVREF (输出幅度增益)
    // TSEN[1]: Thermal ShutDown Enable
    // AOUTIMP[0]: 0=~1kΩ, 1=~30kΩ (Analog Output Impedance for line-level)
    ret = nau88c10_write_reg(NAU88C10_REG_OUTPUT_CTRL, (0 << 3) | (1 << 2) | (1 << 1) | (0 << 0)); // SPKBST=1.5xVREF (+3.5dB), TSEN=1(热关断保护), AOUTIMP=0
    if (ret != ESP_OK) return ret;

    // Speaker Mixer Control (0x32): BYPSPK, DACSPK
    // BYPSPK[1]: 0=D/C, 1=Connected (Boost→Speaker Mixer)
    // DACSPK[0]: 0=D/C, 1=Connected (DAC→Speaker Mixer)
#if NAU88C10_AUDIO_PATH_MODE == 0
    // I2S环回: DAC → 扬声器混音器
    ret = nau88c10_write_reg(NAU88C10_REG_SPK_MIXER_CTRL, (0 << 1) | (1 << 0));
#else
    // 内部直通: PGA/Boost → 扬声器混音器 (模拟旁路，绕过ADC/DAC)
    ret = nau88c10_write_reg(NAU88C10_REG_SPK_MIXER_CTRL, (1 << 1) | (0 << 0));
#endif
    if (ret != ESP_OK) return ret;

    // Speaker Gain Control (0x36)
    ret = nau88c10_set_speaker_gain(config->speaker_gain_db);
    if (ret != ESP_OK) return ret;

    // MONO Mixer Control (0x38): MXMUTE, BYPMOUT, DACMOUT
    // BYPMOUT[1]: 0=D/C, 1=Connected (Boost→MONO Mixer)
    // DACMOUT[0]: 0=D/C, 1=Connected (DAC→MONO Mixer)
#if NAU88C10_AUDIO_PATH_MODE == 0
    // I2S环回: DAC → MONO混音器
    ret = nau88c10_write_reg(NAU88C10_REG_MONO_MIXER_CTRL, (0 << 6) | (0 << 1) | (1 << 0));
#else
    // 内部直通: PGA/Boost → MONO混音器 (模拟旁路)
    ret = nau88c10_write_reg(NAU88C10_REG_MONO_MIXER_CTRL, (0 << 6) | (1 << 1) | (0 << 0));
#endif
    if (ret != ESP_OK) return ret;

    // Output Driver Control (0x45): SPKMOUT, MOUTMT, HVOPU, HVOP
    // 默认值 0x001
#if NAU88C10_OUTPUT_MODE == 0
    // 功放模式: 扬声器走 SPKP/SPKN, MOUT 静音
    ret = nau88c10_write_reg(NAU88C10_REG_OUTPUT_DRV_CTRL,
        (0 << 5) | (1 << 4) | (0 << 2) | (config->mclk_freq_hz > 36000000 ? 1 : 0));
    // SPKMOUT=0, MOUTMT=1(MUTE)
#else
    // MOUT 模式: MONO 正常输出
    ret = nau88c10_write_reg(NAU88C10_REG_OUTPUT_DRV_CTRL,
        (0 << 5) | (0 << 4) | (0 << 2) | (config->mclk_freq_hz > 36000000 ? 1 : 0));
    // SPKMOUT=0, MOUTMT=0(不静音)
#endif
    if (ret != ESP_OK) return ret;
    
    // 9. PLL配置 (如果 config->use_pll 为 true)
    if (config->use_pll) {
        ESP_LOGW(TAG, "Full PLL calculation is complex. Please implement it based on your actual clock and sample rate.");
    }

#if NAU88C10_OUTPUT_MODE == 0 && NAU88C10_AUDIO_PATH_MODE == 0
    // 10. 安全上电最后一步: 先静音 → 启用 DAC → 等稳定 → 解除静音
    //     DACMT=1 保证启用瞬间喇叭不会收到瞬态冲击 (pop/DC)
    ret = nau88c10_write_reg(NAU88C10_REG_DAC_CTRL,
        (1 << 6) | (0 << 4) | (1 << 3) | (1 << 2) | (0 << 0));
    // DACMT=1(数字静音), DACOS=1(128x), AUTOMT=1(无信号自动静音)
    if (ret != ESP_OK) return ret;

    ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3,
        (1 << 6) | (1 << 5) | (1 << 2) | (1 << 0));
    // NSPKEN, PSPKEN, SPKMXEN, DACEN (全部启用, 但 DAC 处于静音状态)
    if (ret != ESP_OK) return ret;
    vTaskDelay(pdMS_TO_TICKS(50));  // 等 DAC 输出稳定

    // 解除数字静音, AUTOMT=1 保证无信号时 DAC 自动重新静音
    ret = nau88c10_write_reg(NAU88C10_REG_DAC_CTRL,
        (0 << 6) | (0 << 4) | (1 << 3) | (1 << 2) | (0 << 0));
    // DACMT=0(解除静音), DACOS=1(128x), AUTOMT=1
    if (ret != ESP_OK) return ret;
    ESP_LOGI(TAG, "DAC enabled (safe power-up: mute→enable→unmute)");
#endif

    // === 全部寄存器回读验证 ===
    uint16_t r[11];
    const char *names[] = {"PWR1","PWR2","PWR3","AIF","CLK1","CLK2","ADCCTL","ADCVOL","IN","PGA","BST"};
    uint8_t regs[] = {0x01,0x02,0x03,0x04,0x06,0x07,0x0E,0x0F,0x2C,0x2D,0x2F};
    for (int i = 0; i < 11; i++) nau88c10_read_reg(regs[i], &r[i]);
    ESP_LOGI(TAG, "=== REG DUMP ===");
    for (int i = 0; i < 11; i++) {
        printf("  %s(0x%02X)=0x%03X ", names[i], regs[i], r[i]);
        if ((i+1) % 4 == 0) printf("\n");
    }
    printf("\n================\n");

    return ESP_OK;
}

esp_err_t nau88c10_enable_adc_path(bool enable) {
    uint16_t reg_val;
    esp_err_t ret = nau88c10_read_reg(NAU88C10_REG_PWR_MGMT_2, &reg_val);
    if (ret != ESP_OK) return ret;

    if (enable) {
        reg_val |= (1 << 0); // Set ADCEN[0]
    } else {
        reg_val &= ~(1 << 0); // Clear ADCEN[0]
    }
    return nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_2, reg_val);
}

esp_err_t nau88c10_enable_dac_path(bool enable) {
    uint16_t reg_val;
    esp_err_t ret;

    if (enable) {
        // ① 先设置 DAC 数字静音, 防止启用瞬间的瞬态冲击打到喇叭
        ret = nau88c10_write_reg(NAU88C10_REG_DAC_CTRL,
            (1 << 6) | (0 << 4) | (1 << 3) | (1 << 2) | (0 << 0));
        // DACMT=1(静音), DACOS=1(128x), AUTOMT=1
        if (ret != ESP_OK) return ret;

        // ② 启用 DAC 电源
        ret = nau88c10_read_reg(NAU88C10_REG_PWR_MGMT_3, &reg_val);
        if (ret != ESP_OK) return ret;
        reg_val |= (1 << 0); // Set DACEN[0]
        ret = nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3, reg_val);
        if (ret != ESP_OK) return ret;
        vTaskDelay(pdMS_TO_TICKS(20)); // 等 DAC 输出稳定

        // ③ 解除数字静音, AUTOMT 会在无信号时自动重新静音
        return nau88c10_write_reg(NAU88C10_REG_DAC_CTRL,
            (0 << 6) | (0 << 4) | (1 << 3) | (1 << 2) | (0 << 0));
        // DACMT=0(解除静音), DACOS=1(128x), AUTOMT=1
    } else {
        // 关闭时: 先静音, 再关 DAC 电源, 避免关闭瞬态冲击喇叭
        ret = nau88c10_write_reg(NAU88C10_REG_DAC_CTRL,
            (1 << 6) | (0 << 4) | (1 << 3) | (1 << 2) | (0 << 0));
        // DACMT=1(静音)
        if (ret != ESP_OK) return ret;

        ret = nau88c10_read_reg(NAU88C10_REG_PWR_MGMT_3, &reg_val);
        if (ret != ESP_OK) return ret;
        reg_val &= ~(1 << 0); // Clear DACEN[0]
        return nau88c10_write_reg(NAU88C10_REG_PWR_MGMT_3, reg_val);
    }
}

esp_err_t nau88c10_set_mic_pga_gain(int8_t gain_db) {
    if (gain_db < -12 || gain_db > 35) {
        ESP_LOGW(TAG, "Mic PGA gain %d dB out of valid range (-12 to +35.25 dB). Clamping.", gain_db);
        if (gain_db < -12) gain_db = -12;
        if (gain_db > 35) gain_db = 35;
    }
    uint16_t pga_reg_val = _nau88c10_pga_gain_to_reg_val(gain_db);
    uint16_t current_val;
    esp_err_t ret = nau88c10_read_reg(NAU88C10_REG_PGA_GAIN, &current_val);
    if (ret != ESP_OK) return ret;
    
    current_val = (current_val & ~0x3F) | pga_reg_val; // Update PGAGAIN[5:0]
    ret = nau88c10_write_reg(NAU88C10_REG_PGA_GAIN, current_val);
    // 回读验证
    uint16_t verify;
    nau88c10_read_reg(NAU88C10_REG_PGA_GAIN, &verify);
    ESP_LOGI(TAG, "PGA gain set: %d dB → reg=0x%02X (verify=0x%02X, PGAGAIN=%d)",
             gain_db, current_val, verify, verify & 0x3F);
    return ret;
}

esp_err_t nau88c10_set_adc_digital_gain(int8_t gain_db) {
    if (gain_db < -127 || gain_db > 0) {
        ESP_LOGW(TAG, "ADC digital gain %d dB out of valid range (-127 to 0 dB). Clamping.", gain_db);
        if (gain_db < -127) gain_db = -127;
        if (gain_db > 0) gain_db = 0;
    }
    uint16_t adc_gain_val = _nau88c10_adc_digital_gain_to_reg_val(gain_db);
    return nau88c10_write_reg(NAU88C10_REG_ADC_VOLUME, adc_gain_val);
}

esp_err_t nau88c10_set_dac_volume(int8_t volume_db) {
    if (volume_db < -127 || volume_db > 0) {
        ESP_LOGW(TAG, "DAC volume %d dB out of valid range (-127 to 0 dB). Clamping.", volume_db);
        if (volume_db < -127) volume_db = -127;
        if (volume_db > 0) volume_db = 0;
    }
    uint16_t dac_reg_val = _nau88c10_dac_volume_to_reg_val(volume_db);
    return nau88c10_write_reg(NAU88C10_REG_DAC_VOLUME, dac_reg_val);
}

esp_err_t nau88c10_set_speaker_gain(int8_t gain_db) {
    if (gain_db < -57 || gain_db > 6) {
        ESP_LOGW(TAG, "Speaker gain %d dB out of valid range (-57 to +6 dB). Clamping.", gain_db);
        if (gain_db < -57) gain_db = -57;
        if (gain_db > 6) gain_db = 6;
    }
    uint16_t spk_reg_val = _nau88c10_speaker_gain_to_reg_val(gain_db);
    uint16_t current_val;
    esp_err_t ret = nau88c10_read_reg(NAU88C10_REG_SPK_GAIN_CTRL, &current_val);
    if (ret != ESP_OK) return ret;

    current_val = (current_val & ~0x3F) | spk_reg_val; // Update SPKGAIN[5:0]
    return nau88c10_write_reg(NAU88C10_REG_SPK_GAIN_CTRL, current_val);
}
 
 
esp_err_t nau88c10_read_chip_ids(uint16_t *silicon_rev, uint16_t *i2c_id, uint16_t *additional_id) {
    esp_err_t ret = ESP_OK;
    uint16_t val;

    if (!g_nau88c10_i2c_dev_handle) {
        ESP_LOGE(TAG, "NAU88C10 I2C device not initialized.");
        return ESP_ERR_INVALID_STATE;
    }

    // Read Silicon Revision (Register 0x3E)
    if (silicon_rev) {
        ret = nau88c10_read_reg(0x3E, &val);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read Silicon Revision (0x3E)");
            return ret;
        }
        *silicon_rev = val;
        ESP_LOGI(TAG, "NAU88C10 Silicon Revision (0x3E): 0x%03X", *silicon_rev);
    }

    // Read 2-WIRE ID (Register 0x3F)
    if (i2c_id) {
        ret = nau88c10_read_reg(0x3F, &val);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read 2-WIRE ID (0x3F)");
            return ret;
        }
        *i2c_id = val;
        ESP_LOGI(TAG, "NAU88C10 2-WIRE ID (0x3F): 0x%03X (Expected 0x01A)", *i2c_id);
    }
    
    // Read Additional ID (Register 0x40)
    if (additional_id) {
        ret = nau88c10_read_reg(0x40, &val);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to read Additional ID (0x40)");
            return ret;
        }
        *additional_id = val;
        ESP_LOGI(TAG, "NAU88C10 Additional ID (0x40): 0x%03X", *additional_id);
    }

    // You can also read 0x41 (Reserved) if needed for debugging, but it's not strictly an "ID"
    // For example:
    // uint16_t reserved_id;
    // ret = nau88c10_read_reg(0x41, &reserved_id);
    // if (ret == ESP_OK) {
    //     ESP_LOGI(TAG, "NAU88C10 Reserved ID (0x41): 0x%03X", reserved_id);
    // }

    return ret;
}

/* ========================================================================== */
/*  I2S 环回模式: 音频环回任务 (从 ADC 读取 → 写入 DAC)                      */
/* ========================================================================== */
#if NAU88C10_AUDIO_PATH_MODE == 0

#define LOOPBACK_BUF_SIZE   2048    // 每次传输 2KB (512个立体声采样点)

#if 0  // 已废弃: 环回由 audio_pipeline 管理
static void audio_loopback_task(void *pvParameters)
{
    size_t bytes_read = 0;
    size_t bytes_written = 0;
    esp_err_t ret;

    if (g_i2s_rx_channel == NULL || g_i2s_tx_channel == NULL) {
        ESP_LOGE(TAG, "I2S channels not initialized!");
        vTaskDelete(NULL);
        return;
    }

    // 分配双缓冲区：RX 和 TX 各一个 (内部DRAM, 共4KB)
    int16_t *rx_buf = (int16_t *)heap_caps_calloc(1, LOOPBACK_BUF_SIZE,
                                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int16_t *tx_buf = (int16_t *)heap_caps_calloc(1, LOOPBACK_BUF_SIZE,
                                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!rx_buf || !tx_buf) {
        ESP_LOGE(TAG, "Failed to allocate audio buffers!");
        if (rx_buf) heap_caps_free(rx_buf);
        if (tx_buf) heap_caps_free(tx_buf);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "Audio buffers: %d bytes x2", LOOPBACK_BUF_SIZE);

    // 先启用 RX，再启用 TX
    ESP_ERROR_CHECK(i2s_channel_enable(g_i2s_rx_channel));
    ESP_ERROR_CHECK(i2s_channel_enable(g_i2s_tx_channel));

    ESP_LOGI(TAG, "=== 麦克风→扬声器 环回启动 ===");
    ESP_LOGI(TAG, "路径: MIC→PGA→ADC→I2S(RX)→ESP32→I2S(TX)→DAC→SPK_MIXER→功放→喇叭");

    uint32_t loop_cnt = 0;

    while (1) {
        // 从 NAU88C10 ADC 读取麦克风数据
        ret = i2s_channel_read(g_i2s_rx_channel, rx_buf, LOOPBACK_BUF_SIZE,
                               &bytes_read, portMAX_DELAY);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "I2S RX read error: %s", esp_err_to_name(ret));
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        if (bytes_read > 0) {
            int sample_count = bytes_read / sizeof(int16_t);

            // 每50次打印一次麦克风数据
            if ((loop_cnt % 50) == 0) {
                int16_t *samples = rx_buf;
                int32_t sum = 0;
                int16_t peak = 0;
                for (int i = 0; i < sample_count; i++) {
                    int16_t s = samples[i];
                    sum += s;
                    if (s > peak) peak = s;
                    else if (-s > peak) peak = -s;
                }
                printf("[MIC] #%lu: read=%d bytes, samples=%d, peak=%d, avg=%d | ",
                       loop_cnt, (int)bytes_read, sample_count, peak,
                       (int)(sum / sample_count));
                for (int i = 0; i < 8 && i < sample_count; i++) {
                    printf("%d ", samples[i]);
                }
                printf("\n");
            }
            loop_cnt++;

            // 麦克风数据直接发送到DAC播放
            memcpy(tx_buf, rx_buf, bytes_read);
            ret = i2s_channel_write(g_i2s_tx_channel, tx_buf, bytes_read,
                                    &bytes_written, portMAX_DELAY);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "I2S TX write error: %s", esp_err_to_name(ret));
            }
        }
    }

    // 清理 (正常情况下不会到达)
    i2s_channel_disable(g_i2s_tx_channel);
    i2s_channel_disable(g_i2s_rx_channel);
    heap_caps_free(rx_buf);
    heap_caps_free(tx_buf);
    vTaskDelete(NULL);
}
#endif  // 已废弃

/* ========================================================================== */
/*  I2S 双工驱动初始化 (ESP32为主机, NAU88C10为从机)                         */
/* ========================================================================== */
static esp_err_t nau88c10_i2s_duplex_init(uint32_t sample_rate_hz)
{
    esp_err_t ret;

    /* Step 0: 给 DIN (GPIO8) 加下拉, 防止 NAU88C10 ADCOUT 未驱动时浮空读到全1 */
    gpio_config_t din_pulldown = {
        .pin_bit_mask = (1ULL << NAU8810_I2S_DIN_IO_NUM),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    gpio_config(&din_pulldown);

    /* Step 1: 创建 I2S 双工通道 (TX+RX 共享 BCLK/WS) */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    /* 增大 DMA 缓冲: 6 描述符 × 480 帧 = 2880 帧 (~180ms @16kHz),
     * 减少 MP3 连续写入时的 underrun 破音 (默认 8×256=2048 帧偏小) */
    chan_cfg.dma_desc_num = 6;
    chan_cfg.dma_frame_num = 480;
    ret = i2s_new_channel(&chan_cfg, &g_i2s_tx_channel, &g_i2s_rx_channel);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Step 2: 配置标准 I2S 模式 (16-bit, 立体声, MCLK=256×Fs) */
    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = sample_rate_hz,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple = 256,                       // MCLK = 256 × Fs, NAU88C10需要此时钟
        },
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = NAU8810_I2S_MCLK_IO_NUM,    // MCLK输出给NAU88C10
            .bclk = NAU8810_I2S_BCLK_IO_NUM,
            .ws   = NAU8810_I2S_WS_IO_NUM,
            .dout = NAU8810_I2S_DOUT_IO_NUM,    // ESP32 TX → NAU88C10 DACIN
            .din  = NAU8810_I2S_DIN_IO_NUM,     // ESP32 RX ← NAU88C10 ADCOUT
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };

    /* 初始化 TX 和 RX 通道 */
    ret = i2s_channel_init_std_mode(g_i2s_tx_channel, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TX i2s_channel_init_std_mode failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ret = i2s_channel_init_std_mode(g_i2s_rx_channel, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "RX i2s_channel_init_std_mode failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "I2S duplex init OK: %ld Hz, 16-bit, MCLK=%ld Hz",
             sample_rate_hz, sample_rate_hz * 256);
    return ESP_OK;
}

/* ========================================================================== */
/*  动态切换采样率 (同时更新NAU88C10寄存器 + 重建I2S时钟)                     */
/* ========================================================================== */
esp_err_t nau88c10_set_sample_rate(uint32_t sample_rate_hz)
{
    // 验证常见采样率
    static const uint32_t valid_rates[] = {
        8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000
    };
    bool valid = false;
    for (int i = 0; i < sizeof(valid_rates) / sizeof(valid_rates[0]); i++) {
        if (sample_rate_hz == valid_rates[i]) { valid = true; break; }
    }
    if (!valid) {
        ESP_LOGW(TAG, "Sample rate %ld Hz not in common list, proceeding anyway", sample_rate_hz);
    }

    ESP_LOGI(TAG, "Switching sample rate to %ld Hz...", sample_rate_hz);

    // 1. 更新 NAU88C10 SMPLR 寄存器 (0x07)
    //    由于 ESP32 I2S 输出 MCLK = 256 × Fs，所以 SMPLR 固定为 ÷256 (0b000)
    uint16_t smplr_val = (0 << 1) | (1 << 0); // SMPLR=000 (÷256), SCLKEN=1
    esp_err_t ret = nau88c10_write_reg(NAU88C10_REG_CLK_CTRL_2, smplr_val);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to update SMPLR: %s", esp_err_to_name(ret));
        return ret;
    }

#if NAU88C10_AUDIO_PATH_MODE == 0
    // 2. 拆除旧 I2S 通道，用新采样率重建
    if (g_i2s_tx_channel != NULL && g_i2s_rx_channel != NULL) {
        i2s_channel_disable(g_i2s_tx_channel);
        i2s_channel_disable(g_i2s_rx_channel);
        i2s_del_channel(g_i2s_tx_channel);
        i2s_del_channel(g_i2s_rx_channel);
        g_i2s_tx_channel = NULL;
        g_i2s_rx_channel = NULL;
    }

    ret = nau88c10_i2s_duplex_init(sample_rate_hz);
    if (ret != ESP_OK) return ret;

    // 3. 启用新通道
    ret = i2s_channel_enable(g_i2s_rx_channel);
    if (ret != ESP_OK) return ret;
    ret = i2s_channel_enable(g_i2s_tx_channel);
    if (ret != ESP_OK) return ret;
#endif

    ESP_LOGI(TAG, "Sample rate switched to %ld Hz OK", sample_rate_hz);
    return ESP_OK;
}

#endif /* NAU88C10_AUDIO_PATH_MODE == 0 */

/* ========================================================================== */
/*  I2S 双工驱动 (TX+RX, 支持播放+录音)                                       */
/* ========================================================================== */

esp_err_t nau88c10_i2s_init(uint32_t sample_rate)
{
    if (g_i2s_tx_channel != NULL) {
        ESP_LOGW(TAG, "I2S already initialized, skip");
        return ESP_OK;
    }

    /* DIN 加下拉, 防止 NAU88C10 ADCOUT 浮空读到全1 */
    gpio_config_t din_pulldown = {
        .pin_bit_mask = (1ULL << NAU8810_I2S_DIN_IO_NUM),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    gpio_config(&din_pulldown);

    /* 创建双工通道 */
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    esp_err_t ret = i2s_new_channel(&chan_cfg, &g_i2s_tx_channel, &g_i2s_rx_channel);
    if (ret != ESP_OK) return ret;

    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = sample_rate,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = NAU8810_I2S_MCLK_IO_NUM,
            .bclk = NAU8810_I2S_BCLK_IO_NUM,
            .ws   = NAU8810_I2S_WS_IO_NUM,
            .dout = NAU8810_I2S_DOUT_IO_NUM,
            .din  = NAU8810_I2S_DIN_IO_NUM,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(g_i2s_tx_channel, &std_cfg);
    if (ret != ESP_OK) return ret;
    ret = i2s_channel_init_std_mode(g_i2s_rx_channel, &std_cfg);
    if (ret != ESP_OK) return ret;

    /* 先启 RX 再启 TX */
    ret = i2s_channel_enable(g_i2s_rx_channel);
    if (ret != ESP_OK) return ret;
    ret = i2s_channel_enable(g_i2s_tx_channel);
    if (ret != ESP_OK) return ret;

    ESP_LOGI(TAG, "I2S duplex init OK: %ld Hz, MCLK=%ld Hz", sample_rate, sample_rate * 256);
    return ESP_OK;
}

/* ========================================================================== */
/*  I2S TX-only 驱动 (仅播放, 无需 RX 通道)                                   */
/* ========================================================================== */

esp_err_t nau88c10_i2s_tx_init(uint32_t sample_rate)
{
    if (g_i2s_tx_channel != NULL) {
        ESP_LOGW(TAG, "I2S TX already initialized, skip");
        return ESP_OK;
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    esp_err_t ret = i2s_new_channel(&chan_cfg, &g_i2s_tx_channel, NULL);
    if (ret != ESP_OK) return ret;

    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = sample_rate,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = NAU8810_I2S_MCLK_IO_NUM,
            .bclk = NAU8810_I2S_BCLK_IO_NUM,
            .ws   = NAU8810_I2S_WS_IO_NUM,
            .dout = NAU8810_I2S_DOUT_IO_NUM,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };

    ret = i2s_channel_init_std_mode(g_i2s_tx_channel, &std_cfg);
    if (ret != ESP_OK) return ret;

    ret = i2s_channel_enable(g_i2s_tx_channel);
    if (ret != ESP_OK) return ret;

    ESP_LOGI(TAG, "I2S TX init OK: %ld Hz, MCLK=%ld Hz", sample_rate, sample_rate * 256);
    return ESP_OK;
}

esp_err_t nau88c10_i2s_tx_set_sample_rate(int sample_rate, int ch_count)
{
    /* 先关 I2S 停掉 MCLK, 避免高频串扰影响 I2C 通信 */
    i2s_channel_disable(g_i2s_tx_channel);
    if (g_i2s_rx_channel != NULL) {
        i2s_channel_disable(g_i2s_rx_channel);
    }

    /* 更新 NAU88C10 SMPLR 寄存器 (÷256, 因 MCLK=256×Fs) */
    nau88c10_write_reg(NAU88C10_REG_CLK_CTRL_2, (0 << 1) | (1 << 0));

    /* 重建 I2S 时钟和 slot */

    i2s_std_clk_config_t clk_cfg = {
        .sample_rate_hz = sample_rate,
        .clk_src = I2S_CLK_SRC_DEFAULT,
        .mclk_multiple = I2S_MCLK_MULTIPLE_256,
    };
    i2s_std_slot_config_t slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_16BIT,
        (ch_count == 1) ? I2S_SLOT_MODE_MONO : I2S_SLOT_MODE_MONO
    );

    i2s_channel_reconfig_std_clock(g_i2s_tx_channel, &clk_cfg);
    i2s_channel_reconfig_std_slot(g_i2s_tx_channel, &slot_cfg);

    i2s_channel_enable(g_i2s_tx_channel);
    if (g_i2s_rx_channel != NULL) {
        i2s_channel_enable(g_i2s_rx_channel);
    }

    ESP_LOGI(TAG, "I2S TX SR switch: %d Hz, ch=%d", sample_rate, ch_count);
    return ESP_OK;
}

/* ========================================================================== */
/*  NAU88C10 初始化 & 音频任务创建                                            */
/* ========================================================================== */
void nau88c10_task_create(void)
{
    int ret = -1;

    // --- 0. 确保 I2C 总线已初始化 ---
    if (g_i2c_bus_handle == NULL) {
        i2c_master_init(&g_i2c_bus_handle);
    }

    // --- 1. 先配置并初始化 NAU88C10 (只依赖 I2C, 不需要 MCLK) ---
    nau88c10_config_t nau_config = {
        .sample_rate_hz = 16000,
        .bit_depth = 16,
        .master_mode = false,           // NAU88C10 为 I2S 从机
        .use_pll = false,               // 不使用内部 PLL，由 ESP32 提供 MCLK
        .mclk_freq_hz = 16000 * 256,   // MCLK = 4.096 MHz (256 × Fs)

        .mic_pga_gain_db = 30,          // 麦克风 PGA 增益 +30dB
        .adc_digital_vol_db = 0,        // ADC 数字增益 0dB (最大)
        .dac_volume_db = -6,            // DAC 音量 -6dB (降低防啸叫)
        .speaker_gain_db = 6,           // 扬声器增益 +6dB (TSEN=1 热关断保护)
    };

    ESP_LOGI(TAG, "Initializing NAU88C10 CODEC...");
    ret = nau88c10_init(&nau_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "NAU88C10 init FAILED! (err=%d)", ret);
        return;
    }
    ESP_LOGI(TAG, "NAU88C10 CODEC init SUCCESS.");

    // --- 2. 读取芯片 ID, 验证 I2C 通信 ---
    uint16_t silicon_rev = 0, i2c_id = 0, additional_id = 0;
    ret = nau88c10_read_chip_ids(&silicon_rev, &i2c_id, &additional_id);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "Chip ID: Rev=0x%03X, I2C_ID=0x%03X, AddID=0x%03X",
                 silicon_rev, i2c_id, additional_id);
    } else {
        ESP_LOGW(TAG, "Chip ID read failed (err=%d), continuing...", ret);
    }

#if NAU88C10_AUDIO_PATH_MODE == 0
    // --- 3. 初始化 I2S 双工驱动 (仅创建通道, 不 enable) ---
    ret = nau88c10_i2s_duplex_init(16000);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2S duplex init failed (err=%d)", ret);
        return;
    }
    ESP_LOGI(TAG, "I2S channels created, ready for audio_pipeline");
#else
    // --- 内部直通模式: 无需 I2S, 模拟旁路已在上电时配置 ---
    ESP_LOGI(TAG, "=== 芯片内部直通模式 ===");
    ESP_LOGI(TAG, "路径: MIC→PGA→Boost→模拟旁路→混音器→功放→喇叭");
#endif

    // I2S enable 由 audio_pipeline_start() 统一管理
}