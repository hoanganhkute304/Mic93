#include "PianoPerformance.h"

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>

namespace {
constexpr size_t HeaderBytes = 48;
constexpr size_t DescriptionBytes = 388;
constexpr size_t EventBytes = 16;
constexpr size_t ModernKeyBytes = 42;
constexpr size_t LegacyKeyBytes = 12;
constexpr uint32_t MaxSongMilliseconds = 24 * 60 * 60 * 1000;

struct EopKey {
    int pitch = -1;
    uint8_t hand = 0;
    uint8_t command = 0;
};

struct EopLayout {
    std::array<EopKey, 256> keys{};
    int transpose = 0;
    std::array<int, 2> dynamics{70, 100};
    std::array<bool, 2> pedal{false, false};
};

uint32_t ReadU32(const uint8_t* bytes) {
    return bytes[0] | (uint32_t(bytes[1]) << 8) | (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}

int Transpose(uint32_t index) {
    // EOP lists both spellings for Cb/B, C#/Db and F#/Gb.
    constexpr int semitones[] = {-4, -3, -2, -1, -1, 0, 1, 1, 2, 3, 4, 5, 6, 6, 7};
    return index < sizeof(semitones) / sizeof(semitones[0]) ? semitones[index] : 0;
}

void LoadSettings(EopLayout& layout, const uint8_t* data) {
    layout.transpose = Transpose(ReadU32(data));
    for (int hand = 0; hand < 2; ++hand) {
        layout.dynamics[hand] = static_cast<int>(std::min(ReadU32(data + 12 + hand * 4), 100u));
        layout.pedal[hand] = ReadU32(data + 20 + hand * 4) != 0;
    }
}
}

bool PianoPerformance::loadEop(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size < static_cast<std::streamoff>(HeaderBytes) || size > 16 * 1024 * 1024) return false;
    std::vector<uint8_t> data(static_cast<size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(data.data()), size)) return false;
    for (size_t i = 0; i < data.size(); ++i)
        data[i] ^= static_cast<uint8_t>(0x71 + (i % 32) / 4 + i % 4);

    if (std::memcmp(data.data(), "EveryonePiano\0\0", 16) != 0) return false;
    const uint32_t version = ReadU32(data.data() + 16);
    const bool legacy = version == 200;
    if (!legacy && version != 201) return false;
    const size_t descriptions = ReadU32(data.data() + 32);
    if (descriptions > (data.size() - HeaderBytes) / DescriptionBytes) return false;
    const size_t start = HeaderBytes + DescriptionBytes * descriptions;
    const size_t mappingBytes = ReadU32(data.data() + 40);
    const size_t eventBytes = ReadU32(data.data() + 44);
    const size_t prefix = legacy ? 48 : 4;
    if (data.size() - start < prefix || mappingBytes > data.size() - start - prefix ||
        eventBytes < EventBytes || eventBytes % EventBytes != 0) return false;
    const size_t eventStart = start + prefix + mappingBytes;
    if (eventStart >= data.size() || data.size() - eventStart + (legacy ? 15 : 0) != eventBytes) return false;

    std::vector<EopLayout> layouts;
    if (legacy) {
        if (mappingBytes != 256 * LegacyKeyBytes) return false;
        auto& layout = layouts.emplace_back();
        LoadSettings(layout, data.data() + start + 4);
        for (size_t scan = 1; scan < layout.keys.size(); ++scan) {
            const auto* key = data.data() + start + 20 + scan * LegacyKeyBytes;
            if (ReadU32(key) != scan) return false;
            const uint32_t flag = ReadU32(key + 4);
            const uint32_t pitch = ReadU32(key + 8);
            if (pitch && pitch < 128) layout.keys[scan] = {static_cast<int>(pitch), key[6], 0};
            else layout.keys[scan].command = static_cast<uint8_t>(flag >> 24);
        }
    } else {
        for (size_t block = start + 4; block < eventStart;) {
            if (eventStart - block < 32) return false;
            const size_t blockBytes = ReadU32(data.data() + block);
            if (blockBytes < 28 || blockBytes > eventStart - block - 4 ||
                (blockBytes - 28) % ModernKeyBytes != 0) return false;
            const size_t blockEnd = block + 4 + blockBytes;
            auto& layout = layouts.emplace_back();
            LoadSettings(layout, data.data() + block + 4);
            for (size_t pos = block + 32; pos < blockEnd; pos += ModernKeyBytes) {
                const auto* key = data.data() + pos;
                const uint32_t scan = ReadU32(key + 4);
                if (scan >= layout.keys.size()) return false;
                if (key[32] != 0x90) continue;
                if (key[33]) layout.keys[scan].command = key[33];
                else if (key[34] && key[34] < 128) layout.keys[scan] = {key[34], key[8], 0};
            }
            block = blockEnd;
        }
        if (layouts.empty()) return false;
    }

    std::vector<PianoEvent> loaded;
    size_t section = 0;
    EopLayout controls = layouts.front();
    std::array<EopKey, 256> pressed{};
    int held[2][128]{};
    std::array<int, 2> octave{};
    uint32_t duration = 0;
    bool ended = false;
    const auto emit = [&](uint32_t ms, int status, int a, int b, uint8_t scan = 0, bool visualOnly = false) {
        loaded.push_back({ms, static_cast<uint8_t>(status), static_cast<uint8_t>(a), static_cast<uint8_t>(b),
            scan, visualOnly});
    };
    for (int hand = 0; hand < 2; ++hand) {
        emit(0, 0xc0 | hand, 0, 0);
        emit(0, 0xb0 | hand, 7, 127);
        emit(0, 0xb0 | hand, 64, controls.pedal[hand] ? 127 : 0);
    }
    emit(0, 0xb0, 1, 0);
    emit(0, 0xe0, 0, 64);
    bool hasNotes = false;

    for (size_t pos = eventStart; data.size() - pos >= EventBytes; pos += EventBytes) {
        const auto* event = data.data() + pos;
        static_assert(sizeof(double) == 8);
        double time;
        std::memcpy(&time, event, sizeof(time));
        if (!std::isfinite(time) || time < 0 || time > MaxSongMilliseconds) return false;
        const auto ms = static_cast<uint32_t>(std::lround(time));
        if (ms < duration) return false;
        duration = ms;
        const uint8_t status = event[8];
        if (!status) {
            ended = true;
            break;
        }
        if (status != 0x80 && status != 0x90) return false;
        const uint8_t scan = event[9];
        auto& active = pressed[scan];
        if (active.pitch >= 0) {
            const bool stillHeld = --held[active.hand][active.pitch] != 0;
            emit(ms, 0x80 | active.hand, active.pitch, 0, scan, stillHeld);
            active = {};
        }
        if (status == 0x80) continue;
        const auto& key = layouts[section].keys[scan];
        if (key.pitch >= 0) {
            const int hand = key.hand ? 0 : 1;
            const int pitch = std::clamp(key.pitch + controls.transpose + octave[hand] * 12, 0, 127);
            const int velocity = event[10] ? std::min<int>(event[10], 127) :
                std::clamp(static_cast<int>(std::lround(controls.dynamics[hand] * 1.27)), 1, 127);
            active = {pitch, static_cast<uint8_t>(hand), 0};
            const bool alreadyHeld = held[hand][pitch]++ != 0;
            emit(ms, 0x90 | hand, pitch, velocity, scan, alreadyHeld);
            hasNotes = true;
        } else if (key.command == 18 || key.command == 19) {
            section = key.command == 18 ? (section + 1) % layouts.size() :
                (section + layouts.size() - 1) % layouts.size();
            controls = layouts[section];
            octave = {};
            for (int hand = 0; hand < 2; ++hand) emit(ms, 0xb0 | hand, 64, controls.pedal[hand] ? 127 : 0);
        } else if (key.command >= 1 && key.command <= 12) {
            const int hand = key.command <= 10 ? ((key.command - 3) / 2) % 2 : key.command - 11;
            const int change = key.command % 2 ? 1 : -1;
            if (key.command <= 2) controls.transpose = std::clamp(controls.transpose + change, -12, 12);
            else if (key.command <= 6) octave[hand] = std::clamp(octave[hand] + change, -4, 4);
            else if (key.command <= 10)
                controls.dynamics[hand] = std::clamp(controls.dynamics[hand] + change * 5, 0, 100);
            else {
                controls.pedal[hand] = !controls.pedal[hand];
                emit(ms, 0xb0 | hand, 64, controls.pedal[hand] ? 127 : 0);
            }
        }
    }
    if (!ended || !hasNotes) return false;
    for (int hand = 0; hand < 2; ++hand) {
        for (int pitch = 0; pitch < 128; ++pitch)
            if (held[hand][pitch]) emit(duration, 0x80 | hand, pitch, 0);
        emit(duration, 0xb0 | hand, 64, 0);
    }
    events.swap(loaded);
    return true;
}
