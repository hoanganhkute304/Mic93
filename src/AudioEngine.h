#pragma once

#include "../libs/miniaudio.h"
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <filesystem>
#include <windows.h>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <array>
#include "PianoSampler.h"

struct AudioEndpoint {
    std::string name;
    ma_device_id id{};
    bool isDefault = false;
    std::string windowsId;
    std::string adapterName;
};

enum class MemeState { EMPTY, ASSIGNED, PLAYING };

// Cường độ hiệu ứng của một phím nhạc: 0 = tắt, 1.0 = 100%, tối đa 3.0 = 300%
struct SlotFxAmounts {
    float phone = 0.0f;    // Phone  (điện thoại áp sát mic)
    float radio = 0.0f;    // Radio  (loa phát thanh / bộ đàm)
    float noisy = 0.0f;    // Noisy  (nhiễu sóng)
    float deep = 0.0f;     // Deep   (trầm, nghe từ xa)
    float robot = 0.0f;    // Robot  (giọng người máy)
    float bass = 0.0f;     // Bass   (tăng trầm)
    float distort = 0.0f;  // Distort (méo tiếng / earrape)
    float crush = 0.0f;    // 8-Bit  (giảm bit kiểu game cổ)
    float tremolo = 0.0f;
    float echo = 0.0f;
    float flanger = 0.0f;
    float gate = 0.0f;
};

// Trạng thái hiệu ứng âm thanh riêng cho từng phím nhạc.
struct SlotDspState {
    float phoneHp1Y = 0.0f, phoneHp1X = 0.0f;
    float phoneHp2Y = 0.0f, phoneHp2X = 0.0f;
    float phoneLp1Y = 0.0f, phoneLp2Y = 0.0f;

    float radioHpY = 0.0f, radioHpX = 0.0f;
    float radioLpY = 0.0f, radioPhase = 0.0f;

    float noiseLp = 0.0f;

    // Bộ lọc Deep (nghe trầm/xa đều đặn, không bị dập dập như sóng nước)
    float deepLp1Y = 0.0f, deepLp2Y = 0.0f;

    // Bass: 2 tầng lọc thông thấp ~150Hz
    float bassLp1 = 0.0f, bassLp2 = 0.0f;

    // 8-Bit: giữ mẫu + lượng tử hóa
    int crushCounter = 0;
    float crushHeld = 0.0f;

    // Robot: pha của sóng mang điều chế vòng (ring modulation)
    float robotPhase = 0.0f;
    float tremoloPhase = 0.0f;
    float flangerPhase = 0.0f;
    float gateEnvelope = 0.0f;
    float gateGain = 0.0f;
    std::array<float, 512> flangerDelay{};
    size_t flangerCursor = 0;
    std::vector<float> echoDelay;
    size_t echoCursor = 0;

    void enableEcho(bool enabled) {
        if (enabled == !echoDelay.empty()) return;
        echoCursor = 0;
        if (enabled) echoDelay.resize(14400); // 300 ms at 48 kHz.
        else std::vector<float>().swap(echoDelay);
    }

    void reset() {
        phoneHp1Y = phoneHp1X = phoneHp2Y = phoneHp2X = phoneLp1Y = phoneLp2Y = 0.0f;
        radioHpY = radioHpX = radioLpY = radioPhase = 0.0f;
        noiseLp = 0.0f;
        deepLp1Y = deepLp2Y = 0.0f;
        bassLp1 = bassLp2 = 0.0f;
        crushCounter = 0;
        crushHeld = 0.0f;
        robotPhase = 0.0f;
        tremoloPhase = flangerPhase = gateEnvelope = gateGain = 0.0f;
        flangerDelay.fill(0.0f);
        flangerCursor = 0;
        std::fill(echoDelay.begin(), echoDelay.end(), 0.0f);
        echoCursor = 0;
    }

