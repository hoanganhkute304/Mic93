#define NOMINMAX
#if defined(_MSC_VER)
#pragma warning(disable: 4244 4267)
#endif

#define MINIAUDIO_IMPLEMENTATION
#include "../libs/miniaudio.h"
#include "AudioEngine.h"
#include <fstream>
#include <iostream>
#include <algorithm>
#include <sstream>
#include <cmath>
#include <thread>
#include <cwctype>
#include <cctype>
#include <cstdlib>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

static std::wstring UTF8ToWide(const std::string& str) {
    if (str.empty()) return L"";
    int size_needed = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), NULL, 0);
    std::wstring wstrTo(size_needed, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), &wstrTo[0], size_needed);
    return wstrTo;
}

static std::string WideToUTF8(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.size(), NULL, 0, NULL, NULL);
    std::string strTo(size_needed, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.size(), &strTo[0], size_needed, NULL, NULL);
    return strTo;
}

// BỘ XỬ LÝ HÒA TRỘN TẤT CẢ HIỆU ỨNG MICRO
static ma_context g_audioContext;
static bool g_contextInitialized = false;

static bool EnsureAudioContext() {
    if (!g_contextInitialized) {
        if (ma_context_init(nullptr, 0, nullptr, &g_audioContext) == MA_SUCCESS) {
            g_contextInitialized = true;
        }
    }
    return g_contextInitialized;
}

void AudioEngine::resetAudioContext() {
    if (g_contextInitialized) {
        ma_context_uninit(&g_audioContext);
        g_contextInitialized = false;
    }
    EnsureAudioContext();
}

static const size_t kMaxSampleFrames = (size_t)AudioEngine::SAMPLE_RATE * 600;
static const float kInstantHeadSeconds = 3.5f;
static const size_t kIdleAudioCacheBytes = 32u * 1024u * 1024u;
static const ULONGLONG kIdleTailMilliseconds = 5000;
static constexpr size_t kDjStopFadeFrames = AudioEngine::SAMPLE_RATE * 6 / 10;

static float ClampFxAmount(float amount) {
    return std::isfinite(amount) ? std::clamp(amount, 0.0f, 3.0f) : 0.0f;
}

static float ReadFxAmount(const std::string& text) {
    return ClampFxAmount(std::strtof(text.c_str(), nullptr));
}

static void SetExtendedFx(MemeSlot& slot, float tremolo, float echo, float flanger, float gate) {
    slot.fxTremolo = ClampFxAmount(tremolo);
    slot.fxEcho = ClampFxAmount(echo);
    slot.fxFlanger = ClampFxAmount(flanger);
    slot.fxGate = ClampFxAmount(gate);
    slot.dspLine.enableEcho(slot.fxEcho > 0.001f);
    slot.dspMon.enableEcho(slot.fxEcho > 0.001f);
}

static size_t InstantPreviewFrames(float startSec, float endSec) {
    const double start = std::isfinite(startSec) ? std::max(0.0, static_cast<double>(startSec)) : 0.0;
    double seconds = start + kInstantHeadSeconds;
    if (std::isfinite(endSec) && endSec > start) seconds = std::min(seconds, static_cast<double>(endSec) + .5);
    seconds = std::clamp(seconds, 2.0, 600.0);
    return static_cast<size_t>(std::ceil(seconds * AudioEngine::SAMPLE_RATE));
}

static size_t RequiredPlaybackFrames(float endSec, float totalSec) {
    double seconds = std::isfinite(totalSec) && totalSec > 0 ? totalSec : 600.0;
    if (std::isfinite(endSec) && endSec > 0) seconds = std::min(seconds, static_cast<double>(endSec));
    return static_cast<size_t>(std::ceil(std::clamp(seconds, 0.0, 600.0) * AudioEngine::SAMPLE_RATE));
}

static bool CoversPlaybackEnd(size_t frames, float endSec, float totalSec) {
    return frames + 1 >= RequiredPlaybackFrames(endSec, totalSec);
}

static bool IsVideoExtension(const std::wstring& extLower) {
    return extLower == L".mp4" || extLower == L".mkv" || extLower == L".mov" ||
        extLower == L".avi" || extLower == L".webm";
}

static bool WriteMp3File(const std::filesystem::path& path, const std::vector<int16_t>& samples) {
    if (samples.empty() || FAILED(MFStartup(MF_VERSION))) return false;
    IMFMediaType* outputType = nullptr;
    IMFMediaType* inputType = nullptr;
    IMFSinkWriter* writer = nullptr;
    IMFSample* sample = nullptr;
    IMFMediaBuffer* buffer = nullptr;
    bool success = false;
    DWORD stream = 0;

    HRESULT hr = MFCreateMediaType(&outputType);
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, AudioEngine::CHANNELS);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, AudioEngine::SAMPLE_RATE);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
    if (SUCCEEDED(hr)) hr = outputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 1);
    if (SUCCEEDED(hr)) hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer);
    if (SUCCEEDED(hr)) hr = writer->AddStream(outputType, &stream);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&inputType);
    if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    if (SUCCEEDED(hr)) hr = inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, AudioEngine::CHANNELS);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, AudioEngine::SAMPLE_RATE);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, AudioEngine::CHANNELS * 2);
    if (SUCCEEDED(hr)) hr = inputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, AudioEngine::SAMPLE_RATE * AudioEngine::CHANNELS * 2);
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(stream, inputType, nullptr);
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();
    const DWORD byteCount = static_cast<DWORD>(samples.size() * sizeof(int16_t));
    if (SUCCEEDED(hr)) hr = MFCreateMemoryBuffer(byteCount, &buffer);
    BYTE* audio = nullptr;
    if (SUCCEEDED(hr)) hr = buffer->Lock(&audio, nullptr, nullptr);
    if (SUCCEEDED(hr)) {
        memcpy(audio, samples.data(), byteCount);
        buffer->Unlock();
        hr = buffer->SetCurrentLength(byteCount);
    }
    if (SUCCEEDED(hr)) hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer);
    if (SUCCEEDED(hr)) hr = sample->SetSampleTime(0);
    if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(static_cast<LONGLONG>(samples.size()) * 10000000 / AudioEngine::SAMPLE_RATE);
    if (SUCCEEDED(hr)) hr = writer->WriteSample(stream, sample);
    if (SUCCEEDED(hr)) hr = writer->Finalize();
    success = SUCCEEDED(hr);

    if (buffer) buffer->Release();
    if (sample) sample->Release();
    if (inputType) inputType->Release();
    if (outputType) outputType->Release();
    if (writer) writer->Release();
    MFShutdown();
    if (!success) { std::error_code ec; std::filesystem::remove(path, ec); }
    return success;
}

static bool ExtractAudioFromVideo(const std::string& path, std::vector<int16_t>& out, size_t maxFrames = 0, float* outTotalSec = nullptr) {
    std::wstring wpath = UTF8ToWide(path);
    if (outTotalSec) *outTotalSec = 0.0f;

    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) return false;

    IMFSourceReader* pReader = nullptr;
    hr = MFCreateSourceReaderFromURL(wpath.c_str(), NULL, &pReader);
    if (FAILED(hr) || !pReader) {
        MFShutdown();
        return false;
    }

    pReader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    pReader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);

    IMFMediaType* pPartialType = nullptr;
    MFCreateMediaType(&pPartialType);
    pPartialType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    pPartialType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pPartialType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, AudioEngine::CHANNELS);
    pPartialType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, AudioEngine::SAMPLE_RATE);
    pPartialType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    pPartialType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, AudioEngine::CHANNELS * 2);
    pPartialType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, AudioEngine::SAMPLE_RATE * AudioEngine::CHANNELS * 2);

    hr = pReader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, pPartialType);
    pPartialType->Release();

    if (FAILED(hr)) {
        pReader->Release();
        MFShutdown();
        return false;
    }

    size_t limit = (maxFrames > 0 && maxFrames < kMaxSampleFrames) ? maxFrames : kMaxSampleFrames;
    out.clear();
    {
        bool durationKnown = false;
        PROPVARIANT pv; PropVariantInit(&pv);
        if (SUCCEEDED(pReader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &pv)) && pv.vt == VT_UI8) {
            double secs = (double)pv.uhVal.QuadPart / 10000000.0;
            durationKnown = std::isfinite(secs) && secs > 0.0;
            if (durationKnown) {
                if (outTotalSec) *outTotalSec = (float)secs;
                const size_t est = static_cast<size_t>(std::min(secs, 600.0) * AudioEngine::SAMPLE_RATE);
                out.reserve(std::min(est, limit));
            }
        }
        PropVariantClear(&pv);
        // A preview cannot safely describe the duration of an unknown-length
        // source. Decode to EOF (within the existing ten-minute safety cap).
        if (!durationKnown) limit = kMaxSampleFrames;
    }
    while (out.size() < limit) {
        DWORD streamIndex, flags;
        LONGLONG llTimeStamp;
        IMFSample* pSample = nullptr;

        hr = pReader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &streamIndex, &flags, &llTimeStamp, &pSample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
            if (pSample) pSample->Release();
            break;
        }

        if (pSample) {
            IMFMediaBuffer* pBuffer = nullptr;
            hr = pSample->ConvertToContiguousBuffer(&pBuffer);
            if (SUCCEEDED(hr) && pBuffer) {
                BYTE* pAudioData = nullptr;
                DWORD cbCurrentLength = 0;
                hr = pBuffer->Lock(&pAudioData, NULL, &cbCurrentLength);
                if (SUCCEEDED(hr) && pAudioData) {
                    size_t sampleCount = cbCurrentLength / sizeof(int16_t);
                    sampleCount = std::min(sampleCount, limit - out.size());
                    const int16_t* pcm = reinterpret_cast<const int16_t*>(pAudioData);
                    out.insert(out.end(), pcm, pcm + sampleCount);
                    pBuffer->Unlock();
                }
                pBuffer->Release();
            }
            pSample->Release();
        }
    }

    pReader->Release();
    MFShutdown();
    if (out.capacity() > out.size() + out.size() / 10) out.shrink_to_fit();
    if (outTotalSec && *outTotalSec <= 0.0f && !out.empty()) {
        *outTotalSec = (float)out.size() / (float)AudioEngine::SAMPLE_RATE;
    }
    return !out.empty();
}

static std::string NormalizeAppLanguage(std::string language);

