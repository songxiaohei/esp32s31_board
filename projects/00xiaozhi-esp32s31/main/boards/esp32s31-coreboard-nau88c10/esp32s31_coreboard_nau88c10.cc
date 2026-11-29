#include "wifi_board.h"
#include "codecs/nau88c10_audio_codec.h"
#include "display/lcd_display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "led/single_led.h"
#include "mcp_server.h"
#include "audio_codec.h"

// Board-local peripheral drivers (compiled via BOARD_SOURCES glob)
#include "bsp_ec11.h"
#include "bsp_ntc.h"
#include "bsp_pwm_motor.h"
#include "bsp_sdmmc.h"
#include "bsp_sc7a20tr.h"
#include "bsp_uvc.h"
#include "bsp_ws2812.h"
#include "mp3_player.h"
#include "mp3_player_ui.h"
#include "network_radio.h"
#include "radio_ui.h"
#include "servo_control.h"
#include "bsp_i2c.h"
#include "uvc_camera.h"

// IRremoteESP8266 (vendored 组件 components/irremoteidf): 红外收发
#include <IRac.h>
#include <IRremoteESP8266.h>
#include <IRrecv.h>
#include <IRsend.h>
#include <IRutils.h>

#include <esp_log.h>
#include <cstdlib>
#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "Esp32S31CoreboardNau88c10"

/* 上电流水灯 —— 引脚自查
 *
 * 用途: 上电后依次点亮下列 GPIO, 用于肉眼确认引脚是否可用 (焊接/走线/外接 LED)。
 * 引脚取舍 (按板级接线核对):
 *   - GPIO7  (红外发射, IRsend/RMT): 参与流水灯 -> 流水灯运行期间红外发送不可用
 *   - GPIO49 (内置 LED, SingleLed/RMT): 参与流水灯, GetLed() 已改用 NoLed 释放该脚;
 *     否则 RMT 会接管 IO49, 流水灯点不亮它
 *   - GPIO54 (舵机 PWM, servo_control/MCPWM): 默认不驱动, 否则舵机会跟着抖动;
 *     需要连舵机脚一起扫, 把 BSP_BLINK_INCLUDE_SERVO_PIN 改成 1 (舵机将失控)
 * 下列引脚在本板上是空闲的 (核对 config.h / bsp_*.h):
 *   SD 卡走 SDMMC slot0 (GPIO20~25), slot1 (GPIO35~40) 未使用;
 *   但 35/36/37 已让给 EC11, 38/39/40 为 strapping 脚 (上电后作普通 IO 无碍)。
 *   GPIO41 在本芯片上不存在 (SOC_GPIO_VALID_GPIO_MASK 排除了 29 与 41)。
 *
 * 放在本文件而不是独立 .c: main/CMakeLists.txt 的 BOARD_SOURCES 是不带
 * CONFIGURE_DEPENDS 的 file(GLOB), 新增板级源文件必须重新 configure 才参与编译。
 */
#define BSP_BLINK_INCLUDE_SERVO_PIN 0

namespace {

/* 单个引脚点亮时长 (ms) */
constexpr int kBlinkIntervalMs = 100;

/* 流水灯引脚表 (按点亮顺序; 与裸机测试工程保持一致) */
const gpio_num_t kBlinkPins[] = {
    GPIO_NUM_7, /* 红外发射脚: 流水灯期间红外发送不可用 */
    GPIO_NUM_5,
    GPIO_NUM_4,
    GPIO_NUM_1,
    GPIO_NUM_0,
    GPIO_NUM_3,
    GPIO_NUM_2,

    GPIO_NUM_38, /* strapping */
    GPIO_NUM_39, /* strapping */
    GPIO_NUM_40, /* strapping */
    /* GPIO41 不存在 */

    GPIO_NUM_42,
    GPIO_NUM_43,
    GPIO_NUM_44,
    GPIO_NUM_45,
    GPIO_NUM_46,
    GPIO_NUM_47,
    GPIO_NUM_48,
    GPIO_NUM_49, /* 内置 LED 脚: 已由 GetLed() 改用 NoLed 释放 */
    GPIO_NUM_50,
    GPIO_NUM_51,
    GPIO_NUM_52,
    GPIO_NUM_53,
#if BSP_BLINK_INCLUDE_SERVO_PIN
    GPIO_NUM_54, /* 舵机 PWM 脚 */
#endif
};

constexpr size_t kBlinkPinCount = sizeof(kBlinkPins) / sizeof(kBlinkPins[0]);

void BlinkTestTask(void* arg) {
    bool first_round = true;

    while (true) {
        for (size_t i = 0; i < kBlinkPinCount; i++) {
            gpio_set_level(kBlinkPins[i], 1);
            if (first_round) {
                /* 只打第一轮: 常驻流水灯若每次都打印会淹没小智的运行日志 */
                ESP_LOGI(TAG, "GPIO%d -> HIGH", kBlinkPins[i]);
            }
            vTaskDelay(pdMS_TO_TICKS(kBlinkIntervalMs));
            gpio_set_level(kBlinkPins[i], 0);
        }
        if (first_round) {
            ESP_LOGI(TAG, "blink first round done, %u pins cycling quietly",
                     (unsigned)kBlinkPinCount);
            first_round = false;
        }
    }
}

void StartBlinkTest() {
    uint64_t pin_mask = 0;
    for (size_t i = 0; i < kBlinkPinCount; i++) {
        pin_mask |= (1ULL << kBlinkPins[i]);
    }

    gpio_config_t io_conf = {};
    io_conf.pin_bit_mask = pin_mask;
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;

    esp_err_t ret = gpio_config(&io_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "blink gpio_config failed: %s", esp_err_to_name(ret));
        return;
    }

