#include <deque>
#include <future>

static std::filesystem::path PickPianoFile(bool save, const wchar_t* filter, const wchar_t* extension) {
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g_MainHwnd;
    dialog.lpstrFilter = filter;
    dialog.lpstrDefExt = extension;
    dialog.lpstrFile = path;
    dialog.nMaxFile = IM_ARRAYSIZE(path);
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))) return {};
    return path;
}

static const char* g_PianoTransportStatus = "";
static std::string g_PianoSongTitle;
static std::future<bool> g_PianoBankLoad;
static bool g_PianoBankLoadStarted = false;
static bool g_PianoBankLoadFailed = false;
static bool g_PianoSeeking = false, g_PianoSeekWasPlaying = false, g_PianoSeekWasPaused = false;
static void StopPianoPerformance();

static void StartPianoBankLoad() {
    if (!gEngine || g_PianoBankLoadStarted || gEngine->samplePiano().ready()) return;
    g_PianoBankLoadStarted = true;
    const auto bankPath = g_PianoBankPath;
    try {
        g_PianoBankLoad = std::async(std::launch::async, [engine = gEngine, bankPath] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            return engine->samplePiano().load(bankPath);
        });
    } catch (...) {
        g_PianoBankLoadFailed = true;
    }
}

static bool EnsurePianoBankLoaded() {
    auto& sampler = gEngine->samplePiano();
    if (sampler.ready()) return true;
    StartPianoBankLoad();
    if (g_PianoBankLoad.valid() && g_PianoBankLoad.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        try { g_PianoBankLoadFailed = !g_PianoBankLoad.get(); }
        catch (...) { g_PianoBankLoadFailed = true; }
    }
    return sampler.ready();
}
static std::array<int, 256> g_PianoSongKeys{};
static std::array<std::array<uint8_t, 128>, PianoSampler::PlaybackFirst> g_PianoSongNotes{};
struct PianoPracticeVoice {
    int channel = -1;
    uint8_t velocity = 0;
};
static std::array<PianoPracticeVoice, 128> g_PianoFirstVoices{};
static std::array<PianoPracticeVoice, 128> g_PianoCurrentVoices{};
static std::array<int, kPianoBindingCount> g_PianoFirstPracticeNotes{};
static UINT PianoSongVirtualKey(UINT scan);

static bool PianoSongUsesKey(UINT vk) {
    return vk != VK_SHIFT && vk != VK_LSHIFT && vk != VK_RSHIFT;
}

static int PianoSongBinding(UINT vk) {
    return PianoSongUsesKey(vk) ? PianoBindingForKey(vk) : -1;
}

static void PlayPianoPracticeNote(PianoSampler& sampler, int hand, int midi, bool down, float velocity) {
    if (!sampler.practiceFollowsPlayback.load()) {
        sampler.note(hand, midi, down, velocity);
        return;
    }

    auto& heldChannel = g_PianoHeldChannel[hand][midi];
    if (down) {
        auto voice = g_PianoCurrentVoices[midi];
        if (voice.channel < 0) voice.channel = hand;
        if (!g_PianoSongNotes[voice.channel][midi]) {
            for (int channel = 0; channel < PianoSampler::PlaybackFirst; ++channel) {
                if (channel == 9 || !g_PianoSongNotes[channel][midi]) continue;
                voice = {channel, g_PianoSongNotes[channel][midi]};
                break;
            }
        }
        heldChannel = voice.channel;
        sampler.note(heldChannel, midi, true, voice.velocity ? voice.velocity / 127.0f : velocity);
    } else if (!g_PianoSampleDown[1 - hand][midi] || g_PianoHeldChannel[1 - hand][midi] != heldChannel) {
        sampler.note(heldChannel, midi, false, 0);
    }
}