AudioEngine::AudioEngine(const std::filesystem::path& installLanguagePath) {
    for (auto& command : pianoCommands) command.store(0, std::memory_order_relaxed);
    for (auto& dynamics : pianoDynamics) dynamics.store(1.0f, std::memory_order_relaxed);
    std::error_code ec;
    std::filesystem::create_directories("memes_data", ec);
    std::filesystem::create_directories("profiles", ec);
    micMonBuffer.resize(SAMPLE_RATE * DEVICE_CHANNELS, 0.0f);
    if (listProfiles().empty()) {
        createProfile("Default");
    }

    std::string startProf = "Default";
    std::ifstream inLast("memes_data/last_profile.txt");
    if (inLast.is_open()) {
        std::string savedName;
        std::getline(inLast, savedName);
        while (!savedName.empty() && (savedName.back() == '\r' || savedName.back() == '\n' || savedName.back() == ' ')) {
            savedName.pop_back();
        }
        if (!savedName.empty()) {
            startProf = savedName;
        }
        inLast.close();
    }

    {
        std::ifstream inMode("memes_data/ram_mode.txt");
        std::string m;
        // ===== SỬA: mặc định Tiết kiệm RAM nếu chưa có file cấu hình =====
        if (inMode.is_open() && std::getline(inMode, m)) {
            ramSaver.store(!m.empty() && m[0] == '1');
        }
        else {
            ramSaver.store(true);
        }
    }

    auto profiles = listProfiles();
    if (!profiles.empty()) {
        const auto active = std::find(profiles.begin(), profiles.end(), startProf);
        if (active != profiles.end()) std::rotate(profiles.begin(), active, active + 1);
        startProf = profiles.front();
        for (size_t i = MAX_PROFILES; i < profiles.size(); ++i) removeProfile(profiles[i]);
    }
    switchProfile(startProf);
    std::string language;
    std::ifstream savedLanguage("memes_data/language.txt");
    if (!(savedLanguage >> language)) {
        std::ifstream profileSettings(std::filesystem::path(UTF8ToWide(getProfileDir())) / "settings.dat");
        std::string line;
        while (std::getline(profileSettings, line)) {
            if (line.compare(0, 5, "LANG=") == 0) {
                language = line.substr(5);
                break;
            }
        }
        if (language.empty()) {
            std::ifstream installLanguage(installLanguagePath);
            installLanguage >> language;
        }
    }
    currentLanguage = NormalizeAppLanguage(language);
}

AudioEngine::~AudioEngine() {
    loadGen.fetch_add(1);
    stop();
    for (int i = 0; i < 300 && pendingLoads.load() > 0; i++) Sleep(10);
}

static std::string NormalizeAppLanguage(std::string language) {
    language.erase(std::remove_if(language.begin(), language.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    }), language.end());
    for (char& c : language) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return language == "VI" ? "VI" : "EN";
}

void AudioEngine::setLanguage(const std::string& language) {
    const std::string normalized = NormalizeAppLanguage(language);
    if (currentLanguage == normalized) return;
    currentLanguage = normalized;
    std::ofstream("memes_data/language.txt") << currentLanguage << '\n';
}

void AudioEngine::setPianoNote(int midi, bool down, float dynamics) {
    if (midi < PianoSynthState::FIRST_MIDI || midi > PianoSynthState::LAST_MIDI) return;
    auto& command = pianoCommands[midi - PianoSynthState::FIRST_MIDI];
    if (down) pianoDynamics[midi - PianoSynthState::FIRST_MIDI].store(dynamics, std::memory_order_relaxed);
    uint32_t previous = command.load(std::memory_order_relaxed);
    for (;;) {
        if (((previous & 1u) != 0) == down) return;
        const uint32_t next = down ? ((previous + 2u) | 1u) : (previous & ~1u);
        if (command.compare_exchange_weak(previous, next, std::memory_order_release, std::memory_order_relaxed)) return;
    }
}

void AudioEngine::stopPianoNotes() {
    pianoSampler.resetChannels(true);
    stopLivePianoNotes();
}

void AudioEngine::stopLivePianoNotes() {
    pianoSampler.resetChannels(false);
    for (auto& command : pianoCommands) command.fetch_and(~1u, std::memory_order_relaxed);
    pianoResetGeneration.fetch_add(1, std::memory_order_release);
}

void AudioEngine::setPianoVolume(float volume) {
    pianoVolume.store(std::isfinite(volume) ? std::clamp(volume, 0.0f, 3.0f) : 0.0f, std::memory_order_relaxed);
}

void AudioEngine::mixPiano(float* stereo, ma_uint32 frames, PianoSynthState& state, float gain) {
    const bool liveSamples = pianoSampler.enabled.load() && pianoSampler.ready();
    if (liveSamples || (pianoSampler.playbackActive.load() && pianoSampler.ready())) {
        pianoSampler.render(&state == &pianoLine ? 0 : 1, stereo, frames, gain, getPianoPitchBend(), getPianoModulation());
    }
    if (liveSamples) return;
    const uint32_t generation = pianoResetGeneration.load(std::memory_order_acquire);
    if (state.resetGeneration != generation) {
        state.reset();
        state.resetGeneration = generation;
    }
    uint32_t commands[PianoSynthState::NOTE_COUNT];
    float dynamics[PianoSynthState::NOTE_COUNT];
    for (int i = 0; i < PianoSynthState::NOTE_COUNT; ++i) {
        commands[i] = pianoCommands[i].load(std::memory_order_acquire);
        dynamics[i] = pianoDynamics[i].load(std::memory_order_relaxed);
    }
    state.render(stereo, frames, commands, gain, getPianoTone(),
        getPianoPitchBend(), getPianoModulation(), getPianoOperator(0), getPianoOperator(1), dynamics);
}

std::string AudioEngine::getProfileDir() const {
    return "profiles/" + currentProfile;
}

std::vector<std::string> AudioEngine::listProfiles() {
    std::vector<std::string> profiles;
    std::vector<std::pair<std::filesystem::file_time_type, std::string>> ordered;
    std::error_code ec;
    std::filesystem::path profPath("profiles");
    if (!std::filesystem::exists(profPath, ec)) return profiles;
    for (std::filesystem::directory_iterator it(profPath, ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        std::error_code info;
        if (!it->is_directory(info) || path.filename() == "_export_staging" ||
            path.filename() == "_temp_import" || _wcsicmp(path.filename().c_str(), L"Piano") == 0)
            continue;
        const auto modified = it->last_write_time(info);
        ordered.emplace_back(info ? std::filesystem::file_time_type::min() : modified, WideToUTF8(path.filename().wstring()));
    }
    std::sort(ordered.rbegin(), ordered.rend());
    for (auto& entry : ordered) profiles.push_back(std::move(entry.second));
    return profiles;
}

bool AudioEngine::createProfile(const std::string& profileName) {
    const auto name = UTF8ToWide(profileName);
    if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t ch) { return ch < 32; }) ||
        _wcsicmp(name.c_str(), L"_export_staging") == 0 || _wcsicmp(name.c_str(), L"_temp_import") == 0 ||
        _wcsicmp(name.c_str(), L"Piano") == 0 ||
        listProfiles().size() >= MAX_PROFILES) return false;
    std::error_code ec;
    return std::filesystem::create_directory(std::filesystem::path("profiles") / name, ec);
}

bool AudioEngine::removeProfile(const std::string& profileName) {
    const auto profiles = listProfiles();
    if (profiles.size() <= 1 || std::find(profiles.begin(), profiles.end(), profileName) == profiles.end())
        return false;
    const auto name = UTF8ToWide(profileName);
    const std::filesystem::path backup = "profile_backups";
    std::error_code ec;
    std::filesystem::create_directories(backup, ec);
    if (ec) return false;
    auto destination = backup / name;
    for (unsigned suffix = 1; std::filesystem::exists(destination, ec) && !ec; ++suffix)
        destination = backup / (name + L" (" + std::to_wstring(suffix) + L")");
    if (ec) return false;
    std::filesystem::rename(std::filesystem::path("profiles") / name, destination, ec);
    return !ec;
}

void AudioEngine::switchProfile(const std::string& profileName) {
    stopAllSounds();
    const unsigned newGen = loadGen.fetch_add(1) + 1;

    std::vector<std::vector<int16_t>> garbageBuffers;
    garbageBuffers.reserve(MAX_SLOTS);
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (!slots[i].samples.empty()) {
                garbageBuffers.push_back(std::move(slots[i].samples));
            }
            slots[i].loaded = false;
            slots[i].loading = false;
            slots[i].pendingPlay = false;
            slots[i].state = MemeState::EMPTY;
            slots[i].displayName = "";
            slots[i].filePath = "";
            slots[i].hotkey = 0;
            slots[i].startTime = 0.0f;
            slots[i].endTime = 0.0f;
            slots[i].totalDuration = 0.0f;
            slots[i].fxPhone = 0.0f;
            slots[i].fxMegaphone = 0.0f;
            slots[i].fxStatic = 0.0f;
            slots[i].fxUnderwater = 0.0f;
            slots[i].fxRobotSlot = 0.0f;
            slots[i].fxBass = 0.0f;
            slots[i].fxDistort = 0.0f;
            slots[i].fxCrush = 0.0f;
            SetExtendedFx(slots[i], 0.0f, 0.0f, 0.0f, 0.0f);
            slots[i].dspLine.reset();
            slots[i].dspMon.reset();
            slots[i].playingLine = false;
            slots[i].playingMonitor = false;
            slots[i].positionLine = 0;
            slots[i].positionMonitor = 0;
            slots[i].djPaused = slots[i].djLoopEnabled = false;
            slots[i].djGain = 1.0f;
            slots[i].stopFadeRemainingLine = slots[i].stopFadeRemainingMonitor = 0;
            slots[i].rewindRemainingLine = slots[i].rewindRemainingMonitor = 0;
            slots[i].sourceFractionLine = slots[i].sourceFractionMonitor = 0.0;
        }
        currentProfile = profileName;
    }

    if (!garbageBuffers.empty()) {
        std::thread([old = std::move(garbageBuffers)]() mutable {
            old.clear();
            }).detach();
    }

    std::ofstream outLast("memes_data/last_profile.txt");
    if (outLast.is_open()) {
        outLast << profileName;
        outLast.close();
    }

    loadSettings();
    std::error_code touched;
    std::filesystem::last_write_time(std::filesystem::path("profiles") / UTF8ToWide(profileName),
        std::filesystem::file_time_type::clock::now(), touched);
    startProfilePreload(newGen);
}

bool AudioEngine::loadAudioFile(const std::string& path, std::vector<int16_t>& out, size_t maxFrames, float* outTotalSec) {
    out.clear();
    if (outTotalSec) *outTotalSec = 0.0f;
    size_t limit = (maxFrames > 0 && maxFrames < kMaxSampleFrames) ? maxFrames : kMaxSampleFrames;

    ma_decoder decoder;
    ma_decoder_config config = ma_decoder_config_init(ma_format_s16, CHANNELS, SAMPLE_RATE);
    if (ma_decoder_init_file(path.c_str(), &config, &decoder) == MA_SUCCESS) {
        ma_uint64 frameCount = 0;
        if (ma_decoder_get_length_in_pcm_frames(&decoder, &frameCount) == MA_SUCCESS && frameCount > 0) {
            if (outTotalSec) *outTotalSec = (float)frameCount / (float)SAMPLE_RATE;
            out.reserve(std::min<size_t>((size_t)frameCount, limit));
        }
        else limit = kMaxSampleFrames; // do not report a preview as a complete unknown-length file
        std::vector<int16_t> chunk(16384);
        while (out.size() < limit) {
            ma_uint64 got = 0;
            size_t toRead = std::min<size_t>(chunk.size(), limit - out.size());
            ma_decoder_read_pcm_frames(&decoder, chunk.data(), (ma_uint64)toRead, &got);
            if (got == 0) break;
            out.insert(out.end(), chunk.begin(), chunk.begin() + (size_t)got);
        }
        ma_decoder_uninit(&decoder);
        if (!out.empty()) {
            if (out.capacity() > out.size() + out.size() / 10) out.shrink_to_fit();
            if (outTotalSec && *outTotalSec <= 0.0f) {
                *outTotalSec = (float)out.size() / (float)SAMPLE_RATE;
            }
            return true;
        }
    }
    return ExtractAudioFromVideo(path, out, maxFrames, outTotalSec);
}

