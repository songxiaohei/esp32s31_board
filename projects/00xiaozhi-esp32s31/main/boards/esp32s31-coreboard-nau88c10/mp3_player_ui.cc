/* SD 卡 MP3 播放器全屏界面 (深色, 240x240)
 *
 * 布局 (自上而下):
 *   顶栏: 音符图标 + "音乐" | 音量 (图标+百分比, 0 显示"静音") | 曲目序号 "3 / 12"
 *   唱片: 旋转黑胶 (渐变外圈 + 沟槽弧线 + 青色中心标签), 播放时旋转
 *   歌名: 超宽自动循环滚动
 *   频谱: 12 根实时频带条 (由播放任务驱动)
 *   进度: 进度条 + 已播/总时长 (总时长按码率估算)
 *   按钮: 上一首 | 播放/暂停 (高亮) | 下一首
 *
 * 全屏层挂在 lv_layer_top() 上, 显示期间表情区被隐藏 (回调由板级提供)。 */

#include "mp3_player_ui.h"

#include <cstdio>
#include <cstring>

#include <esp_heap_caps.h>

#include "display/display.h"
#include "display/lvgl_display/lvgl_theme.h"
#include <material_symbols.h>

namespace {

/* --- 配色 (深色播放器风格) --- */
constexpr uint32_t kColorBackground = 0x000000;  // 纯黑背景
constexpr uint32_t kColorTextWhite = 0xFFFFFF;   // 主文字
constexpr uint32_t kColorTextDim = 0x90A4AE;     // 次文字 (序号/时间)
constexpr uint32_t kColorAccent = 0x4DD0E1;      // 强调色 (青)
constexpr uint32_t kColorMsg = 0xFFB74D;         // 状态消息 (橙)
constexpr uint32_t kColorDiscOuter = 0x455A64;   // 唱片外圈顶部
constexpr uint32_t kColorDiscInner = 0x1B262C;   // 唱片外圈底部 (渐变)
constexpr uint32_t kColorDiscBorder = 0x546E7A;
constexpr uint32_t kColorGroove = 0x78909C;      // 唱片沟槽弧线
constexpr uint32_t kColorDiscHub = 0x00897B;     // 唱片中心标签 (青绿)
constexpr uint32_t kColorBarBg = 0x263238;       // 进度条底色
constexpr uint32_t kColorBtnBg = 0x263238;       // 普通按钮底色
constexpr uint32_t kColorBtnBorder = 0x37474F;
constexpr uint32_t kColorBtnPressed = 0x37474F;
constexpr uint32_t kColorPlayBtn = 0x00BFA5;     // 播放按钮 (青绿)
constexpr uint32_t kColorPlayBorder = 0x00897B;
constexpr uint32_t kColorPlayPressed = 0x00ACC1;

/* --- 布局常量 (240x240) --- */
constexpr int kSpectrumBaseY = 156;   // 频谱条底边 y
constexpr int kSpectrumMinH = 2;      // 频谱条最小高度 (静音细线)
constexpr int kSpectrumMaxH = 23;     // 频谱条最大高度 (顶边 156-23=133)

void FormatTime(int ms, char* buf, size_t len) {
    if (ms < 0) {
        ms = 0;
    }
    int total = ms / 1000;
    snprintf(buf, len, "%02d:%02d", total / 60, total % 60);
}

/* 圆形图标按钮 (返回按钮对象, 图标为其第 0 个子对象) */
lv_obj_t* CreateRoundButton(lv_obj_t* parent, const char* icon, const lv_font_t* font,
                            int size, uint32_t bg, uint32_t border) {
    lv_obj_t* btn = lv_button_create(parent);
    lv_obj_set_size(btn, size, size);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(border), 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(kColorBtnPressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_t* label = lv_label_create(btn);
    lv_obj_center(label);
    lv_label_set_text(label, icon);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(kColorTextWhite), 0);
    return btn;
}

}  // namespace

void Mp3PlayerUi::Initialize(Display* display,
                             std::function<void()> on_prev,
                             std::function<void()> on_toggle,
                             std::function<void()> on_next,
                             std::function<void(bool)> emoji_suppressor,
                             std::function<int()> volume_getter) {
    display_ = display;
    on_prev_ = std::move(on_prev);
    on_toggle_ = std::move(on_toggle);
    on_next_ = std::move(on_next);
    emoji_suppressor_ = std::move(emoji_suppressor);
    volume_getter_ = std::move(volume_getter);
}

