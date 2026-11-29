#include "nau88c10_audio_codec.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/i2s_common.h>
#include <algorithm>

#define TAG "Nau88c10AudioCodec"

Nau88c10AudioCodec::Nau88c10AudioCodec(int input_sample_rate, int output_sample_rate) {
    duplex_ = true;
    input_reference_ = false;
    input_channels_ = 1;
    output_channels_ = 1;
    input_sample_rate_ = input_sample_rate;
    output_sample_rate_ = output_sample_rate;

    assert(input_sample_rate_ == output_sample_rate_);

    // Initialize NAU88C10 codec (I2C + registers + I2S channels)
    nau88c10_task_create();

    // Use the I2S channels created by the NAU88C10 driver
    tx_handle_ = g_i2s_tx_channel;
    rx_handle_ = g_i2s_rx_channel;

    if (tx_handle_ == nullptr || rx_handle_ == nullptr) {
        ESP_LOGE(TAG, "NAU88C10 I2S channels not created!");
    } else {
        // Enable I2S channels (nau88c10_task_create only creates them, doesn't enable)
        ESP_ERROR_CHECK(i2s_channel_enable(rx_handle_));
        ESP_ERROR_CHECK(i2s_channel_enable(tx_handle_));
        ESP_LOGI(TAG, "Nau88c10AudioCodec initialized: %d Hz duplex, I2S channels enabled", input_sample_rate);
    }
}

Nau88c10AudioCodec::~Nau88c10AudioCodec() {
    // I2S channels are managed by the NAU88C10 driver, do not delete here
}

void Nau88c10AudioCodec::SetOutputVolume(int volume) {
    std::lock_guard<std::mutex> lock(data_if_mutex_);

    // Map 0-100 volume to NAU88C10 DAC volume (-127 to 0 dB).
    // Reshaped curve: reaches 0dB at vol=70 (instead of vol=100),
    // so typical listening range (60-80) is loud enough.
    //   vol=25 -> -28.6dB, vol=50 -> -10.7dB, vol=70 -> 0dB, vol=100 -> 0dB
    int8_t dac_db;
    if (volume <= 0) {
        dac_db = -127;  // Digital mute
    } else if (volume >= 70) {
        dac_db = 0;  // 0dB from vol=70 onwards
    } else {
        float t = volume / 70.0f;
        dac_db = (int8_t)(-45.0f * (1.0f - t) * (1.0f - t));
    }
    nau88c10_set_dac_volume(dac_db);

    // Speaker gain +6dB: restore original design level.
    // SPKBST=1.5x (+3.5dB) + SPKGAIN=+6dB = +9.5dB total analog gain.
    // Previously burned speaker due to missing thermal protection.
    // Now TSEN=1 (thermal shutdown) prevents overheating damage.
    nau88c10_set_speaker_gain(6);

    AudioCodec::SetOutputVolume(volume);
    ESP_LOGI(TAG, "Volume set: %d -> DAC=%ddB, SPK=+6dB (total analog +9.5dB, TSEN=ON)", volume, dac_db);
}

void Nau88c10AudioCodec::EnableInput(bool enable) {
    std::lock_guard<std::mutex> lock(data_if_mutex_);
    if (enable == input_enabled_) {
        return;
    }
    // Only control the NAU88C10 ADC path, keep I2S channels always enabled
    nau88c10_enable_adc_path(enable);
    AudioCodec::EnableInput(enable);
}

void Nau88c10AudioCodec::EnableOutput(bool enable) {
    std::lock_guard<std::mutex> lock(data_if_mutex_);
    if (enable == output_enabled_) {
        return;
    }
    // Only control the NAU88C10 DAC path, keep I2S channels always enabled
    nau88c10_enable_dac_path(enable);
    AudioCodec::EnableOutput(enable);
}

int Nau88c10AudioCodec::Read(int16_t* dest, int samples) {
    if (rx_handle_ == nullptr) {
        return 0;
    }
    // I2S runs in stereo mode (NAU88C10 requires standard I2S L/R slots),
    // but the codec is mono. Read stereo frames and extract the left channel
    // (NAU88C10 ADC is configured to output on the left phase, ADCPHS=0).
    static constexpr int kChunkFrames = 128;  // 128 stereo frames = 512 bytes per chunk
    int16_t stereo_buf[kChunkFrames * 2];
    int copied = 0;
    while (copied < samples) {
        int chunk = std::min(kChunkFrames, samples - copied);
        size_t bytes_to_read = chunk * 2 * sizeof(int16_t);
        size_t bytes_read = 0;
        // Note: timeout param is in milliseconds (NOT ticks) since IDF v5.x.
        // Data arrives at real-time pace (8ms per 128-frame chunk), so wait
        // indefinitely; i2s_channel_disable() breaks the block safely.
        esp_err_t ret = i2s_channel_read(rx_handle_, stereo_buf, bytes_to_read, &bytes_read, portMAX_DELAY);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "I2S RX read error: %s", esp_err_to_name(ret));
            break;
        }
        int frames = bytes_read / (2 * sizeof(int16_t));
        for (int i = 0; i < frames; i++) {
            dest[copied + i] = stereo_buf[i * 2];  // Left channel only
        }
        copied += frames;
        if (frames < chunk) {
            break;  // Partial read, avoid busy-loop
        }
    }
    return copied;
}

int Nau88c10AudioCodec::Write(const int16_t* data, int samples) {
    if (tx_handle_ == nullptr) {
        return 0;
    }
    // Expand mono samples to stereo frames (duplicate to both L and R slots,
    // NAU88C10 DAC listens on the left phase, DACPHS=0).
    static constexpr int kChunkFrames = 128;  // 128 stereo frames = 512 bytes per chunk
    int16_t stereo_buf[kChunkFrames * 2];
    int written = 0;
    while (written < samples) {
        int chunk = std::min(kChunkFrames, samples - written);
        for (int i = 0; i < chunk; i++) {
            stereo_buf[i * 2]     = data[written + i];  // Left
            stereo_buf[i * 2 + 1] = data[written + i];  // Right
        }
        size_t bytes_to_write = chunk * 2 * sizeof(int16_t);
        size_t bytes_written = 0;
        // Note: timeout param is in milliseconds (NOT ticks) since IDF v5.x.
        esp_err_t ret = i2s_channel_write(tx_handle_, stereo_buf, bytes_to_write, &bytes_written, portMAX_DELAY);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "I2S TX write error: %s", esp_err_to_name(ret));
            break;
        }
        written += bytes_written / (2 * sizeof(int16_t));
    }
    return written;
}
