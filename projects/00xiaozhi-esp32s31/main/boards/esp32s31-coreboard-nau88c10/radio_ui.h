#ifndef RADIO_UI_H_
#define RADIO_UI_H_

#include <lvgl.h>

#include <functional>
#include <string>

#include "spectrum_analyzer.h"

class Display;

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
 * 全屏覆盖层挂在 lv_layer_top() 上, 盖住表情区/状态栏等全部原有 UI;
 * 显示时通过 emoji_suppressor 回调隐藏表情并停止 GIF 动画, 退出时恢复。
 *
 * 线程安全: 所有公开方法内部获取 LVGL 锁, 可从收音机任务 / MCP 回调 /
 * 任意 FreeRTOS 任务调用。律动定时器 (80ms) 在 LVGL 任务上下文执行
 * (此时锁已被 esp_lvgl_port 持有), 直接操作控件, 不再加锁。
 */
class RadioUi {
public:
    static RadioUi& GetInstance() {
        static RadioUi instance;
        return instance;
    }

    /* display: LVGL 锁来源
     * on_prev / on_stop / on_next: 收音机控制回调 (保留接口兼容: 当前界面
     *                              无按钮, 控制走 EC11/MCP/语音)
     * emoji_suppressor: true=隐藏表情区并停 GIF, false=恢复 (自行加锁)
     * volume_getter: 返回当前音量 0..100 (LVGL 任务内约 480ms 轮询, 可为空) */
    void Initialize(Display* display,
                    std::function<void()> on_prev,
                    std::function<void()> on_stop,
                    std::function<void()> on_next,
                    std::function<void(bool)> emoji_suppressor,
                    std::function<int()> volume_getter);

    void Show();  // 创建/显示全屏覆盖层并隐藏表情
    void Hide();  // 删除覆盖层并恢复表情
    bool IsVisible() const { return overlay_ != nullptr; }

    void SetStation(int index, int total, const std::string& name);  // 1 起的序号
    void SetStatus(const std::string& text, bool live);  // live=true 即播放中
    void SetLevels(const uint8_t* levels, int count);    // 实时频带能量 0..255

private:
    static constexpr int kBarCount = 7;  // 律动条数量

    RadioUi() = default;
    ~RadioUi() = default;
    RadioUi(const RadioUi&) = delete;
    RadioUi& operator=(const RadioUi&) = delete;

    void CreateOverlay();  // 调用前需已持 LVGL 锁
    void DeleteOverlay();  // 调用前需已持 LVGL 锁
    void UpdateBars();             // 80ms 律动: 条高动画 (按 bar_state_ 三态驱动)
    void UpdateVolumeDisplay();    // 音量指示刷新 (值变化才改控件, LVGL 任务内调用)

    static void BarTimerCb(lv_timer_t* timer);

    Display* display_ = nullptr;
    std::function<void()> on_prev_;  // 保留接口兼容 (当前界面无按钮)
    std::function<void()> on_stop_;
    std::function<void()> on_next_;
    std::function<void(bool)> emoji_suppressor_;
    std::function<int()> volume_getter_;
    bool emoji_suppressed_ = false;

    lv_obj_t* overlay_ = nullptr;        // lv_layer_top() 全屏层
    lv_obj_t* ch_label_ = nullptr;       // "CH 3/23" 频道指示 (右对齐)
    lv_obj_t* station_label_ = nullptr;  // 跑马灯电台名
    lv_obj_t* bars_[kBarCount] = {};     // 7 根律动条 (中线为轴上下对称)
    lv_obj_t* status_dot_ = nullptr;     // 状态圆点 (连接中呼吸)
    lv_obj_t* status_label_ = nullptr;   // 状态文字
    lv_obj_t* volume_icon_ = nullptr;    // 音量喇叭图标 (静音换关闭图标)
    lv_obj_t* volume_label_ = nullptr;   // 音量百分比 / "静音"
    lv_timer_t* bar_timer_ = nullptr;    // 80ms 律动定时器
    uint32_t tick_ = 0;                  // 律动节拍 (每 80ms +1)
    int bar_state_ = 1;                  // 律动状态: 0 停止 / 1 连接 / 2 播放
    int last_volume_ = -1;               // 上次轮询音量 (-1 强制首次刷新)
    uint8_t levels_[SpectrumAnalyzer::kBandCount] = {};  // 最新频带能量 (0..255)
};

#endif  // RADIO_UI_H_
