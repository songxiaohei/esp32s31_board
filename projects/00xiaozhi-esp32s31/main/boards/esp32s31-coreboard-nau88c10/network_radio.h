#ifndef NETWORK_RADIO_H_
#define NETWORK_RADIO_H_

#include <atomic>
#include <mutex>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* 网络收音机: HTTP MP3 直播流 -> minimp3 解码 -> 16kHz 单声道 -> 声卡播放
 *
 * 移植自参考工程 13esp32s31_cxiaozhi 的 network_radio.c, 适配当前工程:
 *   - 输出通路走 AudioCodec::OutputData (与 Mp3Player 一致, 512 样本/块)
 *   - 界面为专属全屏页 RadioUi (深色调谐盘, 直播红点, 实时频谱)
 *   - 声卡独占: 与 Mp3Player 双向互斥; 广播期间服务器 TTS 被抑制丢弃,
 *     语音交互 (唤醒/识别) 与 MCP 语音控制全程可用
 *   - 语音控制: 板级注册 MCP 工具 self.radio.* (开关/切台/查询)
 *
 * 23 个内置电台 (蜻蜓 FM 64k MP3 流); 断流/超时自动切换下一台;
 * 切台/停止经原子请求量即时生效 (读超时 1.5s 内响应)。
 * Start/Stop 可在任意任务调用 (阻塞); StopAsync 供 LVGL 按钮回调 (不阻塞)。 */
class NetworkRadio {
public:
    static NetworkRadio& GetInstance();

    bool Start();       // 启动收音机 (先停 SD 卡 MP3), 已在运行返回 true
    void Stop();        // 停止并等待广播任务退出 (阻塞, 最多约 3s)
    void StopAsync();   // 请求停止 (非阻塞, LVGL 按钮上下文安全)
    void Next();        // 下一台
    void Prev();        // 上一台
    bool SetChannel(int index);  // 0 起; 越界或未开启返回 false

    bool IsRunning() const { return running_.load(); }
    int channel_index() const { return channel_index_.load(); }  // 0 起, 未播 -1
    std::string station_name() const;
    static int channel_count();

private:
    NetworkRadio() = default;
    ~NetworkRadio() = default;
    NetworkRadio(const NetworkRadio&) = delete;
    NetworkRadio& operator=(const NetworkRadio&) = delete;

    static void TaskEntry(void* arg);
    void TaskLoop();
    bool StreamStation(int index);  // 播放单个电台直到断流/停止/切台请求
    void SetStationName(const std::string& name);

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<int> requested_channel_{-1};  // >=0 为待切换目标 (0 起)
    std::atomic<int> channel_index_{-1};      // 当前电台 (0 起, -1 未播)
    mutable std::mutex name_mutex_;
    std::string station_name_;
    TaskHandle_t task_ = nullptr;
};

#endif  // NETWORK_RADIO_H_