static void PreparePianoPractice() {
    g_PianoPracticeNotes.fill(0);
    g_PianoFirstVoices.fill({});
    const bool useEopKeys = PianoUsesEopKeys();
    std::array<bool, 128> needsBinding{};
    int first = -1;
    for (const auto& event : g_PianoPerformance.events) {
        if ((event.status & 0xf0) != 0x90 || !event.b || event.a >= 128) continue;
        const auto channel = event.status & 15;
        if (channel == 9) continue;
        const int key = useEopKeys && event.sourceScan
            ? PianoSongBinding(PianoSongVirtualKey(event.sourceScan)) : -1;
        if (key >= 0 && event.a >= PianoSynthState::FIRST_MIDI && event.a <= PianoSynthState::LAST_MIDI) {
            if (!g_PianoPracticeNotes[key]) g_PianoPracticeNotes[key] = event.a;
        } else if (useEopKeys) {
            needsBinding[event.a] = true;
        }
        if (event.visualOnly) continue;
        if (first < 0) first = channel;
        auto& voice = g_PianoFirstVoices[event.a];
        if (voice.channel < 0) voice = {channel, event.b};
    }
    for (auto& voice : g_PianoFirstVoices) if (voice.channel < 0) voice.channel = std::max(0, first);
    g_PianoCurrentVoices = g_PianoFirstVoices;
    gEngine->samplePiano().practiceFollowsPlayback.store(first >= 0);

    if (!useEopKeys) {
        g_PianoFirstPracticeNotes = g_PianoPracticeNotes;
        return;
    }
    std::array<int, 128> bindings{};
    for (int key = 0; key < kPianoBindingCount; ++key)
        if (PianoSongUsesKey(kPianoBindings[key].vk)) ++bindings[PianoMidi(key)];
    for (int midi = PianoSynthState::FIRST_MIDI; midi <= PianoSynthState::LAST_MIDI; ++midi) {
        if (!needsBinding[midi] || bindings[midi]) continue;
        int best = -1, distance = 128;
        for (int key = 0; key < kPianoBindingCount; ++key) {
            if (g_PianoPracticeNotes[key] || !PianoSongUsesKey(kPianoBindings[key].vk)) continue;
            const int original = PianoMidi(key);
            if (needsBinding[original] && bindings[original] <= 1) continue;
            const int gap = std::abs(original - midi);
            if (gap < distance) { best = key; distance = gap; }
        }
        if (best >= 0) {
            --bindings[PianoMidi(best)];
            g_PianoPracticeNotes[best] = midi;
            ++bindings[midi];
        }
    }
    g_PianoFirstPracticeNotes = g_PianoPracticeNotes;
}

static UINT PianoSongVirtualKey(UINT scan) {
    if (scan == 0x9c) return BackgroundKeyboard::KeypadEnter;
    if (scan == 0xb5) return VK_DIVIDE;
    if (scan == 0x37) return VK_MULTIPLY;
    if (scan == 0x4a) return VK_SUBTRACT;
    if (scan == 0x4e) return VK_ADD;
    if (scan == 0x45) return VK_NUMLOCK;
    if (const UINT numpad = KeyboardNumpadKey(scan)) return numpad;
    return MapVirtualKeyW((scan & 128) ? 0xe000 | (scan & 127) : scan, MAPVK_VSC_TO_VK_EX);
}

static int PianoPlaybackKeyNote(UINT vk, int binding) {
    if ((!g_PianoPerformance.playing && !g_PianoPerformance.paused) || binding < 0 || !PianoSongUsesKey(vk)) return -1;
    const bool useEopKeys = PianoUsesEopKeys();
    if (useEopKeys && vk < g_PianoSongKeys.size() && g_PianoSongKeys[vk] >= 0)
        return g_PianoSongKeys[vk];
    const int midi = PianoMidi(binding);
    if (!g_PianoPlaybackDown[0][midi] && !g_PianoPlaybackDown[1][midi]) return -1;
    const int hand = g_PianoPlaybackDown[0][midi] ? 0 : 1;
    int first = -1;
    for (int candidate = 0; candidate < kPianoBindingCount; ++candidate) {
        const UINT key = kPianoBindings[candidate].vk;
        if (!PianoSongUsesKey(key)) continue;
        if (useEopKeys && key < g_PianoSongKeys.size() && g_PianoSongKeys[key] == midi)
            return -1; // The recorded key is already lit.
        if (PianoMidi(candidate) != midi) continue;
        if (first < 0) first = candidate;
        if ((kPianoBindings[candidate].leftHand ? 0 : 1) == hand &&
            (kPianoBindings[first].leftHand ? 0 : 1) != hand) first = candidate;
    }
    return binding == first ? midi : -1;
}

