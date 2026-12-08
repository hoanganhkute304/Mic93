#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include "PianoEffects.h"

struct tsf;

class PianoSampler {
public:
    static constexpr int PlaybackFirst = 16;
    static constexpr int ChannelCount = PlaybackFirst + 16;
    PianoSampler();
    ~PianoSampler();
    bool load(const std::filesystem::path& path);
    bool ready() const { return loaded.load(); }
    const char* programName(int id) const { return names[id].c_str(); }
    void note(int hand, int midi, bool down, float velocity, int instrument = -1);
    void reset();
    void resetChannels(bool playback);
    void render(int output, float* stereo, unsigned frames, float gain, float pitch, float modulation);

    std::atomic<bool> enabled{true};
    std::atomic<bool> playbackActive{false};
    std::atomic<bool> practiceFollowsPlayback{false};
    std::atomic<float> playbackPitch{0}, playbackModulation{0};
    std::array<std::atomic<int>, ChannelCount> program{};
    std::array<std::atomic<float>, ChannelCount> volume{};
    std::array<std::atomic<bool>, ChannelCount> sustain{};
    std::array<std::atomic<float>, PianoEffects::Count> effects{};
    std::atomic<bool> customEnvelope{false};
    std::atomic<float> attack{.005f}, decay{.2f}, sustainLevel{.75f}, release{.1f}, portamento{0};

private:
    struct Output {
        tsf* bank = nullptr;
        uint32_t last[ChannelCount][128]{};
        std::array<unsigned, 2> generation{};
        PianoEffects fx;
        int lastKey[ChannelCount]{};
        float glide[256]{};
    };
    Output outputs[2];
    double outputPhase[2]{};
    std::atomic<uint32_t> notes[ChannelCount][128]{};
    std::array<std::atomic<unsigned>, 2> resetGeneration{};
    std::atomic<bool> loaded{false};
    std::array<std::string, 129> names;
    std::mutex mutex[2];
    bool install(tsf* first);
};
