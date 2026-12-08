#include "PianoPerformance.h"
#include <mmsystem.h>

// The computer keyboard uses the requested C-major layout. The piano below
// exposes all twelve semitones, including notes without a physical binding.
static constexpr int kPianoKeyCount = 48;
static constexpr int kPianoBindingCount = kPianoKeyCount + 27;
struct PianoBinding {
    UINT vk;
    ImGuiKey key;
    const char* label;
    int midi;
    unsigned char row, column;
    bool leftHand;
};
static constexpr PianoBinding kPianoBindings[kPianoBindingCount] = {
    {'1',ImGuiKey_1,"1",72,0,0,true}, {'2',ImGuiKey_2,"2",74,0,1,true},
    {'3',ImGuiKey_3,"3",76,0,2,true}, {'4',ImGuiKey_4,"4",77,0,3,true},
    {'5',ImGuiKey_5,"5",79,0,4,true}, {'6',ImGuiKey_6,"6",81,0,5,true},
    {'7',ImGuiKey_7,"7",83,0,6,true}, {'8',ImGuiKey_8,"8",84,0,7,true},
    {'9',ImGuiKey_9,"9",86,0,8,true}, {'0',ImGuiKey_0,"0",88,0,9,true},
    {VK_OEM_MINUS,ImGuiKey_Minus,"-",89,0,10,true}, {VK_OEM_PLUS,ImGuiKey_Equal,"=",91,0,11,true},

    {'Q',ImGuiKey_Q,"Q",60,1,0,true}, {'W',ImGuiKey_W,"W",62,1,1,true},
    {'E',ImGuiKey_E,"E",64,1,2,true}, {'R',ImGuiKey_R,"R",65,1,3,true},
    {'T',ImGuiKey_T,"T",67,1,4,true}, {'Y',ImGuiKey_Y,"Y",69,1,5,true},
    {'U',ImGuiKey_U,"U",71,1,6,true}, {'I',ImGuiKey_I,"I",72,1,7,true},
    {'O',ImGuiKey_O,"O",74,1,8,true}, {'P',ImGuiKey_P,"P",76,1,9,true},
    {VK_OEM_4,ImGuiKey_LeftBracket,"[",77,1,10,true}, {VK_OEM_6,ImGuiKey_RightBracket,"]",79,1,11,true},

    {'A',ImGuiKey_A,"A",48,2,0,false}, {'S',ImGuiKey_S,"S",50,2,1,false},
    {'D',ImGuiKey_D,"D",52,2,2,false}, {'F',ImGuiKey_F,"F",53,2,3,false},
    {'G',ImGuiKey_G,"G",55,2,4,false}, {'H',ImGuiKey_H,"H",57,2,5,false},
    {'J',ImGuiKey_J,"J",59,2,6,false}, {'K',ImGuiKey_K,"K",60,2,7,false},
    {'L',ImGuiKey_L,"L",62,2,8,false}, {VK_OEM_1,ImGuiKey_Semicolon,";",64,2,9,false},
    {VK_OEM_7,ImGuiKey_Apostrophe,"'",65,2,10,false}, {VK_OEM_5,ImGuiKey_Backslash,"\\",66,2,11,false},

    {'Z',ImGuiKey_Z,"Z",36,3,0,false}, {'X',ImGuiKey_X,"X",38,3,1,false},
    {'C',ImGuiKey_C,"C",40,3,2,false}, {'V',ImGuiKey_V,"V",41,3,3,false},
    {'B',ImGuiKey_B,"B",43,3,4,false}, {'N',ImGuiKey_N,"N",45,3,5,false},
    {'M',ImGuiKey_M,"M",47,3,6,false}, {VK_OEM_COMMA,ImGuiKey_Comma,",",48,3,7,false},
    {VK_OEM_PERIOD,ImGuiKey_Period,".",50,3,8,false}, {VK_OEM_2,ImGuiKey_Slash,"/",52,3,9,false},
    {VK_LSHIFT,ImGuiKey_LeftShift,"LShift",53,3,10,false}, {VK_RSHIFT,ImGuiKey_RightShift,"RShift",55,3,11,false},
    {VK_INSERT,ImGuiKey_None,"Ins",89,0,0,false}, {VK_HOME,ImGuiKey_None,"Home",91,0,1,false}, {VK_PRIOR,ImGuiKey_None,"PgUp",93,0,2,false},
    {VK_DELETE,ImGuiKey_None,"Del",84,1,0,false}, {VK_END,ImGuiKey_None,"End",86,1,1,false}, {VK_NEXT,ImGuiKey_None,"PgDn",88,1,2,false},
    {VK_UP,ImGuiKey_None,"Up",53,3,1,false}, {VK_LEFT,ImGuiKey_None,"Left",48,4,0,false}, {VK_DOWN,ImGuiKey_None,"Down",50,4,1,false}, {VK_RIGHT,ImGuiKey_None,"Right",52,4,2,false},
    {VK_DIVIDE,ImGuiKey_None,"/",79,0,1,false}, {VK_MULTIPLY,ImGuiKey_None,"*",81,0,2,false}, {VK_SUBTRACT,ImGuiKey_None,"-",83,0,3,false},
    {VK_NUMPAD7,ImGuiKey_None,"7",71,1,0,false}, {VK_NUMPAD8,ImGuiKey_None,"8",72,1,1,false}, {VK_NUMPAD9,ImGuiKey_None,"9",74,1,2,false},
    {VK_ADD,ImGuiKey_None,"+",76,1,3,false}, {VK_NUMPAD4,ImGuiKey_None,"4",65,2,0,false}, {VK_NUMPAD5,ImGuiKey_None,"5",67,2,1,false},
    {VK_NUMPAD6,ImGuiKey_None,"6",69,2,2,false}, {VK_NUMPAD1,ImGuiKey_None,"1",60,3,0,false}, {VK_NUMPAD2,ImGuiKey_None,"2",62,3,1,false},
    {VK_NUMPAD3,ImGuiKey_None,"3",64,3,2,false}, {VK_NUMPAD0,ImGuiKey_None,"0",55,4,0,false}, {VK_DECIMAL,ImGuiKey_None,".",57,4,2,false},
    {BackgroundKeyboard::KeypadEnter,ImGuiKey_None,"Enter",59,3,3,false},
    {VK_NUMLOCK,ImGuiKey_None,"Num",77,0,0,false},
};
static bool g_PianoKeyboardDown[kPianoBindingCount] = {};
static bool g_PianoUiDown[kPianoBindingCount] = {};
static bool g_PianoMouseDown[kPianoBindingCount] = {};
static bool g_PianoSounding[128]{};
static bool g_PianoSampleDown[2][128]{};
static bool g_PianoPlaybackDown[2][128]{};
static int g_PianoMouseMidi = -1;
static std::filesystem::path g_PianoBankPath;
static PianoPerformance g_PianoPerformance;
static std::array<int, kPianoBindingCount> g_PianoPracticeNotes{};
static std::array<int, kPianoBindingCount> g_PianoPracticeExtraNotes{};
static bool g_PianoSongHasScans = false;
static int g_PianoHeldPitch[kPianoBindingCount]{};
static int g_PianoHeldChannel[2][128]{};
static HMIDIIN g_PianoMidiDevice = nullptr;
static float g_PianoMidiIn[2][128]{};
static bool g_PianoPracticeMode = false, g_PianoPracticeGroupActive = false;
static bool g_PianoPracticeExpected[128]{}, g_PianoPracticePressed[128]{};
static size_t g_PianoPracticeNextCursor = 0;
static uint32_t g_PianoPracticeGroupAt = 0;
static ULONGLONG g_PianoPracticeErrorUntil = 0;
static void PlayPianoPracticeNote(PianoSampler& sampler, int hand, int midi, bool down, float velocity);
static void HandlePianoPracticeKey(int midi, bool down);
static void StopPianoPractice();
static int PianoBindingForKey(UINT vk) {
    for (int i = 0; i < kPianoBindingCount; ++i) if (kPianoBindings[i].vk == vk) return i;
    return -1;
}

