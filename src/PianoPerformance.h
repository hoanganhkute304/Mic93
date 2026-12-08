#pragma once
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <vector>
#include "PianoEffects.h"

struct PianoEvent {
    uint32_t ms;
    uint8_t status, a, b;
    uint8_t sourceScan = 0;
    bool visualOnly = false;
    uint32_t durationMs = 0;
};

struct PianoPerformance {
    std::vector<PianoEvent> events;
    bool recording = false, playing = false, paused = false, loop = false;
    uint64_t recordStart = 0, lastTick = 0;
    double position = 0;
    float speed = 1;
    size_t cursor = 0;

    void capture(uint64_t now, int status, int a, int b) {
        if (recording && events.size() < 1000000 && now - recordStart < 86400000)
            events.push_back({static_cast<uint32_t>(now - recordStart), static_cast<uint8_t>(status),
                static_cast<uint8_t>(a), static_cast<uint8_t>(b)});
    }
    uint32_t duration() const { return events.empty() ? 0 : events.back().ms; }
    bool loadMidi(const std::filesystem::path& path);
    bool loadEop(const std::filesystem::path& path);
    bool saveMidi(const std::filesystem::path& path) const;
    bool saveWav(const std::filesystem::path& path, const std::filesystem::path& soundFont,
        float gain, const PianoEffects::Values& effects) const;
};
