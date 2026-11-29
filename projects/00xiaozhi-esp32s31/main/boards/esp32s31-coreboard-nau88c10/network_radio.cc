/* 网络收音机核心实现 (移植自 13esp32s31_cxiaozhi 的 network_radio.c,
 * 输出通路改为本项目的 AudioCodec::OutputData, 界面为专属 RadioUi) */

#include "network_radio.h"

#include <cstring>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/idf_additions.h"
#include "sdkconfig.h"
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif

#include "application.h"
#include "audio_codec.h"
#include "board.h"

#include "mp3_player.h"
#include "radio_ui.h"
#include "spectrum_analyzer.h"

#include "minimp3.h"  // 仅使用声明与 mp3dec_t (实现 TU 在 mp3_player.cc)

#include "esp_ae_rate_cvt.h"

namespace {

const char* TAG = "network_radio";

struct RadioStation {
    const char* name;
    const char* url;
};

/* 23 个内置电台 (蜻蜓 FM 64k MP3 直播流, 与参考工程一致) */
constexpr RadioStation kStations[] = {
    {"江苏经典流行音乐", "http://lhttp.qingting.fm/live/4938/64k.mp3"},
    {"广东音乐之声", "http://lhttp.qingting.fm/live/1260/64k.mp3"},
    {"上海动/磁101", "http://lhttp.qingting.fm/live/274/64k.mp3"},
    {"怀旧好声音", "http://lhttp.qingting.fm/live/1223/64k.mp3"},
    {"年代音乐怀旧好声音", "http://lhttp.qingting.fm/live/5021381/64k.mp3"},
    {"华语经典", "http://lhttp.qingting.fm/live/5022308/64k.mp3"},
    {"应门音乐广播", "http://lhttp.qingting.fm/live/1739/64k.mp3"},
    {"欧美音乐88.7", "http://lhttp.qingting.fm/live/15318703/64k.mp3"},
    {"无锡音乐广播", "http://lhttp.qingting.fm/live/2779/64k.mp3"},
    {"四川城市之音", "http://lhttp.qingting.fm/live/1111/64k.mp3"},
    {"杭州90.7", "http://lhttp.qingting.fm/live/15318146/64k.mp3"},
    {"长春广播电视台 88.0", "http://lhttp.qingting.fm/live/4850/64k.mp3"},
    {"中国之声", "https://lhttp.qtfm.cn/live/15318317/64k.mp3"},
    {"京津冀之声", "https://lhttp.qtfm.cn/live/5022463/64k.mp3"},
    {"国际新闻", "https://lhttp.qtfm.cn/live/20500172/64k.mp3"},
    {"北京新闻广播", "https://lhttp.qingting.fm/live/339/64k.mp3"},
    {"山东经济广播", "https://lhttp.qtfm.cn/live/20236/64k.mp3"},
    {"深圳新闻广播", "http://lhttp.qingting.fm/live/1270/64k.mp3"},
    {"济南交通广播", "https://lhttp.qingting.fm/live/1669/64k.mp3"},
    /* 潍坊新闻广播: 字库缺"潍"字, 显示名改用潍坊别称"鸢都" (与旧界面同处理) */
    {"鸢都电台", "https://lhttp.qtfm.cn/live/20320/64k.mp3"},
    {"重庆音乐广播", "http://lhttp.qingting.fm/live/647/64k.mp3"},
    {"重庆之声", "http://lhttp.qingting.fm/live/1498/64k.mp3"},
    {"山西音乐广播", "http://lhttp.qingting.fm/live/4932/64k.mp3"},
};

constexpr int kStationCount = sizeof(kStations) / sizeof(kStations[0]);

constexpr size_t kHttpBufSize = 65536;                     // HTTP 压缩数据缓冲 (PSRAM, 64KB 抗网络抖动)
constexpr int kPcmSamples = MINIMP3_MAX_SAMPLES_PER_FRAME; // 2304
constexpr int kOutputRate = 16000;                         // 与板级输出采样率一致
constexpr int kChunk = 512;                                // 每块输出样本数 (32ms)
constexpr int kConnectTimeoutMs = 8000;                    // 连接/响应头阶段超时
constexpr int kReadTimeoutMs = 1000;                       // 流读取超时 (缩短: 避免阻塞过久导致 DMA 重复旧音频)
constexpr int kMaxIdleReads = 60;                          // 连续空读次数 (~60s) 判为断流
constexpr int kMaxRetries = 3;                             // 断流后重连同电台次数

/* 重采样器配置 (与 audio_service.cc 一致: complexity=2, SPEED 模式) */
esp_ae_rate_cvt_cfg_t MakeRateCvtCfg(uint32_t src_rate) {
    return esp_ae_rate_cvt_cfg_t{
        .src_rate = src_rate, .dest_rate = kOutputRate, .channel = 1,
        .bits_per_sample = ESP_AUDIO_BIT16, .complexity = 2,
        .perf_type = ESP_AE_RATE_CVT_PERF_TYPE_SPEED,
    };
}

int NextIndex(int index) { return (index + 1) % kStationCount; }
int PrevIndex(int index) { return (index + kStationCount - 1) % kStationCount; }

}  // namespace