    // Với mỗi hiệu ứng: <=100% là trộn giữa âm gốc và âm đã xử lý, >100% là hiệu ứng nặng/mạnh hơn.
    float process(float sample, const SlotFxAmounts& fx) {
        const float EPS = 0.001f;
        if (fx.phone <= EPS && fx.radio <= EPS && fx.noisy <= EPS && fx.deep <= EPS &&
            fx.robot <= EPS && fx.bass <= EPS && fx.distort <= EPS && fx.crush <= EPS &&
            fx.tremolo <= EPS && fx.echo <= EPS && fx.flanger <= EPS && fx.gate <= EPS) {
            return sample;
        }

        // 0. 8-BIT
        if (fx.crush > EPS) {
            float crushPower = fx.crush * 1.0f;
            float wet = std::min(crushPower, 1.0f);
            float dry = sample;
            if (crushCounter <= 0) {
                float levels = std::max(2.0f, std::exp2(5.0f - 0.45f * (crushPower - 1.0f)));
                float driven = std::clamp(sample * (1.15f + 0.12f * crushPower), -1.0f, 1.0f);
                crushHeld = std::floor(driven * levels + 0.5f) / levels;
                crushCounter = std::min(160, 10 + (int)((crushPower - 1.0f) * 4.5f));
            }
            crushCounter--;
            sample = std::clamp(dry * (1.0f - wet) + crushHeld * wet, -1.0f, 1.0f);
        }

        // 0b. BASS
        if (fx.bass > EPS) {
            const float BASS_GAIN = 6.6f;
            bassLp1 += 0.0195f * (sample - bassLp1);
            bassLp2 += 0.0195f * (bassLp1 - bassLp2);
            float boosted = sample + bassLp2 * (BASS_GAIN * fx.bass);
            sample = std::tanh(boosted);
        }

        // 0c. ROBOT
        if (fx.robot > EPS) {
            float wet = std::min(fx.robot, 1.0f);
            float boost = std::max(fx.robot, 1.0f);
            float dry = sample;
            float freq = 70.0f + 55.0f * (boost - 1.0f);
            robotPhase += 6.2831853f * freq / 48000.0f;
            if (robotPhase > 6.2831853f) robotPhase -= 6.2831853f;
            float wetSig = std::clamp(sample * std::sin(robotPhase) * 1.7f, -1.0f, 1.0f);
            sample = dry * (1.0f - wet) + wetSig * wet;
        }

        // 1. PHONE
        if (fx.phone > EPS) {
            float wet = std::min(fx.phone, 1.0f);
            float boost = std::max(fx.phone, 1.0f);
            float dry = sample;

            phoneHp1Y = 0.82f * (phoneHp1Y + sample - phoneHp1X);
            phoneHp1X = sample;
            phoneHp2Y = 0.82f * (phoneHp2Y + phoneHp1Y - phoneHp2X);
            phoneHp2X = phoneHp1Y;

            phoneLp1Y += 0.28f * (phoneHp2Y - phoneLp1Y);
            phoneLp2Y += 0.28f * (phoneLp1Y - phoneLp2Y);

            float driven = phoneLp2Y * 7.5f * boost;
            if (driven > 0.0f) {
                driven = std::tanh(driven * 1.4f);
            }
            else {
                driven = std::tanh(driven * 0.9f) * 0.85f;
            }
            float wetSig = std::clamp(driven * 0.95f, -0.9f, 0.9f);
            sample = dry * (1.0f - wet) + wetSig * wet;
        }

        // 2. RADIO
        if (fx.radio > EPS) {
            float wet = std::min(fx.radio, 1.0f);
            float boost = std::max(fx.radio, 1.0f);
            float dry = sample;

            radioHpY = 0.78f * (radioHpY + sample - radioHpX);
            radioHpX = sample;
            radioLpY += 0.35f * (radioHpY - radioLpY);

            radioPhase += 6.2831853f * 32.0f / 48000.0f;
            if (radioPhase > 6.2831853f) radioPhase -= 6.2831853f;
            float amMod = 1.0f + 0.12f * std::sin(radioPhase);

            float hardClip = std::clamp(radioLpY * 9.0f * amMod * boost, -0.55f, 0.55f);
            float wetSig = hardClip * 1.65f;
            sample = dry * (1.0f - wet) + wetSig * wet;
        }

        // 3. DEEP
        if (fx.deep > EPS) {
            float wet = std::min(fx.deep, 1.0f);
            float boost = std::max(fx.deep, 1.0f);
            float dry = sample;

            const float coeff = 0.036f / (1.0f + (boost - 1.0f) * 0.5f);
            deepLp1Y += coeff * (sample - deepLp1Y);
            deepLp2Y += coeff * (deepLp1Y - deepLp2Y);
            float wetSig = std::tanh(deepLp2Y * 7.0f * (1.0f + 0.25f * (boost - 1.0f)));
            sample = dry * (1.0f - wet) + wetSig * wet;
        }

        // 4. NOISY
        if (fx.noisy > EPS) {
            float wet = std::min(fx.noisy, 1.0f);
            float boost = std::max(fx.noisy, 1.0f);
            float absSig = std::abs(sample);
            if (absSig > 0.003f) {
                float dry = sample;
                float driven = std::clamp(sample * 3.2f * boost, -0.75f, 0.75f);
                float harsh = (driven > 0.0f) ? std::pow(driven, 0.85f) : -std::pow(-driven, 0.85f);

                float rawNoise = ((float)rand() / (float)RAND_MAX) * 2.0f - 1.0f;
                noiseLp += 0.35f * (rawNoise - noiseLp);

                float modScale = std::min(1.0f, absSig * 2.8f);
                float hiss = noiseLp * 0.20f * modScale * boost;
                float crackle = (std::abs(rawNoise) > 0.80f) ? (rawNoise * 0.42f * modScale * boost) : 0.0f;

                float wetSig = harsh * 0.75f + hiss + crackle;
                sample = dry * (1.0f - wet) + wetSig * wet;
            }
        }

        // 5. DISTORT
        if (fx.distort > EPS) {
            float wet = std::min(fx.distort, 1.0f);
            float boost = std::max(fx.distort, 1.0f);
            float dry = sample;
            float drive = 5.0f + 9.0f * (boost - 1.0f);
            float wetSig = std::clamp(sample * drive, -1.0f, 1.0f) * 0.75f;
            sample = dry * (1.0f - wet) + wetSig * wet;
        }

        constexpr float twoPi = 6.2831853f;
        if (fx.tremolo > EPS) {
            const float strength = std::min(fx.tremolo, 1.0f);
            const float rateHz = 5.0f + 4.0f * std::max(0.0f, fx.tremolo - 1.0f);
            tremoloPhase += twoPi * rateHz / 48000.0f;
            if (tremoloPhase >= twoPi) tremoloPhase -= twoPi;
            sample *= 1.0f - strength * (0.5f + 0.5f * std::sin(tremoloPhase));
        }
        if (fx.flanger > EPS) {
            const float strength = std::min(fx.flanger, 1.0f);
            const float boost = std::max(0.0f, fx.flanger - 1.0f);
            flangerPhase += twoPi * (0.28f + 0.2f * boost) / 48000.0f;
            if (flangerPhase >= twoPi) flangerPhase -= twoPi;
            const float delay = 145.0f + (112.0f + 5.0f * boost) * std::sin(flangerPhase);
            const auto delayFrames = static_cast<size_t>(delay);
            const size_t mask = flangerDelay.size() - 1;
            const float delayedA = flangerDelay[(flangerCursor - delayFrames) & mask];
            const float delayedB = flangerDelay[(flangerCursor - delayFrames - 1) & mask];
            const float delayed = delayedA + (delay - static_cast<float>(delayFrames)) * (delayedB - delayedA);
            flangerDelay[flangerCursor] = sample + delayed * (0.22f + 0.1f * boost) * strength;
            flangerCursor = (flangerCursor + 1) & mask;
            sample = sample * (1.0f - 0.30f * strength) + delayed * 0.5f * strength;
        }
        if (fx.echo > EPS && !echoDelay.empty()) {
            const float strength = std::min(fx.echo, 1.0f);
            const float feedback = 0.32f + 0.17f * std::max(0.0f, fx.echo - 1.0f);
            const float delayed = echoDelay[echoCursor];
            echoDelay[echoCursor] = sample + delayed * feedback;
            if (++echoCursor == echoDelay.size()) echoCursor = 0;
            sample = sample * (1.0f - 0.25f * strength) + delayed * 0.55f * strength;
        }
        if (fx.gate > EPS) {
            const float strength = std::min(fx.gate, 1.0f);
            const float threshold = 0.06f + 0.09f * std::max(0.0f, fx.gate - 1.0f);
            const float magnitude = std::abs(sample);
            gateEnvelope += (magnitude - gateEnvelope) * (magnitude > gateEnvelope ? 0.03f : 0.001f);
            const float target = gateEnvelope >= threshold ? 1.0f : 0.0f;
            gateGain += (target - gateGain) * (target > gateGain ? 0.04f : 0.004f);
            sample *= 1.0f - strength * (1.0f - gateGain);
        }
        return std::clamp(sample, -1.0f, 1.0f);
    }
};

