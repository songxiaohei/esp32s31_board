/* 网络收音机专属全屏界面 (青色霓虹风, 240x240)
 *
 * 布局 (自上而下):
 *   顶栏: "网络电台" 徽标 (WIFI 图标 + 青色描边胶囊) | 频道指示 "CH 3/23"
 *   电台名: 超宽自动循环滚动的跑马灯
 *   律动条: 7 根青色霓虹条 (以中线为轴上下对称波动) —— 播放时正弦
 *           错相起伏 (幅度随实时频带能量调制), 连接时缓动呼吸,
 *           停止时收为中线上的低平细线
 *   状态行: 圆点 + 状态文字 (左, 三态配色: 播放青/连接黄/停止灰)
 *           | 音量指示 (右: 喇叭图标 + 百分比, 0% 显示"静音")
 *
 * 全屏层挂在 lv_layer_top() 上, 显示期间表情区被隐藏 (回调由板级提供);
 * 律动动画由 80ms 定时器驱动 (LVGL 任务上下文, 锁已被持有)。 */

#include "radio_ui.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "display/display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include <material_symbols.h>

namespace {

/* --- 配色 (青色霓虹: 深蓝黑渐变底 + 亮青发光) --- */
constexpr uint32_t kColorBgTop = 0x0B1016;        // 渐变底 顶部
constexpr uint32_t kColorBgBottom = 0x02060A;     // 渐变底 底部
constexpr uint32_t kColorTextMain = 0xE0F7FA;     // 电台名 (近白青)
constexpr uint32_t kColorCyan = 0x4DD0E1;         // 主青色 (徽标)
constexpr uint32_t kColorCyanDim = 0x2E7D8C;      // 暗青 (CH 指示)
constexpr uint32_t kColorBarTop = 0x6FFBFF;       // 律动条 顶部
constexpr uint32_t kColorBarBottom = 0x00838F;    // 律动条 底部
constexpr uint32_t kColorBadgeBg = 0x07242C;      // 徽标底
constexpr uint32_t kColorBadgeBorder = 0x0E5F6E;  // 徽标描边
constexpr uint32_t kColorLive = 0x00E5FF;         // 播放 (青)
constexpr uint32_t kColorConnecting = 0xFFD54F;   // 连接中 (黄)
constexpr uint32_t kColorStopped = 0x78909C;      // 已停止 (灰)

/* --- 布局几何 (240x240) --- */
constexpr int kBadgeX = 12, kBadgeY = 3, kBadgeH = 30;  // 徽标胶囊
constexpr int kChX = 138, kChY = 6, kChW = 90;          // CH 指示 (右对齐)
constexpr int kNameX = 16, kNameY = 40, kNameW = 208;   // 电台名跑马灯
constexpr int kBarW = 14;        // 律动条宽
constexpr int kBarPitch = 30;    // 条中心距
constexpr int kBarX0 = 23;       // 首条 x ((240 - 7*14 - 6*16) / 2)
constexpr int kBarCenterY = 138;  // 律动中线 (条以此为轴对称上下伸缩)
constexpr int kBarMinH = 3;       // 最小全高 (停止态中线细线)
constexpr int kBarMaxH = 98;      // 最大全高 (上下各 49)

constexpr int kStatusX = 16, kStatusY = 202, kStatusW = 120, kStatusH = 28;  // 状态行 (左)
constexpr int kVolIconX = 146, kVolIconY = 205;                    // 音量图标
constexpr int kVolLabelX = 170, kVolLabelY = 203, kVolLabelW = 54;  // 音量百分比 (右对齐)

constexpr uint32_t kBarTimerMs = 80;   // 律动定时器周期 (毫秒)
constexpr uint32_t kVolumePollTicks = 6;  // 音量轮询节拍 (80ms*6 ≈ 480ms)

/* 律动状态 (UpdateBars 按状态驱动条的动画) */
constexpr int kStateStopped = 0;
constexpr int kStateConnecting = 1;
constexpr int kStatePlaying = 2;

}  // namespace

void RadioUi::Initialize(Display* display,
                         std::function<void()> on_prev,
                         std::function<void()> on_stop,
                         std::function<void()> on_next,
                         std::function<void(bool)> emoji_suppressor,
                         std::function<int()> volume_getter) {
    display_ = display;
    on_prev_ = std::move(on_prev);
    on_stop_ = std::move(on_stop);
    on_next_ = std::move(on_next);
    emoji_suppressor_ = std::move(emoji_suppressor);
    volume_getter_ = std::move(volume_getter);
}