    /* 上电先全部熄灭, 避免残留高电平 */
    for (size_t i = 0; i < kBlinkPinCount; i++) {
        gpio_set_level(kBlinkPins[i], 0);
    }

    if (xTaskCreate(BlinkTestTask, "blink_test", 3072, nullptr, 1, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "create blink task failed");
        return;
    }

    ESP_LOGI(TAG, "running light started on %u pins, %d ms each", (unsigned)kBlinkPinCount,
             kBlinkIntervalMs);
}

}  // namespace

// Dark-theme display + fullscreen camera preview.
// - Dark theme: LcdDisplay defaults to the "light" theme (gray/white
//   background with black text). This board wants black background with white
//   text, so switch to the "dark" theme after the LVGL UI is created.
//   Same approach as the electron-bot / otto-robot boards.
// - Fullscreen preview: the base class shows the photo in a centered
//   half-size image with the status bars and emoji still visible. This board
//   instead shows it edge-to-edge on lv_layer_top() (above every UI element)
//   with the emoji hidden while the photo is up. The base class 5-second
//   auto-dismiss is reused: preview_timer_'s callback calls
//   SetPreviewImage(nullptr), which virtually dispatches back here.
class Esp32S31DarkDisplay : public SpiLcdDisplay {
public:
    Esp32S31DarkDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                        int width, int height, int offset_x, int offset_y,
                        bool mirror_x, bool mirror_y, bool swap_xy)
        : SpiLcdDisplay(panel_io, panel, width, height, offset_x, offset_y,
                        mirror_x, mirror_y, swap_xy) {}

    void SetupUI() override {
        if (setup_ui_called_) {
            return;
        }
        SpiLcdDisplay::SetupUI();
        auto* dark_theme = LvglThemeManager::GetInstance().GetTheme("dark");
        if (dark_theme != nullptr) {
            SetTheme(dark_theme);
        }
    }

    ~Esp32S31DarkDisplay() override {
        // ~LcdDisplay 也会调用 SetPreviewImage(nullptr), 但析构期虚调用只会
        // 分派到基类版本, 子类的全屏层必须在这里自行清理, 否则残留对象会
        // 引用已释放的图像数据。
        DisplayLockGuard lock(this);
        if (fullscreen_preview_ != nullptr) {
            lv_obj_del(fullscreen_preview_);
            fullscreen_preview_ = nullptr;
            fullscreen_image_ = nullptr;
        }
        preview_cached_.reset();
    }

    // 全屏预览: image 为空表示 5 秒预览结束 (由 preview_timer_ 回调触发)。
    void SetPreviewImage(std::unique_ptr<LvglImage> image) override {
        DisplayLockGuard lock(this);

        if (image == nullptr) {
            // 预览结束: 删除全屏层, 恢复表情显示
            // (若 MP3 播放界面正激活, 表情保持隐藏, 由其退出时恢复)
            if (fullscreen_preview_ != nullptr) {
                lv_obj_del(fullscreen_preview_);
                fullscreen_preview_ = nullptr;
                fullscreen_image_ = nullptr;
            }
            preview_cached_.reset();
            if (emoji_box_ != nullptr && !emoji_suppressed_) {
                lv_obj_remove_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
            }
            if (gif_controller_ && !emoji_suppressed_) {
                gif_controller_->Start();
            }
            return;
        }

        auto img_dsc = image->image_dsc();
        if (img_dsc == nullptr || img_dsc->header.w <= 0 || img_dsc->header.h <= 0) {
            return;
        }

        // 旧图像数据必须等 lv_image_set_src 切换完成后再释放, 否则会留下
        // 悬空引用 (函数全程持有 LVGL 端口锁, 渲染不会穿插进来)。
        std::unique_ptr<LvglImage> old_image = std::move(preview_cached_);
        preview_cached_ = std::move(image);

        // 首次预览时创建全屏层: 黑色不透明背景, 挂在 lv_layer_top() 上,
        // 盖住屏幕层的一切 (顶栏/状态栏/字幕栏/表情区)。
        if (fullscreen_preview_ == nullptr) {
            fullscreen_preview_ = lv_obj_create(lv_layer_top());
            lv_obj_set_size(fullscreen_preview_, width_, height_);
            lv_obj_center(fullscreen_preview_);
            lv_obj_set_style_radius(fullscreen_preview_, 0, 0);
            lv_obj_set_style_border_width(fullscreen_preview_, 0, 0);
            lv_obj_set_style_pad_all(fullscreen_preview_, 0, 0);
            lv_obj_set_style_bg_color(fullscreen_preview_, lv_color_black(), 0);
            lv_obj_set_style_bg_opa(fullscreen_preview_, LV_OPA_COVER, 0);
            lv_obj_remove_flag(fullscreen_preview_, LV_OBJ_FLAG_SCROLLABLE);
            fullscreen_image_ = lv_image_create(fullscreen_preview_);
            lv_obj_center(fullscreen_image_);
        }

        lv_image_set_src(fullscreen_image_, img_dsc);
        lv_obj_move_to_index(fullscreen_preview_, -1);  // 置顶, 防止被其他层遮挡

        // 等比铺满 (fit 缩放): 输入 240x240 时 scale=256 恰好 1:1
        const int32_t zoom_w = ((int32_t)width_ * 256) / img_dsc->header.w;
        const int32_t zoom_h = ((int32_t)height_ * 256) / img_dsc->header.h;
        lv_image_set_scale(fullscreen_image_, (uint32_t)((zoom_w < zoom_h) ? zoom_w : zoom_h));

        old_image.reset();

        // 预览期间不显示表情 (视觉上已有全屏层覆盖; 同时停掉 GIF 动画省 CPU)
        if (gif_controller_) {
            gif_controller_->Stop();
        }
        if (emoji_box_ != nullptr) {
            lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
        }

        // 复用基类的 5 秒预览定时器: 到期回调 SetPreviewImage(nullptr) 虚分派回本函数
        if (preview_timer_ != nullptr) {
            esp_timer_stop(preview_timer_);
            ESP_ERROR_CHECK(esp_timer_start_once(preview_timer_, PREVIEW_IMAGE_DURATION_MS * 1000));
        }
    }

    /* MP3 播放界面激活时隐藏表情区并停 GIF, 退出时恢复。
     * 内部自行获取 LVGL 锁, 可从任意任务调用 (由 Mp3PlayerUi 回调触发)。 */
    void SetEmojiSuppressed(bool suppress) {
        DisplayLockGuard lock(this);
        emoji_suppressed_ = suppress;
        if (suppress) {
            if (gif_controller_ != nullptr) {
                gif_controller_->Stop();
            }
            if (emoji_box_ != nullptr) {
                lv_obj_add_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            if (emoji_box_ != nullptr) {
                lv_obj_remove_flag(emoji_box_, LV_OBJ_FLAG_HIDDEN);
            }
            if (gif_controller_ != nullptr) {
                gif_controller_->Start();
            }
        }
    }

private:
    lv_obj_t* fullscreen_preview_ = nullptr;  // lv_layer_top() 上的全屏黑底层
    lv_obj_t* fullscreen_image_ = nullptr;    // 层内的图像控件 (等比缩放铺满)
    std::unique_ptr<LvglImage> preview_cached_ = nullptr;  // 持有预览图像数据所有权
    bool emoji_suppressed_ = false;           // MP3 界面激活中 (表情保持隐藏)
};