static void ClearPianoPlayback() {
    auto& sampler = gEngine->samplePiano();
    sampler.resetChannels(true);
    sampler.playbackActive.store(false);
    g_PianoSongKeys.fill(-1);
    g_PianoSongNotes = {};
    for (auto& hand : g_PianoPlaybackDown) std::fill_n(hand, 128, false);
}

static void ApplyPianoEvent(PianoSampler& sampler, const PianoEvent& event, bool sound = true) {
    const int midiChannel = event.status & 15;
    const int channel = PianoSampler::PlaybackFirst + midiChannel;
    switch (event.status & 0xf0) {
    case 0x80:
    case 0x90: {
        const bool on = (event.status & 0xf0) == 0x90 && event.b;
        if (PianoUsesEopKeys() && event.sourceScan) {
            const UINT vk = PianoSongVirtualKey(event.sourceScan);
            const int key = PianoSongBinding(vk);
            if (key >= 0 && event.a >= PianoSynthState::FIRST_MIDI && event.a <= PianoSynthState::LAST_MIDI) {
                if (vk < g_PianoSongKeys.size()) g_PianoSongKeys[vk] = on ? event.a : -1;
                if (on) g_PianoPracticeNotes[key] = event.a;
            }
        }
        if (on && midiChannel != 9 && event.a < 128)
            g_PianoCurrentVoices[event.a] = {midiChannel, event.b};
        if (event.visualOnly || event.a >= 128) break;
        g_PianoSongNotes[midiChannel][event.a] = on ? event.b : 0;
        for (int hand = 0; hand < 2; ++hand) {
            bool held = g_PianoSongNotes[hand][event.a] != 0;
            if (hand == (event.a < 60 ? 0 : 1))
                for (int other = 2; other < PianoSampler::PlaybackFirst && !held; ++other)
                    held = other != 9 && g_PianoSongNotes[other][event.a] != 0;
            g_PianoPlaybackDown[hand][event.a] = held;
        }
        if (sound) sampler.note(channel, event.a, on, event.b / 127.0f);
        break;
    }
    case 0xc0: sampler.program[channel].store(midiChannel == 9 ? 128 : event.a); break;
    case 0xe0: sampler.playbackPitch.store((event.a + 128 * event.b - 8192) / 4096.0f); break;
    case 0xb0:
        if (event.a == 1) sampler.playbackModulation.store(event.b / 127.0f);
        if (event.a == 64) sampler.sustain[channel].store(event.b >= 64);
        if (event.a == 7) sampler.volume[channel].store(event.b / 127.0f);
        break;
    }
}

static void PreparePianoNoteLengths(PianoPerformance& take) {
    std::array<std::deque<size_t>, 16 * 128> held;
    for (size_t i = 0; i < take.events.size(); ++i) {
        auto& event = take.events[i];
        event.durationMs = 0;
        if (event.a >= 128) continue;
        const size_t voice = (event.status & 15) * 128 + event.a;
        const bool noteOn = (event.status & 0xf0) == 0x90 && event.b;
        const bool noteOff = (event.status & 0xf0) == 0x80 || ((event.status & 0xf0) == 0x90 && !event.b);
        if (noteOn) held[voice].push_back(i);
        else if (noteOff && !held[voice].empty()) {
            const size_t onset = held[voice].front();
            held[voice].pop_front();
            take.events[onset].durationMs = event.ms > take.events[onset].ms
                ? event.ms - take.events[onset].ms : 1;
        }
    }
}