void RadioUi::Show() {
    if (display_ == nullptr) {
        return;
    }
    {
        DisplayLockGuard lock(display_);
        if (overlay_ == nullptr) {
            CreateOverlay();
        }
        if (overlay_ != nullptr) {
            lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_to_index(overlay_, -1);  // 置顶, 盖住其他层 (如拍照预览)
        }
    }
    if (emoji_suppressor_ && !emoji_suppressed_) {
        emoji_suppressed_ = true;
        emoji_suppressor_(true);  // 隐藏表情并停 GIF (回调自行加锁)
    }
}

void RadioUi::Hide() {
    if (display_ == nullptr) {
        return;
    }
    {
        DisplayLockGuard lock(display_);
        if (overlay_ != nullptr) {
            DeleteOverlay();
        }
    }
    if (emoji_suppressor_ && emoji_suppressed_) {
        emoji_suppressed_ = false;
        emoji_suppressor_(false);  // 恢复表情
    }
}

void RadioUi::SetStation(int index, int total, const std::string& name) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    char buf[32];
    if (index > 0 && total > 0) {
        snprintf(buf, sizeof(buf), "CH %d/%d", index, total);
    } else {
        snprintf(buf, sizeof(buf), "CH --/--");
    }
    lv_label_set_text(ch_label_, buf);
    lv_label_set_text(station_label_, name.empty() ? "未知电台" : name.c_str());
}

void RadioUi::SetStatus(const std::string& text, bool live) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    lv_label_set_text(status_label_, text.c_str());
    uint32_t color;
    if (live) {
        bar_state_ = kStatePlaying;  // 播放: 正弦错相律动
        color = kColorLive;
        lv_obj_set_style_bg_opa(status_dot_, LV_OPA_COVER, 0);
    } else if (text.find("连接") != std::string::npos) {
        bar_state_ = kStateConnecting;  // 连接中: 缓动呼吸 + 圆点呼吸
        color = kColorConnecting;
    } else {
        bar_state_ = kStateStopped;  // 已停止: 低平静止
        color = kColorStopped;
        lv_obj_set_style_bg_opa(status_dot_, LV_OPA_60, 0);
    }
    lv_obj_set_style_text_color(status_label_, lv_color_hex(color), 0);
    lv_obj_set_style_bg_color(status_dot_, lv_color_hex(color), 0);
}