bool AudioEngine::importSound(int slot, const std::string& originalPath, UINT customHotkey, const std::string& overrideName) {
    if (slot < 0 || slot >= MAX_SLOTS) return false;
    const unsigned gen = loadGen.load();
    const size_t previewLimit = ramSaver.load() ? InstantPreviewFrames(0, 0) : 0;
    std::error_code ec;
    std::filesystem::path profDirPath = std::filesystem::path(UTF8ToWide(getProfileDir()));
    std::filesystem::create_directories(profDirPath, ec);

    std::filesystem::path srcPath(UTF8ToWide(originalPath));
    std::string originalDisplayName = overrideName.empty() ? WideToUTF8(srcPath.stem().wstring()) : overrideName;
    std::wstring ext = srcPath.extension().wstring();
    std::wstring extLower = ext;
    std::transform(extLower.begin(), extLower.end(), extLower.begin(), ::towlower);

    std::vector<int16_t> data;
    float totalSec = 0.0f;
    std::string safeDiskName;
    std::filesystem::path destPath;

    if (IsVideoExtension(extLower)) {
        if (!loadAudioFile(originalPath, data, 0, &totalSec) || data.empty()) {
            return false;
        }
        safeDiskName = "slot_" + std::to_string(slot) + "_" + std::to_string(GetTickCount64() % 100000) + ".mp3";
        destPath = profDirPath / UTF8ToWide(safeDiskName);
        if (!WriteMp3File(destPath, data)) {
            return false;
        }
        // The converted WAV is complete on disk. Only its instant-play prefix
        // stays resident in RAM Saver; conversion never truncates the saved file.
        totalSec = static_cast<float>(data.size()) / SAMPLE_RATE;
        if (previewLimit > 0 && data.size() > previewLimit) {
            std::vector<int16_t> preview(data.begin(), data.begin() + previewLimit);
            data.swap(preview);
        }
    }
    else {
        safeDiskName = "slot_" + std::to_string(slot) + "_" + std::to_string(GetTickCount64() % 100000) + WideToUTF8(ext);
        destPath = profDirPath / UTF8ToWide(safeDiskName);
        std::filesystem::copy(srcPath, destPath, std::filesystem::copy_options::overwrite_existing, ec);

        std::string fullPathUtf8 = WideToUTF8(destPath.wstring());
        if (!loadAudioFile(fullPathUtf8, data, previewLimit, &totalSec)) {
            std::filesystem::remove(destPath, ec);
            return false;
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (gen != loadGen.load()) return false;
        slots[slot].loaded = CoversPlaybackEnd(data.size(), totalSec, totalSec);
        slots[slot].loading = false;
        slots[slot].pendingPlay = false;
        slots[slot].lastUsedTick = GetTickCount64();
        slots[slot].filePath = safeDiskName;
        slots[slot].displayName = originalDisplayName;
        slots[slot].samples = std::move(data);
        slots[slot].totalDuration = totalSec > 0 ? totalSec : static_cast<float>(slots[slot].samples.size()) / SAMPLE_RATE;
        slots[slot].endTime = slots[slot].totalDuration;
        slots[slot].startTime = 0.0f;
        slots[slot].fxPhone = 0.0f;
        slots[slot].fxMegaphone = 0.0f;
        slots[slot].fxStatic = 0.0f;
        slots[slot].fxUnderwater = 0.0f;
        slots[slot].fxRobotSlot = 0.0f;
        slots[slot].fxBass = 0.0f;
        slots[slot].fxDistort = 0.0f;
        slots[slot].fxCrush = 0.0f;
        SetExtendedFx(slots[slot], 0.0f, 0.0f, 0.0f, 0.0f);
        slots[slot].dspLine.reset();
        slots[slot].dspMon.reset();
        slots[slot].positionLine = 0;
        slots[slot].positionMonitor = 0;
        slots[slot].djPaused = slots[slot].djLoopEnabled = false;
        slots[slot].djGain = 1.0f;
        slots[slot].state = MemeState::ASSIGNED;
        slots[slot].playingLine = false;
        slots[slot].playingMonitor = false;
        slots[slot].hotkey = customHotkey;
        if (!ramSaver.load() && !slots[slot].loaded) requestLoad(slot, false);
    }

    saveSettings();
    return true;
}

bool AudioEngine::loadSoundDirect(int slot, const std::string& filename) {
    if (slot < 0 || slot >= MAX_SLOTS) return false;
    const unsigned gen = loadGen.load();
    float startSec, endSec;
    {
        std::lock_guard<std::mutex> lock(mutex);
        startSec = slots[slot].startTime;
        endSec = slots[slot].endTime;
    }
    const size_t previewLimit = ramSaver.load() ? InstantPreviewFrames(startSec, endSec) : 0;
    std::filesystem::path fullPath = std::filesystem::path(UTF8ToWide(getProfileDir())) / UTF8ToWide(filename);
    std::string fullPathUtf8 = WideToUTF8(fullPath.wstring());
    std::vector<int16_t> data;
    float totalSec = 0.0f;
    if (!loadAudioFile(fullPathUtf8, data, previewLimit, &totalSec)) return false;

    std::lock_guard<std::mutex> lock(mutex);
    if (gen != loadGen.load()) return false;
    slots[slot].filePath = filename;
    slots[slot].loaded = CoversPlaybackEnd(data.size(), endSec, totalSec);
    slots[slot].loading = false;
    slots[slot].lastUsedTick = GetTickCount64();
    slots[slot].samples = std::move(data);
    slots[slot].totalDuration = totalSec > 0 ? totalSec : static_cast<float>(slots[slot].samples.size()) / SAMPLE_RATE;
    if (slots[slot].endTime <= 0.0f || slots[slot].endTime > slots[slot].totalDuration) {
        slots[slot].endTime = slots[slot].totalDuration;
    }
    slots[slot].dspLine.reset();
    slots[slot].dspMon.reset();
    slots[slot].positionLine = static_cast<size_t>(slots[slot].startTime * SAMPLE_RATE);
    slots[slot].positionMonitor = slots[slot].positionLine;
    slots[slot].state = MemeState::ASSIGNED;
    slots[slot].playingLine = false;
    slots[slot].playingMonitor = false;
    if (!ramSaver.load() && !slots[slot].loaded) requestLoad(slot, false);
    return true;
}

bool AudioEngine::changeSound(int slot, const std::string& newPath, const std::string& overrideName) {
    if (slot < 0 || slot >= MAX_SLOTS) return false;

    std::string oldFile = "";
    UINT curHotkey = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        oldFile = slots[slot].filePath;
        curHotkey = slots[slot].hotkey;

        slots[slot].playingLine = false;
        slots[slot].playingMonitor = false;
        slots[slot].state = MemeState::ASSIGNED;
        slots[slot].startTime = 0.0f;
        slots[slot].endTime = 0.0f;
        slots[slot].volume = 1.0f;
        slots[slot].loaded = false;
        slots[slot].pendingPlay = false;
        slots[slot].samples.clear();
        slots[slot].samples.shrink_to_fit();
    }

    bool success = importSound(slot, newPath, curHotkey, overrideName);
    if (success) {
        if (!oldFile.empty() && oldFile != slots[slot].filePath) {
            std::error_code ec;
            std::filesystem::path oldFilePath = std::filesystem::path(UTF8ToWide(getProfileDir())) / UTF8ToWide(oldFile);
            std::filesystem::remove(oldFilePath, ec);
        }
        saveSettings();
        return true;
    }
    return false;
}

void AudioEngine::swapSlots(int slotA, int slotB, UINT hotkeyA, UINT hotkeyB) {
    if (slotA < 0 || slotA >= MAX_SLOTS || slotB < 0 || slotB >= MAX_SLOTS || slotA == slotB) return;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (slots[slotA].state == MemeState::PLAYING) {
            slots[slotA].playingLine = false;
            slots[slotA].playingMonitor = false;
            slots[slotA].state = MemeState::ASSIGNED;
        }
        if (slots[slotB].state == MemeState::PLAYING) {
            slots[slotB].playingLine = false;
            slots[slotB].playingMonitor = false;
            slots[slotB].state = MemeState::ASSIGNED;
        }

        std::swap(slots[slotA], slots[slotB]);

        slots[slotA].hotkey = (slots[slotA].state != MemeState::EMPTY) ? hotkeyA : 0;
        slots[slotB].hotkey = (slots[slotB].state != MemeState::EMPTY) ? hotkeyB : 0;

        slots[slotA].dspLine.reset();
        slots[slotA].dspMon.reset();
        slots[slotB].dspLine.reset();
        slots[slotB].dspMon.reset();

        slots[slotA].positionLine = static_cast<size_t>(slots[slotA].startTime * SAMPLE_RATE);
        slots[slotA].positionMonitor = slots[slotA].positionLine;
        slots[slotB].positionLine = static_cast<size_t>(slots[slotB].startTime * SAMPLE_RATE);
        slots[slotB].positionMonitor = slots[slotB].positionLine;
    }
    saveSettings();
}

void AudioEngine::deleteSound(int slot, bool deletePhysicalFile) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::string filenameToDelete = "";
    {
        std::lock_guard<std::mutex> lock(mutex);
        slots[slot].state = MemeState::EMPTY;
        slots[slot].djPaused = slots[slot].djLoopEnabled = false;
        slots[slot].djGain = 1.0f;
        slots[slot].playingLine = false;
        slots[slot].playingMonitor = false;
        slots[slot].loaded = false;
        slots[slot].pendingPlay = false;
        slots[slot].samples.clear();
        slots[slot].samples.shrink_to_fit();
        slots[slot].displayName = "";
        slots[slot].hotkey = 0;
        slots[slot].startTime = 0.0f;
        slots[slot].endTime = 0.0f;
        slots[slot].totalDuration = 0.0f;
        slots[slot].fxPhone = 0.0f;
        slots[slot].fxMegaphone = 0.0f;
        slots[slot].fxStatic = 0.0f;
        slots[slot].fxUnderwater = 0.0f;
        slots[slot].fxRobotSlot = 0.0f;
        slots[slot].fxBass = 0.0f;
        slots[slot].fxDistort = 0.0f;
        slots[slot].fxCrush = 0.0f;
        SetExtendedFx(slots[slot], 0.0f, 0.0f, 0.0f, 0.0f);
        slots[slot].dspLine.reset();
        slots[slot].dspMon.reset();
        filenameToDelete = slots[slot].filePath;
        slots[slot].filePath = "";
    }
    saveSettings();
    if (deletePhysicalFile && !filenameToDelete.empty()) {
        std::error_code ec;
        std::filesystem::path delPath = std::filesystem::path(UTF8ToWide(getProfileDir())) / UTF8ToWide(filenameToDelete);
        std::filesystem::remove(delPath, ec);
    }
}

