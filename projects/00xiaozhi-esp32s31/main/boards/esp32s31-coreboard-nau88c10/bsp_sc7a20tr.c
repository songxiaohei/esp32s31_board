#include "bsp_sc7a20tr.h"
#include "bsp_i2c.h"
#include <math.h>

static const char *TAG = "SC7A20TR";
i2c_master_dev_handle_t g_sc7a20tr_i2c_dev_handle = NULL;

#define SC7A20TR_WAI_RETRIES       3
#define SC7A20TR_SETTLE_MS         5

esp_err_t sc7a20tr_read_reg(uint8_t reg_addr, uint8_t *value)
{
    if (g_sc7a20tr_i2c_dev_handle == NULL || value == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(g_sc7a20tr_i2c_dev_handle,
                                       &reg_addr, 1, value, 1,
                                       I2C_MASTER_TIMEOUT_MS);
}

esp_err_t sc7a20tr_write_reg(uint8_t reg_addr, uint8_t value)
{
    if (g_sc7a20tr_i2c_dev_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t data[2] = {reg_addr, value};
    return i2c_master_transmit(g_sc7a20tr_i2c_dev_handle, data, sizeof(data),
                                I2C_MASTER_TIMEOUT_MS);
}

static esp_err_t sc7a20tr_dev_add(uint8_t i2c_address, uint32_t scl_speed_hz,
                                  i2c_master_dev_handle_t *dev_handle)
{
    i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = i2c_address,
        .scl_speed_hz = scl_speed_hz,
    };
    return i2c_master_bus_add_device(g_i2c_bus_handle, &config, dev_handle);
}

static void sc7a20tr_dev_remove(void)
{
    if (g_sc7a20tr_i2c_dev_handle != NULL) {
        i2c_master_bus_rm_device(g_sc7a20tr_i2c_dev_handle);
        g_sc7a20tr_i2c_dev_handle = NULL;
    }
}

esp_err_t sc7a20tr_bus_scan(void)
{
    if (g_i2c_bus_handle == NULL) {
        ESP_LOGE(TAG, "I2C bus handle is NULL, skip scan");
        return ESP_ERR_INVALID_STATE;
    }
    uint32_t count = 0;
    ESP_LOGI(TAG, "Scanning I2C bus (0x08 ~ 0x77) ...");
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_master_probe(g_i2c_bus_handle, addr, I2C_MASTER_TIMEOUT_MS) == ESP_OK) {
            ESP_LOGI(TAG, "  [%02lu] device found at 0x%02X", (unsigned long)++count, addr);
        }
    }
    if (count == 0) {
        ESP_LOGW(TAG, "Scan: no I2C device responded");
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "Scan: total %lu device(s) found (NAU88C10=0x1A, SC7A20=0x18/0x19)",
             (unsigned long)count);
    return ESP_OK;
}

