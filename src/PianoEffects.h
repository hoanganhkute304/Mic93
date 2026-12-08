#pragma once

#include <array>
#include <algorithm>
#include <cmath>

struct PianoEffects {
    enum Parameter { Reverb, Delay, Chorus, Distortion, Overdrive, Compressor, Equalizer, Tremolo, Pan, Count };
    using Values = std::array<float, Count>;
    void reset() {
        for (auto& side : delay) side.fill(0);
        low[0] = low[1] = envelope = 0;
        phase = 0;
        cursor = 0;
    }

    void mix(float* output, const float* piano, unsigned frames, const Values& values) {
        const float gainL = 1 - std::max(0.0f, values[Pan]);
        const float gainR = 1 + std::min(0.0f, values[Pan]);
        for (unsigned i = 0; i < frames; ++i) {
            const float lfo = static_cast<float>(std::sin(phase));
            const unsigned chorusTap = static_cast<unsigned>(720 + 150 * lfo);
            const float peak = std::max(std::abs(piano[2*i]), std::abs(piano[2*i+1]));
            envelope += (peak > envelope ? .02f : .001f) * (peak - envelope);
            const float compression = 1 / (1 + values[Compressor] * 5 * std::max(0.0f, envelope - .18f));
            for (int channel = 0; channel < 2; ++channel) {
                float sample = piano[2*i + channel] * compression;
                low[channel] += .055f * (sample - low[channel]);
                sample += values[Equalizer] * (sample - 2 * low[channel]);
                if (values[Overdrive] > 0) {
                    const float driven = std::tanh(sample * (1 + 7 * values[Overdrive]));
                    sample += (driven - sample) * values[Overdrive];
                }
                if (values[Distortion] > 0) {
                    const float clipped = std::clamp(sample * (1 + 15 * values[Distortion]), -.65f, .65f);
                    sample += (clipped - sample) * values[Distortion];
                }
                auto& buffer = delay[channel];
                const auto tap = [&](unsigned samples) { return buffer[(cursor + buffer.size() - samples) % buffer.size()]; };
                const float echo = tap(14400);
                const float room = (.51f * tap(1493 + channel * 137) + .32f * tap(2381) + .17f * tap(3517));
                const float chorus = tap(chorusTap + channel * 128);
                buffer[cursor] = sample + echo * values[Delay] * .5f + room * values[Reverb] * .33f;
                sample += echo * values[Delay] * .55f + room * values[Reverb] * .56f + (chorus - sample) * values[Chorus] * .45f;
                sample *= (1 - values[Tremolo] * (.5f + .5f * lfo)) * (channel ? gainR : gainL);
                // Soft knee beginning at -2 dBFS.
                if (std::abs(sample) > .8f)
                    sample = std::copysign(.8f + .2f * std::tanh((std::abs(sample) - .8f) * 5), sample);
                output[2*i + channel] += sample;
            }
            cursor = (cursor + 1) % delay[0].size();
            phase += 6.283185307179586 * 4 / 48000;
            if (phase >= 6.283185307179586) phase -= 6.283185307179586;
        }
    }
private:
    std::array<float, 16384> delay[2]{};
    float low[2]{}, envelope = 0;
    double phase = 0;
    size_t cursor = 0;
};