static int PianoMidi(int binding, bool usePracticeExtras = true) {
    if (usePracticeExtras && g_PianoPracticeMode && g_PianoPracticeGroupActive && g_PianoPracticeExtraNotes[binding] >= 0)
        return g_PianoPracticeExtraNotes[binding];
    const int songNote = g_PianoPracticeNotes[binding];
    return songNote > 0 ? songNote : kPianoBindings[binding].midi;
}

static bool PianoUsesEopKeys() {
    return g_PianoUseEopKeys && g_PianoSongHasScans;
}

static void RefreshPianoNotes() {
    float handGain[2][128]{};
    auto& sampler = gEngine->samplePiano();
    const bool sampled = sampler.ready();
    constexpr float keyVelocity = 100.0f / 127.0f;
    for (int i = 0; i < kPianoBindingCount; ++i) {
        const int hand = kPianoBindings[i].leftHand ? 0 : 1;
        const bool down = g_PianoKeyboardDown[i] || g_PianoMouseDown[i];
        if (down && !g_PianoUiDown[i]) g_PianoHeldPitch[i] = PianoMidi(i);
        g_PianoUiDown[i] = down;
        if (down) handGain[hand][g_PianoHeldPitch[i]] = keyVelocity;
    }
    if (g_PianoMouseMidi >= 0) {
        const int hand = g_PianoMouseMidi < 60 ? 0 : 1;
        handGain[hand][g_PianoMouseMidi] = keyVelocity;
    }
    const auto now = GetTickCount64();
    for (int midi = PianoSynthState::FIRST_MIDI; midi <= PianoSynthState::LAST_MIDI; ++midi) {
        const bool wasHeld = g_PianoSampleDown[0][midi] || g_PianoSampleDown[1][midi];
        for (int hand = 0; hand < 2; ++hand) {
            const float velocity = std::max(handGain[hand][midi], g_PianoMidiIn[hand][midi]);
            handGain[hand][midi] = velocity;
            const bool down = velocity > 0;
            if (down == g_PianoSampleDown[hand][midi]) continue;
            g_PianoSampleDown[hand][midi] = down;
            if (sampled) PlayPianoPracticeNote(sampler, hand, midi, down, velocity);
            g_PianoPerformance.capture(now, (down ? 0x90 : 0x80) | hand, midi,
                static_cast<int>(std::lround(velocity * 127)));
        }
        const bool held = g_PianoSampleDown[0][midi] || g_PianoSampleDown[1][midi];
        if (held != wasHeld) HandlePianoPracticeKey(midi, held);
        if (!sampled) {
            const float gain = std::max(handGain[0][midi], handGain[1][midi]);
            const bool sounding = gain > 0;
            if (sounding || g_PianoSounding[midi]) gEngine->setPianoNote(midi, sounding, gain);
            g_PianoSounding[midi] = sounding;
        }
    }
}
[[maybe_unused]] static bool PianoUsesVirtualKey(UINT vk) {
    for (const auto& binding : kPianoBindings) if (binding.vk == vk) return true;
    return false;
}

