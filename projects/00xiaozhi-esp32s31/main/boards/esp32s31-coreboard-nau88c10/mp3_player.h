#ifndef MP3_PLAYER_H_
#define MP3_PLAYER_H_

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>

/* SD 卡 MP3 播放器 (minimp3 软解码 → AudioCodec 16kHz 单声道输出)
 *
 * 数据通路: SD 卡 FAT 文件 → 16KB 输入缓冲 (PSRAM) → minimp3 解码 →
 * esp_ae_rate_cvt 重采样到 16kHz (带抗混叠滤波) → 512 样本分块 →
 * AudioCodec::OutputData (I2S 阻塞写, 天然按实时速率节流)。
 *
 * 声卡独占: 播放期间调用 AudioService::SetPlaybackSuppressed(true), 服务器
 * TTS/本地提示音一律丢弃不写入声卡 (声卡只出声 MP3), 退出播放时恢复;
 * 语音交互 (唤醒/识别/MCP 控制) 不受影响, 音乐与语音对话全程并行不避让。
 *
 * 控制接口线程安全, 可从 MCP 回调 / LVGL 按钮 / 任意任务调用。
 */
class Mp3Player {
public:
    static Mp3Player& GetInstance() {
        static Mp3Player instance;
        return instance;
    }

    /* 扫描 directory 下全部 .mp3 (按文件名排序) 并从头开始播放。
     * 已在播放时直接返回 true。SD 卡未挂载或无文件返回 false。 */
    bool Start(const std::string& directory = "/sdcard/music");

    void Stop();             // 停止播放并结束任务, 播放界面随之隐藏
    void Pause();            // 暂停 (保留文件位置, 可恢复)
    void Resume();           // 从暂停处恢复
    void TogglePlayPause();  // 播放/暂停切换
    void Next();             // 下一首
    void Prev();             // 上一首 (已播超过 3 秒则回到本曲开头)

    bool IsRunning() const { return running_.load(); }
    bool IsPaused() const { return paused_.load(); }
    int track_index() const { return track_index_.load(); }  // 0 起
    int track_count() const { return track_count_.load(); }
    int elapsed_ms() const { return elapsed_ms_.load(); }
    int duration_ms() const { return duration_ms_.load(); }
    std::string track_title() const;  // 线程安全读取当前曲名

    /* 播放任务退出时 (自然播完 / Stop) 在播放任务上下文回调 */
    void SetExitCallback(std::function<void()> cb) { exit_callback_ = std::move(cb); }

private:
    Mp3Player() = default;
    ~Mp3Player() = default;
    Mp3Player(const Mp3Player&) = delete;
    Mp3Player& operator=(const Mp3Player&) = delete;

    static void PlayTaskEntry(void* arg);
    void PlayTaskFunc();
    int ScanFiles(const std::string& directory);
    bool PlayOneFile(const char* path);
    void SetTrackTitle(const std::string& title);
    void Advance(int dir);  // 播完一曲后的曲目推进 (优先采用 Next/Prev 的指定值)

    /* 专辑封面: 独立任务异步加载 (ID3v2 APIC → 84x84 RGB565), 最新请求优先;
     * 解码完成时若已切歌则丢弃结果 */
    static void CoverTaskEntry(void* arg);
    void CoverTaskLoop();
    void RequestCover(int index, const std::string& path);

    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> skip_requested_{false};   // Next/Prev 请求跳过当前曲
    std::atomic<int> track_index_{0};
    std::atomic<int> track_count_{0};
    std::atomic<int> elapsed_ms_{0};
    std::atomic<int> duration_ms_{0};
    std::atomic<int> pending_index_{-1};        // Next/Prev 指定的目标曲目

    mutable std::mutex title_mutex_;
    std::string track_title_;
    std::function<void()> exit_callback_;
    TaskHandle_t task_ = nullptr;

    int last_cover_idx_ = -1;                  // 已发起封面加载的曲目 (播放任务上下文)
    SemaphoreHandle_t cover_mutex_ = nullptr;  // 保护 cover_req_index_ / cover_req_path_
    bool cover_task_active_ = false;           // 封面任务运行中 (cover_mutex_ 保护)
    int cover_req_index_ = -1;                 // 待处理封面请求曲目 (-1 无)
    std::string cover_req_path_;
};

#endif  // MP3_PLAYER_H_
