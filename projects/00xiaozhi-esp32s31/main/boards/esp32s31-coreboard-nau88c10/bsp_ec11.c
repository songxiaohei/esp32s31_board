/*
 * EC11 旋转编码器驱动 (PCNT 四倍频计数)
 * 改造自 espressif/pcnt rotary encoder 官方例程:
 *   - 删除 app_main (与项目 main.cc 冲突)
 *   - 暴露 ec11_init / ec11_read_delta 接口供板级代码调用
 *   - 按键交由板级 Button 类管理
 *
 * SPDX-FileCopyrightText: 2010-2022 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: CC0-1.0
 */

#include "bsp_ec11.h"

#include "esp_log.h"
#include "driver/pulse_cnt.h"

static const char *TAG = "ec11";

/* 计数窗口足够大, 由 read_delta 周期性清零, 正常不会触顶/触底 */
#define EC11_PCNT_HIGH_LIMIT 1023
#define EC11_PCNT_LOW_LIMIT  -1024

static pcnt_unit_handle_t s_pcnt_unit = NULL;

esp_err_t ec11_init(gpio_num_t gpio_a, gpio_num_t gpio_b)
{
    if (s_pcnt_unit != NULL) {
        return ESP_OK;  /* 防止重复初始化 */
    }

    /* 1. PCNT 单元 */
    pcnt_unit_config_t unit_config = {
        .high_limit = EC11_PCNT_HIGH_LIMIT,
        .low_limit = EC11_PCNT_LOW_LIMIT,
    };
    esp_err_t err = pcnt_new_unit(&unit_config, &s_pcnt_unit);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "pcnt_new_unit failed: %s", esp_err_to_name(err));
        return err;
    }

    /* 2. 毛刺滤波, 消除旋转抖动 */
    pcnt_glitch_filter_config_t filter_config = {
        .max_glitch_ns = 1000,
    };
    err = pcnt_unit_set_glitch_filter(s_pcnt_unit, &filter_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set glitch filter failed: %s", esp_err_to_name(err));
        return err;
    }

    /* 3. A/B 双通道 → 四倍频计数 */
    pcnt_chan_config_t chan_a_config = {
        .edge_gpio_num = gpio_a,
        .level_gpio_num = gpio_b,
    };
    pcnt_channel_handle_t chan_a = NULL;
    err = pcnt_new_channel(s_pcnt_unit, &chan_a_config, &chan_a);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "new channel A failed: %s", esp_err_to_name(err));
        return err;
    }

    pcnt_chan_config_t chan_b_config = {
        .edge_gpio_num = gpio_b,
        .level_gpio_num = gpio_a,
    };
    pcnt_channel_handle_t chan_b = NULL;
    err = pcnt_new_channel(s_pcnt_unit, &chan_b_config, &chan_b);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "new channel B failed: %s", esp_err_to_name(err));
        return err;
    }

    /* 4. 边沿/电平动作: 与官方例程一致, 实现正反转识别 */
    err = pcnt_channel_set_edge_action(chan_a, PCNT_CHANNEL_EDGE_ACTION_DECREASE,
                                       PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    if (err != ESP_OK) {
        return err;
    }
    err = pcnt_channel_set_level_action(chan_a, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                        PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    if (err != ESP_OK) {
        return err;
    }
    err = pcnt_channel_set_edge_action(chan_b, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                       PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    if (err != ESP_OK) {
        return err;
    }
    err = pcnt_channel_set_level_action(chan_b, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                        PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    if (err != ESP_OK) {
        return err;
    }

    /* 5. 使能并启动 */
    err = pcnt_unit_enable(s_pcnt_unit);
    if (err != ESP_OK) {
        return err;
    }
    err = pcnt_unit_clear_count(s_pcnt_unit);
    if (err != ESP_OK) {
        return err;
    }
    err = pcnt_unit_start(s_pcnt_unit);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "EC11 ready on A=GPIO%d B=GPIO%d (4x decoding)", gpio_a, gpio_b);
    return ESP_OK;
}

int ec11_read_delta(void)
{
    if (s_pcnt_unit == NULL) {
        return 0;
    }
    int count = 0;
    if (pcnt_unit_get_count(s_pcnt_unit, &count) != ESP_OK) {
        return 0;
    }
    if (count != 0) {
        pcnt_unit_clear_count(s_pcnt_unit);
    }
    return count;
}