static void ApplyPianoPracticeGroupKeys() {
    g_PianoPracticeExtraNotes.fill(-1);
    if (!g_PianoPracticeGroupActive) return;
    g_PianoPracticeNotes = g_PianoFirstPracticeNotes;
    if (PianoUsesEopKeys()) {
        const auto& events = g_PianoPerformance.events;
        const auto groupEnd = events.begin() + g_PianoPracticeNextCursor;
        auto event = std::lower_bound(events.begin(), groupEnd, g_PianoPracticeGroupAt,
            [](const PianoEvent& item, uint32_t time) { return item.ms < time; });
        for (; event != groupEnd; ++event) {
            if (!event->sourceScan || (event->status & 0xf0) != 0x90 || !event->b || event->a >= 128) continue;
            const int key = PianoSongBinding(PianoSongVirtualKey(event->sourceScan));
            if (key >= 0) g_PianoPracticeNotes[key] = event->a;
        }
    }

    std::array<int, 128> available{};
    for (int key = 0; key < kPianoBindingCount; ++key)
        if (PianoSongUsesKey(kPianoBindings[key].vk)) ++available[PianoMidi(key)];
    for (int midi = 0; midi < 128; ++midi) {
        if (!g_PianoPracticeExpected[midi] || available[midi]) continue;
        // Keep the letter keys and at least one shortcut for every other note in the chord.
        for (int key = kPianoBindingCount - 1; key >= kPianoKeyCount; --key) {
            if (g_PianoPracticeExtraNotes[key] >= 0 || g_PianoUiDown[key] || kPianoBindings[key].vk == VK_NUMLOCK) continue;
            const int original = PianoMidi(key);
            if (g_PianoPracticeExpected[original] && available[original] == 1) continue;
            g_PianoPracticeExtraNotes[key] = midi;
            --available[original];
            ++available[midi];
            break;
        }
    }
}

static void StartNextPianoPracticeGroup() {
    auto& events = g_PianoPerformance.events;
    g_PianoPracticeGroupActive = false;
    std::fill(std::begin(g_PianoPracticeExpected), std::end(g_PianoPracticeExpected), false);
    std::fill(std::begin(g_PianoPracticePressed), std::end(g_PianoPracticePressed), false);
    size_t first = g_PianoPracticeNextCursor;
    while (first < events.size()) {
        const auto& event = events[first];
        if (!event.visualOnly && (event.status & 0xf0) == 0x90 && event.b && (event.status & 15) != 9 &&
            event.a >= PianoSynthState::FIRST_MIDI && event.a <= PianoSynthState::LAST_MIDI) break;
        ++first;
    }
    if (first == events.size()) {
        g_PianoTransportStatus = "Đã hoàn thành bài luyện tập";
        return;
    }

    g_PianoPracticeGroupAt = events[first].ms;
    constexpr uint32_t chordWindowMs = 25;
    size_t next = first;
    for (; next < events.size() && events[next].ms <= g_PianoPracticeGroupAt + chordWindowMs; ++next) {
        const auto& event = events[next];
        if (!event.visualOnly && (event.status & 0xf0) == 0x90 && event.b && (event.status & 15) != 9 &&
            event.a >= PianoSynthState::FIRST_MIDI && event.a <= PianoSynthState::LAST_MIDI)
            g_PianoPracticeExpected[event.a] = true;
    }
    g_PianoPracticeNextCursor = next;
    g_PianoPracticeGroupActive = true;
    g_PianoPracticeErrorUntil = 0;
    ApplyPianoPracticeGroupKeys();
}