void Mp3PlayerUi::Show() {
    if (display_ == nullptr) {
        return;
    }
    {
        DisplayLockGuard lock(display_);
        if (overlay_ == nullptr) {
            CreateOverlay();
        }
        lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_to_index(overlay_, -1);  // 置顶, 盖住其他层 (如拍照预览)
    }
    if (emoji_suppressor_ && !emoji_suppressed_) {
        emoji_suppressed_ = true;
        emoji_suppressor_(true);  // 隐藏表情并停 GIF (回调自行加锁)
    }
}

void Mp3PlayerUi::Hide() {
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

void Mp3PlayerUi::SetTrack(int index, int total, const std::string& title) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "%d / %d", index, total);
    lv_label_set_text(index_label_, buf);
    lv_label_set_text(title_label_, title.empty() ? "未知曲目" : title.c_str());
}

void Mp3PlayerUi::SetProgress(int elapsed_ms, int duration_ms) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    char buf[16];
    FormatTime(elapsed_ms, buf, sizeof(buf));
    lv_label_set_text(elapsed_label_, buf);
    FormatTime(duration_ms, buf, sizeof(buf));
    lv_label_set_text(duration_label_, duration_ms > 0 ? buf : "--:--");
    if (duration_ms > 0) {
        int pos = (int)((int64_t)elapsed_ms * 1000 / duration_ms);
        if (pos < 0) {
            pos = 0;
        }
        if (pos > 1000) {
            pos = 1000;
        }
        lv_bar_set_value(progress_bar_, pos, LV_ANIM_OFF);
    }
}

void Mp3PlayerUi::SetPlaying(bool playing) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    lv_label_set_text(play_icon_, playing ? MATERIAL_SYMBOLS_PAUSE : MATERIAL_SYMBOLS_PLAY_ARROW);
    if (playing) {
        StartDiscAnim();
    } else {
        StopDiscAnim();
    }
}