void AudioEngine::saveSettings() {
    std::filesystem::path settingPath = std::filesystem::path(UTF8ToWide(getProfileDir())) / "settings.dat";
    std::ofstream out(settingPath);
    if (!out.is_open()) return;

    out << "LANG=" << currentLanguage << "\n";

    for (int i = 0; i < MAX_SLOTS; i++) {
        if (slots[i].state != MemeState::EMPTY) {
            out << i << "|" << slots[i].displayName << "|" << slots[i].filePath << "|"
                << slots[i].volume << "|" << slots[i].hotkey << "|"
                << slots[i].startTime << "|" << slots[i].endTime << "|"
                << slots[i].fxPhone << "|"
                << slots[i].fxMegaphone << "|"
                << slots[i].fxStatic << "|"
                << slots[i].fxUnderwater << "|"
                << 0 << "|"
                << slots[i].fxBass << "|"
                << slots[i].fxDistort << "|"
                << slots[i].fxCrush << "|"
                << slots[i].fxRobotSlot << "|"
                << slots[i].totalDuration << "|"
                << slots[i].fxTremolo << "|"
                << slots[i].fxEcho << "|"
                << slots[i].fxFlanger << "|"
                << slots[i].fxGate << "|\n";
        }
    }
}

void AudioEngine::loadSettings() {
    std::filesystem::path profPath = std::filesystem::path(UTF8ToWide(getProfileDir()));
    std::filesystem::path settingPath = profPath / "settings.dat";
    std::ifstream in(settingPath);
    if (!in.is_open()) return;

    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("LANG=", 0) == 0) continue;
        if (line.rfind("FX_", 0) == 0) continue;

        std::stringstream ss(line);
        std::string idStr, name, filename, volStr, hkStr, startStr, endStr;
        std::string phoneStr, megaStr, statStr, underStr, legacyEchoStr, bassStr, distStr, crushStr, robotStr, durStr;
        std::string tremoloStr, echoStr, flangerStr, gateStr;
        std::getline(ss, idStr, '|'); std::getline(ss, name, '|');
        std::getline(ss, filename, '|'); std::getline(ss, volStr, '|');
        std::getline(ss, hkStr, '|'); std::getline(ss, startStr, '|');
        std::getline(ss, endStr, '|');
        std::getline(ss, phoneStr, '|'); std::getline(ss, megaStr, '|');
        std::getline(ss, statStr, '|'); std::getline(ss, underStr, '|');
        std::getline(ss, legacyEchoStr, '|'); std::getline(ss, bassStr, '|');
        std::getline(ss, distStr, '|'); std::getline(ss, crushStr, '|');
        std::getline(ss, robotStr, '|');
        std::getline(ss, durStr, '|');
        std::getline(ss, tremoloStr, '|'); std::getline(ss, echoStr, '|');
        std::getline(ss, flangerStr, '|'); std::getline(ss, gateStr, '|');

        if (!idStr.empty() && !filename.empty()) {
            int slot = std::stoi(idStr);
            const bool slotUsable = !(slot >= 64 && slot < 73 && slot != 68);
            if (slot >= 0 && slot < MAX_SLOTS && slotUsable) {
                std::error_code ec;
                if (!std::filesystem::exists(profPath / UTF8ToWide(filename), ec)) continue;

                std::lock_guard<std::mutex> lock(mutex);
                slots[slot].filePath = filename;
                slots[slot].displayName = name;
                slots[slot].volume = std::clamp(std::stof(volStr), 0.0f, 5.0f);
                slots[slot].hotkey = std::stoul(hkStr);
                slots[slot].startTime = startStr.empty() ? 0.0f : std::stof(startStr);
                slots[slot].endTime = endStr.empty() ? 0.0f : std::stof(endStr);
                slots[slot].totalDuration = durStr.empty() ? slots[slot].endTime : std::stof(durStr);
                if (slots[slot].endTime <= 0.0f && slots[slot].totalDuration > 0.0f) {
                    slots[slot].endTime = slots[slot].totalDuration;
                }
                if (!phoneStr.empty()) slots[slot].fxPhone = std::clamp(std::stof(phoneStr), 0.0f, 3.0f);
                if (!megaStr.empty()) slots[slot].fxMegaphone = std::clamp(std::stof(megaStr), 0.0f, 3.0f);
                if (!statStr.empty()) slots[slot].fxStatic = std::clamp(std::stof(statStr), 0.0f, 3.0f);
                if (!underStr.empty()) slots[slot].fxUnderwater = std::clamp(std::stof(underStr), 0.0f, 3.0f);
                if (!bassStr.empty()) slots[slot].fxBass = std::clamp(std::stof(bassStr), 0.0f, 3.0f);
                if (!distStr.empty()) slots[slot].fxDistort = std::clamp(std::stof(distStr), 0.0f, 3.0f);
                if (!crushStr.empty()) slots[slot].fxCrush = std::clamp(std::stof(crushStr), 0.0f, 3.0f);
                if (!robotStr.empty()) slots[slot].fxRobotSlot = std::clamp(std::stof(robotStr), 0.0f, 3.0f);
                SetExtendedFx(slots[slot], ReadFxAmount(tremoloStr), ReadFxAmount(echoStr),
                    ReadFxAmount(flangerStr), ReadFxAmount(gateStr));

                slots[slot].loaded = false;
                slots[slot].loading = false;
                slots[slot].pendingPlay = false;
                slots[slot].dspLine.reset();
                slots[slot].dspMon.reset();
                slots[slot].state = MemeState::ASSIGNED;
            }
        }
    }
}

// ===== SỬA: Vòng 2 nạp đầy từ từ, thêm sleep để không lag khi chuyển profile =====
void AudioEngine::startProfilePreload(unsigned gen) {
    pendingLoads.fetch_add(1);
    std::thread([this, gen]() {
        CoInitializeEx(NULL, COINIT_MULTITHREADED);

        // VÒNG 1: Nạp bộ đệm đầu 3.5s cho mọi phím để sẵn sàng phát tức thì
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (gen != loadGen.load()) break;
            std::string file, fullPath;
            float startSec = 0.0f, endSec = 0.0f;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (slots[i].state == MemeState::EMPTY || slots[i].loaded || slots[i].loading || !slots[i].samples.empty()) continue;
                file = slots[i].filePath;
                startSec = slots[i].startTime;
                endSec = slots[i].endTime;
                fullPath = WideToUTF8((std::filesystem::path(UTF8ToWide(getProfileDir())) / UTF8ToWide(file)).wstring());
            }
            if (file.empty()) continue;

            const size_t headFrames = InstantPreviewFrames(startSec, endSec);

            std::vector<int16_t> headData;
            float totalSec = 0.0f;
            bool ok = loadAudioFile(fullPath, headData, headFrames, &totalSec);
            if (!ok || gen != loadGen.load()) continue;

            {
                std::lock_guard<std::mutex> lock(mutex);
                if (gen == loadGen.load() && slots[i].filePath == file && slots[i].samples.empty() && !slots[i].loaded) {
                    slots[i].samples = std::move(headData);
                    if (totalSec > 0.0f) slots[i].totalDuration = totalSec;
                    else if (slots[i].totalDuration <= 0.0f) {
                        slots[i].totalDuration = static_cast<float>(slots[i].samples.size()) / SAMPLE_RATE;
                    }
                    if (slots[i].endTime <= 0.0f || slots[i].endTime > slots[i].totalDuration) {
                        slots[i].endTime = slots[i].totalDuration;
                    }
                    if (slots[i].samples.size() < headFrames || CoversPlaybackEnd(slots[i].samples.size(), slots[i].endTime, slots[i].totalDuration)) {
                        slots[i].loaded = true;
                    }
                    slots[i].lastUsedTick = GetTickCount64();
                }
            }
        }

        // VÒNG 2: Nếu chế độ Bình thường (!ramSaver), nạp đầy đủ các file dài còn lại
        // -> thêm sleep 8ms giữa các file để không làm lag UI khi chuyển profile
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (gen != loadGen.load() || ramSaver.load()) break;
            std::string file, fullPath;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (slots[i].state == MemeState::EMPTY || slots[i].loaded || slots[i].loading) continue;
                if (slots[i].samples.empty()) continue;
                slots[i].loading = true;
                file = slots[i].filePath;
                fullPath = WideToUTF8((std::filesystem::path(UTF8ToWide(getProfileDir())) / UTF8ToWide(file)).wstring());
            }
            if (file.empty()) continue;

            std::vector<int16_t> fullData;
            float totalSec = 0.0f;
            bool ok = loadAudioFile(fullPath, fullData, 0, &totalSec);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (gen == loadGen.load() && slots[i].filePath == file) {
                    slots[i].loading = false;
                    if (ok) {
                        slots[i].samples.swap(fullData);
                        slots[i].totalDuration = totalSec > 0 ? totalSec : static_cast<float>(slots[i].samples.size()) / SAMPLE_RATE;
                        if (slots[i].endTime <= 0.0f || slots[i].endTime > slots[i].totalDuration) {
                            slots[i].endTime = slots[i].totalDuration;
                        }
                        slots[i].loaded = true;
                        slots[i].lastUsedTick = GetTickCount64();
                        if (slots[i].pendingPlay && slots[i].state != MemeState::EMPTY && slots[i].state != MemeState::PLAYING) {
                            startPlayLocked(i);
                        }
                    }
                    slots[i].pendingPlay = false;
                }
            }

            // Nhường CPU/disk cho UI -> chuyển profile mượt, không khựng
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }

        CoUninitialize();
        pendingLoads.fetch_sub(1);
        }).detach();
}

void AudioEngine::startPlayLocked(int slot) {
    if (autoCut) {
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (slots[i].state == MemeState::PLAYING) {
                slots[i].playingLine = false;
                slots[i].playingMonitor = false;
                slots[i].state = MemeState::ASSIGNED;
            }
        }
    }
    size_t startSample = static_cast<size_t>(slots[slot].startTime * SAMPLE_RATE);
    slots[slot].dspLine.reset();
    slots[slot].dspMon.reset();
    slots[slot].positionLine = startSample;
    slots[slot].djPaused = false;
    slots[slot].positionMonitor = startSample;
    slots[slot].sourceFractionLine = slots[slot].sourceFractionMonitor = 0.0;
    slots[slot].stopFadeRemainingLine = slots[slot].stopFadeRemainingMonitor = 0;
    slots[slot].rewindRemainingLine = slots[slot].rewindRemainingMonitor = 0;
    slots[slot].lastUsedTick = GetTickCount64();
    slots[slot].playingLine = true;
    slots[slot].playingMonitor = true;
    slots[slot].state = MemeState::PLAYING;
}