static void StartPianoPractice() {
    if (g_PianoPerformance.events.empty()) return;
    if (g_PianoPerformance.playing || g_PianoPerformance.paused) StopPianoPerformance();
    ClearPianoPlayback();
    g_PianoPracticeMode = true;
    g_PianoPracticeNextCursor = 0;
    g_PianoTransportStatus = "Luyện tập: bấm các phím đang ở vạch đỏ";
    StartNextPianoPracticeGroup();
}

static void StopPianoPractice() {
    if (g_PianoPracticeMode) g_PianoPracticeNotes = g_PianoFirstPracticeNotes;
    g_PianoPracticeMode = false;
    g_PianoPracticeGroupActive = false;
    std::fill(std::begin(g_PianoPracticeExpected), std::end(g_PianoPracticeExpected), false);
    std::fill(std::begin(g_PianoPracticePressed), std::end(g_PianoPracticePressed), false);
    g_PianoPracticeErrorUntil = 0;
}

static void HandlePianoPracticeKey(int midi, bool down) {
    if (!g_PianoPracticeMode || !g_PianoPracticeGroupActive || midi < 0 || midi >= 128) return;
    if (!down) {
        if (g_PianoPracticeExpected[midi] &&
            !std::equal(std::begin(g_PianoPracticeExpected), std::end(g_PianoPracticeExpected),
                std::begin(g_PianoPracticePressed), [](bool expected, bool pressed) { return !expected || pressed; }))
            g_PianoPracticePressed[midi] = false;
        return;
    }
    if (!g_PianoPracticeExpected[midi]) {
        g_PianoPracticeErrorUntil = GetTickCount64() + 240;
        return;
    }
    g_PianoPracticePressed[midi] = true;
    const bool complete = std::equal(std::begin(g_PianoPracticeExpected), std::end(g_PianoPracticeExpected),
        std::begin(g_PianoPracticePressed), [](bool expected, bool pressed) { return !expected || pressed; });
    if (complete) StartNextPianoPracticeGroup();
}

static void SeekPianoPerformance(double position) {
    auto& take = g_PianoPerformance;
    ClearPianoPlayback();
    take.position = position;
    take.cursor = 0;
    take.lastTick = GetTickCount64();
    auto& sampler = gEngine->samplePiano();
    if (!take.playing && !sampler.practiceFollowsPlayback.load()) return;
    g_PianoPracticeNotes = g_PianoFirstPracticeNotes;
    g_PianoCurrentVoices = g_PianoFirstVoices;
    sampler.playbackPitch.store(0);
    sampler.playbackModulation.store(0);
    for (int i = PianoSampler::PlaybackFirst; i < PianoSampler::ChannelCount; ++i) {
        sampler.program[i].store(i == PianoSampler::PlaybackFirst + 9 ? 128 : 0);
        sampler.volume[i].store(1);
        sampler.sustain[i].store(false);
    }
    while (take.cursor < take.events.size() && take.events[take.cursor].ms <= position)
        ApplyPianoEvent(sampler, take.events[take.cursor++], false);
    if (!take.playing) return;
    for (int channel = 0; channel < PianoSampler::PlaybackFirst; ++channel)
        for (int midi = 0; midi < 128; ++midi)
            if (const auto velocity = g_PianoSongNotes[channel][midi])
                sampler.note(PianoSampler::PlaybackFirst + channel, midi, true, velocity / 127.0f);
    sampler.playbackActive.store(true);
}

static void StopPianoPerformance() {
    auto& take = g_PianoPerformance;
    if (take.recording) {
        StopPianoUiNotes();
        const auto now = GetTickCount64();
        for (int hand = 0; hand < 2; ++hand) take.capture(now, 0xb0 | hand, 64, 0);
        PreparePianoNoteLengths(take);
        g_PianoTransportStatus = "Đã kết thúc ghi";
    }
    take.recording = take.playing = take.paused = false;
    SeekPianoPerformance(0);
}