NetworkRadio& NetworkRadio::GetInstance() {
    static NetworkRadio instance;
    return instance;
}

int NetworkRadio::channel_count() {
    return kStationCount;
}

std::string NetworkRadio::station_name() const {
    std::lock_guard<std::mutex> lock(name_mutex_);
    return station_name_;
}

void NetworkRadio::SetStationName(const std::string& name) {
    std::lock_guard<std::mutex> lock(name_mutex_);
    station_name_ = name;
}

bool NetworkRadio::Start() {
    if (running_.load()) {
        return true;  // 已在广播
    }

    /* 声卡互斥: 先停 SD 卡 MP3 (阻塞等待其任务退出并恢复声卡) */
    Mp3Player::GetInstance().Stop();

    stop_requested_ = false;
    requested_channel_ = 0;  // 每次开启从第 1 台开始
    running_ = true;

    /* 声卡独占: 广播期间丢弃服务器 TTS/本地提示音的播放 (声卡只出声收音机),
     * 退出时恢复; 语音识别与 MCP 控制不受影响 */
    Application::GetInstance().GetAudioService().SetPlaybackSuppressed(true);

    RadioUi::GetInstance().Show();
    if (xTaskCreateWithCaps(TaskEntry, "net_radio", 32768, this, 5, &task_,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "创建收音机任务失败");
        running_ = false;
        task_ = nullptr;
        Application::GetInstance().GetAudioService().SetPlaybackSuppressed(false);
        RadioUi::GetInstance().Hide();
        return false;
    }
    return true;
}