void RadioUi::SetLevels(const uint8_t* levels, int count) {
    if (levels == nullptr || count <= 0 || display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    int n = count < SpectrumAnalyzer::kBandCount ? count : SpectrumAnalyzer::kBandCount;
    for (int i = 0; i < n; ++i) {
        levels_[i] = levels[i];
    }
}

/* ---------------- 私有实现 ---------------- */

void RadioUi::CreateOverlay() {
    if (overlay_ != nullptr) {
        return;
    }
    int screen_w = (display_ != nullptr) ? display_->width() : 240;
    int screen_h = (display_ != nullptr) ? display_->height() : 240;
    if (screen_w <= 0 || screen_h <= 0) {
        screen_w = 240;
        screen_h = 240;
    }

    /* 字体: 取深色主题的文字/图标字体 (与表情/状态栏同一套字库) */
    const lv_font_t* text_font = nullptr;
    const lv_font_t* icon_font = nullptr;
    auto* theme = LvglThemeManager::GetInstance().GetTheme("dark");
    if (theme != nullptr) {
        if (theme->text_font() != nullptr) {
            text_font = theme->text_font()->font();
        }
        if (theme->icon_font() != nullptr) {
            icon_font = theme->icon_font()->font();
        }
    }
    if (text_font == nullptr) {
        text_font = LV_FONT_DEFAULT;
    }
    if (icon_font == nullptr) {
        icon_font = text_font;
    }

    /* 全屏覆盖层: 深蓝黑纵向渐变底 (#0B1016 -> #02060A), 无边框无内边距 */
    overlay_ = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_size(overlay_, screen_w, screen_h);
    lv_obj_set_style_radius(overlay_, 0, 0);
    lv_obj_set_style_border_width(overlay_, 0, 0);
    lv_obj_set_style_pad_all(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(kColorBgTop), 0);
    lv_obj_set_style_bg_grad_color(overlay_, lv_color_hex(kColorBgBottom), 0);
    lv_obj_set_style_bg_grad_dir(overlay_, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_CLICKABLE);

    /* --- 顶栏: "网络电台" 徽标 (WIFI 图标 + 青色描边胶囊) --- */
    auto* badge = lv_obj_create(overlay_);
    lv_obj_set_pos(badge, kBadgeX, kBadgeY);
    lv_obj_set_size(badge, LV_SIZE_CONTENT, kBadgeH);
    lv_obj_set_style_radius(badge, kBadgeH / 2, 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(kColorBadgeBg), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(kColorBadgeBorder), 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_pad_left(badge, 9, 0);
    lv_obj_set_style_pad_right(badge, 9, 0);
    lv_obj_set_style_pad_top(badge, 0, 0);
    lv_obj_set_style_pad_bottom(badge, 0, 0);
    lv_obj_set_style_pad_column(badge, 4, 0);
    lv_obj_set_flex_flow(badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);

    auto* badge_icon = lv_label_create(badge);
    lv_label_set_text(badge_icon, MATERIAL_SYMBOLS_WIFI);
    lv_obj_set_style_text_font(badge_icon, icon_font, 0);
    lv_obj_set_style_text_color(badge_icon, lv_color_hex(kColorCyan), 0);

    auto* badge_text = lv_label_create(badge);
    lv_label_set_text(badge_text, "网络电台");
    lv_obj_set_style_text_font(badge_text, text_font, 0);
    lv_obj_set_style_text_color(badge_text, lv_color_hex(kColorCyan), 0);

    ch_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(ch_label_, kChX, kChY);
    lv_obj_set_width(ch_label_, kChW);
    lv_obj_set_style_text_align(ch_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(ch_label_, "CH --/--");
    lv_obj_set_style_text_font(ch_label_, text_font, 0);
    lv_obj_set_style_text_color(ch_label_, lv_color_hex(kColorCyanDim), 0);

    /* --- 电台名 (跑马灯, 长名自动循环滚动) --- */
    station_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(station_label_, kNameX, kNameY);
    lv_obj_set_width(station_label_, kNameW);
    lv_label_set_long_mode(station_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(station_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(station_label_, "正在连接…");
    lv_obj_set_style_text_font(station_label_, text_font, 0);
    lv_obj_set_style_text_color(station_label_, lv_color_hex(kColorTextMain), 0);

    /* --- 律动条 x7 (以中线为轴上下对称伸缩, 高度由 80ms 定时器驱动) --- */
    for (int i = 0; i < kBarCount; ++i) {
        lv_obj_t* bar = lv_obj_create(overlay_);
        lv_obj_set_pos(bar, kBarX0 + i * kBarPitch, kBarCenterY - kBarMinH / 2);
        lv_obj_set_size(bar, kBarW, kBarMinH);
        lv_obj_set_style_radius(bar, kBarW / 2, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(kColorBarTop), 0);
        lv_obj_set_style_bg_grad_color(bar, lv_color_hex(kColorBarBottom), 0);
        lv_obj_set_style_bg_grad_dir(bar, LV_GRAD_DIR_VER, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bar, 0, 0);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        bars_[i] = bar;
    }

    /* --- 状态行: 圆点 + 状态文字 (flex 行, 靠左) --- */
    auto* status_box = lv_obj_create(overlay_);
    lv_obj_set_pos(status_box, kStatusX, kStatusY);
    lv_obj_set_size(status_box, kStatusW, kStatusH);
    lv_obj_set_style_bg_opa(status_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(status_box, 0, 0);
    lv_obj_set_style_pad_all(status_box, 0, 0);
    lv_obj_set_style_pad_column(status_box, 6, 0);
    lv_obj_set_flex_flow(status_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(status_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(status_box, LV_OBJ_FLAG_CLICKABLE);

    status_dot_ = lv_obj_create(status_box);
    lv_obj_set_size(status_dot_, 8, 8);
    lv_obj_set_style_radius(status_dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(status_dot_, lv_color_hex(kColorConnecting), 0);
    lv_obj_set_style_bg_opa(status_dot_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(status_dot_, 0, 0);
    lv_obj_remove_flag(status_dot_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(status_dot_, LV_OBJ_FLAG_CLICKABLE);

    status_label_ = lv_label_create(status_box);
    lv_label_set_text(status_label_, "连接中…");
    lv_obj_set_style_text_font(status_label_, text_font, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_hex(kColorConnecting), 0);

    /* --- 音量指示 (状态行右侧): 喇叭图标 + 百分比, 0% 显示"静音";
     * 数值由律动定时器顺带轮询刷新 (旋钮/语音/MCP 均可改音量) --- */
    volume_icon_ = lv_label_create(overlay_);
    lv_obj_set_pos(volume_icon_, kVolIconX, kVolIconY);
    lv_label_set_text(volume_icon_, MATERIAL_SYMBOLS_VOLUME_UP);
    lv_obj_set_style_text_font(volume_icon_, icon_font, 0);
    lv_obj_set_style_text_color(volume_icon_, lv_color_hex(kColorCyan), 0);

    volume_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(volume_label_, kVolLabelX, kVolLabelY);
    lv_obj_set_width(volume_label_, kVolLabelW);
    lv_obj_set_style_text_align(volume_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(volume_label_, "--%");
    lv_obj_set_style_text_font(volume_label_, text_font, 0);
    lv_obj_set_style_text_color(volume_label_, lv_color_hex(kColorCyanDim), 0);

    /* --- 80ms 律动定时器 (LVGL 任务上下文执行, 锁已被 esp_lvgl_port 持有) --- */
    tick_ = 0;
    bar_state_ = kStateConnecting;  // 默认连接态 (呼吸), 收到直播状态转播放律动
    last_volume_ = -1;              // 强制首次轮询刷新音量显示
    UpdateVolumeDisplay();
    bar_timer_ = lv_timer_create(BarTimerCb, kBarTimerMs, this);
}

void RadioUi::DeleteOverlay() {
    if (bar_timer_ != nullptr) {
        lv_timer_delete(bar_timer_);
        bar_timer_ = nullptr;
    }
    if (overlay_ != nullptr) {
        lv_obj_delete(overlay_);
    }
    overlay_ = nullptr;
    ch_label_ = nullptr;
    station_label_ = nullptr;
    for (auto& bar : bars_) {
        bar = nullptr;
    }
    status_dot_ = nullptr;
    status_label_ = nullptr;
    volume_icon_ = nullptr;
    volume_label_ = nullptr;
    last_volume_ = -1;
    tick_ = 0;
    bar_state_ = kStateConnecting;
    memset(levels_, 0, sizeof(levels_));
}

void RadioUi::UpdateBars() {
    if (bars_[0] == nullptr) {
        return;
    }
    ++tick_;
    if (tick_ % kVolumePollTicks == 0) {
        UpdateVolumeDisplay();  // 音量轮询 (约 480ms 一次, 值变化才改控件)
    }
    auto set_bar = [this](int i, int h) {
        if (lv_obj_get_height(bars_[i]) != h) {
            lv_obj_set_height(bars_[i], h);
            lv_obj_set_y(bars_[i], kBarCenterY - h / 2);  // 以中线为轴上下对称
        }
    };
    if (bar_state_ == kStatePlaying) {
        /* 播放: 7 条以 0.9rad 错相正弦起伏, 幅度随实时频带能量调制
         * (12 段频谱每约 96ms 由收音机任务送入; 无数据时保底 0.45) */
        const float t = (float)tick_ * 0.28f;
        for (int i = 0; i < kBarCount; ++i) {
            int lo = i * SpectrumAnalyzer::kBandCount / kBarCount;
            int hi = (i + 1) * SpectrumAnalyzer::kBandCount / kBarCount;
            int sum = 0;
            for (int b = lo; b < hi; ++b) {
                sum += levels_[b];
            }
            int avg = (hi > lo) ? (sum / (hi - lo)) : 0;
            float amp = 0.45f + 0.55f * (float)avg / 255.0f;
            float wave = 0.5f + 0.5f * std::sin(t + (float)i * 0.9f);
            set_bar(i, kBarMinH + (int)((float)(kBarMaxH - kBarMinH) * wave * amp));
        }
    } else if (bar_state_ == kStateConnecting) {
        /* 连接中: 7 条同步缓动呼吸 + 状态圆点呼吸 */
        float wave = 0.5f + 0.5f * std::sin((float)tick_ * 0.16f);
        int h = kBarMinH + (int)((float)kBarMaxH * 0.30f * wave);
        for (int i = 0; i < kBarCount; ++i) {
            set_bar(i, h);
        }
        lv_obj_set_style_bg_opa(status_dot_, (lv_opa_t)(80 + (int)(140.0f * wave)), 0);
    } else {
        /* 已停止: 低平静止 */
        for (int i = 0; i < kBarCount; ++i) {
            set_bar(i, kBarMinH);
        }
    }
}

void RadioUi::BarTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<RadioUi*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->UpdateBars();
    }
}

void RadioUi::UpdateVolumeDisplay() {
    if (volume_getter_ == nullptr || volume_icon_ == nullptr || volume_label_ == nullptr) {
        return;
    }
    int vol = volume_getter_();
    if (vol < 0) {
        vol = 0;
    }
    if (vol > 100) {
        vol = 100;
    }
    if (vol == last_volume_) {
        return;  // 无变化不碰控件
    }
    last_volume_ = vol;
    char buf[8];
    if (vol == 0) {
        lv_label_set_text(volume_icon_, MATERIAL_SYMBOLS_VOLUME_OFF);
        lv_label_set_text(volume_label_, "静音");
        lv_obj_set_style_text_color(volume_icon_, lv_color_hex(kColorStopped), 0);
        lv_obj_set_style_text_color(volume_label_, lv_color_hex(kColorStopped), 0);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", vol);
        lv_label_set_text(volume_icon_, MATERIAL_SYMBOLS_VOLUME_UP);
        lv_label_set_text(volume_label_, buf);
        lv_obj_set_style_text_color(volume_icon_, lv_color_hex(kColorCyan), 0);
        lv_obj_set_style_text_color(volume_label_, lv_color_hex(kColorCyanDim), 0);
    }
}