void AudioEngine::requestLoad(int slot, bool playAfter) {
    MemeSlot& sl = slots[slot];
    if (playAfter) sl.pendingPlay = true;
    if (sl.loading || sl.filePath.empty()) return;
    sl.loading = true;
    const std::string file = sl.filePath;
    const std::string fullPath = WideToUTF8((std::filesystem::path(UTF8ToWide(getProfileDir())) / UTF8ToWide(file)).wstring());
    const unsigned gen = loadGen.load();
    const size_t decodeLimit = ramSaver.load() ? RequiredPlaybackFrames(sl.endTime, sl.totalDuration) : 0;
    pendingLoads.fetch_add(1);
    std::thread([this, file, fullPath, gen, decodeLimit]() {
        CoInitializeEx(NULL, COINIT_MULTITHREADED);
        std::vector<int16_t> data;
        float totalSec = 0.0f;
        bool ok = loadAudioFile(fullPath, data, decodeLimit, &totalSec);
        const bool reachedEnd = decodeLimit == 0 || data.size() < decodeLimit;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (gen == loadGen.load()) {
                for (int i = 0; i < MAX_SLOTS; i++) {
                    MemeSlot& t = slots[i];
                    if (!t.loading || t.filePath != file) continue;
                    t.loading = false;
                    if (ok) {
                        t.samples.swap(data);
                        t.totalDuration = totalSec > 0 ? totalSec : static_cast<float>(t.samples.size()) / SAMPLE_RATE;
                        if (t.endTime <= 0.0f || t.endTime > t.totalDuration) t.endTime = t.totalDuration;
                        t.loaded = reachedEnd || CoversPlaybackEnd(t.samples.size(), t.endTime, t.totalDuration);
                        t.lastUsedTick = GetTickCount64();
                        if (t.pendingPlay && t.state != MemeState::EMPTY && t.state != MemeState::PLAYING) {
                            startPlayLocked(i);
                        }
                    }
                    t.pendingPlay = false;
                    // A trim may have grown while this prefix was decoding.
                    // Continue loading the new end without resetting live positions.
                    if (ok && !t.loaded && (t.playingLine || t.playingMonitor || !ramSaver.load())) requestLoad(i, false);
                    break;
                }
            }
        }
        CoUninitialize();
        pendingLoads.fetch_sub(1);
        }).detach();
}

void AudioEngine::setRamSaver(bool v) {
    ramSaver.store(v);
    {
        std::ofstream out("memes_data/ram_mode.txt");
        if (out.is_open()) out << (v ? "1" : "0");
    }
    if (!v) loadAllUnloaded();
    else trimMemory();
}

void AudioEngine::loadAllUnloaded() {
    startProfilePreload(loadGen.load());
}

void AudioEngine::trimMemory() {
    if (!ramSaver.load()) return;
    const ULONGLONG now = GetTickCount64();
    // Destroy the retired large allocations after unlocking, so audio callbacks
    // never wait for the allocator to release a whole decoded track.
    std::vector<int16_t> retired[MAX_SLOTS];
    int retiredCount = 0;
    std::unique_lock<std::mutex> lock(mutex, std::try_to_lock);
    if (!lock.owns_lock()) return;
    size_t residentBytes = 0;
    int oldestFirst[MAX_SLOTS];
    for (int i = 0; i < MAX_SLOTS; ++i) {
        residentBytes += slots[i].samples.capacity() * sizeof(int16_t);
        oldestFirst[i] = i;
    }
    std::sort(oldestFirst, oldestFirst + MAX_SLOTS, [this](int a, int b) {
        return slots[a].lastUsedTick < slots[b].lastUsedTick;
    });
    for (const int i : oldestFirst) {
        auto& sl = slots[i];
        if (sl.state == MemeState::EMPTY || sl.loading || sl.pendingPlay || sl.state == MemeState::PLAYING
            || sl.playingLine || sl.playingMonitor || sl.djPaused) continue;
        const size_t keepFrames = InstantPreviewFrames(sl.startTime, sl.endTime);
        if (sl.samples.size() <= keepFrames + static_cast<size_t>(SAMPLE_RATE)) continue;
        if (now - sl.lastUsedTick < kIdleTailMilliseconds && residentBytes <= kIdleAudioCacheBytes) continue;
        const size_t oldBytes = sl.samples.capacity() * sizeof(int16_t);
        std::vector<int16_t> headOnly(sl.samples.begin(), sl.samples.begin() + keepFrames);
        sl.samples.swap(headOnly);
        retired[retiredCount++].swap(headOnly);
        residentBytes -= oldBytes - sl.samples.capacity() * sizeof(int16_t);
        sl.loaded = CoversPlaybackEnd(sl.samples.size(), sl.endTime, sl.totalDuration);
    }
    lock.unlock();
}

void AudioEngine::toggleSound(int slot, bool djStop) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    if (slots[slot].state == MemeState::EMPTY) return;

    if (slots[slot].playingLine || slots[slot].playingMonitor || slots[slot].pendingPlay) {
        auto& s = slots[slot];
        if (djStop && (s.playingLine || s.playingMonitor)) {
            s.pendingPlay = false;
            const bool braking = s.stopFadeRemainingLine > 0 || s.stopFadeRemainingMonitor > 0;
            s.djPaused = false;
            if (braking) {
                s.stopFadeRemainingLine = s.stopFadeRemainingMonitor = 0;
                s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
                s.state = MemeState::PLAYING;
                return;
            }
            if (s.playingLine) s.stopFadeRemainingLine = kDjStopFadeFrames;
            if (s.playingMonitor) s.stopFadeRemainingMonitor = kDjStopFadeFrames;
            s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
            return;
        }
        s.pendingPlay = false;
        s.playingLine = s.playingMonitor = false;
        s.stopFadeRemainingLine = s.stopFadeRemainingMonitor = 0;
        s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
        s.djPaused = false;
        s.state = MemeState::ASSIGNED;
        return;
    }

    size_t startSample = static_cast<size_t>(slots[slot].startTime * SAMPLE_RATE);
    if (!slots[slot].samples.empty() && startSample < slots[slot].samples.size()) {
        startPlayLocked(slot);
        if (!slots[slot].loaded) {
            requestLoad(slot, false);
        }
    }
    else {
        requestLoad(slot, true);
    }
}

void AudioEngine::playSound(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    if (slots[slot].state == MemeState::EMPTY) return;

    size_t startSample = static_cast<size_t>(slots[slot].startTime * SAMPLE_RATE);
    if (!slots[slot].samples.empty() && startSample < slots[slot].samples.size()) {
        startPlayLocked(slot);
        if (!slots[slot].loaded) {
            requestLoad(slot, false);
        }
    }
    else {
        requestLoad(slot, true);
    }
}

int AudioEngine::latestPlayingSlot() {
    std::lock_guard<std::mutex> lock(mutex);
    int playing = -1;
    int pending = -1;
    for (int i = 0; i < MAX_SLOTS; ++i) {
        const auto& sound = slots[i];
        if (sound.playingLine || sound.playingMonitor) {
            if (playing < 0 || sound.lastUsedTick > slots[playing].lastUsedTick) playing = i;
        } else if (sound.pendingPlay) {
            pending = i;
        }
    }
    return playing >= 0 ? playing : pending;
}

static size_t DjPosition(const MemeSlot& slot) {
    return slot.playingMonitor && !slot.playingLine ? slot.positionMonitor : slot.positionLine;
}

static size_t DjLoadedEnd(const MemeSlot& slot) {
    return slot.endTime > 0.0f
        ? std::min(slot.samples.size(), static_cast<size_t>(slot.endTime * AudioEngine::SAMPLE_RATE))
        : slot.samples.size();
}

DjSnapshot AudioEngine::getDjSnapshot(int index, bool showWaveform) {
    DjSnapshot result;
    if (index < 0 || index >= MAX_SLOTS) return result;
    std::lock_guard<std::mutex> lock(mutex);
    const auto& s = slots[index];
    result.valid = s.state != MemeState::EMPTY;
    result.playing = !s.djPaused && (s.playingLine || s.playingMonitor);
    result.paused = s.djPaused;
    result.loading = s.loading;
    result.position = static_cast<float>(DjPosition(s)) / SAMPLE_RATE;
    result.duration = s.totalDuration;
    result.loadedDuration = static_cast<float>(s.samples.size()) / SAMPLE_RATE;
    result.loopEnabled = s.djLoopEnabled;
    result.loopStart = static_cast<float>(s.djLoopStart) / SAMPLE_RATE;
    result.loopEnd = static_cast<float>(s.djLoopEnd) / SAMPLE_RATE;
    if (!showWaveform || result.duration <= 0.0f) return result;
    result.waveDuration = std::min(result.duration, 6.0f);
    result.waveStart = std::clamp(result.position - result.waveDuration * 0.32f,
        0.0f, result.duration - result.waveDuration);
    const double firstFrame = static_cast<double>(result.waveStart) * SAMPLE_RATE;
    const double framesPerBar = static_cast<double>(result.waveDuration) * SAMPLE_RATE / result.waveform.size();
    for (size_t i = 0; i < result.waveform.size(); ++i) {
        const size_t begin = static_cast<size_t>(firstFrame + i * framesPerBar);
        const size_t end = std::min(s.samples.size(), static_cast<size_t>(firstFrame + (i + 1) * framesPerBar));
        if (begin >= end) break;
        const size_t stride = std::max<size_t>(1, (end - begin) / 96);
        float peak = 0.0f, energy = 0.0f;
        size_t count = 0;
        for (size_t p = begin; p < end; p += stride) {
            const float sample = static_cast<float>(s.samples[p]) / 32768.0f;
            peak = std::max(peak, std::abs(sample));
            energy += sample * sample;
            ++count;
        }
        result.waveform[i] = 0.4f * peak + 0.6f * std::sqrt(energy / count);
    }
    return result;
}

void AudioEngine::seekDj(int index, float seconds) {
    if (index < 0 || index >= MAX_SLOTS || !std::isfinite(seconds)) return;
    std::lock_guard<std::mutex> lock(mutex);
    seekDjLocked(index, static_cast<double>(seconds) * SAMPLE_RATE);
}

void AudioEngine::seekDjRelative(int index, float deltaSeconds) {
    if (index < 0 || index >= MAX_SLOTS || !std::isfinite(deltaSeconds)) return;
    std::lock_guard<std::mutex> lock(mutex);
    const double target = static_cast<double>(DjPosition(slots[index])) +
        static_cast<double>(deltaSeconds) * SAMPLE_RATE;
    seekDjLocked(index, target);
}

void AudioEngine::seekDjLocked(int index, double samplePosition) {
    auto& s = slots[index];
    if (s.state == MemeState::EMPTY) return;
    const size_t start = static_cast<size_t>(std::max(0.0f, s.startTime) * SAMPLE_RATE);
    const size_t end = DjLoadedEnd(s);
    if (end <= start) {
        if (!s.loaded) requestLoad(index, false);
        return;
    }
    const size_t target = static_cast<size_t>(std::clamp(samplePosition,
        static_cast<double>(start), static_cast<double>(end - 1)));
    if (s.djPaused) {
        // A seek while pausing must not keep drifting through the brake fade.
        s.playingLine = s.playingMonitor = false;
        s.stopFadeRemainingLine = s.stopFadeRemainingMonitor = 0;
    }
    s.positionLine = s.positionMonitor = target;
    s.sourceFractionLine = s.sourceFractionMonitor = 0;
    s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
    s.dspLine.reset(); s.dspMon.reset();
    if (!s.loaded) requestLoad(index, false);
}