class Esp32S31CoreboardNau88c10 : public WifiBoard {
private:
    Button boot_button_;
    Button ec11_button_;
    Esp32S31DarkDisplay* display_ = nullptr;  // 具体类型: 需调用 SetEmojiSuppressed

    // 红外收发: 发送上电即就绪; 接收懒启动 (仅 self.ir.learn 期间开启,
    // 平时零中断开销)。1024 段缓冲可容纳常见空调长码 (~200ms 报文)。
    IRsend ir_send_{IR_SEND_GPIO};
    IRac ir_ac_{IR_SEND_GPIO};  // 空调统一封装: 按品牌组状态帧发送 (复用 IO7)
    IRrecv ir_recv_{IR_RECV_GPIO, 1024};
    bool ir_recv_active_ = false;
    // 空调状态帧基线: 记录上次发送的整帧, 用户只改部分参数 (如只说"调到26度")
    // 时其余设置沿用上帧, 不会被重置回默认值
    stdAc::state_t ir_ac_last_ = {};
    bool ir_ac_has_last_ = false;

    // 注意: ESP-IDF v6.1 的 riscv GCC 15.2 会拒绝 "类内前向声明 + 类内后置定义"
    // 的写法 (报 cannot be overloaded), 因此这里直接按顺序定义成员函数。

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_SPI_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_SPI_SCK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(DISPLAY_SPI_NUM, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_SPI_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = 0;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(DISPLAY_SPI_NUM, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        panel_config.bits_per_pixel = 16;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, true);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);

        display_ = new Esp32S31DarkDisplay(panel_io, panel,
                                           DISPLAY_WIDTH, DISPLAY_HEIGHT,
                                           DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
                                           DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        ESP_LOGI(TAG, "ST7789 display initialized (%dx%d)", DISPLAY_WIDTH, DISPLAY_HEIGHT);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
    }

    /* --- 外设 (SD卡/风扇/舵机/WS2812/SC7A20/NTC) 初始化, 失败仅告警不阻塞启动 --- */
    void InitializePeripherals() {
        /* SD 卡: 上电即挂载, 供 MP3 播放; 失败仅告警
         * (MCP 的 mp3.set_enabled 工具会按需重试挂载) */
        if (bsp_sdmmc_mount() != ESP_OK) {
            ESP_LOGW(TAG, "SD card mount failed, retry via self.mp3.set_enabled later");
        }

        // SC7A20 与 NAU88C10 共享 I2C 总线 (GPIO8/9), 确保总线就绪后再初始化
        if (g_i2c_bus_handle == NULL) {
            i2c_master_init(&g_i2c_bus_handle);
        }
        if (sc7a20tr_init(SC7A20TR_I2C_ADDR_HIGH) != ESP_OK) {
            ESP_LOGW(TAG, "SC7A20TR not found, attitude tool will report errors");
        }
        ntc_init();  // 失败时驱动内部只报一次错误
        // 温度周期打印任务: 每 10 秒打印一次 NTC 采集到的温度
        xTaskCreate(TemperatureReportTask, "ntc_report", 3072, nullptr, 2, nullptr);

        if (motor_init() != ESP_OK) {
            ESP_LOGW(TAG, "Fan init failed (GPIO%d)", DC_MOTOR_PWM_GPIO);
        }
        if (servo_init(SERVO_PWM_GPIO) != ESP_OK) {
            ESP_LOGW(TAG, "servo init failed (GPIO%d)", SERVO_PWM_GPIO);
        } else {
            /* 启动自检: 独立任务扫动 -90 -> +90 -> 0, 上电明显可见,
             * 用于肉眼确认 MCPWM 输出、舵机供电与接线是否正常 */
            xTaskCreate(ServoBootTestTask, "servo_test", 3072, nullptr, 2, nullptr);
        }

        // 红外发射: 仅配置 GPIO 空闲输出低 (LED 不亮); 接收在学习时才启动
        ir_send_.begin();
        ESP_LOGI(TAG, "IR ready (send GPIO%d, recv GPIO%d)", IR_SEND_GPIO, IR_RECV_GPIO);
        if (ws2812_init() != ESP_OK) {
            ESP_LOGW(TAG, "WS2812 init failed (GPIO%d)", WS2812_GPIO);
        }

        /* USB 摄像头 (UVC): 装载 USB Host 驱动与帧任务; 摄像头未插时任务内自动重试。
         * GetCamera() 非空后核心自动注册 self.camera.take_photo, 识别 URL 由服务器下发 */
        uvc_task_create();
    }

