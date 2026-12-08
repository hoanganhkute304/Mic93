#include "PianoPerformance.h"
#include <fstream>
#include <memory>
#include "PianoSampler.h"

#define TML_IMPLEMENTATION
#include "tml.h"

bool PianoPerformance::loadMidi(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size < 14 || size > 16 * 1024 * 1024) return false;
    std::vector<char> data(static_cast<size_t>(size));
    input.seekg(0);
    if (!input.read(data.data(), size)) return false;
    auto* parsed = tml_load_memory(data.data(), static_cast<int>(size));
    if (!parsed) return false;
    std::vector<PianoEvent> loaded;
    for (auto* m = parsed; m; m = m->next) {
        const int channel = m->channel & 15;
        if (m->type == TML_NOTE_ON || m->type == TML_NOTE_OFF)
            loaded.push_back({m->time, static_cast<uint8_t>(m->type | channel),
                static_cast<uint8_t>(m->key), static_cast<uint8_t>(m->velocity)});
        if (m->type == TML_PROGRAM_CHANGE)
            loaded.push_back({m->time, static_cast<uint8_t>(0xc0 | channel), static_cast<uint8_t>(m->program), 0});
        if (m->type == TML_CONTROL_CHANGE && (m->control == 64 || m->control == 7 || m->control == 1))
            loaded.push_back({m->time, static_cast<uint8_t>(0xb0 | channel),
                static_cast<uint8_t>(m->control), static_cast<uint8_t>(m->control_value)});
        if (m->type == TML_PITCH_BEND)
            loaded.push_back({m->time, static_cast<uint8_t>(0xe0 | channel),
                static_cast<uint8_t>(m->pitch_bend & 127), static_cast<uint8_t>((m->pitch_bend >> 7) & 127)});
    }
    tml_free(parsed);
    if (loaded.empty()) return false;
    events.swap(loaded);
    return true;
}

bool PianoPerformance::saveMidi(const std::filesystem::path& path) const {
    if (events.empty()) return false;
    // Format 0 with 1000 ticks per quarter and a one-second quarter note.
    std::vector<uint8_t> track{0,0xff,0x51,3,0x0f,0x42,0x40};
    auto delta = [&](uint32_t value) {
        uint8_t bytes[5];
        unsigned count = 0;
        bytes[count++] = value & 127;
        while ((value >>= 7) != 0) bytes[count++] = (value & 127) | 128;
        while (count) track.push_back(bytes[--count]);
    };
    uint32_t previous = 0;
    for (const auto& event : events) {
        if (event.visualOnly) continue;
        delta(event.ms - previous);
        previous = event.ms;
        track.push_back(event.status);
        track.push_back(event.a);
        if ((event.status & 0xf0) != 0xc0) track.push_back(event.b);
    }
    track.insert(track.end(), {0,0xff,0x2f,0});
    const uint32_t size = static_cast<uint32_t>(track.size());
    const uint8_t header[] = {'M','T','h','d',0,0,0,6,0,0,0,1,3,232,'M','T','r','k',
        static_cast<uint8_t>(size >> 24), static_cast<uint8_t>(size >> 16), static_cast<uint8_t>(size >> 8), static_cast<uint8_t>(size)};
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(header), sizeof(header));
    output.write(reinterpret_cast<const char*>(track.data()), track.size());
    output.close();
    return static_cast<bool>(output);
}

bool PianoPerformance::saveWav(const std::filesystem::path& path, const std::filesystem::path& soundFont,
    float gain, const PianoEffects::Values& effects) const {
    if (events.empty() || duration() > 30u * 60 * 1000) return false;
    auto sampler = std::make_unique<PianoSampler>();
    if (!sampler->load(soundFont)) return false;
    for (size_t i = 0; i < effects.size(); ++i) sampler->effects[i].store(effects[i]);
    const uint32_t frames = static_cast<uint32_t>(duration() * 48 / speed + 96000);
    const uint32_t bytes = frames * 4;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    const auto u32 = [&](uint32_t value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
    out.write("RIFF", 4); u32(36 + bytes); out.write("WAVEfmt ", 8);
    u32(16); u32(0x00020001); u32(48000); u32(192000); u32(0x00100004);
    out.write("data", 4); u32(bytes);
    size_t eventIndex = 0;
    float pitch = 0, modulation = 0;
    for (uint32_t frame = 0; frame < frames && out;) {
        while (eventIndex < events.size() && static_cast<uint32_t>(events[eventIndex].ms * 48 / speed) <= frame) {
            const auto& event = events[eventIndex++];
            if (event.visualOnly) continue;
            const int hand = event.status & 15;
            switch (event.status & 0xf0) {
            case 0x80: case 0x90:
                sampler->note(hand, event.a, (event.status & 0xf0) == 0x90 && event.b != 0, event.b / 127.0f);
                break;
            case 0xc0: sampler->program[hand].store(hand == 9 ? 128 : event.a); break;
            case 0xe0: pitch = (event.a + 128 * event.b - 8192) / 4096.0f; break;
            case 0xb0:
                if (event.a == 1) modulation = event.b / 127.0f;
                if (event.a == 64) sampler->sustain[hand].store(event.b >= 64);
                if (event.a == 7) sampler->volume[hand].store(event.b / 127.0f);
                break;
            }
        }
        unsigned block = std::min<uint32_t>(256, frames - frame);
        if (eventIndex < events.size())
            block = std::min(block, static_cast<uint32_t>(events[eventIndex].ms * 48 / speed) - frame);
        float audio[512]{};
        sampler->render(0, audio, block, gain, pitch, modulation);
        int16_t pcm[512];
        for (unsigned i = 0; i < 2 * block; ++i)
            pcm[i] = static_cast<int16_t>(std::lround(std::clamp(audio[i], -1.0f, 1.0f) * 32767));
        out.write(reinterpret_cast<const char*>(pcm), 4 * block);
        frame += block;
    }
    out.close();
    return static_cast<bool>(out);
}