static void RecordPianoPerformance() {
    if (g_PianoPerformance.recording) {
        StopPianoPerformance();
        return;
    }
    StopPianoPerformance();
    StopPianoUiNotes();
    auto& take = g_PianoPerformance;
    auto& sampler = gEngine->samplePiano();
    if (!sampler.ready()) { g_PianoTransportStatus = "Cần nạp nguồn âm SF2"; return; }
    sampler.enabled.store(true);
    take.events.clear();
    sampler.practiceFollowsPlayback.store(false);
    g_PianoPracticeNotes.fill(0);
    g_PianoFirstPracticeNotes.fill(0);
    g_PianoSongHasScans = false;
    g_PianoSongTitle.clear();
    take.recordStart = GetTickCount64();
    take.recording = true;
    for (int hand = 0; hand < 2; ++hand) {
        take.capture(take.recordStart, 0xc0 | hand, std::min(127, sampler.program[hand].load()), 0);
        take.capture(take.recordStart, 0xb0 | hand, 64, sampler.sustain[hand].load() ? 127 : 0);
        take.capture(take.recordStart, 0xb0 | hand, 7, static_cast<int>(sampler.volume[hand].load() * 127));
    }
    take.capture(take.recordStart, 0xb0, 1, static_cast<int>(std::lround(gEngine->getPianoModulation() * 127)));
    g_PianoTransportStatus = "Đang ghi MIDI";
}

static void PlayPausePianoPerformance() {
    auto& take = g_PianoPerformance;
    auto& sampler = gEngine->samplePiano();
    if (take.recording) StopPianoPerformance();
    if (take.events.empty() || !sampler.ready()) return;
    if (take.playing) {
        take.playing = false;
        take.paused = true;
        // Retain the current reference note and keyboard guide while practicing a paused phrase.
        sampler.resetChannels(true);
        sampler.playbackActive.store(false);
    } else {
        take.playing = true;
        take.paused = false;
        SeekPianoPerformance(take.position);
    }
}

static void UpdatePianoPerformance() {
    auto& take = g_PianoPerformance;
    if (!take.playing) return;
    const uint64_t now = GetTickCount64();
    take.position += (now - take.lastTick) * static_cast<double>(take.speed);
    take.lastTick = now;
    auto& sampler = gEngine->samplePiano();
    while (take.cursor < take.events.size() && take.events[take.cursor].ms <= take.position)
        ApplyPianoEvent(sampler, take.events[take.cursor++]);
    if (take.position >= take.duration() + 1200.0) {
        if (take.loop) SeekPianoPerformance(0);
        else StopPianoPerformance();
    }
}

static void OpenPianoSong(const std::filesystem::path& path, bool eop, bool play) {
    const bool resumePractice = g_PianoPracticeMode;
    PianoPerformance song;
    if (!(eop ? song.loadEop(path) : song.loadMidi(path))) {
        g_PianoTransportStatus = eop ? "Không đọc được tệp EOP" : "Không đọc được MIDI";
        return;
    }
    StopPianoPerformance();
    g_PianoPerformance.events.swap(song.events);
    PreparePianoNoteLengths(g_PianoPerformance);
    g_PianoSongHasScans = eop;
    g_PianoSongTitle = WideToUTF8(path.stem().wstring());
    StopPianoUiNotes();
    PreparePianoPractice();
    SeekPianoPerformance(0);
    const auto& sampler = gEngine->samplePiano();
    g_PianoTransportStatus = !sampler.ready() ? "Piano đang thiếu mẫu âm" : "";
    if (resumePractice) StartPianoPractice();
    else if (play) PlayPausePianoPerformance();
}

static bool IsPianoLibrarySong(const std::filesystem::path& path) {
    const auto ext = path.extension().wstring();
    return _wcsicmp(ext.c_str(), L".eop") == 0 ||
        _wcsicmp(ext.c_str(), L".mid") == 0 || _wcsicmp(ext.c_str(), L".midi") == 0;
}

