/*
 * 直流电机 PWM 驱动 (基于 MCPWM)
 * 由 espressif mcpwm dc_motor 例程改造为可复用驱动模块
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "bsp_pwm_motor.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_check.h"
#include "driver/mcpwm_prelude.h"

static const char *TAG = "pwm_motor";

/* MCPWM 句柄 (init 后供 set_duty 使用) */
static mcpwm_cmpr_handle_t s_comparator = NULL;
static bool s_motor_ready = false;

esp_err_t motor_init(void)
{
    if (s_motor_ready) {
        return ESP_OK;  /* 防止重复初始化 */
    }

    ESP_LOGI(TAG, "Create timer and operator");
    mcpwm_timer_handle_t timer = NULL;
    mcpwm_timer_config_t timer_config = {
        .group_id = 0,
        .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = DC_MOTOR_TIMEBASE_RESOLUTION_HZ,
        .period_ticks = DC_MOTOR_TIMEBASE_PERIOD,
        .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_timer(&timer_config, &timer), TAG, "create timer failed");

    mcpwm_oper_handle_t oper = NULL;
    mcpwm_operator_config_t operator_config = {
        .group_id = 0, // operator must be in the same group to the timer
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_operator(&operator_config, &oper), TAG, "create operator failed");

    ESP_LOGI(TAG, "Connect timer and operator");
    ESP_RETURN_ON_ERROR(mcpwm_operator_connect_timer(oper, timer), TAG, "connect timer failed");

    ESP_LOGI(TAG, "Create comparator and generator from the operator");
    mcpwm_cmpr_handle_t comparator = NULL;
    mcpwm_comparator_config_t comparator_config = {
        .flags.update_cmp_on_tez = true,
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_comparator(oper, &comparator_config, &comparator), TAG, "create comparator failed");

    mcpwm_gen_handle_t generator = NULL;
    mcpwm_generator_config_t generator_config = {
        .gen_gpio_num = DC_MOTOR_PWM_GPIO,
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_generator(oper, &generator_config, &generator), TAG, "create generator failed");

    // set the initial compare value to 0 (motor stopped)
    ESP_RETURN_ON_ERROR(mcpwm_comparator_set_compare_value(comparator, 0), TAG, "set compare failed");

    ESP_LOGI(TAG, "Set generator action on timer and compare event");
    // go high on counter empty
    ESP_RETURN_ON_ERROR(mcpwm_generator_set_action_on_timer_event(generator,
                                                                  MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH)),
                        TAG, "set timer action failed");
    // go low on compare threshold
    ESP_RETURN_ON_ERROR(mcpwm_generator_set_action_on_compare_event(generator,
                                                                    MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, comparator, MCPWM_GEN_ACTION_LOW)),
                        TAG, "set compare action failed");

    ESP_LOGI(TAG, "Enable and start timer");
    ESP_RETURN_ON_ERROR(mcpwm_timer_enable(timer), TAG, "enable timer failed");
    ESP_RETURN_ON_ERROR(mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP), TAG, "start timer failed");

    s_comparator = comparator;
    s_motor_ready = true;
    ESP_LOGI(TAG, "DC motor ready on GPIO%d", DC_MOTOR_PWM_GPIO);
    return ESP_OK;
}

esp_err_t motor_set_duty(int percent)
{
    if (!s_motor_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    /* 百分比 -> 比较 tick 值 */
    uint32_t compare_ticks = (uint32_t)percent * DC_MOTOR_TIMEBASE_PERIOD / 100;
    ESP_LOGI(TAG, "motor duty -> %d%% (compare %u/%u, GPIO%d)",
             percent, (unsigned)compare_ticks, DC_MOTOR_TIMEBASE_PERIOD, DC_MOTOR_PWM_GPIO);
    return mcpwm_comparator_set_compare_value(s_comparator, compare_ticks);
}

esp_err_t motor_stop(void)
{
    return motor_set_duty(0);
}
