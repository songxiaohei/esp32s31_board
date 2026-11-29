/*
 * WS2812 灯珠驱动 (基于 espressif/led_strip 组件, RMT 后端)
 * 由 blink 例程改造为可复用驱动模块
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "bsp_ws2812.h"

#include "esp_log.h"
#include "esp_check.h"
#include "led_strip.h"

static const char *TAG = "ws2812";

static led_strip_handle_t s_strip = NULL;

esp_err_t ws2812_init(void)
{
    if (s_strip) {
        return ESP_OK;  /* 防止重复初始化 */
    }

    ESP_LOGI(TAG, "Init WS2812 strip: %d LEDs on GPIO%d", WS2812_NUM, WS2812_GPIO);
    led_strip_config_t strip_config = {
        .strip_gpio_num = WS2812_GPIO,
        .max_leds = WS2812_NUM,
    };
    led_strip_rmt_config_t rmt_config = {
        .resolution_hz = 10 * 1000 * 1000,  /* 10MHz */
        .flags.with_dma = false,
    };
    ESP_RETURN_ON_ERROR(led_strip_new_rmt_device(&strip_config, &rmt_config, &s_strip),
                        TAG, "create WS2812 strip failed");

    /* 上电先全灭, 清掉残留状态 */
    return led_strip_clear(s_strip);
}

esp_err_t ws2812_set_pixel(int index, uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_strip) {
        return ESP_ERR_INVALID_STATE;
    }
    if (index < 0 || index >= WS2812_NUM) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = led_strip_set_pixel(s_strip, index, r, g, b);
    if (err != ESP_OK) {
        return err;
    }
    return led_strip_refresh(s_strip);
}

esp_err_t ws2812_set_all(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_strip) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    for (int i = 0; i < WS2812_NUM && err == ESP_OK; i++) {
        err = led_strip_set_pixel(s_strip, i, r, g, b);
    }
    if (err != ESP_OK) {
        return err;
    }
    return led_strip_refresh(s_strip);
}

esp_err_t ws2812_clear(void)
{
    if (!s_strip) {
        return ESP_ERR_INVALID_STATE;
    }
    return led_strip_clear(s_strip);
}