void AudioEngine::setDjLoop(int index, bool enabled, float start, float end) {
    if (index < 0 || index >= MAX_SLOTS || !std::isfinite(start) || !std::isfinite(end)) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto& s = slots[index];
    const double limit = static_cast<double>(s.samples.size());
    const size_t a = static_cast<size_t>(std::clamp(static_cast<double>(start) * SAMPLE_RATE, 0.0, limit));
    const size_t b = static_cast<size_t>(std::clamp(static_cast<double>(end) * SAMPLE_RATE, 0.0, limit));
    s.djLoopStart = a; s.djLoopEnd = b;
    s.djLoopEnabled = enabled && b > a + SAMPLE_RATE / 20;
}

void AudioEngine::pauseDj(int index, bool stopEffect) {
    if (index < 0 || index >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    pauseDjLocked(index, stopEffect);
}

void AudioEngine::pauseDjLocked(int index, bool stopEffect) {
    auto& s = slots[index];
    if (s.djPaused || (!s.playingLine && !s.playingMonitor)) return;
    if (soundboardResumeSlot == index) soundboardResumeSlot = -1;
    s.pendingPlay = false;
    s.djPaused = true;
    s.state = MemeState::ASSIGNED;
    s.stopFadeRemainingLine = stopEffect && s.playingLine ? kDjStopFadeFrames : 0;
    s.stopFadeRemainingMonitor = stopEffect && s.playingMonitor ? kDjStopFadeFrames : 0;
    if (!stopEffect) s.playingLine = s.playingMonitor = false;
    s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
}

void AudioEngine::resumeDj(int index) {
    if (index < 0 || index >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    resumeDjLocked(index);
}

void AudioEngine::resumeDjLocked(int index) {
    auto& s = slots[index];
    if (!s.djPaused || s.state == MemeState::EMPTY) return;
    const size_t start = static_cast<size_t>(std::max(0.0f, s.startTime) * SAMPLE_RATE);
    const size_t end = DjLoadedEnd(s);
    if (end <= start) {
        if (!s.loaded) requestLoad(index, false);
        return;
    }
    const size_t position = std::clamp(DjPosition(s), start, end - 1);
    s.positionLine = s.positionMonitor = position;
    s.sourceFractionLine = s.sourceFractionMonitor = 0.0;
    s.stopFadeRemainingLine = s.stopFadeRemainingMonitor = 0;
    s.playingLine = s.playingMonitor = true;
    s.state = MemeState::PLAYING;
    s.djPaused = false;
    if (soundboardResumeSlot == index) soundboardResumeSlot = -1;
    if (!s.loaded) requestLoad(index, false);
}

void AudioEngine::togglePauseDj(int index) {
    if (index < 0 || index >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    if (slots[index].djPaused) resumeDjLocked(index);
    else pauseDjLocked(index);
}

void AudioEngine::toggleSoundboardPause(int preferredSlot) {
    std::lock_guard<std::mutex> lock(mutex);
    int resumeSlot = -1;
    bool hasPendingPlay = false;
    for (int i = 0; i < MAX_SLOTS; ++i) {
        const auto& slot = slots[i];
        hasPendingPlay |= slot.pendingPlay;
        if (slot.djPaused || (!slot.playingLine && !slot.playingMonitor)) continue;
        if (i == preferredSlot || resumeSlot < 0
            || (resumeSlot != preferredSlot && slot.lastUsedTick > slots[resumeSlot].lastUsedTick)) {
            resumeSlot = i;
        }
    }
    if (resumeSlot >= 0 || hasPendingPlay) {
        soundboardResumeSlot = resumeSlot;
        for (auto& slot : slots) {
            slot.pendingPlay = false;
            if (!slot.playingLine && !slot.playingMonitor) continue;
            slot.djPaused = true;
            slot.stopFadeRemainingLine = slot.stopFadeRemainingMonitor = 0;
            slot.rewindRemainingLine = slot.rewindRemainingMonitor = 0;
            slot.playingLine = slot.playingMonitor = false;
            if (slot.state != MemeState::EMPTY) slot.state = MemeState::ASSIGNED;
        }
        return;
    }
    if (soundboardResumeSlot >= 0) {
        if (slots[soundboardResumeSlot].djPaused) resumeDjLocked(soundboardResumeSlot);
        else soundboardResumeSlot = -1;
    }
}

bool AudioEngine::isAnySoundPlaying() {
    std::lock_guard<std::mutex> lock(mutex);
    return std::any_of(slots, slots + MAX_SLOTS,
        [](const MemeSlot& slot) { return slot.playingLine || slot.playingMonitor; });
}

void AudioEngine::setDjProcessing(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex);
    if (djProcessing == enabled) return;
    djProcessing = enabled;
    // A stopped track resets its DSP state in startPlayLocked(). Reset only
    // tracks already in flight here; clearing every saved slot can stall the
    // UI the first time DJ mode is enabled, especially with echo buffers.
    for (auto& slot : slots) {
        if (!slot.playingLine && !slot.playingMonitor) continue;
        slot.dspLine.reset();
        slot.dspMon.reset();
    }
}

void AudioEngine::setDjGain(int index, float gain) {
    if (index < 0 || index >= MAX_SLOTS || !std::isfinite(gain)) return;
    std::lock_guard<std::mutex> lock(mutex);
    slots[index].djGain = std::clamp(gain, 0.0f, MAX_DJ_GAIN);
}

void AudioEngine::rewindSound(int slot, bool rewindEffect) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    MemeSlot& sound = slots[slot];
    if (sound.state == MemeState::EMPTY) return;
    const size_t startSample = static_cast<size_t>(sound.startTime * SAMPLE_RATE);
    const size_t endSample = sound.endTime > 0.0f
        ? std::min(sound.samples.size(), static_cast<size_t>(sound.endTime * SAMPLE_RATE))
        : sound.samples.size();
    if (sound.samples.empty() || startSample >= endSample) {
        sound.pendingPlay = true;
        requestLoad(slot, true);
        return;
    }
    if (!rewindEffect) {
        sound.positionLine = sound.positionMonitor = startSample;
        sound.sourceFractionLine = sound.sourceFractionMonitor = 0.0;
        sound.dspLine.reset(); sound.dspMon.reset();
        if (!sound.playingLine && !sound.playingMonitor) {
            sound.playingLine = sound.playingMonitor = true;
            sound.state = MemeState::PLAYING;
        }
        sound.stopFadeRemainingLine = sound.stopFadeRemainingMonitor = 0;
        sound.rewindRemainingLine = sound.rewindRemainingMonitor = 0;
        sound.djPaused = false;
        return;
    }
    if (!sound.playingLine && !sound.playingMonitor) {
        sound.positionLine = sound.positionMonitor = endSample - 1;
        sound.sourceFractionLine = sound.sourceFractionMonitor = 0.0;
        sound.dspLine.reset(); sound.dspMon.reset();
        sound.playingLine = sound.playingMonitor = true;
        sound.state = MemeState::PLAYING;
    }
    sound.stopFadeRemainingLine = sound.stopFadeRemainingMonitor = 0;
    sound.djPaused = false;
    sound.rewindRemainingLine = sound.playingLine ? kDjStopFadeFrames : 0;
    sound.rewindRemainingMonitor = sound.playingMonitor ? kDjStopFadeFrames : 0;
}

void AudioEngine::stopSound(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    if (soundboardResumeSlot == slot) soundboardResumeSlot = -1;
    slots[slot].pendingPlay = false;
    auto& s = slots[slot];
    s.playingLine = s.playingMonitor = false;
    s.stopFadeRemainingLine = s.stopFadeRemainingMonitor = 0;
    s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
    s.djPaused = false;
    if (s.state != MemeState::EMPTY) s.state = MemeState::ASSIGNED;
}

void AudioEngine::stopAllSounds(bool djStop) {
    std::lock_guard<std::mutex> lock(mutex);
    soundboardResumeSlot = -1;
    for (auto& s : slots) {
        s.pendingPlay = false;
        if (s.state != MemeState::EMPTY) {
            if (djStop && (s.playingLine || s.playingMonitor)) {
                if (s.playingLine && !s.stopFadeRemainingLine) s.stopFadeRemainingLine = kDjStopFadeFrames;
                if (s.playingMonitor && !s.stopFadeRemainingMonitor) s.stopFadeRemainingMonitor = kDjStopFadeFrames;
                s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
                s.djPaused = false;
                continue;
            }
            s.playingLine = false;
            s.playingMonitor = false;
            s.positionLine = static_cast<size_t>(s.startTime * SAMPLE_RATE);
            s.positionMonitor = s.positionLine;
            s.sourceFractionLine = s.sourceFractionMonitor = 0.0;
            s.stopFadeRemainingLine = s.stopFadeRemainingMonitor = 0;
            s.rewindRemainingLine = s.rewindRemainingMonitor = 0;
            s.djPaused = false;
            s.state = MemeState::ASSIGNED;
        }
    }
}

void AudioEngine::setSoundVolume(int slot, float v, bool save) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    slots[slot].volume = std::clamp(v, 0.0f, 5.0f);
    if (save) saveSettings();
}

void AudioEngine::setSoundHotkey(int slot, UINT hotkey, bool save) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    {
        std::lock_guard<std::mutex> lock(mutex);
        slots[slot].hotkey = hotkey;
    }
    if (save) saveSettings();
}

void AudioEngine::setSoundName(int slot, const std::string& newName) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    slots[slot].displayName = newName;
    saveSettings();
}

void AudioEngine::setSoundTrim(int slot, float startSec, float endSec) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    slots[slot].startTime = std::max(0.0f, startSec);
    slots[slot].endTime = (endSec > slots[slot].startTime) ? std::min(endSec, slots[slot].totalDuration) : slots[slot].totalDuration;
    slots[slot].loaded = CoversPlaybackEnd(slots[slot].samples.size(), slots[slot].endTime, slots[slot].totalDuration);
    size_t neededStart = static_cast<size_t>((slots[slot].startTime + 1.0f) * SAMPLE_RATE);
    if (!slots[slot].loaded && (neededStart >= slots[slot].samples.size() || slots[slot].playingLine || slots[slot].playingMonitor || !ramSaver.load())) {
        requestLoad(slot, false);
    }
    saveSettings();
}

static void SetLegacyFx(MemeSlot& slot, float phone, float radio, float noisy, float deep,
    float robot, float bass, float distort, float crush) {
    slot.fxPhone = ClampFxAmount(phone);
    slot.fxMegaphone = ClampFxAmount(radio);
    slot.fxStatic = ClampFxAmount(noisy);
    slot.fxUnderwater = ClampFxAmount(deep);
    slot.fxRobotSlot = ClampFxAmount(robot);
    slot.fxBass = ClampFxAmount(bass);
    slot.fxDistort = ClampFxAmount(distort);
    slot.fxCrush = ClampFxAmount(crush);
}