void Mp3PlayerUi::SetLevels(const uint8_t* levels, int count) {
    if (levels == nullptr || count <= 0 || display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    int n = count < 12 ? count : 12;
    for (int i = 0; i < n; ++i) {
        if (spectrum_[i] == nullptr) {
            continue;
        }
        int h = kSpectrumMinH + (levels[i] * (kSpectrumMaxH - kSpectrumMinH)) / 255;
        lv_obj_set_height(spectrum_[i], h);
        lv_obj_set_y(spectrum_[i], kSpectrumBaseY - h);
    }
}

void Mp3PlayerUi::SetMessage(const std::string& msg) {
    if (display_ == nullptr) {
        return;
    }
    DisplayLockGuard lock(display_);
    if (overlay_ == nullptr) {
        return;
    }
    lv_label_set_text(msg_label_, msg.c_str());
    bool empty = msg.empty();
    // 消息显示期间让出中间区域 (覆盖时间显示)
    if (elapsed_label_ != nullptr) {
        if (empty) {
            lv_obj_remove_flag(elapsed_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(elapsed_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (duration_label_ != nullptr) {
        if (empty) {
            lv_obj_remove_flag(duration_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(duration_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void Mp3PlayerUi::SetCover(uint8_t* rgb565, int width, int height) {
    if (display_ == nullptr) {
        if (rgb565 != nullptr) {
            heap_caps_free(rgb565);  // 无显示时直接回收 (所有权已移交本类)
        }
        return;
    }
    DisplayLockGuard lock(display_);
    /* 旧封面延迟到本函数结束时释放: 切换背景图后渲染不再引用旧图 */
    std::unique_ptr<LvglImage> old = std::move(cover_image_);
    if (overlay_ == nullptr || rgb565 == nullptr || width <= 0 || height <= 0) {
        if (rgb565 != nullptr) {
            heap_caps_free(rgb565);
        }
        if (disc_ != nullptr) {
            lv_obj_set_style_bg_image_src(disc_, nullptr, 0);
        }
        SetDiscDecorVisible(true);  // 恢复默认黑胶外观
        return;
    }
    cover_image_ = std::make_unique<LvglAllocatedImage>(
        rgb565, (size_t)width * height * 2, width, height, width * 2, LV_COLOR_FORMAT_RGB565);
    /* 背景图按唱片圆角 (CIRCLE) 裁剪成圆形; 旋转动画作用于对象, 封面随盘自转 */
    lv_obj_set_style_bg_image_src(disc_, cover_image_->image_dsc(), 0);
    SetDiscDecorVisible(false);
}

void Mp3PlayerUi::SetDiscDecorVisible(bool visible) {
    lv_obj_t* objs[] = {groove1_, groove2_, hub_};
    for (lv_obj_t* obj : objs) {
        if (obj == nullptr) {
            continue;
        }
        if (visible) {
            lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ---------------- 私有实现 ---------------- */

void Mp3PlayerUi::CreateOverlay() {
    if (overlay_ != nullptr) {
        return;
    }
    int screen_w = (display_ != nullptr) ? display_->width() : 240;
    int screen_h = (display_ != nullptr) ? display_->height() : 240;
    if (screen_w <= 0 || screen_h <= 0) {
        screen_w = 240;
        screen_h = 240;
    }

    // 字体: 取深色主题的文字/图标字体 (大图标为 30px Material Symbols)
    const lv_font_t* text_font = nullptr;
    const lv_font_t* icon_font = nullptr;
    const lv_font_t* large_font = nullptr;
    auto* theme = LvglThemeManager::GetInstance().GetTheme("dark");
    if (theme != nullptr) {
        if (theme->text_font() != nullptr) {
            text_font = theme->text_font()->font();
        }
        if (theme->icon_font() != nullptr) {
            icon_font = theme->icon_font()->font();
        }
        if (theme->large_icon_font() != nullptr) {
            large_font = theme->large_icon_font()->font();
        }
    }
    if (text_font == nullptr) {
        text_font = LV_FONT_DEFAULT;
    }
    if (icon_font == nullptr) {
        icon_font = text_font;
    }
    if (large_font == nullptr) {
        large_font = icon_font;
    }

    /* 全屏覆盖层: 纯黑不透明, 无边框无内边距 */
    overlay_ = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(overlay_, 0, 0);
    lv_obj_set_size(overlay_, screen_w, screen_h);
    lv_obj_set_style_radius(overlay_, 0, 0);
    lv_obj_set_style_border_width(overlay_, 0, 0);
    lv_obj_set_style_pad_all(overlay_, 0, 0);
    lv_obj_set_style_bg_color(overlay_, lv_color_hex(kColorBackground), 0);
    lv_obj_set_style_bg_opa(overlay_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(overlay_, LV_OBJ_FLAG_SCROLLABLE);

    /* --- 顶栏: 音符 + "音乐" | 序号 --- */
    auto* header_icon = lv_label_create(overlay_);
    lv_obj_set_pos(header_icon, 12, 3);
    lv_label_set_text(header_icon, MATERIAL_SYMBOLS_MUSIC_NOTE);
    lv_obj_set_style_text_font(header_icon, icon_font, 0);
    lv_obj_set_style_text_color(header_icon, lv_color_hex(kColorAccent), 0);

    auto* header_title = lv_label_create(overlay_);
    lv_obj_set_pos(header_title, 38, 1);
    lv_label_set_text(header_title, "音乐");
    lv_obj_set_style_text_font(header_title, text_font, 0);
    lv_obj_set_style_text_color(header_title, lv_color_hex(kColorTextWhite), 0);

    index_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(index_label_, 156, 1);
    lv_obj_set_width(index_label_, 72);
    lv_obj_set_style_text_align(index_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(index_label_, "- / -");
    lv_obj_set_style_text_font(index_label_, text_font, 0);
    lv_obj_set_style_text_color(index_label_, lv_color_hex(kColorTextDim), 0);

    /* 音量 (顶栏中部, 夹在 "音乐" 与序号之间): 图标 + 百分比, 0% 显示"静音";
     * 数值由 500ms 轮询回调刷新 (旋钮/静音键/MCP/语音均可改动音量) */
    volume_icon_ = lv_label_create(overlay_);
    lv_obj_set_pos(volume_icon_, 92, 3);
    lv_label_set_text(volume_icon_, MATERIAL_SYMBOLS_VOLUME_UP);
    lv_obj_set_style_text_font(volume_icon_, icon_font, 0);
    lv_obj_set_style_text_color(volume_icon_, lv_color_hex(kColorAccent), 0);

    volume_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(volume_label_, 114, 1);
    lv_obj_set_width(volume_label_, 44);
    lv_obj_set_style_text_align(volume_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(volume_label_, "--%");
    lv_obj_set_style_text_font(volume_label_, text_font, 0);
    lv_obj_set_style_text_color(volume_label_, lv_color_hex(kColorTextDim), 0);

    /* --- 旋转唱片 (84x84): 渐变外圈 + 沟槽弧线 + 青色中心标签 --- */
    disc_ = lv_obj_create(overlay_);
    lv_obj_set_pos(disc_, 78, 24);
    lv_obj_set_size(disc_, 84, 84);
    lv_obj_set_style_radius(disc_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(disc_, lv_color_hex(kColorDiscOuter), 0);
    lv_obj_set_style_bg_grad_color(disc_, lv_color_hex(kColorDiscInner), 0);
    lv_obj_set_style_bg_grad_dir(disc_, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(disc_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(disc_, lv_color_hex(kColorDiscBorder), 0);
    lv_obj_set_style_border_width(disc_, 1, 0);
    lv_obj_set_style_pad_all(disc_, 0, 0);
    /* 旋转轴心 = 唱片中心: pivot 默认 (0,0) 即对象左上角,
     * 不设置会导致唱片绕左上角公转甩动而不是原地自转 */
    lv_obj_set_style_transform_pivot_x(disc_, lv_pct(50), 0);
    lv_obj_set_style_transform_pivot_y(disc_, lv_pct(50), 0);
    lv_obj_remove_flag(disc_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(disc_, LV_OBJ_FLAG_CLICKABLE);

    // 沟槽弧线 x2: 旋转时肉眼可辨的"纹理"
    auto make_groove = [this](int size, int start_angle, int end_angle) {
        lv_obj_t* groove = lv_arc_create(disc_);
        lv_obj_remove_style(groove, nullptr, LV_PART_KNOB);
        lv_obj_remove_flag(groove, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(groove, size, size);
        lv_obj_center(groove);
        lv_obj_set_style_pad_all(groove, 0, 0);
        lv_obj_set_style_bg_opa(groove, LV_OPA_TRANSP, 0);
        lv_obj_set_style_arc_width(groove, 2, LV_PART_MAIN);
        lv_obj_set_style_arc_color(groove, lv_color_hex(kColorGroove), LV_PART_MAIN);
        lv_obj_set_style_arc_opa(groove, LV_OPA_60, LV_PART_MAIN);
        lv_obj_set_style_arc_opa(groove, LV_OPA_TRANSP, LV_PART_INDICATOR);
        lv_arc_set_bg_angles(groove, start_angle, end_angle);
        return groove;
    };
    groove1_ = make_groove(74, 210, 330);
    groove2_ = make_groove(64, 30, 100);

    // 中心标签 (青绿圆, 含音符; 显示专辑封面时整体隐藏)
    hub_ = lv_obj_create(disc_);
    lv_obj_set_size(hub_, 44, 44);
    lv_obj_center(hub_);
    lv_obj_set_style_radius(hub_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(hub_, lv_color_hex(kColorDiscHub), 0);
    lv_obj_set_style_bg_opa(hub_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(hub_, lv_color_hex(kColorAccent), 0);
    lv_obj_set_style_border_width(hub_, 1, 0);
    lv_obj_set_style_pad_all(hub_, 0, 0);
    lv_obj_remove_flag(hub_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(hub_, LV_OBJ_FLAG_CLICKABLE);

    auto* note = lv_label_create(hub_);
    lv_obj_center(note);
    lv_label_set_text(note, MATERIAL_SYMBOLS_MUSIC_NOTE);
    lv_obj_set_style_text_font(note, large_font, 0);
    lv_obj_set_style_text_color(note, lv_color_hex(kColorTextWhite), 0);

    /* --- 歌名 (超宽循环滚动) --- */
    title_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(title_label_, 16, 108);
    lv_obj_set_width(title_label_, 208);
    lv_label_set_long_mode(title_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(title_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(title_label_, "正在读取曲目…");
    lv_obj_set_style_text_font(title_label_, text_font, 0);
    lv_obj_set_style_text_color(title_label_, lv_color_hex(kColorTextWhite), 0);

    /* --- 频谱条 x12 --- */
    for (int i = 0; i < 12; ++i) {
        spectrum_[i] = lv_obj_create(overlay_);
        lv_obj_set_pos(spectrum_[i], 26 + i * 16, kSpectrumBaseY - kSpectrumMinH);
        lv_obj_set_size(spectrum_[i], 11, kSpectrumMinH);
        lv_obj_set_style_radius(spectrum_[i], 2, 0);
        lv_obj_set_style_bg_color(spectrum_[i], lv_color_hex(kColorAccent), 0);
        lv_obj_set_style_bg_opa(spectrum_[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(spectrum_[i], 0, 0);
        lv_obj_remove_flag(spectrum_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(spectrum_[i], LV_OBJ_FLAG_CLICKABLE);
    }

    /* --- 进度条 --- */
    progress_bar_ = lv_bar_create(overlay_);
    lv_obj_set_pos(progress_bar_, 16, 162);
    lv_obj_set_size(progress_bar_, 208, 6);
    lv_obj_set_style_radius(progress_bar_, 3, LV_PART_MAIN);
    lv_obj_set_style_bg_color(progress_bar_, lv_color_hex(kColorBarBg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(progress_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(progress_bar_, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(progress_bar_, lv_color_hex(kColorAccent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(progress_bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(progress_bar_, 0, 1000);
    lv_bar_set_value(progress_bar_, 0, LV_ANIM_OFF);

    /* --- 时间行: 已播 (左) / 状态消息 (中, 显示时遮盖时间) / 总时长 (右) --- */
    elapsed_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(elapsed_label_, 16, 172);
    lv_label_set_text(elapsed_label_, "00:00");
    lv_obj_set_style_text_font(elapsed_label_, text_font, 0);
    lv_obj_set_style_text_color(elapsed_label_, lv_color_hex(kColorTextDim), 0);

    duration_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(duration_label_, 156, 172);
    lv_obj_set_width(duration_label_, 68);
    lv_obj_set_style_text_align(duration_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(duration_label_, "--:--");
    lv_obj_set_style_text_font(duration_label_, text_font, 0);
    lv_obj_set_style_text_color(duration_label_, lv_color_hex(kColorTextDim), 0);

    msg_label_ = lv_label_create(overlay_);
    lv_obj_set_pos(msg_label_, 16, 172);
    lv_obj_set_width(msg_label_, 208);
    lv_obj_set_style_text_align(msg_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(msg_label_, "");
    lv_obj_set_style_text_font(msg_label_, text_font, 0);
    lv_obj_set_style_text_color(msg_label_, lv_color_hex(kColorMsg), 0);

    /* --- 控制按钮: 上一首 | 播放/暂停 (大, 高亮) | 下一首 --- */
    prev_btn_ = CreateRoundButton(overlay_, MATERIAL_SYMBOLS_SKIP_PREVIOUS, icon_font, 40,
                                  kColorBtnBg, kColorBtnBorder);
    lv_obj_set_pos(prev_btn_, 28, 196);
    lv_obj_add_event_cb(prev_btn_, OnButtonEvent, LV_EVENT_CLICKED, this);

    auto* play_btn = CreateRoundButton(overlay_, MATERIAL_SYMBOLS_PLAY_ARROW, large_font, 44,
                                       kColorPlayBtn, kColorPlayBorder);
    lv_obj_set_pos(play_btn, 98, 194);
    lv_obj_set_style_bg_color(play_btn, lv_color_hex(kColorPlayPressed), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(play_btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(play_btn, OnButtonEvent, LV_EVENT_CLICKED, this);
    play_icon_ = lv_obj_get_child(play_btn, 0);

    next_btn_ = CreateRoundButton(overlay_, MATERIAL_SYMBOLS_SKIP_NEXT, icon_font, 40,
                                  kColorBtnBg, kColorBtnBorder);
    lv_obj_set_pos(next_btn_, 172, 196);
    lv_obj_add_event_cb(next_btn_, OnButtonEvent, LV_EVENT_CLICKED, this);

    /* --- 音量轮询: 创建后立即刷新一次, 之后每 500ms 检查 (值变化才改控件) --- */
    if (volume_getter_ != nullptr) {
        last_volume_ = -1;
        UpdateVolumeDisplay();
        if (volume_timer_ == nullptr) {
            volume_timer_ = lv_timer_create(VolumeTimerCb, 500, this);
        }
    }
}

void Mp3PlayerUi::DeleteOverlay() {
    if (volume_timer_ != nullptr) {
        lv_timer_delete(volume_timer_);
        volume_timer_ = nullptr;
    }
    StopDiscAnim();
    if (overlay_ != nullptr) {
        lv_obj_delete(overlay_);
    }
    cover_image_.reset();  // 覆盖层已删除, 释放封面缓冲
    overlay_ = nullptr;
    disc_ = nullptr;
    groove1_ = nullptr;
    groove2_ = nullptr;
    hub_ = nullptr;
    title_label_ = nullptr;
    index_label_ = nullptr;
    volume_icon_ = nullptr;
    volume_label_ = nullptr;
    progress_bar_ = nullptr;
    elapsed_label_ = nullptr;
    duration_label_ = nullptr;
    msg_label_ = nullptr;
    prev_btn_ = nullptr;
    next_btn_ = nullptr;
    play_icon_ = nullptr;
    for (auto& bar : spectrum_) {
        bar = nullptr;
    }
    last_volume_ = -1;
}

void Mp3PlayerUi::StartDiscAnim() {
    if (disc_ == nullptr || disc_anim_running_) {
        return;
    }
    lv_anim_init(&disc_anim_);
    lv_anim_set_var(&disc_anim_, disc_);
    lv_anim_set_exec_cb(&disc_anim_, DiscRotateCb);
    lv_anim_set_values(&disc_anim_, 0, 3600);  // LVGL 角度单位 0.1°, 一整圈
    lv_anim_set_time(&disc_anim_, 6000);       // 6 秒/圈, 舒缓
    lv_anim_set_repeat_count(&disc_anim_, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&disc_anim_, lv_anim_path_linear);
    lv_anim_start(&disc_anim_);
    disc_anim_running_ = true;
}

void Mp3PlayerUi::StopDiscAnim() {
    if (disc_ == nullptr || !disc_anim_running_) {
        return;
    }
    lv_anim_delete(disc_, DiscRotateCb);
    disc_anim_running_ = false;
}

void Mp3PlayerUi::DiscRotateCb(void* obj, int32_t angle) {
    lv_obj_set_style_transform_rotation((lv_obj_t*)obj, angle, 0);
}

void Mp3PlayerUi::OnButtonEvent(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    auto* self = static_cast<Mp3PlayerUi*>(lv_event_get_user_data(e));
    if (self == nullptr) {
        return;
    }
    lv_obj_t* target = lv_event_get_current_target_obj(e);
    if (target == self->prev_btn_) {
        if (self->on_prev_) {
            self->on_prev_();
        }
    } else if (target == self->next_btn_) {
        if (self->on_next_) {
            self->on_next_();
        }
    } else {
        // 播放/暂停按钮
        if (self->on_toggle_) {
            self->on_toggle_();
        }
    }
}

void Mp3PlayerUi::UpdateVolumeDisplay() {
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
        lv_obj_set_style_text_color(volume_icon_, lv_color_hex(kColorMsg), 0);
        lv_obj_set_style_text_color(volume_label_, lv_color_hex(kColorMsg), 0);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", vol);
        lv_label_set_text(volume_icon_, MATERIAL_SYMBOLS_VOLUME_UP);
        lv_label_set_text(volume_label_, buf);
        lv_obj_set_style_text_color(volume_icon_, lv_color_hex(kColorAccent), 0);
        lv_obj_set_style_text_color(volume_label_, lv_color_hex(kColorTextDim), 0);
    }
}

void Mp3PlayerUi::VolumeTimerCb(lv_timer_t* timer) {
    auto* self = static_cast<Mp3PlayerUi*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->UpdateVolumeDisplay();
    }
}
