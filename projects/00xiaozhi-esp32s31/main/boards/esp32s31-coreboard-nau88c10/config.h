#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

// NAU88C10 audio codec - I2S loopback mode
#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 16000

// I2S pins (defined in bsp_nau88c10.h, listed here for reference)
#define AUDIO_I2S_GPIO_MCLK GPIO_NUM_10
#define AUDIO_I2S_GPIO_BCLK GPIO_NUM_11
#define AUDIO_I2S_GPIO_WS   GPIO_NUM_12
#define AUDIO_I2S_GPIO_DOUT GPIO_NUM_13
#define AUDIO_I2S_GPIO_DIN  GPIO_NUM_14

// I2C pins for NAU88C10 codec (defined in bsp_i2c.h)
#define AUDIO_CODEC_I2C_SDA_PIN GPIO_NUM_8
#define AUDIO_CODEC_I2C_SCL_PIN GPIO_NUM_9

// On-board user controls
/* LED 挪至 GPIO49: 原脚 54 让给舵机 (SingleLed 的 RMT 会抢占 GPIO 输出通道,
 * 若与舵机同脚会导致舵机 PWM 失效) */
#define BUILTIN_LED_GPIO  GPIO_NUM_49
#define BOOT_BUTTON_GPIO  GPIO_NUM_61

// ST7789 SPI Display (240x240)
#define DISPLAY_SPI_NUM   SPI2_HOST

#define DISPLAY_SPI_SCK_PIN   GPIO_NUM_17
#define DISPLAY_SPI_MOSI_PIN  GPIO_NUM_16
#define DISPLAY_SPI_CS_PIN    GPIO_NUM_18
#define DISPLAY_DC_PIN        GPIO_NUM_19
#define DISPLAY_RST_PIN       GPIO_NUM_15
#define DISPLAY_BACKLIGHT_PIN GPIO_NUM_56

#define DISPLAY_WIDTH   240
#define DISPLAY_HEIGHT  240
#define DISPLAY_MIRROR_X false
#define DISPLAY_MIRROR_Y false
#define DISPLAY_SWAP_XY  false
#define DISPLAY_OFFSET_X  0
#define DISPLAY_OFFSET_Y  0

#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false

// --- External peripherals (MCP controlled) ---
// 舵机 PWM 信号脚 (50Hz, 500~2500us 对应 -90~+90 度)
// 实际接线: 舵机信号线在 IO54; GPIO57 已让给 NTC (ADC2_CH7)
#define SERVO_PWM_GPIO    GPIO_NUM_54

// --- EC11 rotary encoder (volume control) ---
#define EC11_GPIO_A       GPIO_NUM_37   /* 编码器 A 相 */
#define EC11_GPIO_B       GPIO_NUM_36   /* 编码器 B 相 */
#define EC11_GPIO_BTN     GPIO_NUM_35   /* 编码器按键 (按下接地, 上拉输入) */

// --- Infrared transceiver (IRremoteESP8266, 发送 IO7 / 接收 IO6) ---
// 发射: GPIO -> 100~330R 限流电阻 -> IR LED(940nm) -> GND;
//       距离要求 >3m 时改用 NPN 三极管 (S8050) 低边驱动
#define IR_SEND_GPIO      GPIO_NUM_7
// 接收: VS1838B 等 38kHz 一体化接收头, OUT 脚接 GPIO (空闲态高电平)
#define IR_RECV_GPIO      GPIO_NUM_6

#endif  // _BOARD_CONFIG_H_