    /* --- EC11 编码器: 旋转调音量, 按键按当前界面模式切换 --- */
    void InitializeEc11() {
        if (ec11_init(EC11_GPIO_A, EC11_GPIO_B) == ESP_OK) {
            xTaskCreate(Ec11VolumeTask, "ec11_volume", 4096, this, 3, nullptr);
        } else {
            ESP_LOGW(TAG, "EC11 init failed, volume knob disabled");
        }

        /* 编码器按键: 按当前界面切换 (回调在按键任务上下文, 只调用原子接口):
         * MP3 播放界面 -> 下一首; 收音机界面 -> 下一台; 其他界面 -> 无操作 */
        ec11_button_.OnClick([]() {
            if (Mp3PlayerUi::GetInstance().IsVisible()) {
                Mp3Player::GetInstance().Next();
                return;
            }
            if (RadioUi::GetInstance().IsVisible()) {
                NetworkRadio::GetInstance().Next();
            }
        });
    }

    void AdjustVolume(int delta) {
        auto codec = GetAudioCodec();
        int volume = codec->output_volume() + delta;
        if (volume < 0) {
            volume = 0;
        }
        if (volume > 100) {
            volume = 100;
        }
        if (volume != codec->output_volume()) {
            codec->SetOutputVolume(volume);
        }
    }

    static void Ec11VolumeTask(void* arg) {
        auto* board = static_cast<Esp32S31CoreboardNau88c10*>(arg);
        constexpr int kCountsPerDetent = 4;  // 四倍频: 一个物理刻度 4 个计数
        constexpr int kVolumeStep = 5;       // 每刻度 ±5% 音量
        int accumulator = 0;
        while (true) {
            int delta = ec11_read_delta();
            if (delta != 0) {
                accumulator += delta;
                int steps = accumulator / kCountsPerDetent;
                if (steps != 0) {
                    accumulator -= steps * kCountsPerDetent;
                    board->AdjustVolume(steps * kVolumeStep);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(30));
        }
    }

    /* --- NTC 温度周期打印 (每 10 秒一次) --- */
    static void TemperatureReportTask(void* arg) {
        while (true) {
            float temp = ntc_read_temperature_c();
            if (temp == NTC_READ_FAILED) {
                ESP_LOGW(TAG, "NTC read failed (GPIO49 开路/短路? 采样电压超出分压范围)");
            } else {
                ESP_LOGI(TAG, "NTC temperature: %.1f C", temp);
            }
            vTaskDelay(pdMS_TO_TICKS(10000));
        }
    }

    /* --- 舵机启动自检: -90 -> +90 -> 中位(0) 扫动, 上电肉眼可见 --- */
    static void ServoBootTestTask(void* arg) {
        vTaskDelay(pdMS_TO_TICKS(2000));   /* 等启动日志打完再动 */
        ESP_LOGI(TAG, "servo boot test: -90 -> +90 -> 0");
        servo_set_angle(-90);
        vTaskDelay(pdMS_TO_TICKS(600));
        servo_set_angle(90);
        vTaskDelay(pdMS_TO_TICKS(600));
        servo_set_angle(0);
        vTaskDelete(nullptr);
    }

    /* --- MP3 播放器: 接线 UI 与播放核心 (界面按钮 → 播放控制) --- */
    void InitializeMp3Player() {
        auto& ui = Mp3PlayerUi::GetInstance();
        ui.Initialize(display_,
                      [] { Mp3Player::GetInstance().Prev(); },
                      [] { Mp3Player::GetInstance().TogglePlayPause(); },
                      [] { Mp3Player::GetInstance().Next(); },
                      [this](bool suppress) {
                          if (display_ != nullptr) {
                              display_->SetEmojiSuppressed(suppress);
                          }
                      },
                      []() -> int {
                          /* 音量显示数据源: 编解码器缓存的音量 (旋钮/语音/MCP 统一走它) */
                          auto codec = Board::GetInstance().GetAudioCodec();
                          return (codec != nullptr) ? codec->output_volume() : 0;
                      });
    }

    /* --- 网络收音机: 接线专属界面 (界面按钮 → 收音机控制) ---
     * 按钮回调在 LVGL 任务上下文执行, 只能触发原子请求 (不可阻塞):
     * 上一台/下一台 = 原子切台请求, 停止 = StopAsync 标志 */
    void InitializeRadioUi() {
        auto& ui = RadioUi::GetInstance();
        ui.Initialize(display_,
                      [] { NetworkRadio::GetInstance().Prev(); },
                      [] { NetworkRadio::GetInstance().StopAsync(); },
                      [] { NetworkRadio::GetInstance().Next(); },
                      [this](bool suppress) {
                          if (display_ != nullptr) {
                              display_->SetEmojiSuppressed(suppress);
                          }
                      },
                      []() -> int {
                          auto codec = Board::GetInstance().GetAudioCodec();
                          return (codec != nullptr) ? codec->output_volume() : 0;
                      });
    }

    /* --- MCP 工具注册 (AI 控制外设) --- */
    void RegisterMcpTools() {
        auto& mcp_server = McpServer::GetInstance();

        // --- 风扇 (PWM 调速; 底层沿用 bsp_pwm_motor 驱动) ---
        mcp_server.AddTool("self.fan.set_speed",
            "设置风扇转速。speed: 占空比百分比 0~100，0 表示停止",
            PropertyList({Property("speed", kPropertyTypeInteger, 0, 0, 100)}),
            [](const PropertyList& properties) -> ToolResult {
                int speed = properties["speed"].value<int>();
                esp_err_t err = (speed == 0) ? motor_stop() : motor_set_duty(speed);
                if (err != ESP_OK) {
                    return std::unexpected(std::string("风扇操作失败: ") + esp_err_to_name(err));
                }
                return speed;
            });

        // --- 舵机 ---
        mcp_server.AddTool("self.servo.set_angle",
            "设置舵机角度。angle: -90~90 度，0 为中位",
            PropertyList({Property("angle", kPropertyTypeInteger, 0, -90, 90)}),
            [](const PropertyList& properties) -> ToolResult {
                int angle = properties["angle"].value<int>();
                esp_err_t err = servo_set_angle(angle);
                if (err != ESP_OK) {
                    return std::unexpected(std::string("舵机操作失败: ") + esp_err_to_name(err));
                }
                return angle;
            });

        // --- WS2812 RGB 灯 ---
        mcp_server.AddTool("self.ws2812.set_color",
            "设置 WS2812 RGB 灯颜色。index: 灯珠编号 0~2，-1 表示全部灯珠；r/g/b: 颜色分量 0~255",
            PropertyList({Property("index", kPropertyTypeInteger, -1, -1, WS2812_NUM - 1),
                          Property("r", kPropertyTypeInteger, 0, 0, 255),
                          Property("g", kPropertyTypeInteger, 0, 0, 255),
                          Property("b", kPropertyTypeInteger, 0, 0, 255)}),
            [](const PropertyList& properties) -> ToolResult {
                int index = properties["index"].value<int>();
                uint8_t r = (uint8_t)properties["r"].value<int>();
                uint8_t g = (uint8_t)properties["g"].value<int>();
                uint8_t b = (uint8_t)properties["b"].value<int>();
                esp_err_t err = (index < 0) ? ws2812_set_all(r, g, b)
                                            : ws2812_set_pixel(index, r, g, b);
                if (err != ESP_OK) {
                    return std::unexpected(std::string("WS2812 操作失败: ") + esp_err_to_name(err));
                }
                return true;
            });

        mcp_server.AddTool("self.ws2812.clear", "熄灭全部 WS2812 灯珠", PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                esp_err_t err = ws2812_clear();
                if (err != ESP_OK) {
                    return std::unexpected(std::string("WS2812 操作失败: ") + esp_err_to_name(err));
                }
                return true;
            });

        // --- 姿态角 (SC7A20TR 加速度计静态解算) ---
        mcp_server.AddTool("self.attitude.get",
            "获取设备姿态角 (静态重力解算)。返回 JSON: {\"pitch\": 值, \"roll\": 值}，单位度",
            PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                float pitch = 0.0f;
                float roll = 0.0f;
                if (sc7a20tr_read_attitude(&pitch, &roll) != ESP_OK) {
                    return std::unexpected(std::string("SC7A20TR 读取失败 (未初始化或 I2C 异常)"));
                }
                char buf[64];
                snprintf(buf, sizeof(buf), "{\"pitch\":%.1f,\"roll\":%.1f}", pitch, roll);
                return std::string(buf);
            });

