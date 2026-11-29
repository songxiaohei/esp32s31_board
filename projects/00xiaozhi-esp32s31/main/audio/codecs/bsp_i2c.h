#ifndef __BSP_IIC_H
#define __BSP_IIC_H
#include "bsp_common.h"

#ifdef __cplusplus
extern "C" {
#endif


/* 引脚与相关参数定义 */

#define OLED_IIC_NUM_PORT       I2C_NUM_0        /* IIC0 */
#define OLED_IIC_SPEED_CLK      400000           /* 速率400K */
#define OLED_IIC_SDA_GPIO_PIN   GPIO_NUM_8     /* IIC0_SDA引脚 */
#define OLED_IIC_SCL_GPIO_PIN   GPIO_NUM_9     /* IIC0_SCL引脚 */

// #define OLED_IIC_SDA_GPIO_PIN   GPIO_NUM_38     /* IIC0_SDA引脚 */
// #define OLED_IIC_SCL_GPIO_PIN   GPIO_NUM_39     /* IIC0_SCL引脚 */


#define I2C_MASTER_FREQ_HZ          400000 /*!< I2C master clock frequency */
#define I2C_MASTER_TX_BUF_DISABLE   0                           /*!< I2C master doesn't need buffer */
#define I2C_MASTER_RX_BUF_DISABLE   0                           /*!< I2C master doesn't need buffer */
#define I2C_MASTER_TIMEOUT_MS       1000



 
extern i2c_master_bus_handle_t g_i2c_bus_handle;
extern i2c_master_dev_handle_t oled_dev_handle;

/* 函数声明 */


extern void i2c_master_init(i2c_master_bus_handle_t *bus_handle);

#ifdef __cplusplus
}
#endif

#endif