struct MemeSlot {
    std::string displayName;
    std::string filePath;
    // Lưu mẫu dạng int16 (96KB/giây thay vì 192KB/giây của float) -> giảm một nửa RAM
    std::vector<int16_t> samples;
    bool loaded = false;          // đã nạp đầy đủ đoạn cần phát
    bool loading = false;         // đang giải mã ở luồng nền
    bool pendingPlay = false;     // phát ngay khi giải mã xong
    ULONGLONG lastUsedTick = 0;   // lần cuối phát / nạp (để giải phóng khi lâu không dùng)
    float volume = 1.0f;
    UINT hotkey = 0;
    MemeState state = MemeState::EMPTY;

    float startTime = 0.0f;
    float endTime = 0.0f;
    float totalDuration = 0.0f;

    // Hiệu ứng cho phím nhạc này: cường độ 0.0 (tắt) -> 3.0 (300%).
    float fxPhone = 0.0f;      // Phone (Điện thoại áp sát mic)
    float fxMegaphone = 0.0f;  // Radio (Loa phát thanh)
    float fxStatic = 0.0f;     // Noisy (Nhiễu sóng)
    float fxUnderwater = 0.0f; // Deep (Âm thanh trầm / nghe từ xa)
    float fxRobotSlot = 0.0f;  // Robot (Giọng người máy)
    float fxBass = 0.0f;       // Bass (Tăng trầm)
    float fxDistort = 0.0f;    // Distort (Méo tiếng)
    float fxCrush = 0.0f;      // 8-Bit
    float fxTremolo = 0.0f;
    float fxEcho = 0.0f;
    float fxFlanger = 0.0f;
    float fxGate = 0.0f;

