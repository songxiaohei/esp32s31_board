/* SD 卡 MP3 播放器核心实现 (解码参考 13esp32s31_cxiaozhi 的 mp3_play.c,
 * 输出通路改为本项目的 AudioCodec::OutputData) */

#include "mp3_player.h"

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include <vector>

#include "application.h"
#include "audio_codec.h"
#include "board.h"

#include "bsp_jpeg.h"
#include "bsp_sdmmc.h"
#include "gbk_utf8.h"
#include "id3_cover.h"
#include "mp3_player_ui.h"
#include "network_radio.h"
#include "spectrum_analyzer.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"

#include "esp_ae_rate_cvt.h"

namespace {

const char* TAG = "mp3_player";

constexpr int kMaxFiles = 128;                            // 曲目表容量
constexpr int kPathLen = 256;                             // 单个路径长度
constexpr int kInputSize = 16384;                         // 输入缓冲 (PSRAM)
constexpr int kPcmSamples = MINIMP3_MAX_SAMPLES_PER_FRAME;  // 2304
constexpr int kOutputRate = 16000;                        // 与板级输出采样率一致
constexpr int kChunk = 512;                               // 每块输出样本数 (32ms)
constexpr int kSpectrumBands = SpectrumAnalyzer::kBandCount;  // 频谱段数 (实现见 spectrum_analyzer)

/* 重采样器配置 (与 audio_service.cc 一致: complexity=2, SPEED 模式) */
esp_ae_rate_cvt_cfg_t MakeRateCvtCfg(uint32_t src_rate) {
    return esp_ae_rate_cvt_cfg_t{
        .src_rate = src_rate, .dest_rate = kOutputRate, .channel = 1,
        .bits_per_sample = ESP_AUDIO_BIT16, .complexity = 2,
        .perf_type = ESP_AE_RATE_CVT_PERF_TYPE_SPEED,
    };
}

char (*s_files)[kPathLen] = nullptr;  // 曲目路径表 (PSRAM)

std::string TitleFromPath(const char* path) {
    const char* base = strrchr(path, '/');
    base = (base != nullptr) ? base + 1 : path;
    /* SD 卡中文名是 GBK 字节的 8.3 短名 (readdir 返回原始字节),
     * 先转 UTF-8 再显示; fopen 仍用原始字节路径 (不能转换) */
    std::string title = GbkToUtf8(base);
    size_t dot = title.rfind('.');
    if (dot != std::string::npos && dot > 0) {
        title.resize(dot);
    }
    for (auto& ch : title) {
        if (ch == '_') {
            ch = ' ';
        }
    }
    return title;
}

/* --- 频谱分析: 实现提取到 spectrum_analyzer.cc (与网络收音机共用) --- */

/* ---------------- 专辑封面: ID3v2 APIC → 84x84 RGB565 ---------------- */

constexpr int kCoverSize = 84;  // 唱片直径 (mp3_player_ui 的 disc_ 为 84x84)

/* 居中方形裁剪 + box 平均缩放 (与拍照预览同一手法):
 * bsp_jpeg 输出小端 RGB565, 与 LVGL LV_COLOR_FORMAT_RGB565 一致。
 * 返回 PSRAM 缓冲 (调用方 heap_caps_free), 失败返回 nullptr。 */
uint8_t* ScaleCoverToRgb565(const uint8_t* decoded, uint32_t img_w, uint32_t img_h) {
    const uint32_t span = (img_w < img_h) ? img_w : img_h;
    if (span < (uint32_t)kCoverSize) {
        return nullptr;  // 源图小于目标尺寸, 放弃
    }
    const uint32_t aligned_w = (img_w + 15) & ~15u;  // 解码输出行按 16 像素对齐
    const uint32_t crop_x = (img_w - span) / 2;
    const uint32_t crop_y = (img_h - span) / 2;
    uint8_t* out = (uint8_t*)heap_caps_malloc((size_t)kCoverSize * kCoverSize * 2,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (out == nullptr) {
        return nullptr;
    }
    for (uint32_t dy = 0; dy < kCoverSize; dy++) {
        const uint32_t sy0 = crop_y + (dy * span) / kCoverSize;
        const uint32_t sy1 = crop_y + ((dy + 1) * span) / kCoverSize;  // 独占上界
        uint16_t* drow = (uint16_t*)(out + (size_t)dy * kCoverSize * 2);
        for (uint32_t dx = 0; dx < kCoverSize; dx++) {
            const uint32_t sx0 = crop_x + (dx * span) / kCoverSize;
            const uint32_t sx1 = crop_x + ((dx + 1) * span) / kCoverSize;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (uint32_t sy = sy0; sy < sy1; sy++) {
                const uint16_t* srow = (const uint16_t*)(decoded + (size_t)sy * aligned_w * 2);
                for (uint32_t sx = sx0; sx < sx1; sx++) {
                    const uint16_t px = srow[sx];
                    r += (px >> 11) & 0x1F;
                    g += (px >> 5) & 0x3F;
                    b += px & 0x1F;
                    n++;
                }
            }
            // span >= kCoverSize 保证 n 恒 >= 1
            drow[dx] = (uint16_t)(((r / n) << 11) | ((g / n) << 5) | (b / n));
        }
    }
    return out;
}

/* 解码封面 JPEG → 84x84 RGB565; JPEG 解码器为全局单例, 与拍照预览互斥 */
uint8_t* DecodeCoverToRgb565(const uint8_t* jpeg, size_t size) {
    if (!bsp_jpeg_lock(pdMS_TO_TICKS(3000))) {
        ESP_LOGW(TAG, "JPEG 解码器忙, 跳过封面");
        return nullptr;
    }
    uint8_t* rgb = nullptr;
    if (bsp_jpeg_init() == ESP_OK) {
        uint8_t* decoded = nullptr;
        uint32_t img_w = 0, img_h = 0, out_size = 0;
        if (bsp_jpeg_decode(jpeg, size, &decoded, &img_w, &img_h, &out_size) == ESP_OK &&
            decoded != nullptr) {
            rgb = ScaleCoverToRgb565(decoded, img_w, img_h);
        }
        bsp_jpeg_deinit();  // 引擎与输出缓冲即用即还
    }
    bsp_jpeg_unlock();
    return rgb;
}

}  // namespace

bool Mp3Player::Start(const std::string& directory) {
    if (running_.load()) {
        return true;  // 已在播放
    }
    if (!bsp_sdmmc_is_mounted()) {
        ESP_LOGW(TAG, "SD 卡未挂载, 无法播放");
        return false;
    }
    if (s_files == nullptr) {
        s_files = (char(*)[kPathLen])heap_caps_calloc(kMaxFiles, kPathLen,
                                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_files == nullptr) {
        ESP_LOGE(TAG, "曲目表分配失败 (PSRAM?)");
        return false;
    }

    int count = ScanFiles(directory);
    if (count <= 0) {
        ESP_LOGW(TAG, "目录无 MP3 文件: %s", directory.c_str());
        return false;
    }

    /* 与网络收音机互斥: 先停收音机 (阻塞等待其任务退出并恢复声卡) */
    NetworkRadio::GetInstance().Stop();

    track_count_ = count;
    track_index_ = 0;
    pending_index_ = -1;
    skip_requested_ = false;
    stop_requested_ = false;
    paused_ = false;
    last_cover_idx_ = -1;
    running_ = true;

    /* 声卡独占: 播放期间丢弃服务器 TTS/本地提示音的播放 (声卡只出声 MP3),
     * 退出播放 (任务结尾 / Stop 兜底) 时恢复; 语音识别与 MCP 控制不受影响 */
    Application::GetInstance().GetAudioService().SetPlaybackSuppressed(true);

    Mp3PlayerUi::GetInstance().Show();
    if (xTaskCreateWithCaps(PlayTaskEntry, "mp3_play", 24576, this, 5, &task_,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "创建播放任务失败");
        running_ = false;
        task_ = nullptr;
        Application::GetInstance().GetAudioService().SetPlaybackSuppressed(false);
        Mp3PlayerUi::GetInstance().Hide();
        return false;
    }
    return true;
}

void Mp3Player::Stop() {
    if (!running_.load() && task_ == nullptr) {
        return;
    }
    stop_requested_ = true;
    // 播放任务退出时会自行隐藏 UI; 这里最多等 2 秒 (I2S 阻塞写最多 ~32ms)
    for (int i = 0; i < 200 && task_ != nullptr; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (task_ != nullptr) {
        // 兜底 (正常不应发生): 强删任务并手动收尾
        vTaskDelete(task_);
        task_ = nullptr;
        running_ = false;
        paused_ = false;
        Application::GetInstance().GetAudioService().SetPlaybackSuppressed(false);
        Mp3PlayerUi::GetInstance().Hide();
        auto cb = exit_callback_;
        if (cb) {
            cb();
        }
    }
}

void Mp3Player::Pause() {
    if (running_.load()) {
        paused_ = true;
    }
}

void Mp3Player::Resume() {
    if (running_.load()) {
        paused_ = false;
    }
}

void Mp3Player::TogglePlayPause() {
    if (running_.load()) {
        paused_ = !paused_.load();
    }
}

void Mp3Player::Next() {
    if (!running_.load() || track_count_.load() == 0) {
        return;
    }
    pending_index_ = (track_index_.load() + 1) % track_count_.load();
    skip_requested_ = true;
}

void Mp3Player::Prev() {
    if (!running_.load() || track_count_.load() == 0) {
        return;
    }
    // 已播超过 3 秒: 回到本曲开头; 否则切上一首 (常见播放器行为)
    int idx = (elapsed_ms_.load() > 3000)
                  ? track_index_.load()
                  : (track_index_.load() - 1 + track_count_.load()) % track_count_.load();
    pending_index_ = idx;
    skip_requested_ = true;
}

std::string Mp3Player::track_title() const {
    std::lock_guard<std::mutex> lock(title_mutex_);
    return track_title_;
}

void Mp3Player::SetTrackTitle(const std::string& title) {
    std::lock_guard<std::mutex> lock(title_mutex_);
    track_title_ = title;
}

void Mp3Player::Advance(int dir) {
    int count = track_count_.load();
    if (count <= 0) {
        return;
    }
    int pending = pending_index_.exchange(-1);
    track_index_ = (pending >= 0) ? pending : (track_index_.load() + dir + count) % count;
}

/* ---------------- 专辑封面加载任务 ---------------- */

void Mp3Player::RequestCover(int index, const std::string& path) {
    if (cover_mutex_ == nullptr) {
        cover_mutex_ = xSemaphoreCreateMutex();
        if (cover_mutex_ == nullptr) {
            return;
        }
    }
    bool start = false;
    xSemaphoreTake(cover_mutex_, portMAX_DELAY);
    cover_req_index_ = index;
    cover_req_path_ = path;
    if (!cover_task_active_) {
        cover_task_active_ = true;  // 任务已在跑: 只覆盖请求槽 (最新请求优先)
        start = true;
    }
    xSemaphoreGive(cover_mutex_);

    if (start && xTaskCreateWithCaps(CoverTaskEntry, "mp3_cover", 16384, this, 4, nullptr,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "创建封面任务失败");
        xSemaphoreTake(cover_mutex_, portMAX_DELAY);
        cover_task_active_ = false;
        cover_req_index_ = -1;
        cover_req_path_.clear();
        xSemaphoreGive(cover_mutex_);
    }
}

void Mp3Player::CoverTaskEntry(void* arg) {
    static_cast<Mp3Player*>(arg)->CoverTaskLoop();
}

void Mp3Player::CoverTaskLoop() {
    auto& ui = Mp3PlayerUi::GetInstance();
    while (true) {
        int index = -1;
        std::string path;
        xSemaphoreTake(cover_mutex_, portMAX_DELAY);
        if (cover_req_index_ < 0) {
            cover_task_active_ = false;  // 无新请求: 退出, 下次请求再建任务
            xSemaphoreGive(cover_mutex_);
            break;
        }
        index = cover_req_index_;
        path = std::move(cover_req_path_);
        cover_req_path_.clear();
        cover_req_index_ = -1;
        xSemaphoreGive(cover_mutex_);

        size_t cover_size = 0;
        uint8_t* jpeg = Id3ReadCover(path.c_str(), &cover_size);
        uint8_t* rgb = nullptr;
        if (jpeg != nullptr) {
            rgb = DecodeCoverToRgb565(jpeg, cover_size);
            heap_caps_free(jpeg);
        }
        if (rgb != nullptr) {
            /* 解码期间可能已切歌: 仅当仍是同一曲目才显示, 否则丢弃 */
            if (track_index_.load() == index) {
                ui.SetCover(rgb, kCoverSize, kCoverSize);  // 所有权移交 UI
            } else {
                heap_caps_free(rgb);
            }
        }
    }
    vTaskDeleteWithCaps(nullptr);
}

int Mp3Player::ScanFiles(const std::string& directory) {
    DIR* dir = opendir(directory.c_str());
    if (dir == nullptr) {
        ESP_LOGW(TAG, "无法打开目录: %s", directory.c_str());
        return 0;
    }
    int count = 0;
    struct dirent* entry;
    while (count < kMaxFiles && (entry = readdir(dir)) != nullptr) {
        if (entry->d_type == DT_DIR) {
            continue;
        }
        const char* ext = strrchr(entry->d_name, '.');
        if (ext == nullptr || strcasecmp(ext, ".mp3") != 0) {
            continue;
        }
        int n = snprintf(s_files[count], kPathLen, "%s/%s", directory.c_str(), entry->d_name);
        if (n > 0 && n < kPathLen) {
            ++count;
        }
    }
    closedir(dir);
    // FAT 目录返回顺序不稳定, 排序保证每次播放顺序一致
    if (count > 1) {
        qsort(s_files, count, kPathLen,
              +[](const void* a, const void* b) -> int {
                  return strcasecmp((const char*)a, (const char*)b);
              });
    }
    ESP_LOGI(TAG, "扫描到 %d 首 MP3 (%s)", count, directory.c_str());
    return count;
}

void Mp3Player::PlayTaskEntry(void* arg) {
    static_cast<Mp3Player*>(arg)->PlayTaskFunc();
}

void Mp3Player::PlayTaskFunc() {
    auto& ui = Mp3PlayerUi::GetInstance();
    int failed = 0;
    ui.SetPlaying(true);

    while (!stop_requested_.load()) {
        if (track_count_.load() == 0) {
            break;
        }
        int idx = track_index_.load();
        const char* path = s_files[idx];
        std::string title = TitleFromPath(path);
        SetTrackTitle(title);
        elapsed_ms_ = 0;
        duration_ms_ = 0;
        ui.SetTrack(idx + 1, track_count_.load(), title);
        ui.SetProgress(0, 0);
        ui.SetMessage("");
        if (idx != last_cover_idx_) {
            last_cover_idx_ = idx;
            ui.SetCover(nullptr, 0, 0);  // 切歌先恢复默认黑胶, 封面就绪后替换
            RequestCover(idx, path);
        }
        ESP_LOGI(TAG, "播放[%d/%d]: %s", idx + 1, track_count_.load(), title.c_str());

        bool ok = PlayOneFile(path);
        if (stop_requested_.load()) {
            break;
        }
        if (skip_requested_.load()) {
            // Next/Prev 请求的跳转
            skip_requested_ = false;
            failed = 0;
            int pending = pending_index_.exchange(-1);
            if (pending >= 0) {
                track_index_ = pending;
            }
            continue;
        }
        if (!ok) {
            ++failed;
            ESP_LOGW(TAG, "解码失败, 跳过该文件 (%d/%d)", failed, track_count_.load());
            if (failed >= track_count_.load()) {
                ESP_LOGE(TAG, "所有文件均无法播放, 退出");
                break;
            }
            Advance(1);
            continue;
        }
        failed = 0;
        Advance(1);  // 播完自动下一首 (循环)
    }

    running_ = false;
    paused_ = false;
    /* 退出 MP3: 恢复服务器音频输出 (TTS/提示音重新可播放) */
    Application::GetInstance().GetAudioService().SetPlaybackSuppressed(false);
    ui.SetPlaying(false);
    ui.Hide();
    auto cb = exit_callback_;
    if (cb) {
        cb();
    }
    task_ = nullptr;
    vTaskDelete(nullptr);
}

bool Mp3Player::PlayOneFile(const char* path) {
    auto& ui = Mp3PlayerUi::GetInstance();
    AudioCodec* codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) {
        ESP_LOGE(TAG, "AudioCodec 不可用");
        return false;
    }

    FILE* file = fopen(path, "rb");
    if (file == nullptr) {
        ESP_LOGW(TAG, "无法打开: %s (errno=%d)", TitleFromPath(path).c_str(), errno);
        return false;
    }
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);

    /* 解码缓冲全部放在 PSRAM (共约 25KB) */
    uint8_t* input = (uint8_t*)heap_caps_malloc(kInputSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t* pcm = (int16_t*)heap_caps_malloc(kPcmSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t* mono = (int16_t*)heap_caps_malloc(kPcmSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // 单声道混合缓冲
    int16_t* resampled = (int16_t*)heap_caps_malloc(kPcmSamples * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // 2x 容最: 低采样率上采样时输出可能超过 in_frames
    int16_t* pending = (int16_t*)heap_caps_malloc(kChunk * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    mp3dec_t* decoder = (mp3dec_t*)heap_caps_calloc(1, sizeof(mp3dec_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (input == nullptr || pcm == nullptr || mono == nullptr || resampled == nullptr || pending == nullptr ||
        decoder == nullptr) {
        ESP_LOGE(TAG, "解码缓冲分配失败 (PSRAM?)");
        fclose(file);
        heap_caps_free(input);
        heap_caps_free(pcm);
        heap_caps_free(mono);
        heap_caps_free(resampled);
        heap_caps_free(pending);
        heap_caps_free(decoder);
        return false;
    }

    mp3dec_init(decoder);
    size_t buffered = 0;
    size_t pending_samples = 0;
    bool decoded_any = false;
    bool ok = true;
    bool hold_shown = false;   // 暂停/避让提示是否已显示
    int bitrate_kbps = 0;
    esp_ae_rate_cvt_handle_t resampler = nullptr;
    int resampler_hz = 0;
    std::vector<int16_t> out(kChunk);  // codec 输出缓冲 (复用, 避免反复分配)
    uint8_t bands[kSpectrumBands] = {0};
    uint8_t smooth[kSpectrumBands] = {0};
    uint32_t spectrum_counter = 0;   // 每 3 块 (~96ms) 更新一次频谱
    uint32_t progress_counter = 0;   // 每 15 块 (~480ms) 更新一次进度

    while (!stop_requested_.load() && !skip_requested_.load()) {
        /* 暂停: 不解码不输出, 保留文件位置。
         * 语音对话期间不避让 —— 播放期间服务器 TTS 已被 SetPlaybackSuppressed
         * 丢弃, 声卡只出声 MP3, 音乐与语音交互 (唤醒/识别/MCP 控制) 全程并行 */
        bool hold = paused_.load();
        if (hold) {
            if (!hold_shown) {
                hold_shown = true;
                ui.SetPlaying(false);
                ui.SetMessage("已暂停");
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (hold_shown) {
            hold_shown = false;
            ui.SetPlaying(true);
            ui.SetMessage("");
        }

        if (buffered < 4096) {
            size_t rd = fread(input + buffered, 1, kInputSize - buffered, file);
            if (rd == 0) {
                break;  // EOF
            }
            buffered += rd;
        }

        mp3dec_frame_info_t info = {0};
        int samples = mp3dec_decode_frame(decoder, input, (int)buffered, pcm, &info);
        if (info.frame_bytes > 0 && (size_t)info.frame_bytes <= buffered) {
            memmove(input, input + info.frame_bytes, buffered - info.frame_bytes);
            buffered -= (size_t)info.frame_bytes;
        } else if (samples == 0 && buffered > 0) {
            memmove(input, input + 1, buffered - 1);  // 逐字节同步帧头
            buffered--;
        }
        if (samples > 0) {
            decoded_any = true;
            int channels = (info.channels > 0) ? info.channels : 1;
            int hz = (info.hz > 0) ? info.hz : 44100;
            if (info.bitrate_kbps > 0) {
                bitrate_kbps = info.bitrate_kbps;
            }
            /* 总时长估算: 文件大小 / 码率 (VBR 为近似值) */
            if (duration_ms_.load() == 0 && bitrate_kbps > 0 && file_size > 0) {
                duration_ms_ = (int)((long long)file_size * 8 / bitrate_kbps);
            }

            /* 混合到单声道 */
            size_t in_frames = (size_t)samples;
            int16_t* mono_src;
            if (channels > 1) {
                for (size_t i = 0; i < in_frames; ++i) {
                    int32_t value = 0;
                    for (int c = 0; c < channels; ++c) {
                        value += pcm[i * (size_t)channels + c];
                    }
                    mono[i] = (int16_t)(value / channels);
                }
                mono_src = mono;
            } else {
                mono_src = pcm;  // 单声道 MP3: 直接使用解码输出
            }

            /* 创建/更新重采样器 (esp_ae_rate_cvt, 带抗混叠滤波, 消除杂音) */
            if (hz != resampler_hz) {
                if (resampler != nullptr) {
                    esp_ae_rate_cvt_close(resampler);
                    resampler = nullptr;
                }
                auto cfg = MakeRateCvtCfg((uint32_t)hz);
                if (esp_ae_rate_cvt_open(&cfg, &resampler) != ESP_AE_ERR_OK) {
                    ESP_LOGE(TAG, "创建重采样器失败 (%d Hz -> %d Hz)", hz, kOutputRate);
                    resampler = nullptr;
                } else {
                    resampler_hz = hz;
                }
            }

            /* 重采样到 16kHz */
            size_t out_frames = 0;
            if (resampler != nullptr) {
                uint32_t max_out = 0;
                esp_ae_rate_cvt_get_max_out_sample_num(resampler, (uint32_t)in_frames, &max_out);
                uint32_t actual_out = max_out;
                if (esp_ae_rate_cvt_process(resampler, mono_src, (uint32_t)in_frames,
                                            resampled, &actual_out) == ESP_AE_ERR_OK) {
                    out_frames = (size_t)actual_out;
                }
            }
            if (out_frames == 0 && resampler == nullptr) {
                // 重采样器不可用: 最近邻回退 (音质差, 但保证出声)
                out_frames = in_frames * kOutputRate / (size_t)hz;
                for (size_t o = 0; o < out_frames; ++o) {
                    size_t src = o * (size_t)hz / kOutputRate;
                    if (src >= in_frames) src = in_frames - 1;
                    resampled[o] = mono_src[src];
                }
            }

            /* 分块送 codec (I2S 阻塞写天然节流) */
            size_t offset = 0;
            while (offset < out_frames) {
                size_t copy = out_frames - offset;
                size_t room = kChunk - pending_samples;
                if (copy > room) {
                    copy = room;
                }
                memcpy(pending + pending_samples, resampled + offset, copy * sizeof(int16_t));
                pending_samples += copy;
                offset += copy;
                if (pending_samples == kChunk) {
                    memcpy(out.data(), pending, kChunk * sizeof(int16_t));
                    codec->OutputData(out);
                    pending_samples = 0;
                    elapsed_ms_ += kChunk * 1000 / kOutputRate;

                    if (++spectrum_counter >= 3) {
                        spectrum_counter = 0;
                        SpectrumAnalyzer::Compute(pending, kChunk, bands);
                        for (int b = 0; b < kSpectrumBands; ++b) {
                            // 上冲立即生效, 下落平滑衰减 (视觉更自然)
                            smooth[b] = (bands[b] > smooth[b])
                                            ? bands[b]
                                            : (uint8_t)((smooth[b] * 3 + bands[b]) / 4);
                        }
                        ui.SetLevels(smooth, kSpectrumBands);
                    }
                    if (++progress_counter >= 15) {
                        progress_counter = 0;
                        ui.SetProgress(elapsed_ms_.load(), duration_ms_.load());
                    }
                }
            }
        } else if (samples < 0) {
            ok = false;
            break;
        }
    }

    fclose(file);
    if (resampler != nullptr) {
        esp_ae_rate_cvt_close(resampler);
    }
    heap_caps_free(input);
    heap_caps_free(pcm);
    heap_caps_free(mono);
    heap_caps_free(resampled);
    heap_caps_free(pending);
    heap_caps_free(decoder);
    return ok && decoded_any;
}