static void SetPianoKeyMode(bool useEopKeys) {
    if (g_PianoUseEopKeys == useEopKeys) return;
    g_PianoUseEopKeys = useEopKeys;
    SavePianoKeyMode();
    if (!g_PianoSongHasScans) return;

    StopPianoUiNotes();
    PreparePianoPractice();
    if (g_PianoPracticeMode) {
        std::fill_n(g_PianoPracticePressed, 128, false);
        g_PianoPracticeErrorUntil = 0;
        ApplyPianoPracticeGroupKeys();
    } else {
        SeekPianoPerformance(g_PianoPerformance.position);
    }
}

static void DrawPianoTransport(float width, float rowHeight, float gap, float scale) {
    static const wchar_t songFilter[] = L"Piano (*.eop;*.mid;*.midi)\0*.eop;*.mid;*.midi\0EOP (*.eop)\0*.eop\0MIDI (*.mid;*.midi)\0*.mid;*.midi\0\0";
    const std::filesystem::path userLibrary = std::filesystem::path("memes_data") / "piano_library";
    const auto readLibrary = [&] {
        std::vector<std::filesystem::path> songs;
        for (const auto& dir : {GetAssetPath("piano_music"), userLibrary}) {
            std::error_code error;
            std::filesystem::directory_iterator files(dir, error), end;
            for (; !error && files != end; files.increment(error)) {
                std::error_code entryError;
                if (files->is_regular_file(entryError) && IsPianoLibrarySong(files->path()))
                    songs.push_back(files->path());
            }
        }
        std::sort(songs.begin(), songs.end(), [](const auto& a, const auto& b) {
            return _wcsicmp(a.filename().c_str(), b.filename().c_str()) < 0;
        });
        return songs;
    };
    static std::vector<std::filesystem::path> library;
    auto& take = g_PianoPerformance;
    const bool english = UiIsEnglish();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float height = rowHeight * .80f;
    const auto positionRow = [&](int row) {
        ImGui::SetCursorScreenPos(ImVec2(origin.x,
            origin.y + row * (rowHeight + gap) + (rowHeight - height) * .5f));
    };
    const float fontSize = 17.0f * scale;
    ImGui::PushFont(g_FontKey, fontSize);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f * scale, (height - fontSize) * .5f));
    positionRow(0);
    if (ImGui::Button(english ? "EOP library" : "Thư viện EOP", ImVec2(width, height))) {
        library = readLibrary();
        ImGui::OpenPopup("##eopLibrary");
    }
    positionRow(1);
    ImGui::BeginDisabled(take.events.empty() || g_PianoPracticeMode || !gEngine->samplePiano().ready());
    const char* playback = take.playing ? (english ? "Pause" : "Tạm dừng") : (english ? "Play" : "Phát");
    if (ImGui::Button(playback, ImVec2(width, height))) PlayPausePianoPerformance();
    ImGui::EndDisabled();
    positionRow(2);
    ImGui::BeginDisabled(take.events.empty() && !g_PianoPracticeMode);
    const bool practicing = g_PianoPracticeMode;
    if (practicing) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(70,108,211,255));
    const char* practice = practicing ? (english ? "Exit practice" : "Thoát tập") : (english ? "Practice" : "Luyện tập");
    if (ImGui::Button(practice, ImVec2(width, height))) {
        if (g_PianoPracticeMode) StopPianoPractice();
        else StartPianoPractice();
    }
    if (practicing) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    positionRow(3);
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat("##pianoSpeed", &take.speed, .25f, 2.0f,
        english ? "Speed %.2fx" : "Tốc độ %.2fx", ImGuiSliderFlags_AlwaysClamp);
    positionRow(4);
    if (ImGui::Button(english ? "Key settings" : "Cài đặt phím", ImVec2(width, height)))
        ImGui::OpenPopup("##pianoKeySettings");
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    if (ImGui::BeginPopup("##pianoKeySettings")) {
        if (ImGui::RadioButton("Mặc định của tôi", !g_PianoUseEopKeys)) SetPianoKeyMode(false);
        if (ImGui::RadioButton("Theo phím EOP", g_PianoUseEopKeys)) SetPianoKeyMode(true);
        ImGui::Separator();
        if (ImGui::Checkbox(UiIsEnglish() ? "Play with computer keyboard" : "Chơi bằng bàn phím máy tính",
            &g_KeyboardEnabled) && !g_KeyboardEnabled) ReleasePianoWindowInput();
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##eopLibrary")) {
        if (ImGui::Button("Thêm EOP / MIDI")) {
            const auto source = PickPianoFile(false, songFilter, L"eop");
            if (!source.empty()) {
                PianoPerformance song;
                const bool isEop = _wcsicmp(source.extension().c_str(), L".eop") == 0;
                if (!IsPianoLibrarySong(source) || !(isEop ? song.loadEop(source) : song.loadMidi(source))) {
                    g_PianoTransportStatus = "Không đọc được bài EOP / MIDI";
                } else {
                    std::error_code error;
                    const auto destination = userLibrary / source.filename();
                    std::filesystem::create_directories(userLibrary, error);
                    if (!error && std::filesystem::copy_file(source, destination, error)) {
                        library = readLibrary();
                        g_PianoTransportStatus = "Đã thêm vào thư viện";
                    } else if (error == std::errc::file_exists) {
                        g_PianoTransportStatus = "Thư viện đã có tệp cùng tên";
                    } else {
                        g_PianoTransportStatus = "Không lưu được bài vào thư viện";
                    }
                }
            }
        }
        if (g_PianoTransportStatus[0]) ImGui::TextDisabled("%s", g_PianoTransportStatus);
        ImGui::Text("%zu bài", library.size());
        static ImGuiTextFilter filter;
        filter.Draw("##eopFilter", 300);
        ImGui::BeginChild("##eopSongs", ImVec2(360, 280));
        for (size_t i = 0; i < library.size(); ++i) {
            const auto& song = library[i];
            const auto title = WideToUTF8(song.stem().wstring());
            ImGui::PushID(static_cast<int>(i));
            if (filter.PassFilter(title.c_str()) && ImGui::Selectable(title.c_str())) {
                OpenPianoSong(song, _wcsicmp(song.extension().c_str(), L".eop") == 0, true);
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
}

static void DrawPianoTimeline() {
    auto& take = g_PianoPerformance;
    if (!g_PianoSongTitle.empty()) {
        ImGui::TextWrapped("%s", g_PianoSongTitle.c_str());
    }
    if (g_PianoTransportStatus[0]) {
        if (!g_PianoSongTitle.empty()) ImGui::SameLine();
        ImGui::TextDisabled("%s", g_PianoTransportStatus);
    }
    float seconds = static_cast<float>(std::min(take.position, static_cast<double>(take.duration())) / 1000);
    ImGui::BeginDisabled(take.recording || take.events.empty() || g_PianoPracticeMode);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool sliderChanged = ImGui::SliderFloat("##timeline", &seconds, 0, take.duration() / 1000.0f, "%.2f giây", ImGuiSliderFlags_AlwaysClamp);
    const bool sliderActive = ImGui::IsItemActive();
    if (sliderActive && !g_PianoSeeking) {
        g_PianoSeeking = true;
        g_PianoSeekWasPlaying = take.playing;
        g_PianoSeekWasPaused = take.paused;
        if (take.playing) {
            take.playing = false;
            take.paused = true;
            ClearPianoPlayback();
        }
    }
    if (g_PianoSeeking && sliderActive) {
        if (sliderChanged) take.position = seconds * 1000.0;
    } else if (g_PianoSeeking) {
        take.position = seconds * 1000.0;
        take.playing = g_PianoSeekWasPlaying;
        take.paused = g_PianoSeekWasPaused;
        SeekPianoPerformance(take.position);
        g_PianoSeeking = false;
    } else if (sliderChanged) {
        SeekPianoPerformance(seconds * 1000.0);
    }
    ImGui::EndDisabled();

}