std::array<float, AudioEngine::FX_COUNT> AudioEngine::getSoundEffects(int slot) {
    if (slot < 0 || slot >= MAX_SLOTS) return {};
    std::lock_guard<std::mutex> lock(mutex);
    const auto fx = slots[slot].fxAmounts();
    return {fx.phone, fx.radio, fx.noisy, fx.deep, fx.robot, fx.bass, fx.distort, fx.crush,
        fx.tremolo, fx.echo, fx.flanger, fx.gate};
}

void AudioEngine::setSoundEffects(int slot, const std::array<float, FX_COUNT>& amounts, bool save) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    auto& sound = slots[slot];
    SetLegacyFx(sound, amounts[0], amounts[1], amounts[2], amounts[3], amounts[4], amounts[5], amounts[6], amounts[7]);
    SetExtendedFx(sound, amounts[8], amounts[9], amounts[10], amounts[11]);
    if (save) saveSettings();
}

void AudioEngine::setSoundEffects(int slot, float phone, float mega, float stat, float deep, float robot, float bass, float distort, float crush, bool save) {
    if (slot < 0 || slot >= MAX_SLOTS) return;
    std::lock_guard<std::mutex> lock(mutex);
    SetLegacyFx(slots[slot], phone, mega, stat, deep, robot, bass, distort, crush);
    if (save) saveSettings();
}

void AudioEngine::line_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount) {
    auto* engine = static_cast<AudioEngine*>(pDevice->pUserData);
    auto* out = static_cast<float*>(pOutput);
    const auto* in = static_cast<const float*>(pInput);

    std::fill(out, out + frameCount * DEVICE_CHANNELS, 0.0f);

    {
        std::lock_guard<std::mutex> lock(engine->mutex);
        for (auto& slot : engine->slots) {
            if (!slot.playingLine) continue;
            size_t endSample = (slot.endTime > 0.0f) ? static_cast<size_t>(slot.endTime * SAMPLE_RATE) : slot.samples.size();
            const SlotFxAmounts fxAmt = slot.fxAmounts();
            for (ma_uint32 i = 0; i < frameCount; i++) {
                if (!slot.playingLine) break;
                if (engine->djProcessing && slot.djLoopEnabled && slot.rewindRemainingLine == 0 && slot.stopFadeRemainingLine == 0 && slot.positionLine >= slot.djLoopEnd) {
                    slot.positionLine = slot.djLoopStart;
                    slot.sourceFractionLine = 0;
                }
                if (slot.positionLine >= slot.samples.size() || slot.positionLine >= endSample) {
                    slot.playingLine = false;
                    if (!slot.playingMonitor) slot.state = MemeState::ASSIGNED;
                    break;
                }
                float fadeGain = 1.0f;
                double playbackRate = 1.0;
                const bool rewinding = slot.rewindRemainingLine > 0;
                if (rewinding) {
                    const float progress = 1.0f - static_cast<float>(slot.rewindRemainingLine) / static_cast<float>(kDjStopFadeFrames);
                    playbackRate = 1.5 + 1.2 * progress;
                    fadeGain = 1.0f - 0.35f * progress;
                } else if (slot.stopFadeRemainingLine > 0) {
                    const float progress = 1.0f - static_cast<float>(slot.stopFadeRemainingLine) / static_cast<float>(kDjStopFadeFrames);
                    playbackRate = 1.0 - 0.82 * progress;
                    fadeGain = std::pow(std::max(0.0f, 1.0f - progress), 1.35f);
                }
                const size_t firstSample = static_cast<size_t>(slot.startTime * SAMPLE_RATE);
                const size_t nextPos = rewinding
                    ? (slot.positionLine > firstSample ? slot.positionLine - 1 : slot.positionLine)
                    : std::min(slot.positionLine + 1, std::min(endSample, slot.samples.size()) - 1);
                const float a = static_cast<float>(slot.samples[slot.positionLine]);
                const float b = static_cast<float>(slot.samples[nextPos]);
                const float rawSample = (a + (b - a) * static_cast<float>(slot.sourceFractionLine)) * (1.0f / 32768.0f);
                if (rewinding) {
                    slot.sourceFractionLine -= playbackRate;
                    while (slot.sourceFractionLine < 0.0) {
                        if (slot.positionLine > firstSample) --slot.positionLine;
                        slot.sourceFractionLine += 1.0;
                    }
                } else {
                    slot.sourceFractionLine += playbackRate;
                    if (slot.sourceFractionLine >= 1.0) {
                        const size_t advance = static_cast<size_t>(slot.sourceFractionLine);
                        slot.positionLine += advance;
                        slot.sourceFractionLine -= static_cast<double>(advance);
                    }
                }
                const float fxSample = engine->djProcessing ? slot.dspLine.process(rawSample, fxAmt) : rawSample;
                float sampleVal = fxSample * slot.volume * slot.djGain * fadeGain;

                out[i * 2 + 0] += sampleVal;
                out[i * 2 + 1] += sampleVal;
                if (slot.stopFadeRemainingLine > 0 && --slot.stopFadeRemainingLine == 0) {
                    slot.playingLine = false;
                    slot.sourceFractionLine = 0.0;
                    if (!slot.playingMonitor) slot.state = MemeState::ASSIGNED;
                }
                if (rewinding && --slot.rewindRemainingLine == 0) {
                    slot.positionLine = firstSample;
                    slot.sourceFractionLine = 0.0;
                    slot.dspLine.reset();
                }
            }
        }
    }

    float trackPeak = 0.0f;
    for (ma_uint32 i = 0; i < frameCount; ++i)
        trackPeak = std::max(trackPeak, std::abs(out[i * DEVICE_CHANNELS]));
    engine->trackLinePeak.store(trackPeak * engine->masterVolume, std::memory_order_relaxed);

    float peakIn = 0.0f;
    if (in && engine->micEnabled) {
        const bool routeMicToLine = engine->micToLineEnabled.load(std::memory_order_relaxed);
        const float micGain = engine->getMicVolume();

        for (ma_uint32 i = 0; i < frameCount; i++) {
            float inLeft = in[i * DEVICE_CHANNELS + 0] * micGain;
            float inRight = in[i * DEVICE_CHANNELS + 1] * micGain;


            if (routeMicToLine) {
                out[i * 2 + 0] += inLeft;
                out[i * 2 + 1] += inRight;
            }

            if (engine->hearVoice) {
                std::lock_guard<std::mutex> lock(engine->micMonMutex);
                size_t bSize = engine->micMonBuffer.size();
                engine->micMonBuffer[engine->micMonWritePos] = inLeft;
                engine->micMonWritePos = (engine->micMonWritePos + 1) % bSize;
                engine->micMonBuffer[engine->micMonWritePos] = inRight;
                engine->micMonWritePos = (engine->micMonWritePos + 1) % bSize;
            }

            float absL = std::abs(inLeft);
            float absR = std::abs(inRight);
            if (absL > peakIn) peakIn = absL;
            if (absR > peakIn) peakIn = absR;
        }
    }
    engine->micLevel.store(peakIn);

    engine->mixPiano(out, frameCount, engine->pianoLine, engine->pianoVolume.load(std::memory_order_relaxed));
    for (ma_uint32 i = 0; i < frameCount * DEVICE_CHANNELS; i++) {
        out[i] *= engine->masterVolume;
        out[i] = std::clamp(out[i], -1.0f, 1.0f);
    }
}

