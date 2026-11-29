#include "bsp_i2c.h"

i2c_master_bus_handle_t g_i2c_bus_handle;



/**
 * @brief i2c master initialization
 */
void i2c_master_init(i2c_master_bus_handle_t *bus_handle)
{
    i2c_master_bus_config_t bus_config = {
        .i2c_port = OLED_IIC_NUM_PORT,
        .sda_io_num = OLED_IIC_SDA_GPIO_PIN,
        .scl_io_num = OLED_IIC_SCL_GPIO_PIN,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, bus_handle));

    
}

 