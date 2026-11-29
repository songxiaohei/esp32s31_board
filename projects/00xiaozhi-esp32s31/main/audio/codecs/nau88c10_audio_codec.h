#ifndef _NAU88C10_AUDIO_CODEC_H
#define _NAU88C10_AUDIO_CODEC_H

#include "audio_codec.h"
#include "bsp_nau88c10.h"

#include <driver/i2c_master.h>
#include <driver/gpio.h>
#include <mutex>

class Nau88c10AudioCodec : public AudioCodec {
private:
    std::mutex data_if_mutex_;

    virtual int Read(int16_t* dest, int samples) override;
    virtual int Write(const int16_t* data, int samples) override;

public:
    Nau88c10AudioCodec(int input_sample_rate, int output_sample_rate);
    virtual ~Nau88c10AudioCodec();

    virtual void SetOutputVolume(int volume) override;
    virtual void EnableInput(bool enable) override;
    virtual void EnableOutput(bool enable) override;
};

#endif // _NAU88C10_AUDIO_CODEC_H
