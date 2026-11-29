#include "servo_control.h"

#include "esp_log.h"
#include "esp_check.h"
#include "driver/mcpwm_prelude.h"

static const char *TAG = "servo";

// 舵机参数 (MG996R 等通用舵机)
#define SERVO_MIN_PULSEWIDTH_US 500   // -90° 对应脉冲宽度
#define SERVO_MAX_PULSEWIDTH_US 2500  // +90° 对应脉冲宽度
#define SERVO_MIN_DEGREE        -90
#define SERVO_MAX_DEGREE        90

#define SERVO_TIMEBASE_RESOLUTION_HZ 1000000  // 1MHz, 1us per tick
#define SERVO_TIMEBASE_PERIOD        20000    // 20000 ticks = 20ms (50Hz)

// MCPWM 句柄
static mcpwm_timer_handle_t s_timer = NULL;
static mcpwm_oper_handle_t s_oper = NULL;
static mcpwm_cmpr_handle_t s_comparator = NULL;
static mcpwm_gen_handle_t s_generator = NULL;

// 角度 → 比较值 (脉冲宽度 us)
static inline uint32_t angle_to_compare(int angle)
{
    return (angle - SERVO_MIN_DEGREE) * (SERVO_MAX_PULSEWIDTH_US - SERVO_MIN_PULSEWIDTH_US)
           / (SERVO_MAX_DEGREE - SERVO_MIN_DEGREE) + SERVO_MIN_PULSEWIDTH_US;
}

esp_err_t servo_init(int gpio)
{
    ESP_LOGI(TAG, "Init servo on GPIO%d", gpio);

    // 1. 定时器
    mcpwm_timer_config_t timer_config = {
        .group_id = 0,
        .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = SERVO_TIMEBASE_RESOLUTION_HZ,
        .period_ticks = SERVO_TIMEBASE_PERIOD,
        .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
    };
    // 注意: 不用 ESP_ERROR_CHECK, 初始化失败时返回错误码,
    // 让板级容错逻辑生效 (只告警不阻塞启动)
    ESP_RETURN_ON_ERROR(mcpwm_new_timer(&timer_config, &s_timer), TAG, "create timer failed");

    // 2. 算子 (必须与定时器同 group)
    mcpwm_operator_config_t operator_config = {
        .group_id = 0,
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_operator(&operator_config, &s_oper), TAG, "create operator failed");
    ESP_RETURN_ON_ERROR(mcpwm_operator_connect_timer(s_oper, s_timer), TAG, "connect timer failed");

    // 3. 比较器 (TEZ 更新比较值)
    mcpwm_comparator_config_t comparator_config = {
        .flags.update_cmp_on_tez = true,
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_comparator(s_oper, &comparator_config, &s_comparator), TAG, "create comparator failed");

    // 4. 生成器 (PWM 输出)
    mcpwm_generator_config_t generator_config = {
        .gen_gpio_num = gpio,
    };
    ESP_RETURN_ON_ERROR(mcpwm_new_generator(s_oper, &generator_config, &s_generator), TAG, "create generator failed (GPIO%d 可用?)", gpio);

    // 初始位置: 0° (中位)
    ESP_RETURN_ON_ERROR(mcpwm_comparator_set_compare_value(s_comparator, angle_to_compare(0)), TAG, "set initial compare failed");

    // 5. 动作: 计数为空 → 高电平; 到达比较值 → 低电平
    ESP_RETURN_ON_ERROR(mcpwm_generator_set_action_on_timer_event(s_generator,
        MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH)),
        TAG, "set timer action failed");
    ESP_RETURN_ON_ERROR(mcpwm_generator_set_action_on_compare_event(s_generator,
        MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, s_comparator, MCPWM_GEN_ACTION_LOW)),
        TAG, "set compare action failed");

    // 6. 启动定时器
    ESP_RETURN_ON_ERROR(mcpwm_timer_enable(s_timer), TAG, "enable timer failed");
    ESP_RETURN_ON_ERROR(mcpwm_timer_start_stop(s_timer, MCPWM_TIMER_START_NO_STOP), TAG, "start timer failed");

    ESP_LOGI(TAG, "Servo ready on GPIO%d (50Hz, 500~2500us)", gpio);
    return ESP_OK;
}

esp_err_t servo_set_angle(int angle)
{
    if (!s_comparator) {
        ESP_LOGE(TAG, "Servo not initialized!");
        return ESP_ERR_INVALID_STATE;
    }

    // 限幅
    if (angle < SERVO_MIN_DEGREE) angle = SERVO_MIN_DEGREE;
    if (angle > SERVO_MAX_DEGREE) angle = SERVO_MAX_DEGREE;

    uint32_t pulse_us = angle_to_compare(angle);
    ESP_LOGI(TAG, "servo -> %d deg (pulse %u us)", angle, (unsigned)pulse_us);
    return mcpwm_comparator_set_compare_value(s_comparator, pulse_us);
}