static void StopPianoUiNotes() {
    for (int hand = 0; hand < 2; ++hand)
        for (int midi = 0; midi < 128; ++midi)
            if (g_PianoSampleDown[hand][midi]) g_PianoPerformance.capture(GetTickCount64(), 0x80 | hand, midi, 0);
    for (int i = 0; i < kPianoBindingCount; ++i) {
        g_PianoKeyboardDown[i] = false;
        g_PianoUiDown[i] = false;
        g_PianoMouseDown[i] = false;
    }
    std::fill(std::begin(g_PianoSounding), std::end(g_PianoSounding), false);
    for (auto& hand : g_PianoSampleDown) std::fill_n(hand, 128, false);
    for (auto& hand : g_PianoMidiIn) std::fill_n(hand, 128, 0.0f);
    g_PianoMouseMidi = -1;
    if (gEngine) gEngine->stopLivePianoNotes();
}

static void ReleasePianoWindowInput() {
    std::fill_n(g_PianoMouseDown, kPianoBindingCount, false);
    g_PianoMouseMidi = -1;
    if (!g_KeyboardEnabled) {
        std::fill_n(g_PianoKeyboardDown, kPianoBindingCount, false);
    }
    RefreshPianoNotes();
}

static void PianoNoteName(int midi, char (&text)[8]) {
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    snprintf(text, sizeof(text), "%s%d", names[midi % 12], midi / 12 - 1);
}

static UINT PianoSongVirtualKey(UINT scan);
static bool PianoSongUsesKey(UINT vk);
#include "ui/PianoKeybed.inl"
#include "ui/PianoTransport.inl"

static void ConnectPianoMidiInput() {
    if (g_PianoMidiDevice) return;
    for (UINT index = 0; index < midiInGetNumDevs(); ++index) {
        HMIDIIN device = nullptr;
        if (midiInOpen(&device, index, reinterpret_cast<DWORD_PTR>(g_MainHwnd), 0, CALLBACK_WINDOW) != MMSYSERR_NOERROR)
            continue;
        if (midiInStart(device) == MMSYSERR_NOERROR) {
            g_PianoMidiDevice = device;
            return;
        }
        midiInClose(device);
    }
}

static void DisconnectPianoMidiInput() {
    if (!g_PianoMidiDevice) return;
    const auto device = g_PianoMidiDevice;
    g_PianoMidiDevice = nullptr;
    midiInStop(device);
    midiInReset(device);
    midiInClose(device);
}

