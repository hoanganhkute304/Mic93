#include "PianoSampler.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <memory>
#include "miniaudio.h"

#define STB_VORBIS_NO_STDIO
#include "stb_vorbis.c"
#define TSF_IMPLEMENTATION
#include "tsf.h"

PianoSampler::PianoSampler() {
    for (int channel = 0; channel < ChannelCount; ++channel) {
        program[channel].store(channel % PlaybackFirst == 9 ? 128 : 0);
        volume[channel].store(1);
        sustain[channel].store(channel < 2);
    }
}

PianoSampler::~PianoSampler() {
    for (auto& output : outputs) if (output.bank) tsf_close(output.bank);
}

bool PianoSampler::load(const std::filesystem::path& path) {
    auto extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return std::towlower(c); });
    if (extension == L".wav") {
        // Treat a short mono sample as C4 and derive all other notes by pitch.
        ma_decoder decoder{};
        const auto config = ma_decoder_config_init(ma_format_f32, 1, 48000);
        if (ma_decoder_init_file_w(path.c_str(), &config, &decoder) != MA_SUCCESS) return false;
        constexpr unsigned maxFrames = 48000 * 30;
        auto samples = std::make_unique<float[]>(maxFrames);
        ma_uint64 count = 0;
        ma_decoder_read_pcm_frames(&decoder, samples.get(), maxFrames, &count);
        ma_decoder_uninit(&decoder);
        if (count < 2) return false;
        auto* bank = static_cast<tsf*>(calloc(1, sizeof(tsf)));
        auto* preset = static_cast<tsf_preset*>(calloc(1, sizeof(tsf_preset)));
        auto* region = static_cast<tsf_region*>(calloc(1, sizeof(tsf_region)));
        auto* pcm = static_cast<float*>(calloc(static_cast<size_t>(count) + 2, sizeof(float)));
        if (!bank || !preset || !region || !pcm) {
            free(bank); free(preset); free(region); free(pcm);
            return false;
        }
        std::copy_n(samples.get(), static_cast<size_t>(count), pcm);
        tsf_region_clear(region, TSF_FALSE);
        region->pitch_keycenter = 60;
        region->sample_rate = 48000;
        region->end = static_cast<unsigned>(count);
        region->ampenv = {0,.003f,0,0,1,.14f,0,0};
        region->modenv = {};
        region->delayModLFO = region->delayVibLFO = 0;
        memcpy(preset->presetName, "WAV Sample", 11);
        preset->regions = region;
        preset->regionNum = 1;
        bank->presets = preset;
        bank->presetNum = 1;
        bank->fontSamples = pcm;
        return install(bank);
    }
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) return false;
    // TinySoundFont's file entry point uses narrow paths. Use a stream for Unicode paths.
    tsf_stream stream{file,
        [](void* f, void* data, unsigned size) { return static_cast<int>(fread(data, 1, size, static_cast<FILE*>(f))); },
        [](void* f, unsigned size) { return fseek(static_cast<FILE*>(f), static_cast<long>(size), SEEK_CUR) == 0 ? 1 : 0; }};
    tsf* first = tsf_load(&stream);
    fclose(file);
    if (!first) return false;
    return install(first);
}

bool PianoSampler::install(tsf* first) {
    tsf* second = tsf_copy(first);
    bool configured = second != nullptr;
    for (tsf* bank : {first, second}) {
        if (!bank) continue;
        tsf_set_output(bank, TSF_STEREO_INTERLEAVED, 48000, -12.0f);
        if (!tsf_set_max_voices(bank, 256)) configured = false;
        for (int channel = 0; channel < ChannelCount; ++channel)
            if (!tsf_channel_set_presetindex(bank, channel, 0)) configured = false;
    }
    if (!configured) {
        tsf_close(first);
        if (second) tsf_close(second);
        return false;
    }
    for (int slot = 0; slot < 129; ++slot) {
        const int index = tsf_get_presetindex(first, slot == 128 ? 128 : 0, slot == 128 ? 0 : slot);
        names[slot] = index >= 0 ? tsf_get_presetname(first, index) : "";
    }
    {
        std::scoped_lock lock(mutex[0], mutex[1]);
        std::swap(outputs[0].bank, first);
        std::swap(outputs[1].bank, second);
        for (auto& output : outputs) {
            for (auto& hand : output.last) std::fill_n(hand, 128, 0);
            for (int group = 0; group < 2; ++group) output.generation[group] = resetGeneration[group].load() - 1;
            output.fx.reset();
            std::fill_n(output.lastKey, ChannelCount, -1);
            std::fill_n(output.glide, 256, 0.0f);
        }
        loaded.store(true);
    }
    if (first) tsf_close(first);
    if (second) tsf_close(second);
    return true;
}

void PianoSampler::note(int hand, int midi, bool down, float velocity, int instrument) {
    if (hand < 0 || hand >= ChannelCount || midi < 0 || midi > 127) return;
    auto& command = notes[hand][midi];
    const uint32_t old = command.load();
    const uint32_t level = static_cast<uint32_t>(std::lround(std::clamp(velocity, 0.0f, 1.0f) * 127));
    const bool gate = down && level > 0;
    if (((old & 1) != 0) == gate) return;
    const auto patch = static_cast<uint32_t>(std::clamp(instrument, -1, 128) + 1);
    command.store(gate ? (((old & ~65535u) + 65536u) | (patch << 8) | (level << 1) | 1u) : (old & ~1u));
}

void PianoSampler::reset() {
    resetChannels(false);
    resetChannels(true);
}

