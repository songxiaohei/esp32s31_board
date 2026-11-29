#ifndef MP3_PLAYER_UI_H_
#define MP3_PLAYER_UI_H_

#include <lvgl.h>

#include <functional>
#include <memory>
#include <string>

#include "display/lvgl_display/lvgl_image.h"

class Display;

/* SD 卡 MP3 播放器全屏界面 (深色主题, 240x240)
 *
 * 全屏覆盖层挂在 lv_layer_top() 上, 盖住表情区/状态栏等全部原有 UI;
 * 显示时通过 emoji_suppressor 回调隐藏表情并停止 GIF 动画, 退出时恢复。
 *
 * 线程安全: 所有公开方法内部获取 LVGL 锁, 可从播放任务 / MCP 回调 /
 * 任意 FreeRTOS 任务调用。唯一例外是三个按钮回调 —— 它们在 LVGL 任务
 * 上下文执行 (此时锁已被 esp_lvgl_port 持有), 回调里绝不能再碰 LVGL。
 */
class Mp3PlayerUi {
public:
    static Mp3PlayerUi& GetInstance() {
        static Mp3PlayerUi instance;
        return instance;
    }

    /* display: LVGL 锁来源
     * on_prev / on_toggle / on_next: 界面按钮回调 (LVGL 任务上下文)
     * emoji_suppressor: true=隐藏表情区并停 GIF, false=恢复 (自行加锁)
     * volume_getter: 返回当前音量 0..100 (LVGL 任务内 500ms 轮询, 可为空) */
    void Initialize(Display* display,
                    std::function<void()> on_prev,
                    std::function<void()> on_toggle,
                    std::function<void()> on_next,
                    std::function<void(bool)> emoji_suppressor,
                    std::function<int()> volume_getter);

    void Show();   // 创建/显示全屏覆盖层并隐藏表情
    void Hide();   // 删除覆盖层并恢复表情
    bool IsVisible() const { return overlay_ != nullptr; }

    void SetTrack(int index, int total, const std::string& title);  // 1 起的序号
    void SetProgress(int elapsed_ms, int duration_ms);
    void SetPlaying(bool playing);          // 播放/暂停外观 (唱片旋转、图标)
    void SetLevels(const uint8_t* levels, int count);  // 频谱 0..255
    void SetMessage(const std::string& msg);           // "已暂停" / "语音对话中…"

    /* 设置唱片专辑封面 (RGB565 数据, 建议 84x84 与唱片同尺寸):
     * 缓冲所有权移交本类, 换图/删除覆盖层时随 heap_caps_free;
     * 传 nullptr 恢复默认黑胶外观 (渐变盘面 + 沟槽 + 中心标签)。 */
    void SetCover(uint8_t* rgb565, int width, int height);

private:
    Mp3PlayerUi() = default;
    ~Mp3PlayerUi() = default;
    Mp3PlayerUi(const Mp3PlayerUi&) = delete;
    Mp3PlayerUi& operator=(const Mp3PlayerUi&) = delete;

    void CreateOverlay();  // 调用前需已持 LVGL 锁
    void DeleteOverlay();  // 调用前需已持 LVGL 锁
    void StartDiscAnim();  // 调用前需已持 LVGL 锁
    void StopDiscAnim();   // 调用前需已持 LVGL 锁
    void UpdateVolumeDisplay();  // 调用前需已持 LVGL 锁
    void SetDiscDecorVisible(bool visible);  // 沟槽/中心标签显隐, 需已持 LVGL 锁

    static void DiscRotateCb(void* obj, int32_t angle);
    static void OnButtonEvent(lv_event_t* e);
    static void VolumeTimerCb(lv_timer_t* timer);

    Display* display_ = nullptr;
    std::function<void()> on_prev_;
    std::function<void()> on_toggle_;
    std::function<void()> on_next_;
    std::function<void(bool)> emoji_suppressor_;
    std::function<int()> volume_getter_;
    bool emoji_suppressed_ = false;

    lv_obj_t* overlay_ = nullptr;       // lv_layer_top() 全屏层
    lv_obj_t* disc_ = nullptr;          // 旋转唱片 (有专辑封面时显示封面图)
    lv_obj_t* groove1_ = nullptr;       // 沟槽弧线 1 (显示封面时隐藏)
    lv_obj_t* groove2_ = nullptr;       // 沟槽弧线 2 (显示封面时隐藏)
    lv_obj_t* hub_ = nullptr;           // 中心标签圆 (含音符, 显示封面时隐藏)
    std::unique_ptr<LvglImage> cover_image_;  // 当前专辑封面 (RGB565)
    lv_obj_t* title_label_ = nullptr;   // 滚动歌名
    lv_obj_t* index_label_ = nullptr;   // "3 / 12"
    lv_obj_t* volume_icon_ = nullptr;   // 音量图标 (顶栏中部)
    lv_obj_t* volume_label_ = nullptr;  // 音量百分比 / 静音
    lv_obj_t* progress_bar_ = nullptr;
    lv_obj_t* elapsed_label_ = nullptr;
    lv_obj_t* duration_label_ = nullptr;
    lv_obj_t* msg_label_ = nullptr;     // 状态消息
    lv_obj_t* prev_btn_ = nullptr;
    lv_obj_t* next_btn_ = nullptr;
    lv_obj_t* play_icon_ = nullptr;     // 播放/暂停按钮的图标
    lv_obj_t* spectrum_[12] = {};
    lv_anim_t disc_anim_;
    bool disc_anim_running_ = false;
    lv_timer_t* volume_timer_ = nullptr;  // 音量轮询 (500ms)
    int last_volume_ = -1;                // 上次显示值, 变化才刷新
};

#endif  // MP3_PLAYER_UI_H_