void NetworkRadio::Stop() {
    if (!running_.load() && task_ == nullptr) {
        return;
    }
    stop_requested_ = true;
    // 任务自行退出并恢复声卡; 读超时 1s + 收尾, 这里最多等 6 秒
    for (int i = 0; i < 600 && task_ != nullptr; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (task_ != nullptr) {
        // 兜底 (正常不应发生): 强删任务并手动收尾
        vTaskDelete(task_);
        task_ = nullptr;
        running_ = false;
        channel_index_ = -1;
        Application::GetInstance().GetAudioService().SetPlaybackSuppressed(false);
        RadioUi::GetInstance().Hide();
    }
}

void NetworkRadio::StopAsync() {
    stop_requested_ = true;
}

void NetworkRadio::Next() {
    if (!running_.load()) {
        return;
    }
    int base = requested_channel_.load();
    if (base < 0) {
        base = channel_index_.load();
    }
    if (base < 0) {
        base = 0;
    }
    requested_channel_ = NextIndex(base);
}

void NetworkRadio::Prev() {
    if (!running_.load()) {
        return;
    }
    int base = requested_channel_.load();
    if (base < 0) {
        base = channel_index_.load();
    }
    if (base < 0) {
        base = 0;
    }
    requested_channel_ = PrevIndex(base);
}

bool NetworkRadio::SetChannel(int index) {
    if (!running_.load() || index < 0 || index >= kStationCount) {
        return false;
    }
    requested_channel_ = index;
    return true;
}

void NetworkRadio::TaskEntry(void* arg) {
    static_cast<NetworkRadio*>(arg)->TaskLoop();
}

void NetworkRadio::TaskLoop() {
    auto& ui = RadioUi::GetInstance();

    /* 首台: 取 Start 写入的请求 (0); 之后由 Next/Prev/SetChannel 更新 */
    int index = requested_channel_.exchange(-1);
    if (index < 0) {
        index = 0;
    }
    int retries = 0;
    while (!stop_requested_.load()) {
        channel_index_ = index;
        SetStationName(kStations[index].name);
        ui.SetStation(index + 1, kStationCount, kStations[index].name);
        ui.SetStatus("连接中…", false);

        bool ok = StreamStation(index);
        if (stop_requested_.load()) {
            break;
        }
        /* 切台请求优先处理 */
        int requested = requested_channel_.exchange(-1);
        if (requested >= 0) {
            index = requested;
            retries = 0;
        } else if (!ok && retries < kMaxRetries) {
            /* 断流但未满重试上限: 重连同电台 */
            ++retries;
            ESP_LOGW(TAG, "断流, %d/%d 重试同电台: %s", retries, kMaxRetries, kStations[index].name);
            ui.SetStatus("重连中…", false);
            vTaskDelay(pdMS_TO_TICKS(1000));
        } else {
            /* 重试耗尽或正常结束: 切换下一台 */
            if (!ok) {
                ESP_LOGW(TAG, "重试耗尽, 自动切换下一台");
            }
            retries = 0;
            index = NextIndex(index);
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }

    /* 退出收尾: 恢复声卡 + 隐藏界面 (与 MP3 播放器一致) */
    running_ = false;
    channel_index_ = -1;
    Application::GetInstance().GetAudioService().SetPlaybackSuppressed(false);
    ui.SetStatus("已停止", false);
    ui.Hide();
    task_ = nullptr;
    vTaskDelete(nullptr);
}

bool NetworkRadio::StreamStation(int index) {
    auto& ui = RadioUi::GetInstance();
    AudioCodec* codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) {
        ESP_LOGE(TAG, "AudioCodec 不可用");
        return false;
    }

    /* 解码缓冲全部放在 PSRAM (共约 45KB) */
    uint8_t* compressed = (uint8_t*)heap_caps_malloc(kHttpBufSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t* pcm = (int16_t*)heap_caps_malloc(kPcmSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t* mono = (int16_t*)heap_caps_malloc(kPcmSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // 单声道混合缓冲
    int16_t* resampled = (int16_t*)heap_caps_malloc(kPcmSamples * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // 2x 容最: 低采样率上采样时输出可能超过 in_frames
    int16_t* pending = (int16_t*)heap_caps_malloc(kChunk * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    mp3dec_t* decoder = (mp3dec_t*)heap_caps_calloc(1, sizeof(mp3dec_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (compressed == nullptr || pcm == nullptr || mono == nullptr || resampled == nullptr || pending == nullptr ||
        decoder == nullptr) {
        ESP_LOGE(TAG, "音频缓冲分配失败 (PSRAM?)");
        heap_caps_free(compressed);
        heap_caps_free(pcm);
        heap_caps_free(mono);
        heap_caps_free(resampled);
        heap_caps_free(pending);
        heap_caps_free(decoder);
        return false;
    }

    /* 切台: 先关 DAC 输出, 再写静音冲刷 I2S DMA 中残留的旧频道音频,
     * 避免连接期间喇叭播放旧数据产生噪音; HTTP 连接期间 I2S 持续送静音,
     * ~192ms 后 DMA 中旧数据全部被替换; 连接成功后再恢复 DAC */
    bool output_was_disabled = false;
    codec->EnableOutput(false);
    {
        static constexpr int kFlushChunks = 6;  // 6 × 512 帧 = 3072 帧, 覆盖 DMA 缓冲 (~192ms)
        std::vector<int16_t> silent_out(kChunk);  // 零初始化 = 静音
        for (int i = 0; i < kFlushChunks; ++i) {
            codec->OutputData(silent_out);
        }
    }
    output_was_disabled = true;

    esp_http_client_config_t config = {};
    config.url = kStations[index].url;
    config.timeout_ms = kConnectTimeoutMs;  // 连接+响应头阶段
    config.keep_alive_enable = true;
    config.buffer_size = 8192;
    config.buffer_size_tx = 4096;
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
    config.crt_bundle_attach = esp_crt_bundle_attach;  // https 电台证书校验
#endif
    esp_http_client_handle_t http = esp_http_client_init(&config);
    if (http == nullptr || esp_http_client_open(http, 0) != ESP_OK) {
        ESP_LOGW(TAG, "无法连接电台: %s", kStations[index].name);
        if (http != nullptr) {
            esp_http_client_cleanup(http);
        }
        codec->EnableOutput(true);  // 恢复 DAC (切台静音后连接失败)
        heap_caps_free(compressed);
        heap_caps_free(pcm);
        heap_caps_free(mono);
        heap_caps_free(resampled);
        heap_caps_free(pending);
        heap_caps_free(decoder);
        return false;
    }
    if (esp_http_client_fetch_headers(http) < 0) {
        ESP_LOGW(TAG, "读取响应头失败: %s", kStations[index].name);
        esp_http_client_close(http);
        esp_http_client_cleanup(http);
        codec->EnableOutput(true);
        heap_caps_free(compressed);
        heap_caps_free(pcm);
        heap_caps_free(mono);
        heap_caps_free(resampled);
        heap_caps_free(pending);
        heap_caps_free(decoder);
        return false;
    }
    int status = esp_http_client_get_status_code(http);
    if (status < 200 || status >= 400) {
        ESP_LOGW(TAG, "HTTP 状态异常 %d: %s", status, kStations[index].name);
        esp_http_client_close(http);
        esp_http_client_cleanup(http);
        codec->EnableOutput(true);
        heap_caps_free(compressed);
        heap_caps_free(pcm);
        heap_caps_free(mono);
        heap_caps_free(resampled);
        heap_caps_free(pending);
        heap_caps_free(decoder);
        return false;
    }

    /* 连接建立后改用短读超时: 停止/切台请求最多 1s 内生效 */
    esp_http_client_set_timeout_ms(http, kReadTimeoutMs);
    /* 连接成功, 恢复 DAC 输出; DMA 中旧数据已被静音冲刷干净, 新音频即将送入 */
    codec->EnableOutput(true);
    output_was_disabled = false;
    ESP_LOGI(TAG, "正在播放[%d] %s", index + 1, kStations[index].name);

    mp3dec_init(decoder);
    size_t buffered = 0;
    size_t pending_samples = 0;
    bool decoded_any = false;
    bool ok = true;
    int idle_reads = 0;
    esp_ae_rate_cvt_handle_t resampler = nullptr;
    int resampler_hz = 0;
    std::vector<int16_t> out(kChunk);  // codec 输出缓冲 (复用, 避免反复分配)
    std::vector<int16_t> silent_out(kChunk);  // 零初始化 = 静音, 欠载时填充防重复
    uint8_t bands[SpectrumAnalyzer::kBandCount] = {0};
    uint8_t smooth[SpectrumAnalyzer::kBandCount] = {0};
    uint32_t spectrum_counter = 0;  // 每 3 块 (~96ms) 更新一次频谱
    bool live_shown = false;

    while (!stop_requested_.load() && requested_channel_.load() < 0) {
        if (buffered < 16384) {
            // 缓冲偏低时, 先送静音帧冲刷 I2S DMA (6×512=3072帧 > DMA 缓冲 2880帧),
            // 防止 esp_http_client_read 阻塞期间 DMA 循环播放旧音频 ("卡卡卡" 声)
            if (buffered < 4096) {
                for (int i = 0; i < 6; ++i) {
                    codec->OutputData(silent_out);
                }
            }
            int rd = esp_http_client_read(http, (char*)compressed + buffered,
                                          (int)(kHttpBufSize - buffered));
            if (rd < 0) {
                ok = false;  // 连接错误/被重置
                break;
            }
            if (rd == 0) {
                if (esp_http_client_is_complete_data_received(http)) {
                    ok = false;  // 直播流不应正常结束: 服务端关闭 -> 换台
                    break;
                }
                if (++idle_reads >= kMaxIdleReads) {
                    ESP_LOGW(TAG, "读超时累计 %d 次, 判为断流", idle_reads);
                    ok = false;
                    break;
                }
                // 网络暂无数据: 送静音帧冲刷 DMA, 防止下次 read 阻塞时重复旧音频
                for (int i = 0; i < 6; ++i) {
                    codec->OutputData(silent_out);
                }
                vTaskDelay(pdMS_TO_TICKS(10));  // 稍后再读并让出 CPU
                continue;
            }
            idle_reads = 0;
            buffered += (size_t)rd;
        }

        mp3dec_frame_info_t info = {0};
        int samples = mp3dec_decode_frame(decoder, compressed, (int)buffered, pcm, &info);
        if (info.frame_bytes > 0 && (size_t)info.frame_bytes <= buffered) {
            memmove(compressed, compressed + info.frame_bytes, buffered - (size_t)info.frame_bytes);
            buffered -= (size_t)info.frame_bytes;
        } else if (samples == 0 && buffered > 0) {
            memmove(compressed, compressed + 1, buffered - 1);  // 逐字节同步帧头
            buffered--;
        }

        if (samples > 0) {
            decoded_any = true;
            if (!live_shown) {
                live_shown = true;
                ui.SetStatus("正在直播", true);  // 红点开始闪烁
            }
            int channels = (info.channels > 0) ? info.channels : 1;
            int hz = (info.hz > 0) ? info.hz : 44100;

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

                    if (++spectrum_counter >= 3) {
                        spectrum_counter = 0;
                        SpectrumAnalyzer::Compute(pending, kChunk, bands);
                        for (int b = 0; b < SpectrumAnalyzer::kBandCount; ++b) {
                            // 上冲立即生效, 下落平滑衰减 (视觉更自然)
                            smooth[b] = (bands[b] > smooth[b])
                                            ? bands[b]
                                            : (uint8_t)((smooth[b] * 3 + bands[b]) / 4);
                        }
                        ui.SetLevels(smooth, SpectrumAnalyzer::kBandCount);
                    }
                }
            }
        } else {
            // 解码未产出样本 (帧不完整/数据损坏/逐字节扫描中)
            if (buffered == 0) {
                // 缓冲彻底耗尽: 送静音帧, 防止 I2S DMA 循环播放旧音频
                codec->OutputData(silent_out);
                vTaskDelay(pdMS_TO_TICKS(5));  // 让出 CPU
            }
            // buffered > 0 时不写静音: 逐字节扫描很快, 避免产生大量连续静音
        }
    }

    esp_http_client_close(http);
    esp_http_client_cleanup(http);
    if (resampler != nullptr) {
        esp_ae_rate_cvt_close(resampler);
    }
    /* 连接失败时 DAC 仍处于关闭状态, 恢复以确保后续重试/其他音频可出声 */
    if (output_was_disabled) {
        codec->EnableOutput(true);
    }
    heap_caps_free(compressed);
    heap_caps_free(pcm);
    heap_caps_free(mono);
    heap_caps_free(resampled);
    heap_caps_free(pending);
    heap_caps_free(decoder);
    return ok && decoded_any;
}