static void OnPianoMidiInput(LPARAM data) {
    if (!g_ShowPiano || !gEngine || !g_PianoMidiDevice) return;
    const unsigned message = static_cast<unsigned>(data);
    const unsigned type = message & 240;
    const int key = (message >> 8) & 127, velocity = (message >> 16) & 127;
    if (type == 0x90 || type == 0x80) {
        const int hand = key < 60 ? 0 : 1;
        g_PianoMidiIn[hand][key] = type == 0x90 ? velocity / 127.0f : 0.0f;
        RefreshPianoNotes();
    } else if (type == 0xb0 && key == 64 && !gEngine->samplePiano().practiceFollowsPlayback.load()) {
        for (int hand = 0; hand < 2; ++hand) {
            gEngine->samplePiano().sustain[hand].store(velocity >= 64);
            g_PianoPerformance.capture(GetTickCount64(), 0xb0 | hand, 64, velocity);
        }
    }
}
static void DrawPianoComputerKey(int binding, ImVec2 pos, ImVec2 size, float scale) {
    ImGui::PushID(binding);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##extraPianoKey", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool down = ImGui::IsItemActive();
    if (g_PianoMouseDown[binding] != down) {
        g_PianoMouseDown[binding] = down;
        RefreshPianoNotes();
    }
    const int songMidi = PianoPlaybackKeyNote(kPianoBindings[binding].vk, binding);
    const int midi = songMidi >= 0 ? songMidi : PianoMidi(binding);
    const bool sharp = PianoBlackKey(midi);
    const ImU32 accent = g_KeyboardTheme == KeyboardTheme::Colorful ? PianoPitchColor(midi)
        : sharp ? IM_COL32(255, 217, 140, 255) : IM_COL32(110, 212, 237, 255);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    const bool active = g_PianoUiDown[binding] || songMidi >= 0;
    const float inset = sharp ? 2.5f * scale : 0.0f;
    const float radius = 4.0f * scale;
    const ImVec2 capMin(pos.x + inset, pos.y + (active ? 3.0f * scale : 0.0f));
    const ImVec2 capMax(end.x - inset, end.y - (active ? 1.0f : 5.0f) * scale);
    const ImU32 base = sharp ? IM_COL32(36, 38, 43, 255) : IM_COL32(248, 244, 233, 255);
    const ImU32 surface = PianoMixColor(base, accent, active ? (sharp ? .32f : .55f) : hovered ? .12f : 0.0f);
    const ImU32 edge = sharp ? IM_COL32(10, 12, 16, 255) : IM_COL32(157, 151, 142, 255);
    const ImU32 border = active ? accent : sharp ? IM_COL32(89, 92, 100, 255) : IM_COL32(206, 200, 187, 255);
    draw->AddRectFilled(ImVec2(capMin.x, pos.y), ImVec2(capMax.x, end.y), edge, radius);
    draw->AddRectFilled(capMin, capMax, surface, radius);
    draw->AddRect(capMin, capMax, border, radius);
    const char* label = kPianoBindings[binding].label;
    const float labelFont = 18.0f * scale;
    const ImVec2 labelSize = g_FontKey->CalcTextSizeA(labelFont, FLT_MAX, 0, label);
    draw->AddText(g_FontKey, labelFont,
        ImVec2(pos.x + (size.x - labelSize.x) * .5f, capMin.y + (capMax.y - capMin.y) * .36f - labelSize.y * .5f),
        sharp ? IM_COL32(250, 247, 238, 255) : IM_COL32(40, 42, 49, 255), label);
    const float noteFont = 13.0f * scale;
    DrawPianoCaption(draw, ImVec2(pos.x + size.x * .5f, capMax.y - 10.0f * scale),
        midi, noteFont, sharp ? IM_COL32(255, 220, 150, 255) : IM_COL32(76, 82, 94, 255));
    ImGui::PopID();
}

static void RenderModernPiano() {
    if (!gEngine) return;
    ImGui::Spacing();
    if (!EnsurePianoBankLoaded()) {
        ImGui::TextDisabled(g_PianoBankLoadFailed
            ? "Không nạp được bộ tiếng GeneralUser GS."
            : "Đang nạp bộ tiếng piano, bạn có thể chờ trong giây lát…");
        if (g_PianoBankLoadFailed && ImGui::SmallButton("Thử nạp lại bộ tiếng")) {
            g_PianoBankLoadFailed = false;
            g_PianoBankLoadStarted = false;
        }
    }
    DrawPianoTimeline();
    ImGui::Spacing();
    DrawPianoKeybed();
}