    SlotFxAmounts fxAmounts() const {
        SlotFxAmounts a;
        a.phone = fxPhone; a.radio = fxMegaphone; a.noisy = fxStatic; a.deep = fxUnderwater;
        a.robot = fxRobotSlot; a.bass = fxBass; a.distort = fxDistort; a.crush = fxCrush;
        a.tremolo = fxTremolo; a.echo = fxEcho; a.flanger = fxFlanger; a.gate = fxGate;
        return a;
    }

    SlotDspState dspLine;
    SlotDspState dspMon;

    size_t positionLine = 0;
    size_t positionMonitor = 0;
    bool djPaused = false;
    bool djLoopEnabled = false;
    float djGain = 1.0f;
    size_t djLoopStart = 0, djLoopEnd = 0;
    size_t stopFadeRemainingLine = 0;
    size_t stopFadeRemainingMonitor = 0;
    size_t rewindRemainingLine = 0;
    size_t rewindRemainingMonitor = 0;
    double sourceFractionLine = 0.0;
    double sourceFractionMonitor = 0.0;
    bool playingLine = false;
    bool playingMonitor = false;
};

struct DjSnapshot {
    static constexpr size_t WAVEFORM_BARS = 64;
    bool valid = false, playing = false, paused = false, loading = false;
    bool loopEnabled = false;
    float position = 0, duration = 0, loadedDuration = 0, loopStart = 0, loopEnd = 0;
    float waveStart = 0.0f, waveDuration = 0.0f;
    std::array<float, WAVEFORM_BARS> waveform{};
};

// Fixed-size procedural instrument: each device owns an independent timeline.
// No sample library, heap allocation, or UI locks are used while rendering.
struct PianoSynthState {
    static constexpr int TONE_COUNT = 22;
    static constexpr int AXEL_F_LEAD = 20;
    static constexpr int FUNK_SYNTH = 21;
    static constexpr int FIRST_MIDI = 0;
    static constexpr int LAST_MIDI = 127;
    static constexpr int NOTE_COUNT = LAST_MIDI - FIRST_MIDI + 1;
    static constexpr float SAMPLE_RATE = 48000.0f;

    struct Voice {
        double phase = 0.0;
        double funkLayerPhase = 0.0;
        float envelope = 0.0f;
        float brightness = 0.0f;
        float attackStep = 0.0f;
        int attackRemaining = 0;
        uint32_t command = 0;
        bool held = false;
    };
    Voice voices[NOTE_COUNT]{};
    double phaseStep[NOTE_COUNT]{};
    float naturalDecay[NOTE_COUNT]{};
    uint32_t resetGeneration = 0;
    double modulationPhase = 0;
    double axelChorusPhase = 0;

    static bool hasFmOperators(int tone) { return tone == AXEL_F_LEAD || tone == FUNK_SYNTH; }
    float axelDelay[4096]{};
    unsigned axelWrite = 0;
    float axelRoom = 0;

    PianoSynthState() {
        for (int i = 0; i < NOTE_COUNT; ++i) {
            const double frequency = 440.0 * std::exp2((FIRST_MIDI + i - 69) / 12.0);
            phaseStep[i] = 6.283185307179586 * frequency / SAMPLE_RATE;
            const float registerPosition = std::clamp((FIRST_MIDI + i - 36) / 59.0f, 0.0f, 1.0f);
            const float decaySeconds = 3.2f - 1.8f * registerPosition;
            naturalDecay[i] = std::exp(-1.0f / (SAMPLE_RATE * decaySeconds));
        }
    }

    void reset() {
        for (auto& voice : voices) voice = Voice{};
        modulationPhase = 0;
        axelChorusPhase = 0;
        std::fill(std::begin(axelDelay), std::end(axelDelay), 0.0f);
        axelWrite = 0; axelRoom = 0;
    }