void AudioEngine::monitor_callback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount) {
    (void)pInput;
    auto* engine = static_cast<AudioEngine*>(pDevice->pUserData);
    auto* out = static_cast<float*>(pOutput);
    std::fill(out, out + frameCount * DEVICE_CHANNELS, 0.0f);

    {
        const bool audible = engine->hearMeme.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(engine->mutex);
        for (auto& slot : engine->slots) {
            if (!slot.playingMonitor) continue;
            size_t endSample = (slot.endTime > 0.0f) ? static_cast<size_t>(slot.endTime * SAMPLE_RATE) : slot.samples.size();
            if (!audible) {
                const size_t end = std::min(endSample, slot.samples.size());
                if (slot.rewindRemainingMonitor > 0) {
                    const size_t consumed = std::min<size_t>(frameCount, slot.rewindRemainingMonitor);
                    const size_t start = static_cast<size_t>(slot.startTime * SAMPLE_RATE);
                    const size_t advance = static_cast<size_t>(consumed * 2.0);
                    slot.positionMonitor = slot.positionMonitor > start + advance ? slot.positionMonitor - advance : start;
                    slot.rewindRemainingMonitor -= consumed;
                    if (slot.rewindRemainingMonitor == 0) {
                        slot.positionMonitor = start;
                        slot.sourceFractionMonitor = 0.0;
                        slot.dspMon.reset();
                    }
                } else if (slot.stopFadeRemainingMonitor > 0) {
                    const size_t consumed = std::min<size_t>(frameCount, slot.stopFadeRemainingMonitor);
                    const double progress = 1.0 - static_cast<double>(slot.stopFadeRemainingMonitor - consumed) / kDjStopFadeFrames;
                    const size_t advance = static_cast<size_t>(consumed * (1.0 - 0.82 * progress));
                    slot.positionMonitor = std::min(end, slot.positionMonitor + advance);
                    slot.stopFadeRemainingMonitor -= consumed;
                    if (slot.stopFadeRemainingMonitor == 0) slot.playingMonitor = false;
                } else {
                    slot.positionMonitor = std::min(end, slot.positionMonitor + frameCount);
                }
                if (engine->djProcessing && slot.djLoopEnabled && slot.rewindRemainingMonitor == 0 && slot.stopFadeRemainingMonitor == 0 && slot.positionMonitor >= slot.djLoopEnd)
                    slot.positionMonitor = slot.djLoopStart + (slot.positionMonitor - slot.djLoopStart) % (slot.djLoopEnd - slot.djLoopStart);
                if (slot.positionMonitor == end || !slot.playingMonitor) {
                    slot.playingMonitor = false;
                    if (!slot.playingLine) slot.state = MemeState::ASSIGNED;
                }
                continue;
            }
            const SlotFxAmounts fxAmt = slot.fxAmounts();
            for (ma_uint32 i = 0; i < frameCount; i++) {
                if (!slot.playingMonitor) break;
                if (engine->djProcessing && slot.djLoopEnabled && slot.rewindRemainingMonitor == 0 && slot.stopFadeRemainingMonitor == 0 && slot.positionMonitor >= slot.djLoopEnd) {
                    slot.positionMonitor = slot.djLoopStart;
                    slot.sourceFractionMonitor = 0;
                }
                if (slot.positionMonitor >= slot.samples.size() || slot.positionMonitor >= endSample) {
                    slot.playingMonitor = false;
                    if (!slot.playingLine) slot.state = MemeState::ASSIGNED;
                    break;
                }
                float fadeGain = 1.0f;
                double playbackRate = 1.0;
                const bool rewinding = slot.rewindRemainingMonitor > 0;
                if (rewinding) {
                    const float progress = 1.0f - static_cast<float>(slot.rewindRemainingMonitor) / static_cast<float>(kDjStopFadeFrames);
                    playbackRate = 1.5 + 1.2 * progress;
                    fadeGain = 1.0f - 0.35f * progress;
                } else if (slot.stopFadeRemainingMonitor > 0) {
                    const float progress = 1.0f - static_cast<float>(slot.stopFadeRemainingMonitor) / static_cast<float>(kDjStopFadeFrames);
                    playbackRate = 1.0 - 0.82 * progress;
                    fadeGain = std::pow(std::max(0.0f, 1.0f - progress), 1.35f);
                }
                const size_t firstSample = static_cast<size_t>(slot.startTime * SAMPLE_RATE);
                const size_t nextPos = rewinding
                    ? (slot.positionMonitor > firstSample ? slot.positionMonitor - 1 : slot.positionMonitor)
                    : std::min(slot.positionMonitor + 1, std::min(endSample, slot.samples.size()) - 1);
                const float a = static_cast<float>(slot.samples[slot.positionMonitor]);
                const float b = static_cast<float>(slot.samples[nextPos]);
                const float rawSample = (a + (b - a) * static_cast<float>(slot.sourceFractionMonitor)) * (1.0f / 32768.0f);
                if (rewinding) {
                    slot.sourceFractionMonitor -= playbackRate;
                    while (slot.sourceFractionMonitor < 0.0) {
                        if (slot.positionMonitor > firstSample) --slot.positionMonitor;
                        slot.sourceFractionMonitor += 1.0;
                    }
                } else {
                    slot.sourceFractionMonitor += playbackRate;
                    if (slot.sourceFractionMonitor >= 1.0) {
                        const size_t advance = static_cast<size_t>(slot.sourceFractionMonitor);
                        slot.positionMonitor += advance;
                        slot.sourceFractionMonitor -= static_cast<double>(advance);
                    }
                }
                const float fxSample = engine->djProcessing ? slot.dspMon.process(rawSample, fxAmt) : rawSample;
                float sampleVal = fxSample * slot.volume * slot.djGain * fadeGain;

                out[i * 2 + 0] += sampleVal;
                out[i * 2 + 1] += sampleVal;
                if (slot.stopFadeRemainingMonitor > 0 && --slot.stopFadeRemainingMonitor == 0) {
                    slot.playingMonitor = false;
                    slot.sourceFractionMonitor = 0.0;
                    if (!slot.playingLine) slot.state = MemeState::ASSIGNED;
                }
                if (rewinding && --slot.rewindRemainingMonitor == 0) {
                    slot.positionMonitor = firstSample;
                    slot.sourceFractionMonitor = 0.0;
                    slot.dspMon.reset();
                }
            }
        }
    }

    float trackPeak = 0.0f;
    for (ma_uint32 i = 0; i < frameCount; ++i)
        trackPeak = std::max(trackPeak, std::abs(out[i * DEVICE_CHANNELS]));
    engine->trackMonitorPeak.store(trackPeak * engine->masterVolume * engine->monitorVolume, std::memory_order_relaxed);

    if (engine->hearVoice) {
        std::lock_guard<std::mutex> lock(engine->micMonMutex);
        size_t bSize = engine->micMonBuffer.size();
        size_t writePos = engine->micMonWritePos;
        size_t readPos = engine->micMonReadPos;

        size_t avail = (writePos >= readPos) ? (writePos - readPos) : (bSize - readPos + writePos);
        size_t needed = frameCount * DEVICE_CHANNELS;

        if (avail > needed + 2048) {
            readPos = (writePos + bSize - needed) % bSize;
            avail = needed;
        }

        size_t toRead = std::min(avail, needed);
        for (size_t i = 0; i < toRead; i++) {
            out[i] += engine->micMonBuffer[readPos];
            readPos = (readPos + 1) % bSize;
        }
        engine->micMonReadPos = readPos;
    }
    for (ma_uint32 i = 0; i < frameCount * DEVICE_CHANNELS; i++) {
        out[i] *= engine->masterVolume * engine->monitorVolume;
        out[i] = std::clamp(out[i], -1.0f, 1.0f);
    }

    // Practice locally without VB-CABLE; virtual output remains guarded by the
    // existing master mute. Existing mic/meme monitoring behavior is unchanged.
    engine->mixPiano(out, frameCount, engine->pianoMonitor,
        engine->pianoVolume.load(std::memory_order_relaxed) * engine->monitorVolume);
    for (ma_uint32 i = 0; i < frameCount * DEVICE_CHANNELS; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

bool AudioEngine::start(const ma_device_id* mic, const ma_device_id* line, const ma_device_id* monitor) {
    if (isRunning) return true;
    if (!EnsureAudioContext()) return false;

    ma_device_config lineCfg = ma_device_config_init(ma_device_type_duplex);
    lineCfg.capture.format = ma_format_f32;
    lineCfg.capture.channels = DEVICE_CHANNELS;
    lineCfg.capture.pDeviceID = mic;
    lineCfg.playback.format = ma_format_f32;
    lineCfg.playback.channels = DEVICE_CHANNELS;
    lineCfg.playback.pDeviceID = line;
    lineCfg.wasapi.noAutoStreamRouting = MA_TRUE;
    lineCfg.sampleRate = SAMPLE_RATE;
    lineCfg.periodSizeInFrames = 1024;
    lineCfg.dataCallback = line_callback;
    lineCfg.pUserData = this;
    if (ma_device_init(&g_audioContext, &lineCfg, &deviceLine) != MA_SUCCESS) return false;
    if (ma_device_start(&deviceLine) != MA_SUCCESS) {
        ma_device_uninit(&deviceLine);
        return false;
    }
    isRunning = true;
    if (monitor) switchMonitor(monitor);
    return true;
}

bool AudioEngine::switchMonitor(const ma_device_id* monitor) {
    if (!monitor || !isRunning) return false;
    auto replacement = std::make_unique<ma_device>();
    auto cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = DEVICE_CHANNELS;
    cfg.playback.pDeviceID = monitor;
    cfg.wasapi.noAutoStreamRouting = MA_TRUE;
    cfg.sampleRate = SAMPLE_RATE;
    cfg.periodSizeInFrames = 1024;
    cfg.dataCallback = monitor_callback;
    cfg.pUserData = this;
    if (ma_device_init(&g_audioContext, &cfg, replacement.get()) != MA_SUCCESS) return false;
    // Only one monitor callback may advance the playhead at a time.
    if (deviceMonitor) ma_device_stop(deviceMonitor.get());
    if (ma_device_start(replacement.get()) != MA_SUCCESS) {
        ma_device_uninit(replacement.get());
        if (deviceMonitor) ma_device_start(deviceMonitor.get());
        return false;
    }
    if (deviceMonitor) ma_device_uninit(deviceMonitor.get());
    deviceMonitor = std::move(replacement);
    return true;
}

void AudioEngine::stop() {
    stopPianoNotes();
    if (!isRunning) return;
    isRunning = false;
    ma_device_uninit(&deviceLine);
    if (deviceMonitor) {
        ma_device_uninit(deviceMonitor.get());
        deviceMonitor.reset();
    }
    pianoLine.reset();
    pianoMonitor.reset();
}

static std::wstring ReadWindowsEndpointId(IMMDevice& device) {
    LPWSTR rawId = nullptr;
    const HRESULT result = device.GetId(&rawId);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> id(rawId, CoTaskMemFree);
    return SUCCEEDED(result) && id ? id.get() : L"";
}

static std::string ReadWindowsEndpointName(IPropertyStore& properties, const PROPERTYKEY& key) {
    PROPVARIANT value{};
    std::string name;
    if (SUCCEEDED(properties.GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal) {
        name = WideToUTF8(value.pwszVal);
    }
    PropVariantClear(&value);
    return name;
}

static bool ListWindowsEndpoints(IMMDeviceEnumerator& enumerator, EDataFlow flow,
    std::vector<AudioEndpoint>& active, std::vector<AudioEndpoint>* inactive = nullptr) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDevice> defaultDevice;
    std::wstring defaultId;
    if (SUCCEEDED(enumerator.GetDefaultAudioEndpoint(flow, eConsole, defaultDevice.GetAddressOf()))) {
        defaultId = ReadWindowsEndpointId(*defaultDevice.Get());
    }

    ComPtr<IMMDeviceCollection> devices;
    DWORD states = DEVICE_STATE_ACTIVE;
    if (inactive) states |= DEVICE_STATE_DISABLED | DEVICE_STATE_UNPLUGGED;
    if (FAILED(enumerator.EnumAudioEndpoints(flow, states, devices.GetAddressOf()))) return false;
    UINT count = 0;
    if (FAILED(devices->GetCount(&count))) return false;

    active.assign(1, AudioEndpoint{ "Mặc định (Windows)" });
    if (inactive) inactive->clear();
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        DWORD state = 0;
        if (FAILED(devices->Item(i, device.GetAddressOf())) || FAILED(device->GetState(&state))) continue;
        if (state != DEVICE_STATE_ACTIVE &&
            (!inactive || !(state & (DEVICE_STATE_DISABLED | DEVICE_STATE_UNPLUGGED)))) continue;

        const auto id = ReadWindowsEndpointId(*device.Get());
        AudioEndpoint endpoint;
        if (id.empty() || id.size() >= _countof(endpoint.id.wasapi)) continue;
        std::copy(id.cbegin(), id.cend(), endpoint.id.wasapi);
        endpoint.windowsId = WideToUTF8(id);
        endpoint.isDefault = id == defaultId;

        ComPtr<IPropertyStore> properties;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, properties.GetAddressOf()))) {
            endpoint.name = ReadWindowsEndpointName(*properties.Get(), PKEY_Device_FriendlyName);
            endpoint.adapterName = ReadWindowsEndpointName(*properties.Get(), PKEY_DeviceInterface_FriendlyName);
        }
        if (endpoint.name.empty()) endpoint.name = endpoint.adapterName;
        (state == DEVICE_STATE_ACTIVE ? active : *inactive).push_back(std::move(endpoint));
    }
    return true;
}

bool AudioEngine::listDevices(std::vector<AudioEndpoint>& inputs, std::vector<AudioEndpoint>& outputs,
    std::vector<AudioEndpoint>& inactiveOutputs) {
    if (!EnsureAudioContext()) return false;
    if (g_audioContext.backend == ma_backend_wasapi) {
        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            IID_PPV_ARGS(enumerator.GetAddressOf())))) return false;
        return ListWindowsEndpoints(*enumerator.Get(), eRender, outputs, &inactiveOutputs)
            && ListWindowsEndpoints(*enumerator.Get(), eCapture, inputs);
    }

    ma_device_info *play = nullptr, *cap = nullptr;
    ma_uint32 playCount = 0, capCount = 0;
    if (ma_context_get_devices(&g_audioContext, &play, &playCount, &cap, &capCount) != MA_SUCCESS) return false;
    auto copy = [](const ma_device_info* devices, ma_uint32 count, std::vector<AudioEndpoint>& dest) {
        dest.assign(1, AudioEndpoint{ "Mặc định (Windows)" });
        for (ma_uint32 i = 0; i < count; ++i) {
            const auto& d = devices[i];
            dest.push_back({ d.name, d.id, d.isDefault != 0 });
        }
    };
    copy(play, playCount, outputs);
    copy(cap, capCount, inputs);
    inactiveOutputs.clear();
    return true;
}