        // --- NTC 温度 ---
        mcp_server.AddTool("self.ntc.get_temperature",
            "获取 NTC 热敏电阻温度。返回 JSON: {\"temperature\": 值}，单位摄氏度",
            PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                float temp = ntc_read_temperature_c();
                if (temp == NTC_READ_FAILED) {
                    return std::unexpected(std::string("NTC 读取失败 (开路/短路或未接)"));
                }
                char buf[48];
                snprintf(buf, sizeof(buf), "{\"temperature\":%.1f}", temp);
                return std::string(buf);
            });

        // --- 红外收发 (IO7 发 / IO6 收) ---
        mcp_server.AddTool("self.ir.send_nec",
            "红外发送 NEC 协议码 (32 位, 电视/机顶盒等最常见协议)。address: 地址字节 0~255; "
            "command: 命令字节 0~255 (地址与命令的反码自动生成)。",
            PropertyList({Property("address", kPropertyTypeInteger, 0, 0, 255),
                          Property("command", kPropertyTypeInteger, 0, 0, 255)}),
            [this](const PropertyList& properties) -> ToolResult {
                uint16_t addr = (uint16_t)properties["address"].value<int>();
                uint16_t cmd = (uint16_t)properties["command"].value<int>();
                uint32_t data = (uint32_t)addr | ((uint32_t)(~addr & 0xFF) << 8) |
                                ((uint32_t)cmd << 16) | ((uint32_t)(~cmd & 0xFF) << 24);
                ir_send_.sendNEC(data, 32);  // 忙等约 70ms, MCP 任务上下文可接受
                char buf[64];
                snprintf(buf, sizeof(buf), "已发送 NEC 码: 地址 0x%02X, 命令 0x%02X", addr, cmd);
                return std::string(buf);
            });

        mcp_server.AddTool("self.ir.send_raw",
            "红外回放原始时序码。code: 逗号分隔的微秒序列 (发射/空闲交替, 由 self.ir.learn "
            "学习得到, 例如 \"8920,4460,580,560,580,1640\")。",
            PropertyList({Property("code", kPropertyTypeString)}),
            [this](const PropertyList& properties) -> ToolResult {
                std::string code = properties["code"].value<std::string>();
                static uint16_t rawbuf[750];  // 静态避免栈上 1.5KB
                int n = 0;
                size_t pos = 0;
                while (pos < code.size() && n < 750) {
                    char* endp = nullptr;
                    long v = strtol(code.c_str() + pos, &endp, 10);
                    if (endp == code.c_str() + pos) {
                        break;  // 非数字, 解析结束
                    }
                    if (v < 1 || v > 65535) {
                        return std::unexpected("raw 序列每个值须在 1~65535 微秒内");
                    }
                    rawbuf[n++] = (uint16_t)v;
                    pos = endp - code.c_str();
                    while (pos < code.size() && (code[pos] == ',' || code[pos] == ' ')) {
                        pos++;
                    }
                }
                if (n < 4) {
                    return std::unexpected("raw 序列过短 (至少 4 个数值)");
                }
                ir_send_.sendRaw(rawbuf, n, 38);
                char buf[48];
                snprintf(buf, sizeof(buf), "已回放原始码 (%d 段, 38kHz 载波)", n);
                return std::string(buf);
            });

        mcp_server.AddTool("self.ir.learn",
            "学习红外遥控器按键码: 调用后请在限时内将遥控器对准设备接收头并按住目标按键。"
            "成功返回 JSON: protocol=协议名, value=解码值(hex), bits=位长, rawlen=段数, "
            "raw_us=逗号分隔微秒序列 (保存后可传给 self.ir.send_raw 回放); 超时返回失败。"
            "注意: 本工具同步等待, 最长阻塞 timeout_ms (默认 5 秒)。",
            PropertyList({Property("timeout_ms", kPropertyTypeInteger, 5000, 1000, 10000)}),
            [this](const PropertyList& properties) -> ToolResult {
                int timeout_ms = properties["timeout_ms"].value<int>();
                if (!ir_recv_active_) {
                    ir_recv_.enableIRIn();
                    ir_recv_active_ = true;
                }
                decode_results results;
                bool got = false;
                for (int waited = 0; waited < timeout_ms && !got; waited += 50) {
                    if (ir_recv_.decode(&results)) {
                        got = true;
                    } else {
                        vTaskDelay(pdMS_TO_TICKS(50));
                    }
                }
                if (!got) {
                    ir_recv_.disableIRIn();
                    ir_recv_active_ = false;
                    return std::unexpected(
                        "超时未收到红外信号 (检查接收头接线, 并确认限时内按了遥控器按键)");
                }
                // rawbuf 单位为 kRawTick 微秒; 下标 0 是引导占位, 从 1 起; 超长段拆为 65535
                std::string raw;
                char tmp[16];
                for (uint16_t i = 1; i < results.rawlen; i++) {
                    uint32_t usecs = (uint32_t)results.rawbuf[i] * kRawTick;
                    while (usecs > UINT16_MAX) {
                        snprintf(tmp, sizeof(tmp), "%s65535", raw.empty() ? "" : ",");
                        raw += tmp;
                        usecs -= UINT16_MAX;
                    }
                    snprintf(tmp, sizeof(tmp), "%s%lu", raw.empty() ? "" : ",",
                             (unsigned long)usecs);
                    raw += tmp;
                }
                std::string protocol = typeToString(results.decode_type);
                ir_recv_.resume();
                ir_recv_.disableIRIn();
                ir_recv_active_ = false;
                char head[112];
                snprintf(head, sizeof(head),
                         "{\"protocol\":\"%s\",\"value\":\"0x%llX\",\"bits\":%d,"
                         "\"rawlen\":%u,\"raw_us\":\"",
                         protocol.c_str(), (unsigned long long)results.value, results.bits,
                         (unsigned)results.rawlen);
                std::string out(head);
                out += raw;
                out += "\"}";
                ESP_LOGI(TAG, "IR learned: %s, %d bits, %u segments",
                         protocol.c_str(), results.bits, results.rawlen);
                return out;
            });

        // --- 空调控制 (IRac 状态帧: 美的 / 格力 / 海尔) ---
        mcp_server.AddTool("self.ac.set",
            "用红外控制空调(美的/格力/海尔常见机型), 每次调用发送一帧完整设置。"
            "brand: 必填, 取值 midea/gree/haier; power: on/off; mode: 模式, "
            "取值 auto/cool/heat/dry/fan; temperature: 目标温度(摄氏, 16~30); "
            "fan: 风速, 取值 auto/low/medium/high; swing: 导风板摆动 on/off。"
            "只填写用户提到的参数, 其余参数保持默认空值/0, 设备会自动沿用上一次"
            "的设置 (如用户只说'调到26度', 仅传 brand 和 temperature)。"
            "用户未说明品牌时先询问。",
            PropertyList({Property("brand", kPropertyTypeString),
                          Property("power", kPropertyTypeString, ""),
                          Property("mode", kPropertyTypeString, ""),
                          Property("temperature", kPropertyTypeInteger, 0, 0, 30),
                          Property("fan", kPropertyTypeString, ""),
                          Property("swing", kPropertyTypeString, "")}),
            [this](const PropertyList& properties) -> ToolResult {
                std::string brand = properties["brand"].value<std::string>();
                decode_type_t proto;
                if (brand == "midea") {
                    proto = decode_type_t::MIDEA;
                } else if (brand == "gree") {
                    proto = decode_type_t::GREE;
                } else if (brand == "haier") {
                    proto = decode_type_t::HAIER_AC;
                } else {
                    return std::unexpected("暂不支持该空调品牌 (可用: midea/gree/haier)");
                }
                // 以上一帧为基线, 只覆盖本次明确给出的参数; 冷启动无历史时
                // 初始态取 "开机、自动模式、26℃、自动风、不摆风"
                stdAc::state_t st = ir_ac_has_last_ ? ir_ac_last_ : stdAc::state_t{};
                st.protocol = proto;
                st.celsius = true;
                if (!ir_ac_has_last_) {
                    st.power = true;
                    st.mode = stdAc::opmode_t::kAuto;
                    st.degrees = 26.0f;
                    st.fanspeed = stdAc::fanspeed_t::kAuto;
                    st.swingv = stdAc::swingv_t::kOff;
                }
                std::string p = properties["power"].value<std::string>();
                if (p == "on") {
                    st.power = true;
                } else if (p == "off") {
                    st.power = false;
                }
                std::string m = properties["mode"].value<std::string>();
                if (!m.empty()) {
                    st.mode = IRac::strToOpmode(m.c_str(), st.mode);
                }
                int t = properties["temperature"].value<int>();
                if (t >= 16 && t <= 30) {
                    st.degrees = (float)t;
                }
                std::string f = properties["fan"].value<std::string>();
                if (!f.empty()) {
                    st.fanspeed = IRac::strToFanspeed(f.c_str(), st.fanspeed);
                }
                std::string s = properties["swing"].value<std::string>();
                if (s == "on") {
                    st.swingv = stdAc::swingv_t::kAuto;
                } else if (s == "off") {
                    st.swingv = stdAc::swingv_t::kOff;
                }
                // 空调长帧发送阻塞约 100~500ms (取决于协议), MCP 任务上下文可接受
                if (!ir_ac_.sendAc(st)) {
                    return std::unexpected("空调指令发送失败 (协议未启用或发射硬件异常)");
                }
                ir_ac_last_ = st;
                ir_ac_has_last_ = true;
                char buf[160];
                snprintf(buf, sizeof(buf), "已发送%s空调指令: %s %s %.0f℃ 风速%s%s",
                         brand.c_str(), st.power ? "开机" : "关机",
                         IRac::opmodeToString(st.mode).c_str(), st.degrees,
                         IRac::fanspeedToString(st.fanspeed).c_str(),
                         st.swingv != stdAc::swingv_t::kOff ? " 摆动" : "");
                return std::string(buf);
            });

        // --- UVC 摄像头开启/关闭 ---
        mcp_server.AddTool("self.camera.enable",
            "开启 USB 摄像头 (恢复视频流)。摄像头上电默认已开启, 仅在之前调用过 "
            "self.camera.disable 关闭后才需要调用; 拍照 (self.camera.take_photo) "
            "会自动开启摄像头, 一般无需手动调用。",
            PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                bsp_uvc_resume_request();
                return true;
            });

        mcp_server.AddTool("self.camera.disable",
            "关闭 USB 摄像头并释放其占用的资源 (USB 传输缓冲与帧缓冲等)。当系统内存不足、"
            "或用户要求关闭摄像头时调用; 之后用户要求拍照时会通过 "
            "self.camera.take_photo 自动重新开启。",
            PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                bsp_uvc_suspend_request();
                return true;
            });

        // --- SD 卡 MP3 音乐播放 (开启/关闭) ---
        mcp_server.AddTool("self.mp3.set_enabled",
            "开启或关闭 SD 卡音乐播放。enabled=true: 挂载 SD 卡并开始循环播放 /sdcard/music "
            "目录下的全部 MP3 文件, 同时屏幕切换到 MP3 播放界面, 并自动停止网络收音机 (若在播放); "
            "enabled=false: 停止播放并退出界面。",
            PropertyList({Property("enabled", kPropertyTypeBoolean)}),
            [](const PropertyList& properties) -> ToolResult {
                bool enabled = properties["enabled"].value<bool>();
                auto& player = Mp3Player::GetInstance();
                if (enabled) {
                    if (player.IsRunning()) {
                        return std::string("音乐已在播放中");
                    }
                    if (!bsp_sdmmc_is_mounted()) {
                        esp_err_t err = bsp_sdmmc_mount();
                        if (err != ESP_OK) {
                            return std::unexpected(std::string("SD 卡挂载失败: ") + esp_err_to_name(err));
                        }
                    }
                    if (!player.Start("/sdcard/music")) {
                        return std::unexpected(std::string("启动播放失败 (SD 卡无 MP3 文件或未挂载)"));
                    }
                    return std::string("开始播放");
                }
                player.Stop();
                return std::string("已停止播放");
            });

        // --- SD 卡 MP3 音乐播放 (播放/暂停/上一首/下一首) ---
        mcp_server.AddTool("self.mp3.control",
            "控制音乐播放动作。action 取值: play=恢复播放, pause=暂停, toggle=播放/暂停切换, "
            "next=下一首, previous=上一首。需要先通过 self.mp3.set_enabled 开启音乐。",
            PropertyList({Property("action", kPropertyTypeString)}),
            [](const PropertyList& properties) -> ToolResult {
                std::string action = properties["action"].value<std::string>();
                auto& player = Mp3Player::GetInstance();
                if (action == "play") {
                    player.Resume();
                } else if (action == "pause") {
                    player.Pause();
                } else if (action == "toggle") {
                    player.TogglePlayPause();
                } else if (action == "next") {
                    player.Next();
                } else if (action == "previous") {
                    player.Prev();
                } else {
                    return std::unexpected(std::string("未知 action: ") + action +
                                           " (支持 play/pause/toggle/next/previous)");
                }
                return true;
            });

        // --- SD 卡 MP3 播放状态查询 ---
        mcp_server.AddTool("self.mp3.get_status",
            "获取 SD 卡音乐播放状态。返回 JSON: {\"state\":\"playing|paused|stopped\", "
            "\"track\":\"当前/总数\", \"title\":\"曲名\", \"elapsed_ms\":已播毫秒, "
            "\"duration_ms\":总时长毫秒}",
            PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                auto& player = Mp3Player::GetInstance();
                const char* state = "stopped";
                if (player.IsRunning()) {
                    state = player.IsPaused() ? "paused" : "playing";
                }
                char buf[384];
                snprintf(buf, sizeof(buf),
                         "{\"state\":\"%s\",\"track\":\"%d/%d\",\"title\":\"%s\","
                         "\"elapsed_ms\":%d,\"duration_ms\":%d}",
                         state, player.IsRunning() ? player.track_index() + 1 : 0,
                         player.track_count(), player.track_title().c_str(),
                         player.elapsed_ms(), player.duration_ms());
                return std::string(buf);
            });

        // --- 网络收音机 (开启/关闭) ---
        mcp_server.AddTool("self.radio.set_enabled",
            "开启或关闭网络收音机。enabled=true: 开始播放内置网络电台 (23 个中文电台, "
            "断流自动切换下一台), 同时屏幕切换到收音机界面; 开启时会自动停止 SD 卡音乐 (若在播放)。"
            "enabled=false: 停止收音机并退出界面。",
            PropertyList({Property("enabled", kPropertyTypeBoolean)}),
            [](const PropertyList& properties) -> ToolResult {
                bool enabled = properties["enabled"].value<bool>();
                auto& radio = NetworkRadio::GetInstance();
                if (enabled) {
                    if (radio.IsRunning()) {
                        return std::string("收音机已在播放中");
                    }
                    if (!radio.Start()) {
                        return std::unexpected(std::string("启动收音机失败 (任务创建失败?)"));
                    }
                    return std::string("收音机已开启");
                }
                radio.Stop();
                return std::string("收音机已关闭");
            });

        // --- 网络收音机 (切台控制) ---
        mcp_server.AddTool("self.radio.control",
            "控制网络收音机的切台动作。action 取值: next=下一台, previous=上一台。"
            "需要先通过 self.radio.set_enabled 开启收音机。",
            PropertyList({Property("action", kPropertyTypeString)}),
            [](const PropertyList& properties) -> ToolResult {
                std::string action = properties["action"].value<std::string>();
                auto& radio = NetworkRadio::GetInstance();
                if (!radio.IsRunning()) {
                    return std::unexpected(std::string("收音机未开启, 请先调用 self.radio.set_enabled"));
                }
                if (action == "next") {
                    radio.Next();
                } else if (action == "previous") {
                    radio.Prev();
                } else {
                    return std::unexpected(std::string("未知 action: ") + action +
                                           " (支持 next/previous)");
                }
                return true;
            });

        // --- 网络收音机 (按序号切台) ---
        mcp_server.AddTool("self.radio.set_channel",
            "切换到指定序号的网络电台。channel: 电台序号 1~" +
                std::to_string(NetworkRadio::channel_count()) +
                " (可用 self.radio.get_status 查询总数)。需要先开启收音机。",
            PropertyList({Property("channel", kPropertyTypeInteger, 1, 1,
                                   NetworkRadio::channel_count())}),
            [](const PropertyList& properties) -> ToolResult {
                int channel = properties["channel"].value<int>();
                auto& radio = NetworkRadio::GetInstance();
                if (!radio.IsRunning()) {
                    return std::unexpected(std::string("收音机未开启, 请先调用 self.radio.set_enabled"));
                }
                if (!radio.SetChannel(channel - 1)) {
                    return std::unexpected(std::string("切换电台失败: 序号超出范围 (1~") +
                                           std::to_string(NetworkRadio::channel_count()) + ")");
                }
                return true;
            });

        // --- 网络收音机状态查询 ---
        mcp_server.AddTool("self.radio.get_status",
            "获取网络收音机状态。返回 JSON: {\"state\":\"playing|stopped\", "
            "\"channel\":\"当前序号/总数\", \"station\":\"电台名\"}",
            PropertyList(),
            [](const PropertyList& properties) -> ToolResult {
                auto& radio = NetworkRadio::GetInstance();
                int index = radio.channel_index();
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "{\"state\":\"%s\",\"channel\":\"%d/%d\",\"station\":\"%s\"}",
                         radio.IsRunning() ? "playing" : "stopped", (index >= 0) ? index + 1 : 0,
                         NetworkRadio::channel_count(), radio.station_name().c_str());
                return std::string(buf);
            });

        ESP_LOGI(TAG, "Peripheral MCP tools registered");
    }

