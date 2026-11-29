/* 12 段对数频谱分析 (提取自 mp3_player.cc, 供 MP3 与网络收音机共用)
 * 512 点实数 FFT -> 12 对数频带 (dB) -> 相对 AGC 峰值的 36dB 窗口映射 */

#include "spectrum_analyzer.h"

#include <math.h>

#include "esp_dsp.h"
#include "esp_log.h"
#include "sdkconfig.h"

namespace SpectrumAnalyzer {
namespace {

const char* TAG = "spectrum";

constexpr int kSpectrumBands = kBandCount;
constexpr int kFftSize = 512;  // 一个输出块 (32ms @16kHz)

/* 12 带 bin 边界 (512 点 @16kHz, 分辨率 31.25Hz): 约 60Hz ~ 6.8kHz 对数分布 */
constexpr int kBandBins[kSpectrumBands + 1] = {2, 4, 6, 9, 12, 18, 25, 35, 50, 70, 102, 147, 218};

float s_fft_buf[kFftSize] __attribute__((aligned(16)));  // FFT 工作缓冲
float s_hann[kFftSize] __attribute__((aligned(16)));     // Hann 窗系数
bool s_fft_ready = false;
float s_peak_db = 60.0f;  // AGC 峰值跟踪 (dB): 快升慢降, 适配不同录音电平

bool EnsureFftReady() {
    if (s_fft_ready) {
        return true;
    }
    esp_err_t ret2r = dsps_fft2r_init_fc32(nullptr, CONFIG_DSP_MAX_FFT_SIZE);
    esp_err_t ret4r = dsps_fft4r_init_fc32(nullptr, CONFIG_DSP_MAX_FFT_SIZE);
    if (ret2r != ESP_OK || ret4r != ESP_OK) {
        ESP_LOGE(TAG, "FFT 表初始化失败: %d / %d", (int)ret2r, (int)ret4r);
        return false;
    }
    dsps_wind_hann_f32(s_hann, kFftSize);
    s_fft_ready = true;
    return true;
}

/* 时域对数映射 (FFT 初始化失败时的兜底) */
void ComputeFallback(const int16_t* pcm, size_t n, uint8_t* bands) {
    for (int b = 0; b < kSpectrumBands; ++b) {
        size_t start = b * n / kSpectrumBands;
        size_t end = (b + 1) * n / kSpectrumBands;
        int32_t peak = 0;
        for (size_t i = start; i < end; ++i) {
            int32_t v = pcm[i] < 0 ? -(int32_t)pcm[i] : (int32_t)pcm[i];
            if (v > peak) {
                peak = v;
            }
        }
        bands[b] = (peak <= 1) ? 0
                               : (uint8_t)(255.0f * logf((float)peak + 1.0f) / logf(32768.0f + 1.0f));
    }
}

}  // namespace

void Compute(const int16_t* pcm, size_t n, uint8_t* bands) {
    if (!EnsureFftReady()) {
        ComputeFallback(pcm, n, bands);
        return;
    }
    if (n > (size_t)kFftSize) {
        n = (size_t)kFftSize;
    }
    /* Hann 窗 + 实数 FFT (512 实样本按 256 复点处理) */
    for (int i = 0; i < kFftSize; ++i) {
        float sample = (i < (int)n) ? (float)pcm[i] : 0.0f;
        s_fft_buf[i] = sample * s_hann[i];
    }
    dsps_fft2r_fc32(s_fft_buf, kFftSize >> 1);
    dsps_bit_rev2r_fc32(s_fft_buf, kFftSize >> 1);
    dsps_cplx2real_fc32(s_fft_buf, kFftSize >> 1);
    /* 输出布局: bin i 的 re/im 在 [2i]/[2i+1], i = 0..255 */
    float dbs[kSpectrumBands];
    float frame_peak_db = -160.0f;
    for (int b = 0; b < kSpectrumBands; ++b) {
        int k0 = kBandBins[b];
        int k1 = kBandBins[b + 1];
        float power = 0.0f;
        for (int k = k0; k < k1; ++k) {
            float re = s_fft_buf[k * 2];
            float im = s_fft_buf[k * 2 + 1];
            power += re * re + im * im;
        }
        power /= (float)(k1 - k0);
        float db = 10.0f * log10f(power / (float)kFftSize + 1e-10f);
        dbs[b] = db;
        if (db > frame_peak_db) {
            frame_peak_db = db;
        }
    }
    /* AGC: 峰值立即跟涨, 缓慢回落 */
    if (frame_peak_db > s_peak_db) {
        s_peak_db = frame_peak_db;
    } else {
        s_peak_db += (frame_peak_db - s_peak_db) * 0.02f;
    }
    /* 相对峰值 36dB 动态窗口映射到 0..255 */
    const float floor_db = s_peak_db - 36.0f;
    for (int b = 0; b < kSpectrumBands; ++b) {
        float v = (dbs[b] - floor_db) / 36.0f;
        v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        bands[b] = (uint8_t)(v * 255.0f);
    }
}

}  // namespace SpectrumAnalyzer
