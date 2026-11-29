#ifndef SPECTRUM_ANALYZER_H_
#define SPECTRUM_ANALYZER_H_

#include <stddef.h>
#include <stdint.h>

/* 12 段对数频谱分析 (512 点实数 FFT @16kHz, Hann 窗, 相对 AGC 峰值 36dB 窗口)
 *
 * 从 mp3_player.cc 提取, 供 SD 卡 MP3 播放器与网络收音机共用;
 * 内部维护峰值 AGC 状态, Compute 输出 0..255 的频带能量 (视觉用)。
 * 两个播放器互斥运行, 与播放任务同线程调用即可, 无需加锁。
 */
namespace SpectrumAnalyzer {

constexpr int kBandCount = 12;

/* pcm: 16kHz 单声道样本; bands: 输出数组, 至少 kBandCount 个元素 */
void Compute(const int16_t* pcm, size_t count, uint8_t* bands);

}  // namespace SpectrumAnalyzer

#endif  // SPECTRUM_ANALYZER_H_