void PianoSampler::resetChannels(bool playback) {
    const int first = playback ? PlaybackFirst : 0;
    for (int hand = first; hand < first + PlaybackFirst; ++hand)
        for (auto& command : notes[hand]) command.fetch_and(~1u);
    resetGeneration[playback].fetch_add(1);
}

void PianoSampler::render(int id, float* stereo, unsigned frames, float gain, float pitch, float modulation) {
    std::lock_guard<std::mutex> lock(mutex[id]);
    auto& output = outputs[id];
    if (!output.bank) return;
    const std::array<unsigned, 2> generation{resetGeneration[0].load(), resetGeneration[1].load()};
    if (output.generation[0] != generation[0] && output.generation[1] != generation[1]) output.fx.reset();
    const bool envelope = customEnvelope.load();
    const tsf_envelope custom{0, attack.load(), 0, decay.load(), sustainLevel.load(), release.load(), 0, 0};
    const float glideSeconds = portamento.load();
    const float vibrato = static_cast<float>(.14 * std::sin(outputPhase[id]));
    const float bend[] = {pitch + modulation * vibrato, playbackPitch.load() + playbackModulation.load() * vibrato};
    struct Tap { int channel, key; };
    Tap shortTaps[128]{};
    unsigned tapCount = 0;
    for (int hand = 0; hand < ChannelCount; ++hand) {
        const int group = hand >= PlaybackFirst;
        const bool follow = !group && practiceFollowsPlayback.load();
        const int controls = follow ? hand + PlaybackFirst : hand;
        const bool reset = output.generation[group] != generation[group];
        if (reset) {
            tsf_channel_sounds_off_all(output.bank, hand);
            output.lastKey[hand] = -1;
            for (int i = 0; i < output.bank->voiceNum; ++i)
                if (output.bank->voices[i].playingChannel == hand) output.glide[i] = 0;
        }
        const int selected = program[controls].load();
        if (!tsf_channel_set_presetnumber(output.bank, hand, selected == 128 ? 0 : selected, selected == 128))
            tsf_channel_set_presetindex(output.bank, hand, 0);
        tsf_channel_set_volume(output.bank, hand, std::clamp(gain * volume[controls].load(), 0.0f, 3.0f));
        tsf_channel_set_pitchwheel(output.bank, hand, std::clamp(static_cast<int>(8192 + bend[group || follow] * 4096), 0, 16383));
        tsf_channel_set_sustain(output.bank, hand, sustain[controls].load());
        for (int midi = 0; midi < 128; ++midi) {
            const uint32_t current = notes[hand][midi].load();
            const uint32_t previous = output.last[hand][midi];
            if (current == previous) continue;
            const bool struck = (current & ~65535u) != (previous & ~65535u);
            if ((previous & 1u) && (struck || !(current & 1u))) tsf_channel_note_off(output.bank, hand, midi);
            if (struck && ((current & 1u) || (!reset && tapCount < 128))) {
                const unsigned strike = output.bank->voicePlayIndex;
                const short velocity = static_cast<short>((current >> 1) & 127u);
                const int patch = static_cast<int>((current >> 8) & 255u) - 1;
                const int fallback = tsf_channel_get_preset_index(output.bank, hand);
                if (patch >= 0) tsf_channel_set_presetnumber(output.bank, hand, patch == 128 ? 0 : patch, patch == 128);
                tsf_channel_note_on(output.bank, hand, midi, velocity / 127.0f);
                if (patch >= 0) tsf_channel_set_presetindex(output.bank, hand, fallback);
                if (!(current & 1u)) shortTaps[tapCount++] = {hand, midi};
                for (int i = 0; i < output.bank->voiceNum; ++i) {
                    auto& voice = output.bank->voices[i];
                    if (voice.playingPreset < 0 || voice.playIndex != strike) continue;
                    output.glide[i] = glideSeconds > 0 && output.lastKey[hand] >= 0 ? static_cast<float>(output.lastKey[hand] - midi) : 0;
                    if (envelope) {
                        auto parameters = custom;
                        tsf_voice_envelope_setup(&voice.ampenv, &parameters, midi, velocity, true, 48000);
                    }
                }
                output.lastKey[hand] = midi;
            }
            output.last[hand][midi] = current;
        }
    }
    output.generation = generation;
    outputPhase[id] = std::fmod(outputPhase[id] + frames * (6.283185307179586 * 5.0 / 48000.0), 6.283185307179586);
    PianoEffects::Values settings{};
    for (size_t i = 0; i < settings.size(); ++i) settings[i] = effects[i].load();
    constexpr unsigned block = 256;
    float piano[block * 2];
    for (unsigned offset = 0; offset < frames; offset += block) {
        const unsigned samples = std::min(block, frames - offset);
        const float glideDecay = glideSeconds > 0 ? std::exp(-4.6f * samples / (48000 * glideSeconds)) : 0;
        for (int i = 0; i < output.bank->voiceNum; ++i) {
            auto& voice = output.bank->voices[i];
            if (voice.playingPreset < 0 || output.glide[i] == 0) continue;
            const float next = output.glide[i] * glideDecay;
            const float semitones = std::abs(next) < .01f ? 0.0f : output.glide[i];
            tsf_voice_calcpitchratio(&voice, std::clamp(bend[voice.playingChannel >= PlaybackFirst], -2.0f, 2.0f) + semitones, 48000);
            output.glide[i] = semitones == 0 ? 0 : next;
        }
        tsf_render_float(output.bank, piano, static_cast<int>(samples), 0);
        if (offset == 0) for (unsigned i = 0; i < tapCount; ++i)
            tsf_channel_note_off(output.bank, shortTaps[i].channel, shortTaps[i].key);
        output.fx.mix(stereo + 2 * offset, piano, samples, settings);
    }
}