    // The low command bit is the held gate; upper bits count distinct strikes.
    // This helper is independent of ma_device for deterministic DSP tests.
    void render(float* stereo, uint32_t frames, const uint32_t* commands, float gain, int toneIndex = 0,
        float pitchBend = 0, float modulation = 0, float carrier = 1, float modulator = 1,
        const float* dynamics = nullptr) {
        gain = std::isfinite(gain) ? std::clamp(gain, 0.0f, 3.0f) : 0.0f;
        struct Tone { int attack; float decay, release, brightness, sustain; float h[5]; };
        static constexpr Tone tones[TONE_COUNT] = {
            {192,1,.20f,1,0,{.72f,.20f,.11f,.05f,.025f}}, // Piano: natural tail after release
            {144,1.5f,.065f,.6f,0,{.68f,.29f,.16f,.09f,.04f}}, // Pop
            {240,.7f,.08f,.2f,.55f,{.5f,-.25f,.166f,-.125f,.1f}}, // DJ
            {96,1.3f,.10f,.8f,0,{.75f,.16f,.06f,.02f,.01f}}, // Electric
            {288,1.8f,.06f,1.8f,0,{.8f,.09f,.03f,.01f,0}}, // Lo-Fi
            {480,.1f,.08f,0,.85f,{.55f,.28f,.16f,.1f,.06f}}, // Organ
            {2400,.15f,.24f,.15f,.7f,{.6f,.22f,.14f,.08f,.05f}}, // Strings
            {48,5,.035f,3,0,{.8f,-.12f,.09f,-.04f,.025f}}, // Pluck
            {192,1.1f,.08f,2,0,{.9f,.13f,.04f,0,0}}, // Bass
            {48,2.4f,.18f,.5f,0,{.7f,.06f,.03f,0,0}}, // Bell
            {336,.3f,.15f,.1f,.65f,{.62f,0,.28f,0,.16f}}, // Synth
            {240,.65f,.18f,.8f,.35f,{.70f,.20f,.10f,.05f,.02f}}, // 80s FM lead
            {240,.8f,.26f,1.0f,0,{.76f,.20f,.12f,.06f,.025f}}, // Grand Piano
            {120,1.25f,.16f,1.25f,0,{.72f,.24f,.14f,.08f,.035f}}, // Upright Piano
            {120,1.05f,.18f,.65f,0,{.78f,.16f,.09f,.035f,.015f}}, // Digital Piano
            {100,.8f,.15f,.5f,.25f,{.65f,.25f,.13f,.06f,.02f}}, // Keyboard
            {260,.25f,.18f,.25f,.7f,{.64f,.27f,.15f,.08f,.04f}}, // Synthesizer
            {140,.85f,.15f,.55f,.2f,{.70f,.18f,.12f,.06f,.025f}}, // MIDI Keyboard tone
            {960,.02f,.22f,0,.9f,{.60f,.30f,.16f,.10f,.06f}}, // Pipe Organ
            {24,3.4f,.065f,2.4f,0,{.65f,.30f,.18f,.11f,.07f}}, // Harpsichord
            {240,1,.10f,0,.75f,{.65f,.32f,.21f,.16f,.13f}}, // Axel F Lead
            {96,1,.075f,0,.68f,{}} // Funk Synth
        };
        toneIndex = std::clamp(toneIndex, 0, TONE_COUNT - 1);
        const Tone& tone = tones[toneIndex];
        const bool axel = hasFmOperators(toneIndex);
        const bool funk = toneIndex == FUNK_SYNTH;
        const double bentRate = std::exp2(pitchBend / 12.0);
        int active[NOTE_COUNT];
        int activeCount = 0;
        for (int i = 0; i < NOTE_COUNT; ++i) {
            auto& voice = voices[i];
            const uint32_t command = commands[i];
            if ((voice.command & ~1u) != (command & ~1u)) {
                if (voice.envelope < 0.00001f) {
                    voice.phase = 0.0;
                    voice.funkLayerPhase = 0.0;
                }
                // Ramp from the existing tail on a fast retrigger, avoiding an
                // abrupt envelope reset while the previous strike is audible.
                voice.attackRemaining = tone.attack;
                voice.attackStep = (1.0f - voice.envelope) / static_cast<float>(tone.attack);
                voice.brightness = 1.0f;
            }
            voice.command = command;
            voice.held = (command & 1u) != 0;
            // A quick tap can arrive as a strike and release in the same block.
            if (!voice.held && !axel) voice.attackRemaining = 0;
            if (voice.envelope > 0.00001f || voice.attackRemaining > 0) {
                if (!axel || activeCount < 16) active[activeCount++] = i;
                else { voice.envelope = 0; voice.attackRemaining = 0; }
            }
        }
        if (activeCount == 0) return;
        const float releaseDecay = std::exp((axel ? -4.60517f : -1.0f) / (SAMPLE_RATE * tone.release));
        const float brightnessDecay = axel ? std::exp(-1.0f / (SAMPLE_RATE * .035f)) : std::pow(.999971f, tone.brightness);
        float decay[NOTE_COUNT];
        for (int i = 0; i < NOTE_COUNT; ++i) decay[i] = std::pow(naturalDecay[i], tone.decay);
        for (uint32_t frame = 0; frame < frames; ++frame) {
            const double pitchRate = bentRate * (1.0 + .016 * modulation * std::sin(modulationPhase));
            float mixed = 0.0f;
            for (int n = 0; n < activeCount; ++n) {
                const int i = active[n];
                auto& voice = voices[i];
                if (voice.attackRemaining > 0) {
                    voice.envelope += voice.attackStep;
                    --voice.attackRemaining;
                }
                else if (voice.held && axel) {
                    const float decaySeconds = funk ? .12f : .20f;
                    voice.envelope = std::max(tone.sustain, voice.envelope - (1.0f - tone.sustain) / (SAMPLE_RATE * decaySeconds));
                }
                else if (voice.held) voice.envelope = std::max(tone.sustain, voice.envelope * decay[i]);
                else voice.envelope *= releaseDecay;
                if (voice.envelope < 0.00001f) {
                    voice.envelope = 0.0f;
                    continue;
                }
                voice.brightness *= brightnessDecay;
                const float fundamental = static_cast<float>(std::sin(voice.phase));
                const float twiceCos = 2.0f * static_cast<float>(std::cos(voice.phase));
                const float second = fundamental * twiceCos;
                const float third = second * twiceCos - fundamental;
                const float fourth = third * twiceCos - second;
                const float fifth = fourth * twiceCos - third;
                const float b = voice.brightness;
                float sound = tone.h[0] * fundamental + tone.h[1] * b * second + tone.h[2] * b * b * third
                    + tone.h[3] * b * b * b * fourth + tone.h[4] * b * b * b * b * fifth;
                if (toneIndex == 2) sound = std::tanh(sound * 2.6f) * (.65f + .35f * static_cast<float>(std::sin(modulationPhase)));
                else if (toneIndex == 3) sound = .75f * static_cast<float>(std::sin(voice.phase + .9f * b * second)) + .2f * fundamental;
                else if (toneIndex == 4) sound = std::round(sound * 12.0f) / 12.0f;
                else if (toneIndex == 8) sound = .92f * fundamental + .16f * b * second;
                else if (toneIndex == 9) sound += .42f * b * static_cast<float>(std::sin(voice.phase * 7.0));
                else if (toneIndex == 11) sound = .75f * static_cast<float>(std::sin(voice.phase + (1.2f + .8f * b) * std::sin(voice.phase * 2.0))) + .25f * fundamental;
                else if (funk) {
                    // Pair a bright FM strike with a softer, slightly detuned octave layer.
                    const float lead = static_cast<float>(std::sin(voice.phase + modulator * (.62f + 1.8f * b) * second));
                    const double layer = voice.funkLayerPhase;
                    const float body = static_cast<float>(std::sin(layer + .6 * modulator * std::sin(2.0 * layer)));
                    sound = carrier * ((.69f + .32f * b) * lead + .23f * body + .13f * b * third);
                    voice.funkLayerPhase += phaseStep[i] * pitchRate * .50175;
                    if (voice.funkLayerPhase >= 6.283185307179586) voice.funkLayerPhase -= 6.283185307179586;
                }
                else if (axel) {
                    // More upper harmonics on the strike, then a rounder held tone.
                    const float saw = .64f * fundamental - .32f * second + .21f * third - .16f * fourth + .13f * fifth;
                    const float fm = static_cast<float>(std::sin(voice.phase + modulator * (.65f + 1.9f * b) * second));
                    sound = (.58f * saw + .42f * fm) * carrier * (1.0f + .45f * b);
                }
                mixed += sound * voice.envelope * (dynamics ? dynamics[i] : 1.0f);
                voice.phase += phaseStep[i] * pitchRate;
                if (voice.phase >= 6.283185307179586) voice.phase -= 6.283185307179586;
            }
            float sample = std::tanh(mixed * .22f);
            if (axel) {
                const double chorusOffset = 770.0 + 120.0 * std::sin(axelChorusPhase);
                const unsigned offset = static_cast<unsigned>(chorusOffset);
                const float fraction = static_cast<float>(chorusOffset - offset);
                const unsigned tap = (axelWrite + 4096u - offset) % 4096u;
                const float chorus = axelDelay[tap] * (1.0f - fraction) + axelDelay[(tap + 4095u) % 4096u] * fraction;
                axelChorusPhase += 6.283185307179586 * .8 / SAMPLE_RATE;
                if (axelChorusPhase >= 6.283185307179586) axelChorusPhase -= 6.283185307179586;
                axelRoom += .003f * (axelDelay[(axelWrite + 4096u - 3200u) % 4096u] - axelRoom);
                axelDelay[axelWrite] = sample + axelRoom * .3f;
                axelWrite = (axelWrite + 1u) % 4096u;
                sample = sample * .82f + chorus * .10f + axelRoom * .08f;
            }
            sample *= gain;
            stereo[frame * 2] += sample;
            stereo[frame * 2 + 1] += sample;
            modulationPhase += 6.283185307179586 * 5.0 / SAMPLE_RATE;
            if (modulationPhase >= 6.283185307179586) modulationPhase -= 6.283185307179586;
        }
    }
};
static_assert(sizeof(PianoSynthState) * 2 + (sizeof(std::atomic<uint32_t>) + sizeof(std::atomic<float>)) * PianoSynthState::NOTE_COUNT < 65536,
    "Piano voice state must stay below 64 KiB");