public:
    Esp32S31CoreboardNau88c10() : boot_button_(BOOT_BUTTON_GPIO), ec11_button_(EC11_GPIO_BTN) {
        InitializeSpi();
        InitializeDisplay();
        InitializeButtons();
        InitializePeripherals();
        InitializeEc11();
        InitializeMp3Player();
        InitializeRadioUi();
        RegisterMcpTools();
        GetBacklight()->SetBrightness(100);

        /* 引脚自查: 上电后常驻流水灯 (引脚取舍见本文件顶部的说明) */
        StartBlinkTest();
    }

    AudioCodec* GetAudioCodec() override {
        static Nau88c10AudioCodec audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE);
        return &audio_codec;
    }

    /* GPIO49 已让给上电流水灯 (bsp_blink.c): SingleLed 用 RMT 独占该脚,
     * 两者同时存在时 RMT 会接管 IO49 导致流水灯点不亮, 因此改用 NoLed 释放引脚 */
    Led* GetLed() override {
        static NoLed led;
        return &led;
    }

    /* USB 摄像头: 非空即使能 self.camera.take_photo (核心自动注册),
     * 识别 URL/Token 由服务器 MCP capabilities 的 vision 字段自动下发 */
    Camera* GetCamera() override {
        static UvcCamera camera;
        return &camera;
    }

    Display* GetDisplay() override {
        return display_;
    }

    Backlight* GetBacklight() override {
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return &backlight;
    }
};

DECLARE_BOARD(Esp32S31CoreboardNau88c10);
