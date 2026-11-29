#ifndef SC7A20TR_H
#define SC7A20TR_H

#include "bsp_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SC7A20TR_I2C_ADDR_LOW       0x18   /* SA0/SDO = GND */
#define SC7A20TR_I2C_ADDR_HIGH      0x19   /* SA0/SDO = VDD/浮空 -> 1 */
#define SC7A20TR_REG_WHO_AM_I       0x0F
#define SC7A20TR_REG_CTRL1          0x20
#define SC7A20TR_REG_CTRL4          0x23
#define SC7A20TR_REG_OUT_X_L        0x28
#define SC7A20TR_WHO_AM_I_VALUE     0x11

typedef struct {
    int16_t x;
    int16_t y;
    int16_t z;
} sc7a20tr_raw_accel_t;

extern i2c_master_dev_handle_t g_sc7a20tr_i2c_dev_handle;

esp_err_t sc7a20tr_init(uint8_t i2c_address);
esp_err_t sc7a20tr_read_reg(uint8_t reg_addr, uint8_t *value);
esp_err_t sc7a20tr_write_reg(uint8_t reg_addr, uint8_t value);
esp_err_t sc7a20tr_read_raw(sc7a20tr_raw_accel_t *accel);
esp_err_t sc7a20tr_bus_scan(void);

/*
 * 读取姿态角 (静态重力解算, 单位: 度)
 *   pitch: 绕 Y 轴, = atan2(-ax, sqrt(ay^2+az^2))
 *   roll : 绕 X 轴, = atan2(ay, az)
 * 仅在静态 (无运动加速度) 时准确。
 */
esp_err_t sc7a20tr_read_attitude(float *pitch_deg, float *roll_deg);

#ifdef __cplusplus
}
#endif

#endif