class AudioEngine {
public:
    static constexpr int SAMPLE_RATE = 48000;
    static constexpr int CHANNELS = 1;
    static constexpr int DEVICE_CHANNELS = 2;
    static constexpr int MAX_SLOTS = 99;
    static constexpr int FX_COUNT = 12;

private:
    friend struct AudioEngineMemoryTests;
    ma_device deviceLine{};
    std::unique_ptr<ma_device> deviceMonitor;
    std::atomic<bool> isRunning{ false };
    std::mutex mutex;
    MemeSlot slots[MAX_SLOTS];

    bool micEnabled = true;
    std::atomic<bool> micToLineEnabled{ false };
    std::atomic<bool> hearMeme{ true };
    std::atomic<bool> hearVoice{ false };
    bool autoCut = true;
    bool djProcessing = false;
    float masterVolume = 0.5f;
    std::atomic<float> micVolume{1.0f};
    float monitorVolume = 1.0f;
    std::string currentLanguage = "EN";
    std::string currentProfile = "Default";


    std::atomic<uint32_t> pianoCommands[PianoSynthState::NOTE_COUNT]{};
    std::atomic<float> pianoDynamics[PianoSynthState::NOTE_COUNT]{};
    std::atomic<uint32_t> pianoResetGeneration{ 0 };
    std::atomic<float> pianoVolume{ 1.0f };
    std::atomic<int> pianoTone{ 0 };
    std::atomic<float> pianoPitchBend{ 0 }, pianoModulation{ 0 };
    std::atomic<float> pianoCarrier{ 1 }, pianoModulator{ 1 };
    PianoSynthState pianoLine;
    PianoSynthState pianoMonitor;
    PianoSampler pianoSampler;
    void mixPiano(float* stereo, ma_uint32 frames, PianoSynthState& state, float gain);


