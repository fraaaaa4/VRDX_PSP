#pragma once
#include "vr.h"
#ifndef SND_RATE
#define SND_RATE 53267 // the FM chip's own rate
#endif
#define PSG_MAX 4608
#define FM_GAIN 226
extern struct Snd {
    u8 dac_on;
} snd;
void sound_init(void);
void sound_render(s16 *stereo, int samples);
u32 sound_pwm_status(void);