static esp_err_t sc7a20tr_probe_at(uint8_t i2c_address, uint32_t scl_speed_hz,
                                   bool *ok)
{
    esp_err_t err = sc7a20tr_dev_add(i2c_address, scl_speed_hz,
                                     &g_sc7a20tr_i2c_dev_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x%02X @%lu kHz failed: %s", i2c_address,
                 (unsigned long)(scl_speed_hz / 1000), esp_err_to_name(err));
        return err;
    }

    /* 器件入总线后稍作稳定 */
    vTaskDelay(pdMS_TO_TICKS(SC7A20TR_SETTLE_MS));

    uint8_t who_am_i = 0;
    for (int attempt = 0; attempt <= SC7A20TR_WAI_RETRIES; attempt++) {
        who_am_i = 0;
        err = sc7a20tr_read_reg(SC7A20TR_REG_WHO_AM_I, &who_am_i);
        if (err == ESP_OK && who_am_i == SC7A20TR_WHO_AM_I_VALUE) {
            break;
        }
        if (attempt < SC7A20TR_WAI_RETRIES) {
            ESP_LOGW(TAG, "WHO_AM_I attempt %d @0x%02X @%lu kHz: err=%s, read 0x%02X (expect 0x%02X), retry...",
                     attempt + 1, i2c_address, (unsigned long)(scl_speed_hz / 1000),
                     esp_err_to_name(err), who_am_i, SC7A20TR_WHO_AM_I_VALUE);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    if (err != ESP_OK || who_am_i != SC7A20TR_WHO_AM_I_VALUE) {
        ESP_LOGE(TAG, "WHO_AM_I @0x%02X @%lu kHz: err=%s, read 0x%02X (expect 0x%02X)",
                 i2c_address, (unsigned long)(scl_speed_hz / 1000),
                 esp_err_to_name(err), who_am_i, SC7A20TR_WHO_AM_I_VALUE);
        sc7a20tr_dev_remove();
        *ok = false;
        return err != ESP_OK ? err : ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "WHO_AM_I OK: 0x%02X @0x%02X @%lu kHz", who_am_i, i2c_address,
             (unsigned long)(scl_speed_hz / 1000));

    /* 与旧 STC8H 工程一致：400 Hz、XYZ 使能、+/-8g、高分辨率。 */
    err = sc7a20tr_write_reg(SC7A20TR_REG_CTRL1, 0x47);
    if (err == ESP_OK) {
        err = sc7a20tr_write_reg(SC7A20TR_REG_CTRL4, 0xA8);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "CTRL register config failed: %s", esp_err_to_name(err));
        sc7a20tr_dev_remove();
        *ok = false;
        return err;
    }

    ESP_LOGI(TAG, "device ready on I2C address 0x%02X @%lu kHz", i2c_address,
             (unsigned long)(scl_speed_hz / 1000));
    *ok = true;
    return ESP_OK;
}

esp_err_t sc7a20tr_init(uint8_t i2c_address)
{
    if (g_i2c_bus_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (i2c_address != SC7A20TR_I2C_ADDR_LOW &&
        i2c_address != SC7A20TR_I2C_ADDR_HIGH) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 本板实测 SC7A20 地址为 0x19 (SA0=1)，固定只探测该地址。 */
    bool ok = false;
    esp_err_t err = sc7a20tr_probe_at(i2c_address, I2C_MASTER_FREQ_HZ, &ok);

    if (!ok) {
        ESP_LOGE(TAG, "SC7A20TR init FAILED at address 0x%02X.", i2c_address);
        sc7a20tr_bus_scan();   /* 现场诊断：打印总线上实际有哪些设备 */
        return ESP_ERR_NOT_FOUND;
    }
    return err;
}

esp_err_t sc7a20tr_read_raw(sc7a20tr_raw_accel_t *accel)
{
    if (accel == NULL || g_sc7a20tr_i2c_dev_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t reg = SC7A20TR_REG_OUT_X_L | 0x80;
    uint8_t data[6];
    esp_err_t err = i2c_master_transmit_receive(g_sc7a20tr_i2c_dev_handle,
                                                &reg, 1, data, sizeof(data),
                                                I2C_MASTER_TIMEOUT_MS);
    if (err != ESP_OK) {
        return err;
    }
    accel->x = (int16_t)((data[1] << 8) | data[0]);
    accel->y = (int16_t)((data[3] << 8) | data[2]);
    accel->z = (int16_t)((data[5] << 8) | data[4]);
    return ESP_OK;
}

esp_err_t sc7a20tr_read_attitude(float *pitch_deg, float *roll_deg)
{
    if (pitch_deg == NULL || roll_deg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    sc7a20tr_raw_accel_t accel;
    esp_err_t err = sc7a20tr_read_raw(&accel);
    if (err != ESP_OK) {
        return err;
    }

    /* 静态重力解算 (角度只依赖轴向比值, 与量程换算无关):
     *   roll  = atan2(ay, az)
     *   pitch = atan2(-ax, sqrt(ay^2 + az^2))
     */
    float ax = (float)accel.x;
    float ay = (float)accel.y;
    float az = (float)accel.z;
    const float rad2deg = 180.0f / 3.14159265358979323846f;
    *roll_deg  = atan2f(ay, az) * rad2deg;
    *pitch_deg = atan2f(-ax, sqrtf(ay * ay + az * az)) * rad2deg;
    return ESP_OK;
}