    std::vector<float> micMonBuffer;
    size_t micMonWritePos = 0;
    size_t micMonReadPos = 0;
    std::mutex micMonMutex;

    std::atomic<unsigned> loadGen{ 0 };        // tăng mỗi lần đổi profile -> bỏ kết quả nạp cũ
    std::atomic<int> pendingLoads{ 0 };        // số luồng nền đang giải mã
    std::atomic<bool> ramSaver{ false };       // false = Bình thường, true = Tiết kiệm RAM

    bool loadAudioFile(const std::string& path, std::vector<int16_t>& out, size_t maxFrames = 0, float* outTotalSec = nullptr);
    void startPlayLocked(int slot);            // cần giữ mutex
    void requestLoad(int slot, bool playAfter); // cần giữ mutex
    void startProfilePreload(unsigned gen);
    void seekDjLocked(int slot, double samplePosition);
    void pauseDjLocked(int slot, bool stopEffect = true);
    void resumeDjLocked(int slot);
    int soundboardResumeSlot = -1;
    std::atomic<float> trackLinePeak{0.0f};
    std::atomic<float> trackMonitorPeak{0.0f};
    static void line_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount);
    static void monitor_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount);

public:
    std::atomic<float> micLevel{ 0.0f };

    explicit AudioEngine(const std::filesystem::path& installLanguagePath = {});
    ~AudioEngine();

    bool start(const ma_device_id* mic, const ma_device_id* line, const ma_device_id* monitor);
    bool switchMonitor(const ma_device_id* monitor);
    void stop();
    bool running() const { return isRunning.load(); }
    bool isLineOutput(const ma_device_id* id) const {
        return isRunning && id && deviceLine.playback.pID &&
            ma_device_id_equal(deviceLine.playback.pID, id);
    }
    bool isCaptureInput(const ma_device_id& id) const {
        return isRunning && ma_device_id_equal(&deviceLine.capture.id, &id);
    }
    bool monitorRunning() const { return deviceMonitor && ma_device_is_started(deviceMonitor.get()); }
    float musicLevel() const {
        const float line = running() ? trackLinePeak.load(std::memory_order_relaxed) : 0.0f;
        const float monitor = monitorRunning() ? trackMonitorPeak.load(std::memory_order_relaxed) : 0.0f;
        return std::max(line, monitor);
    }

    void setPianoNote(int midi, bool down, float dynamics = 1.0f);
    PianoSampler& samplePiano() { return pianoSampler; }
    void stopPianoNotes();
    void stopLivePianoNotes();
    void setPianoVolume(float volume);
    float getPianoVolume() const { return pianoVolume.load(std::memory_order_relaxed); }
    int getPianoTone() const { return pianoTone.load(std::memory_order_relaxed); }
    float getPianoPitchBend() const { return pianoPitchBend.load(std::memory_order_relaxed); }
    float getPianoModulation() const { return pianoModulation.load(std::memory_order_relaxed); }
    float getPianoOperator(int op) const { return (op == 0 ? pianoCarrier : pianoModulator).load(std::memory_order_relaxed); }
    void setPianoPitchBend(float value) { pianoPitchBend.store(std::clamp(value, -2.0f, 2.0f), std::memory_order_relaxed); }
    void setPianoModulation(float value) { pianoModulation.store(std::clamp(value, 0.0f, 1.0f), std::memory_order_relaxed); }
    void setPianoOperator(int op, float value) { (op == 0 ? pianoCarrier : pianoModulator).store(std::clamp(value, 0.0f, 2.0f), std::memory_order_relaxed); }
    void setPianoTone(int tone) { pianoTone.store(std::clamp(tone, 0, PianoSynthState::TONE_COUNT - 1), std::memory_order_relaxed); }


    std::string getLanguage() const { return currentLanguage; }
    void setLanguage(const std::string& language);

    std::string getProfileDir() const;
    std::vector<std::string> listProfiles();
    static constexpr size_t MAX_PROFILES = 5;
    void switchProfile(const std::string& profileName);
    bool createProfile(const std::string& profileName);
    bool removeProfile(const std::string& profileName);
    std::string getCurrentProfile() const { return currentProfile; }

    void setMicEnabled(bool v) { micEnabled = v; }
    void setMicToLineEnabled(bool v) { micToLineEnabled.store(v, std::memory_order_relaxed); }

    void setHearMeme(bool v) { hearMeme = v; }
    bool getHearMeme() const { return hearMeme; }
    void setHearVoice(bool v) { hearVoice = v; }
    bool getHearVoice() const { return hearVoice; }

    void setAutoCut(bool v) { autoCut = v; }
    bool getAutoCut() const { return autoCut; }

    void setMicVolume(float v) { micVolume.store(v, std::memory_order_relaxed); }
    float getMicVolume() const { return micVolume.load(std::memory_order_relaxed); }
    void setMonitorVolume(float v) { monitorVolume = std::isfinite(v) ? std::clamp(v, 0.0f, 5.0f) : 1.0f; }
    float getMonitorVolume() const { return monitorVolume; }
    void setMasterVolume(float v) { masterVolume = v; }
    float getMasterVolume() const { return masterVolume; }

    bool importSound(int slot, const std::string& originalPath, UINT customHotkey, const std::string& overrideName = "");
    bool loadSoundDirect(int slot, const std::string& filename);
    bool changeSound(int slot, const std::string& newPath, const std::string& overrideName = "");
    void swapSlots(int slotA, int slotB, UINT hotkeyA, UINT hotkeyB);
    void deleteSound(int slot, bool deletePhysicalFile);

    void saveSettings();
    void loadSettings();

    // Giữ sẵn đầu phát 3.5s; thu hồi đuôi file không phát sau 5s hoặc khi vượt ngân sách cache.
    void trimMemory();

    // Chế độ RAM: false = Bình thường (mặc định), true = Tiết kiệm RAM. Được lưu vào memes_data/ram_mode.txt
    void setRamSaver(bool v);
    bool getRamSaver() const { return ramSaver.load(); }
    void loadAllUnloaded();   // nạp lại mọi file đang bị thu gọn (khi chuyển về Bình thường)

    void toggleSound(int slot, bool djStop = false);
    void playSound(int slot);
    int latestPlayingSlot();
    DjSnapshot getDjSnapshot(int slot, bool showWaveform);
    void seekDj(int slot, float seconds);
    void seekDjRelative(int slot, float deltaSeconds);
    void setDjLoop(int slot, bool enabled, float start, float end);
    void pauseDj(int slot, bool stopEffect = true);
    void resumeDj(int slot);
    void togglePauseDj(int slot);
    void toggleSoundboardPause(int preferredSlot);
    bool isAnySoundPlaying();
    static constexpr float MAX_DJ_GAIN = 3.0f;
    void setDjGain(int slot, float gain);
    void setDjProcessing(bool enabled);
    void rewindSound(int slot, bool rewindEffect = true);
    void stopSound(int slot);
    void stopAllSounds(bool djStop = false);
    void setSoundVolume(int slot, float v, bool save = true);
    void setSoundHotkey(int slot, UINT hotkey, bool save = true);
    void setSoundName(int slot, const std::string& newName);
    void setSoundTrim(int slot, float startSec, float endSec);
    std::array<float, FX_COUNT> getSoundEffects(int slot);
    void setSoundEffects(int slot, const std::array<float, FX_COUNT>& amounts, bool save = true);
    void setSoundEffects(int slot, float phone, float mega, float stat, float deep, float robot, float bass, float distort, float crush, bool save = true);

    const MemeSlot& getSlot(int slot) const { return slots[slot]; }

    static void resetAudioContext();
    static bool listDevices(std::vector<AudioEndpoint>& inputs, std::vector<AudioEndpoint>& outputs,
        std::vector<AudioEndpoint>& inactiveOutputs);
};
