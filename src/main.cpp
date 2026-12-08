#define NOMINMAX
#include "WebAccountBridge.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <string>
#include <vector>
#include <cmath>
#include <thread>
#include <chrono>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <filesystem>
#include <urlmon.h>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <climits>
#include <functional>
#include <utility>

#include "imgui/imgui.h"
#include "imgui/imgui_impl_win32.h"
#include "imgui/imgui_impl_dx11.h"
#include "AudioEngine.h"
#include "BackgroundKeyboard.h"
#include "ui/WicMemory.h"


#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "urlmon.lib")

static ID3D11Device* g_pd3dDevice = nullptr;
static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
static IDXGISwapChain* g_pSwapChain = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;
static UINT g_PendingRenderWidth = 0, g_PendingRenderHeight = 0;

static AudioEngine* gEngine = nullptr;
static HWND g_MainHwnd = nullptr;
static WebAccountBridge g_WebAccountBridge;
static BackgroundKeyboard g_BackgroundKeyboard;
static bool g_BackgroundKeyboardReady = false;
static UINT g_LastKeyboardKey = 0;

#include "DefaultRender.h"

static ImFont* g_FontBody = nullptr;
static ImFont* g_FontMainBold = nullptr;
static ImFont* g_FontKey = nullptr;
static ImFont* g_FontKeySub = nullptr;
static ImFont* g_FontDonate = nullptr;

static ID3D11ShaderResourceView* g_TexDonate1 = nullptr;
static ID3D11ShaderResourceView* g_TexDonate2 = nullptr;
static ID3D11ShaderResourceView* g_TexDonate3 = nullptr;
static ID3D11ShaderResourceView* g_TexDonateBg = nullptr;
static ID3D11ShaderResourceView* g_TexLibraryAvatar = nullptr;
static bool g_TexLibraryAvatarAttempted = false;
static ID3D11ShaderResourceView* g_FullPreviewTex = nullptr;
static bool g_DonatePaypalLocal = false;
static bool g_DonateMomoLocal = false;
static bool g_DonateQr3Local = false;

enum AppTab { TAB_SOUNDBOARD, TAB_SETTINGS };
static AppTab gCurrentTab = TAB_SOUNDBOARD;
static constexpr int kAppWidth = 1620;
static constexpr int kAppHeight = 1000;
static constexpr LONG kAppMinWidth = 1080;
static constexpr LONG kCompactMinHeight = 430;
static constexpr LONG kStudioMinHeight = 800;
static constexpr float kSidebarWidth = 166.0f;
static constexpr float kMainInset = kSidebarWidth + 30.0f;
static constexpr float kStudioHeadingHeight = 0.0f;
static constexpr ImGuiWindowFlags kFixedPanel = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

static bool SoundboardNeedsTwoToolbarRows(float panelWidth) { return panelWidth < 865.0f; }

static float SoundboardToolbarHeight(float panelWidth) {
    return kStudioHeadingHeight + (SoundboardNeedsTwoToolbarRows(panelWidth) ? 94.0f : 56.0f);
}

static std::vector<AudioEndpoint> g_InputDevices;
static std::vector<AudioEndpoint> g_OutputDevices;
static int g_SelectedMic = 0;
static int g_SelectedLine = 0;
static int g_SelectedMon = 0;
static bool g_FoundVirtualOutput = false;
static bool g_FoundVbCable = false;
static std::string g_InactiveVirtualOutput;
static std::string g_VirtualCaptureName;

static std::atomic<bool> g_InstallingDriver{ false };
static std::atomic<bool> g_NeedReconnectDriver{ false };
static std::atomic<int> g_InstallResult{ 0 };
static bool g_ShowRestartModal = false;
static int g_RestartKind = 0;
static int g_AutoStartRetries = 0;
static ULONGLONG g_LastStartTry = 0;

static float g_InputVolPercent = 100.0f;
static float g_OutputVolPercent = 50.0f;
static float g_MonitorVolPercent = 100.0f;

static bool g_AutoMode = true;
static bool g_HearMeme = true;
static bool g_HearVoice = false;
static bool g_KeyboardEnabled = true;
static bool g_ShowPiano = false;
static bool g_PianoUseEopKeys = false;
enum class KeyboardTheme { Simple, Normal, Colorful };
static KeyboardTheme g_KeyboardTheme = KeyboardTheme::Normal;
static bool g_ShowDjStudio = false;
static int g_DjTracks[2] = {0, 1};
static int g_DjControlDeck = 0;
static bool g_DjNumpadEnabled = true;
static int g_DjBackSeconds = 5;
static bool g_DjStopEffectEnabled = true;
static bool g_DjRewindEffectEnabled = true;
static ULONGLONG g_ModeSwitchAudioGraceUntil = 0;
static int g_DjSelectedFx[2] = {0, 0};
static float g_DjGains[2] = {1, 1}, g_DjMix = .5f;
static std::atomic<int> g_DownloadTrackToPlay{-1};

static bool StudioAccountConnected() {
    return g_WebAccountBridge.GetStatus().connected;
}
static bool g_RunOnStartup = false;

static bool g_ShowStartupModal = true;

static char g_UrlInputBuf[512] = "";
static std::string g_UrlStatusMsg = "";
static std::atomic<bool> g_UrlDownloading{ false };
static std::atomic<float> g_UrlDownloadPercent{ 0.0f };
static bool g_ShowUrlModal = false;
static int g_UrlTargetSlot = -1;
static void SaveLinkLibrary();
static bool WriteLinkLibraryJson(const std::filesystem::path& path, std::string* linkedProfileJson = nullptr, int* linkedSlotCount = nullptr);
static std::wstring UTF8ToWide(const std::string& str);
static std::array<std::string, AudioEngine::MAX_SLOTS> g_SlotSourceUrls;
static std::mutex g_SlotSourceUrlsMutex;
static void ImportProfileJson(HWND hwnd, const std::wstring& jsonPath);
static void SaveSlotSourceUrls() {
    if (!gEngine) return;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(UTF8ToWide(gEngine->getProfileDir()));
    std::filesystem::create_directories(dir, ec);
    std::ofstream out(dir / "source_urls.dat", std::ios::binary | std::ios::trunc);
    for (int i = 0; i < AudioEngine::MAX_SLOTS; ++i)
        if (!g_SlotSourceUrls[i].empty()) out << i << "|" << g_SlotSourceUrls[i] << "\r\n";
}
static void SetSlotSourceUrl(int slot, std::string url) {
    std::lock_guard<std::mutex> lock(g_SlotSourceUrlsMutex);
    if (g_SlotSourceUrls[slot] == url) return;
    g_SlotSourceUrls[slot] = std::move(url);
    SaveSlotSourceUrls();
}
static void SwapSlotSourceUrls(int first, int second) {
    std::lock_guard<std::mutex> lock(g_SlotSourceUrlsMutex);
    if (g_SlotSourceUrls[first] == g_SlotSourceUrls[second]) return;
    std::swap(g_SlotSourceUrls[first], g_SlotSourceUrls[second]);
    SaveSlotSourceUrls();
}
static void LoadSlotSourceUrls() {
    std::lock_guard<std::mutex> lock(g_SlotSourceUrlsMutex);
    for (auto& url : g_SlotSourceUrls) url.clear();
    if (!gEngine) return;
    std::ifstream in(std::filesystem::path(UTF8ToWide(gEngine->getProfileDir())) / "source_urls.dat", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t sep = line.find('|');
        if (sep == std::string::npos) continue;
        try {
            int slot = std::stoi(line.substr(0, sep));
            if (slot >= 0 && slot < AudioEngine::MAX_SLOTS) g_SlotSourceUrls[slot] = line.substr(sep + 1);
        } catch (...) {}
    }
}

static bool g_ShowEmptyKeyChoiceModal = false;
static int g_EmptyKeyTargetSlot = -1;

static int g_SelectedKeySlot = 0;
static int g_SwapSourceSlot = -1;
static char g_PanelNameBuf[256] = "";
static float g_PanelVol = 100.0f;
static float g_PanelStart = 0.0f;
static float g_PanelEnd = 0.0f;
static float g_PanelFx[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
static int g_PanelConfirmDeleteSlot = -1;
static std::atomic<bool> g_NeedSyncRightPanel{ true };
static std::atomic<int> g_PendingSelectionAfterImport{ -1 };

static bool AdjustSelectedSoundVolume(float delta);

#include "ui/Language.h"

static std::string WideToUTF8(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.size(), NULL, 0, NULL, NULL);
    std::string strTo(size_needed, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), (int)wstr.size(), &strTo[0], size_needed, NULL, NULL);
    return strTo;
}

static std::wstring UTF8ToWide(const std::string& str) {
    if (str.empty()) return L"";
    int size_needed = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), NULL, 0);
    std::wstring wstrTo(size_needed, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), (int)str.size(), &wstrTo[0], size_needed);
    return wstrTo;
}

struct Hotkey { UINT vk = 0; bool ctrl = false; bool shift = false; bool alt = false; };
enum HotkeyAction { HK_FX0 = 0, HK_AUTO = AudioEngine::FX_COUNT, HK_HEAR, HK_KEYBOARD, HK_STOP, HK_COUNT };
// Display and shortcut order. Keep the audio engine's persisted effect indices intact.
static constexpr int kFxOrder[] = { 0, 3, 7, 5, 1, 2, 4, 6, 8, 9, 10, 11 };
static constexpr UINT kFxDefaultKeys[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', VK_OEM_4, VK_OEM_6 };
static_assert(IM_ARRAYSIZE(kFxOrder) == AudioEngine::FX_COUNT && IM_ARRAYSIZE(kFxDefaultKeys) == AudioEngine::FX_COUNT);
static const char* kHotkeyNames[HK_COUNT] = {
    "Phone", "Deep", "8-Bit", "Bass", "Radio", "Noisy", "Robot", "Distort",
    "Tremolo", "Echo", "Flanger", "Gate",
    "Auto (tự ngắt âm cũ)", "Hear Music (nghe nhạc)", "Keyboard (dùng bàn phím)", "Dừng âm thanh"
};
static Hotkey g_Hotkeys[HK_COUNT];
static bool g_StopShortcutEnabled = true;
static std::atomic<int> g_CaptureAction{ -1 };
static bool g_KeyDownState[256] = {};
static ULONGLONG g_HeldControlNextRepeat[256] = {};
static void AdjustDjNumpadFx(UINT vk);

static void UpdateHeldControlRepeats() {
    const ULONGLONG now = GetTickCount64();
    constexpr UINT repeatKeys[] = { VK_ADD, VK_SUBTRACT, VK_OEM_MINUS, VK_OEM_PLUS };
    for (UINT vk : repeatKeys) {
        auto& nextRepeat = g_HeldControlNextRepeat[vk];
        if (!g_KeyDownState[vk] || !nextRepeat || now < nextRepeat) continue;
        if (vk == VK_ADD || vk == VK_SUBTRACT) {
            if (g_ShowDjStudio && g_DjNumpadEnabled && g_KeyboardEnabled)
                AdjustDjNumpadFx(vk);
        } else if (gCurrentTab == TAB_SOUNDBOARD &&
            !(GetAsyncKeyState(VK_SHIFT) & 0x8000) && !(GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
            !(GetAsyncKeyState(VK_MENU) & 0x8000) && !(GetAsyncKeyState(VK_LWIN) & 0x8000) && !(GetAsyncKeyState(VK_RWIN) & 0x8000)) {
            AdjustSelectedSoundVolume(vk == VK_OEM_MINUS ? -0.1f : 0.1f);
        }
        nextRepeat = now + 85;
    }
}

static void SetDefaultHotkeys() {
    for (int i = HK_FX0; i < HK_AUTO; ++i) g_Hotkeys[i] = { kFxDefaultKeys[i], true };
    g_Hotkeys[HK_AUTO] = { VK_F10, true, true, false };
    g_Hotkeys[HK_HEAR] = { VK_F11, true, true, false };
    g_Hotkeys[HK_KEYBOARD] = { VK_F12, true, true, false };
    g_Hotkeys[HK_STOP] = { VK_RETURN };
    g_StopShortcutEnabled = true;
}

static bool SameShortcut(const Hotkey& a, const Hotkey& b) {
    return a.vk && a.vk == b.vk && a.ctrl == b.ctrl && a.shift == b.shift && a.alt == b.alt;
}

static UINT NormalizeVk(UINT vk) {
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return (UINT)('0' + (vk - VK_NUMPAD0));
    return vk;
}

static std::string KeyNameFromVk(UINT vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, (char)vk);
    if (vk >= VK_F1 && vk <= VK_F24) return "F" + std::to_string(vk - VK_F1 + 1);
    switch (vk) {
    case VK_SPACE: return "Space";
    case VK_BACK: return "Backspace";
    case VK_TAB: return "Tab";
    case VK_RETURN: return "Enter";
    case VK_ESCAPE: return "Esc";
    case VK_CAPITAL: return "Caps Lock";
    case VK_OEM_3: return "`";
    case VK_OEM_MINUS: return "-";
    case VK_OEM_PLUS: return "=";
    case VK_OEM_4: return "[";
    case VK_OEM_6: return "]";
    case VK_OEM_5: return "\\";
    case VK_OEM_1: return ";";
    case VK_OEM_7: return "'";
    case VK_OEM_COMMA: return ",";
    case VK_OEM_PERIOD: return ".";
    case VK_OEM_2: return "/";
    default: break;
    }
    UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    LONG lp = (LONG)(sc << 16);
    switch (vk) {
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT:
    case VK_END: case VK_HOME: case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK:
        lp |= (1 << 24); break;
    default: break;
    }
    wchar_t buf[64] = {};
    int n = GetKeyNameTextW(lp, buf, 64);
    if (n > 0) return WideToUTF8(std::wstring(buf));
    return "VK" + std::to_string(vk);
}

static std::string HotkeyToString(const Hotkey& h) {
    if (h.vk == 0) return "Chưa gán";
    std::string s;
    if (h.ctrl) s += "Ctrl+";
    if (h.shift) s += "Shift+";
    if (h.alt) s += "Alt+";
    return s + KeyNameFromVk(h.vk);
}

static void SaveHotkeys() {
    std::error_code ec;
    std::filesystem::create_directories("memes_data", ec);
    std::ofstream out("memes_data/hotkeys.dat");
    if (!out.is_open()) return;
    out << "format=3\nstop_enabled=" << g_StopShortcutEnabled << "\n";
    for (int i = 0; i < HK_COUNT; i++) {
        out << i << "=" << g_Hotkeys[i].vk << "," << (int)g_Hotkeys[i].ctrl << ","
            << (int)g_Hotkeys[i].shift << "," << (int)g_Hotkeys[i].alt << "\n";
    }
}

static void LoadHotkeys() {
    SetDefaultHotkeys();
    std::ifstream in("memes_data/hotkeys.dat");
    if (!in.is_open()) return;
    std::string line;
    int format = 1;
    while (std::getline(in, line)) {
        if (line == "format=2") format = 2;
        if (line == "format=3") format = 3;
        if (line == "stop_enabled=0") g_StopShortcutEnabled = false;
        int idx = -1, vk = 0, c = 0, s = 0, a = 0;
        if (sscanf_s(line.c_str(), "%d=%d,%d,%d,%d", &idx, &vk, &c, &s, &a) == 5 && idx >= 0 && vk >= 0 && vk < 256) {
            if (format < 3) {
                if (idx >= 12) continue;
                if (idx >= 8) idx += HK_AUTO - 8;
            }
            if (idx >= HK_COUNT) continue;
            g_Hotkeys[idx].vk = (UINT)vk;
            g_Hotkeys[idx].ctrl = (c != 0);
            g_Hotkeys[idx].shift = (s != 0);
            g_Hotkeys[idx].alt = (a != 0);
        }
    }
    in.close();
    if (format == 1) {
        Hotkey& keyboard = g_Hotkeys[HK_KEYBOARD];
        if (SameShortcut(keyboard, { '3', false, true }) || SameShortcut(keyboard, { VK_F12, true, true }))
            keyboard = {};
        for (int a : { HK_AUTO, HK_HEAR }) {
            if (!SameShortcut(g_Hotkeys[a], { a == HK_AUTO ? UINT('1') : UINT('2'), false, true })) continue;
            Hotkey replacement = { a == HK_AUTO ? UINT(VK_F10) : UINT(VK_F11), true, true };
            bool used = std::any_of(std::begin(g_Hotkeys), std::end(g_Hotkeys), [&](const Hotkey& k) { return SameShortcut(k, replacement); });
            if (!used) g_Hotkeys[a] = replacement;
        }
    }
    if (format < 3) {
        for (int a = 8; a < HK_AUTO; ++a) {
            for (int other = 0; other < HK_COUNT; ++other) {
                if (other != a && SameShortcut(g_Hotkeys[other], g_Hotkeys[a])) {
                    g_Hotkeys[a] = {};
                    break;
                }
            }
        }
        SaveHotkeys();
    }
}

static const std::filesystem::path kKeyboardThemePath = L"memes_data/keyboard_theme.txt";

static void LoadKeyboardTheme() {
    std::ifstream settings(kKeyboardThemePath);
    std::string name;
    if (!std::getline(settings, name)) return;
    if (name == "normal") g_KeyboardTheme = KeyboardTheme::Normal;
    else if (name == "colorful") g_KeyboardTheme = KeyboardTheme::Colorful;
}

static void SetKeyboardTheme(KeyboardTheme theme) {
    if (g_KeyboardTheme == theme) return;
    g_KeyboardTheme = theme;

    const char* name = "simple";
    if (theme == KeyboardTheme::Normal) name = "normal";
    else if (theme == KeyboardTheme::Colorful) name = "colorful";

    auto temporaryPath = kKeyboardThemePath;
    temporaryPath += L".tmp";
    std::ofstream settings(temporaryPath);
    settings << name << '\n';
    settings.close();
    if (!settings || !MoveFileExW(temporaryPath.c_str(), kKeyboardThemePath.c_str(), MOVEFILE_REPLACE_EXISTING))
        DeleteFileW(temporaryPath.c_str());
}

static const std::filesystem::path kPianoKeyModePath = L"memes_data/piano_key_mode.txt";

static void LoadPianoKeyMode() {
    std::ifstream settings(kPianoKeyModePath);
    std::string mode;
    g_PianoUseEopKeys = (settings >> mode) && mode == "eop";
}

static void SavePianoKeyMode() {
    auto temporaryPath = kPianoKeyModePath;
    temporaryPath += L".tmp";
    std::ofstream settings(temporaryPath);
    settings << (g_PianoUseEopKeys ? "eop" : "default") << '\n';
    settings.close();
    if (!settings || !MoveFileExW(temporaryPath.c_str(), kPianoKeyModePath.c_str(), MOVEFILE_REPLACE_EXISTING))
        DeleteFileW(temporaryPath.c_str());
}

static void ToggleSlotFx(int orderIdx) {
    if (!gEngine || orderIdx < HK_FX0 || orderIdx >= HK_AUTO) return;
    const int sel = g_ShowDjStudio ? g_DjTracks[g_DjControlDeck] : g_SelectedKeySlot;
    if (sel < 0 || sel >= AudioEngine::MAX_SLOTS) return;
    const auto& s = gEngine->getSlot(sel);
    if (s.state == MemeState::EMPTY) return;
    auto levels = gEngine->getSoundEffects(sel);
    const int fx = kFxOrder[orderIdx];
    levels[fx] = levels[fx] > 0.005f ? 0.0f : 1.0f;
    gEngine->setSoundEffects(sel, levels);
    if (g_ShowDjStudio) g_DjSelectedFx[g_DjControlDeck] = orderIdx;
    g_NeedSyncRightPanel.store(true);
}

static void TriggerHotkeyAction(int a) {
    if (a >= HK_FX0 && a < HK_AUTO) ToggleSlotFx(a);
    else if (a == HK_AUTO) { g_AutoMode = !g_AutoMode; if (gEngine) gEngine->setAutoCut(g_AutoMode && !g_ShowDjStudio); }
    else if (a == HK_HEAR) { g_HearMeme = !g_HearMeme; if (gEngine) gEngine->setHearMeme(g_HearMeme); }
    else if (a == HK_KEYBOARD) { g_KeyboardEnabled = !g_KeyboardEnabled; }
}

bool IsRunOnStartupEnabled() {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        wchar_t pathBuf[MAX_PATH];
        DWORD pathLen = sizeof(pathBuf);
        LONG res = RegQueryValueExW(hKey, L"Mic93", NULL, NULL, (LPBYTE)pathBuf, &pathLen);
        if (res != ERROR_SUCCESS) {
            pathLen = sizeof(pathBuf);
            res = RegQueryValueExW(hKey, L"GayMic", NULL, NULL, (LPBYTE)pathBuf, &pathLen);
        }
        RegCloseKey(hKey);
        return (res == ERROR_SUCCESS);
    }
    return false;
}

void SetRunOnStartup(bool enable) {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        if (enable) {
            wchar_t exePath[MAX_PATH];
            GetModuleFileNameW(NULL, exePath, MAX_PATH);
            std::wstring quotedPath = L"\"" + std::wstring(exePath) + L"\"";
            RegDeleteValueW(hKey, L"GayMic");
            RegSetValueExW(hKey, L"Mic93", 0, REG_SZ, (const BYTE*)quotedPath.c_str(), (DWORD)((quotedPath.size() + 1) * sizeof(wchar_t)));
        }
        else {
            RegDeleteValueW(hKey, L"Mic93");
            RegDeleteValueW(hKey, L"GayMic");
        }
        RegCloseKey(hKey);
    }
}

static std::filesystem::path GetAssetPath(const std::string& relPath) {
    if (std::filesystem::exists(relPath)) return std::filesystem::absolute(relPath);

    wchar_t exePathBuf[MAX_PATH];
    GetModuleFileNameW(NULL, exePathBuf, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePathBuf).parent_path();

    std::vector<std::filesystem::path> roots = { std::filesystem::current_path(), exeDir };
    std::vector<std::filesystem::path> searchTree;

    for (const auto& r : roots) {
        std::filesystem::path cur = r;
        for (int i = 0; i < 6; ++i) {
            searchTree.push_back(cur);
            if (!cur.has_parent_path() || cur == cur.parent_path()) break;
            cur = cur.parent_path();
        }
    }

    std::vector<std::string> subFolders = {
        relPath,
        "src/data/logo/" + relPath,
        "src/data/" + relPath,
        "memes_data/" + relPath
    };

    for (const auto& base : searchTree) {
        for (const auto& sub : subFolders) {
            std::filesystem::path candidate = base / sub;
            if (std::filesystem::exists(candidate)) return std::filesystem::absolute(candidate);
        }
    }
    return relPath;
}

static void ApplySafeOutputRouting();

static std::string LowerEndpointName(const std::string& name) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

static bool IsVbCableName(const std::string& lower) {
    return lower.find("vb-cable") != std::string::npos ||
        (lower.find("vb-audio") != std::string::npos && lower.find("cable") != std::string::npos) ||
        lower.rfind("cable input", 0) == 0 || lower.rfind("cable output", 0) == 0 ||
        lower.rfind("cable in ", 0) == 0;
}

static bool IsVbCable(const AudioEndpoint& endpoint) {
    return IsVbCableName(LowerEndpointName(endpoint.adapterName.empty() ? endpoint.name : endpoint.adapterName));
}

static bool IsMic93VirtualEndpoint(const AudioEndpoint& endpoint) {
    const auto matches = [](const std::string& name) {
        const auto lower = LowerEndpointName(name);
        return lower.find("mic93 virtual cable") != std::string::npos ||
            lower.find("mic93 virtual microphone") != std::string::npos;
    };
    return matches(endpoint.adapterName) || matches(endpoint.name);
}

static bool IsCableEndpoint(const AudioEndpoint& endpoint) {
    if (IsMic93VirtualEndpoint(endpoint)) return true;
    const auto name = LowerEndpointName(endpoint.adapterName.empty() ? endpoint.name : endpoint.adapterName);
    return IsVbCableName(name) || name.find("voicemeeter") != std::string::npos ||
        name.find("virtual audio cable") != std::string::npos;
}

static bool IsVirtualCapture(const AudioEndpoint& endpoint) {
    if (IsCableEndpoint(endpoint)) return true;
    const auto name = LowerEndpointName(endpoint.adapterName + " " + endpoint.name);
    return name.find("virtual microphone") != std::string::npos ||
        name.find("virtual audio device") != std::string::npos ||
        name.find("voicemod") != std::string::npos;
}

static int PhysicalDefault(const std::vector<AudioEndpoint>& devices) {
    int first = 0;
    for (int i = 1; i < static_cast<int>(devices.size()); ++i) {
        if (IsCableEndpoint(devices[i])) continue;
        if (devices[i].isDefault) return i;
        if (!first) first = i;
    }
    return first;
}

static int FindEndpoint(const std::vector<AudioEndpoint>& devices, const ma_device_id& id) {
    for (int i = 1; i < static_cast<int>(devices.size()); ++i)
        if (ma_device_id_equal(&devices[i].id, &id)) return i;
    return 0;
}

static std::string g_ObservedOutputId;
static std::string g_PendingMonitorId;
static std::string g_DisconnectedMonitorId;
static bool g_MonitorChangeFailed = false;
static ULONGLONG g_PianoMonitorRetryUntil = 0;
static ULONGLONG g_PianoMonitorNextRetry = 0;
static const char kMonitorPreference[] = "memes_data/monitor_endpoint.txt";

static bool RefreshAudioDeviceLists(bool autoConfigure = false) {
    std::vector<AudioEndpoint> inputs, outputs, inactiveOutputs;
    if (!AudioEngine::listDevices(inputs, outputs, inactiveOutputs)) return false;
    auto previous = [](const std::vector<AudioEndpoint>& oldList, int selected, const std::vector<AudioEndpoint>& newList) {
        return selected > 0 && selected < static_cast<int>(oldList.size()) ? FindEndpoint(newList, oldList[selected].id) : 0;
    };
    const int mic = previous(g_InputDevices, g_SelectedMic, inputs);
    const int line = previous(g_OutputDevices, g_SelectedLine, outputs);
    int mon = previous(g_OutputDevices, g_SelectedMon, outputs);
    if (!mon && !autoConfigure && g_SelectedMon > 0 && g_SelectedMon < static_cast<int>(g_OutputDevices.size()))
        g_DisconnectedMonitorId = g_OutputDevices[g_SelectedMon].windowsId;
    if (!g_DisconnectedMonitorId.empty()) {
        for (int i = 1; i < static_cast<int>(outputs.size()); ++i) {
            if (outputs[i].windowsId != g_DisconnectedMonitorId || IsCableEndpoint(outputs[i])) continue;
            if (gEngine->running() && !gEngine->switchMonitor(&outputs[i].id)) break;
            mon = i;
            g_DisconnectedMonitorId.clear();
            break;
        }
    }
    g_InputDevices.swap(inputs);
    g_OutputDevices.swap(outputs);
    int cable = 0;
    g_FoundVbCable = false;
    for (int i = 1; i < static_cast<int>(g_OutputDevices.size()); ++i) {
        const auto& endpoint = g_OutputDevices[i];
        if (!IsCableEndpoint(endpoint)) continue;
        g_FoundVbCable |= IsVbCable(endpoint);
        if (!cable) cable = i;
        if (LowerEndpointName(endpoint.name).rfind("cable input (", 0) == 0 &&
            LowerEndpointName(g_OutputDevices[cable].name).rfind("cable input (", 0) != 0) cable = i;
    }
    g_FoundVirtualOutput = cable != 0;
    g_InactiveVirtualOutput.clear();
    const auto inactiveCable = std::find_if(inactiveOutputs.begin(), inactiveOutputs.end(), IsCableEndpoint);
    if (inactiveCable != inactiveOutputs.end()) g_InactiveVirtualOutput = inactiveCable->name;
    g_VirtualCaptureName.clear();
    const auto virtualCapture = std::find_if(g_InputDevices.begin(), g_InputDevices.end(), IsVirtualCapture);
    if (virtualCapture != g_InputDevices.end()) g_VirtualCaptureName = virtualCapture->name;
    g_SelectedLine = autoConfigure && !line ? cable : line;
    g_SelectedMic = autoConfigure && !mic ? PhysicalDefault(g_InputDevices) : mic;
    g_SelectedMon = !g_DisconnectedMonitorId.empty() ? -1 :
        (autoConfigure && !mon ? PhysicalDefault(g_OutputDevices) : mon);
    ApplySafeOutputRouting();
    return true;
}

static const ma_device_id* EndpointId(const std::vector<AudioEndpoint>& devices, int index) {
    return index > 0 && index < static_cast<int>(devices.size()) ? &devices[index].id : nullptr;
}

static bool IsVirtualCableOutputSelected() {
    return g_SelectedLine > 0 && g_SelectedLine < static_cast<int>(g_OutputDevices.size()) &&
        IsCableEndpoint(g_OutputDevices[g_SelectedLine]);
}

static bool IsMic93CableOutputSelected() {
    return IsVirtualCableOutputSelected() && IsMic93VirtualEndpoint(g_OutputDevices[g_SelectedLine]);
}

static bool IsMic93CaptureOpen() {
    return std::any_of(g_InputDevices.begin(), g_InputDevices.end(), [](const AudioEndpoint& endpoint) {
        return IsMic93VirtualEndpoint(endpoint) && gEngine->isCaptureInput(endpoint.id);
    });
}

static bool StartSelectedAudio(int monitorIndex) {
    ApplySafeOutputRouting();
    const auto* line = IsVirtualCableOutputSelected() ? EndpointId(g_OutputDevices, g_SelectedLine) : nullptr;
    int micIndex = g_SelectedMic;
    if (!micIndex && IsMic93CableOutputSelected() &&
        std::any_of(g_InputDevices.begin(), g_InputDevices.end(), [](const AudioEndpoint& endpoint) {
            return endpoint.isDefault && IsMic93VirtualEndpoint(endpoint);
        })) {
        micIndex = PhysicalDefault(g_InputDevices);
    }
    const bool started = gEngine->start(EndpointId(g_InputDevices, micIndex), line,
        EndpointId(g_OutputDevices, monitorIndex));
    ApplySafeOutputRouting();
    return started;
}

static bool StartSelectedAudio() {
    return StartSelectedAudio(g_SelectedMon);
}

static void SaveMonitorPreference() {
    if (!g_DisconnectedMonitorId.empty()) { std::ofstream(kMonitorPreference) << g_DisconnectedMonitorId; return; }
    if (g_SelectedMon <= 0 || g_SelectedMon >= static_cast<int>(g_OutputDevices.size())) return;
    std::ofstream(kMonitorPreference) << g_OutputDevices[g_SelectedMon].windowsId;
}

static void ReadMonitorPreference() {
    std::string saved;
    std::ifstream in(kMonitorPreference);
    if (!std::getline(in, saved) || saved.empty()) return;
    for (int i = 1; i < static_cast<int>(g_OutputDevices.size()); ++i)
        if (g_OutputDevices[i].windowsId == saved && !IsCableEndpoint(g_OutputDevices[i])) g_SelectedMon = i;
}

static bool SelectMonitor(int index) {
    if (!index) index = PhysicalDefault(g_OutputDevices);
    if (!EndpointId(g_OutputDevices, index) || IsCableEndpoint(g_OutputDevices[index])) return false;
    if (gEngine->running()) {
        if (!gEngine->switchMonitor(&g_OutputDevices[index].id)) return false;
    } else {
        if (!StartSelectedAudio(index)) return false;
        if (!gEngine->monitorRunning()) { gEngine->stop(); return false; }
    }
    g_SelectedMon = index;
    g_DisconnectedMonitorId.clear();
    SaveMonitorPreference();
    g_PendingMonitorId.clear();
    g_MonitorChangeFailed = false;
    return true;
}

// COM delivers changes on its own threads. Re-enumerate on the UI thread once the change settles.
class OutputNotifications final : public IMMNotificationClient {
public:
    std::atomic<ULONGLONG> changedAt{0};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IMMNotificationClient)) return E_NOINTERFACE;
        *out = static_cast<IMMNotificationClient*>(this);
        AddRef();
        return S_OK;
    }
    // The static listener outlives its registration and every callback.
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if ((flow == eRender || flow == eCapture) && role == eConsole) MarkChanged();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return MarkChanged(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return MarkChanged(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return MarkChanged(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override {
        if (IsEqualPropertyKey(key, PKEY_Device_FriendlyName) ||
            IsEqualPropertyKey(key, PKEY_DeviceInterface_FriendlyName)) return MarkChanged();
        return S_OK;
    }

private:
    HRESULT MarkChanged() {
        changedAt.store(GetTickCount64());
        return S_OK;
    }
};
static OutputNotifications g_OutputNotifications;

static void UpdateMonitorNotice(bool initial) {
    std::string id;
    int target = 0;
    for (int i = 1; i < static_cast<int>(g_OutputDevices.size()); ++i) {
        if (g_OutputDevices[i].isDefault) { id = g_OutputDevices[i].windowsId; target = i; break; }
    }
    if (!initial && id == g_ObservedOutputId) return;
    g_ObservedOutputId = id;
    g_PendingMonitorId.clear();
    g_MonitorChangeFailed = false;
    if (!initial && target && target != g_SelectedMon && !IsCableEndpoint(g_OutputDevices[target])) g_PendingMonitorId = id;
}

static void DrawMonitorNotice() {
    if (gCurrentTab != TAB_SOUNDBOARD || g_ShowStartupModal || g_PendingMonitorId.empty()) return;
    int target = 0;
    for (int i = 1; i < static_cast<int>(g_OutputDevices.size()); ++i)
        if (g_OutputDevices[i].windowsId == g_PendingMonitorId) { target = i; break; }
    if (!target) { g_PendingMonitorId.clear(); return; }
    const auto* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x - 20, viewport->Pos.y + 18), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowSize(ImVec2(370, 0));
    if (ImGui::Begin("##headphonesChanged", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::TextUnformatted("Tai nghe đã thay đổi");
        ImGui::TextWrapped("Dùng %s để nghe trong Mic93?", g_OutputDevices[target].name.c_str());
        if (g_MonitorChangeFailed) ImGui::TextWrapped("Chưa mở được tai nghe. Bạn có thể thử lại.");
        if (ImGui::Button("Có##switchMonitor", ImVec2(82, 30))) g_MonitorChangeFailed = !SelectMonitor(target);
        ImGui::SameLine();
        if (ImGui::Button("Không##keepMonitor", ImVec2(82, 30))) {
            SaveMonitorPreference();
            g_PendingMonitorId.clear();
        }
    }
    ImGui::End();
}

static void ApplySafeOutputRouting() {
    if (!gEngine) return;
    const bool virtualMicOpen = IsVirtualCableOutputSelected() &&
        gEngine->isLineOutput(EndpointId(g_OutputDevices, g_SelectedLine));
    gEngine->setMicToLineEnabled(virtualMicOpen && !(IsMic93CableOutputSelected() && IsMic93CaptureOpen()));
    // The duplex output must never send the live microphone to the user's
    // default headphones/speakers when no virtual cable is selected.
    gEngine->setMasterVolume(virtualMicOpen ? g_OutputVolPercent / 100.0f : 0.0f);
}

void InstallVBCableDriver(HWND hwnd) {
    if (g_InstallingDriver.exchange(true)) return;
    if (gEngine && gEngine->running()) gEngine->stop();
    std::thread([hwnd]() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        PWSTR programs = nullptr;
        int result = 3;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFilesX64, 0, nullptr, &programs))) {
            const auto helper = std::filesystem::path(programs) / L"Mic93 Audio Setup" / L"Mic93DriverSetup.exe";
            CoTaskMemFree(programs);
            SHELLEXECUTEINFOW launch{sizeof(launch)};
            launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
            launch.hwnd = hwnd;
            launch.lpVerb = L"runas";
            launch.lpFile = helper.c_str();
            launch.lpParameters = L"--install";
            launch.nShow = SW_NORMAL;
            if (ShellExecuteExW(&launch) && launch.hProcess) {
                WaitForSingleObject(launch.hProcess, INFINITE);
                DWORD code = 2;
                GetExitCodeProcess(launch.hProcess, &code);
                CloseHandle(launch.hProcess);
                result = code == 4 ? 4 : (code == 0 || code == 3010 ? 1 : 3);
            }
        }
        g_InstallResult.store(result);
        g_NeedReconnectDriver.store(true);
        g_InstallingDriver.store(false);
        if (SUCCEEDED(com)) CoUninitialize();
    }).detach();
}

static std::string TrimSpaces(const std::string& str) {
    size_t first = str.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\r\n");
    return str.substr(first, (last - first + 1));
}

static std::string Utf8Truncate(const std::string& str, size_t maxChars) {
    size_t count = 0;
    for (unsigned char c : str) if ((c & 0xC0) != 0x80) count++;
    if (count <= maxChars) return str;
    size_t keep = (maxChars > 2) ? maxChars - 2 : maxChars;
    size_t seen = 0, i = 0;
    for (; i < str.size(); i++) {
        if (((unsigned char)str[i] & 0xC0) != 0x80) {
            if (seen == keep) break;
            seen++;
        }
    }
    return str.substr(0, i) + "..";
}

static std::string CleanMediaUrl(const std::string& rawUrl) {
    std::string url = TrimSpaces(rawUrl);
    // Pasted Markdown may escape ampersands, and HTML export may encode spaces.
    for (size_t p = 0; (p = url.find("\\&", p)) != std::string::npos;) url.erase(p, 1);
    for (size_t p = 0; (p = url.find("&amp;", p)) != std::string::npos;) url.replace(p, 5, "&");
    for (size_t p = 0; (p = url.find("&#x20;", p)) != std::string::npos;) url.replace(p, 6, " ");
    if (url.find("youtube.com") != std::string::npos || url.find("youtu.be") != std::string::npos) {
        size_t listPos = url.find("&list=");
        if (listPos != std::string::npos) {
            url = url.substr(0, listPos);
        }
        else {
            listPos = url.find("?list=");
            if (listPos != std::string::npos) {
                url = url.substr(0, listPos);
            }
        }
    }
    return url;
}

static void SyncRightPanelFromSlot(int slot) {
    if (!gEngine || slot < 0 || slot >= AudioEngine::MAX_SLOTS) return;
    const auto& s = gEngine->getSlot(slot);
    strcpy_s(g_PanelNameBuf, s.displayName.c_str());
    g_PanelVol = s.volume * 100.0f;
    g_PanelStart = s.startTime;
    g_PanelEnd = (s.endTime > 0.0f) ? s.endTime : s.totalDuration;
    g_PanelFx[0] = s.fxPhone * 100.0f;
    g_PanelFx[1] = s.fxMegaphone * 100.0f;
    g_PanelFx[2] = s.fxStatic * 100.0f;
    g_PanelFx[3] = s.fxUnderwater * 100.0f;
    g_PanelFx[4] = s.fxRobotSlot * 100.0f;
    g_PanelFx[5] = s.fxBass * 100.0f;
    g_PanelFx[6] = s.fxDistort * 100.0f;
    g_PanelFx[7] = s.fxCrush * 100.0f;
    g_PanelConfirmDeleteSlot = -1;
}

static void ApplyPanelFxToEngine(int slot, bool save) {
    if (!gEngine) return;
    gEngine->setSoundEffects(slot,
        g_PanelFx[0] / 100.0f, g_PanelFx[1] / 100.0f, g_PanelFx[2] / 100.0f, g_PanelFx[3] / 100.0f,
        g_PanelFx[4] / 100.0f, g_PanelFx[5] / 100.0f, g_PanelFx[6] / 100.0f, g_PanelFx[7] / 100.0f, save);
}

void DownloadAudioFromUrl(int slot, const std::string& rawUrl, bool playAfterDownload = true) {
    if (g_UrlDownloading || slot < 0) return;
    g_UrlDownloading = true;
    g_UrlDownloadPercent.store(0.0f);
    g_UrlStatusMsg = "Dang tai nhac tu link...";

    std::string cleanUrl = CleanMediaUrl(rawUrl);

    std::thread([slot, cleanUrl, playAfterDownload]() {
        std::error_code ec;
        std::filesystem::create_directories("memes_data", ec);
        std::filesystem::path ytdlPath = std::filesystem::absolute("memes_data/yt-dlp.exe");

        if (!std::filesystem::exists(ytdlPath) || std::filesystem::file_size(ytdlPath) < 5000000) {
            g_UrlStatusMsg = "Dang tai cong cu yt-dlp lan dau (~15MB)...";
            std::filesystem::remove(ytdlPath, ec);

            const HRESULT downloaded = URLDownloadToFileW(nullptr,
                L"https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe",
                ytdlPath.wstring().c_str(), 0, nullptr);
            if (FAILED(downloaded)) std::filesystem::remove(ytdlPath, ec);

        }

        if (!std::filesystem::exists(ytdlPath) || std::filesystem::file_size(ytdlPath) < 5000000) {
            g_UrlStatusMsg = "Loi link vui long kiem tra lai";
            g_UrlDownloading = false;
            return;
        }

        for (const auto& entry : std::filesystem::directory_iterator("memes_data", ec)) {
            if (entry.path().stem().string() == "link_slot_" + std::to_string(slot)) {
                std::filesystem::remove(entry.path(), ec);
            }
        }
        std::filesystem::remove("memes_data/temp_title.txt", ec);

        g_UrlStatusMsg = "Dang lay audio tu link...";

        const std::string ytdlArgs = "--no-playlist --no-simulate --newline --progress-template \"download:__MIC93_PROGRESS__%(progress._percent_str)s\" -f \"140/ba[ext=m4a]/ba/b\" -o \"link_slot_" + std::to_string(slot) +
            ".%(ext)s\" --print-to-file \"%(title)s\" \"temp_title.txt\" \"" + cleanUrl + "\"";
        auto runYtDlp = [&](const std::string& args, DWORD timeout) {
            const std::string exePath = ytdlPath.string();
            const std::string workDir = std::filesystem::absolute("memes_data").string();
            SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
            HANDLE readPipe = nullptr, writePipe = nullptr;
            if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return;
            SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = writePipe;
            si.hStdError = writePipe;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
            PROCESS_INFORMATION pi{};
            std::string commandLine = "\"" + exePath + "\" " + args;
            std::vector<char> mutableCommand(commandLine.begin(), commandLine.end());
            mutableCommand.push_back('\0');
            const BOOL created = CreateProcessA(exePath.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW, nullptr, workDir.c_str(), &si, &pi);
            CloseHandle(writePipe);
            if (!created) { CloseHandle(readPipe); return; }
            std::string pending;
            const ULONGLONG startTick = GetTickCount64();
            char buffer[2048];
            for (;;) {
                DWORD available = 0;
                while (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
                    DWORD read = 0;
                    if (!ReadFile(readPipe, buffer, std::min<DWORD>(available, sizeof(buffer)), &read, nullptr) || read == 0) break;
                    pending.append(buffer, buffer + read);
                    size_t newline = 0;
                    while ((newline = pending.find('\n')) != std::string::npos) {
                        std::string logLine = pending.substr(0, newline);
                        pending.erase(0, newline + 1);
                        const size_t marker = logLine.find("__MIC93_PROGRESS__");
                        if (marker != std::string::npos) {
                            const size_t percent = logLine.find('%', marker);
                            if (percent != std::string::npos) {
                                try { g_UrlDownloadPercent.store(std::clamp(std::stof(logLine.substr(marker + 18, percent - marker - 18)), 0.0f, 100.0f)); } catch (...) {}
                            }
                        }
                    }
                }
                const DWORD wait = WaitForSingleObject(pi.hProcess, 100);
                if (wait == WAIT_OBJECT_0) break;
                if (GetTickCount64() - startTick > timeout) { TerminateProcess(pi.hProcess, 1); break; }
            }
            WaitForSingleObject(pi.hProcess, 1000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            CloseHandle(readPipe);
        };
        // Launch yt-dlp directly so URL characters such as &, %, and ? are not
        // reinterpreted by cmd.exe. Refresh the extractor and retry if needed.
        runYtDlp(ytdlArgs, 90000);

        std::string foundAudioFile = "";
        for (const auto& entry : std::filesystem::directory_iterator("memes_data", ec)) {
            if (entry.path().stem().string() == "link_slot_" + std::to_string(slot) &&
                entry.path().extension() != ".txt" &&
                entry.path().extension() != ".part" &&
                entry.file_size() > 1000) {
                foundAudioFile = entry.path().string();
                break;
            }
        }

        if (foundAudioFile.empty()) {
            runYtDlp("-U", 60000);
            runYtDlp(ytdlArgs, 90000);
            for (const auto& entry : std::filesystem::directory_iterator("memes_data", ec)) {
                if (entry.path().stem().string() == "link_slot_" + std::to_string(slot) &&
                    entry.path().extension() != ".txt" && entry.path().extension() != ".part" && entry.file_size() > 1000) {
                    foundAudioFile = entry.path().string();
                    break;
                }
            }
        }

        std::string videoTitle = "";
        if (std::filesystem::exists("memes_data/temp_title.txt")) {
            std::ifstream inT("memes_data/temp_title.txt");
            if (inT.is_open()) {
                std::getline(inT, videoTitle);
                inT.close();
            }
            std::filesystem::remove("memes_data/temp_title.txt", ec);
        }
        videoTitle = TrimSpaces(videoTitle);

        if (!foundAudioFile.empty() && gEngine->changeSound(slot, foundAudioFile, videoTitle)) {
            SetSlotSourceUrl(slot, cleanUrl);
            if (playAfterDownload) g_DownloadTrackToPlay.store(slot);
            g_PendingSelectionAfterImport.store(slot);
            g_NeedSyncRightPanel.store(true);
            g_UrlStatusMsg = "Thanh cong";
            g_UrlDownloading = false;
            g_ShowUrlModal = false;
        }
        else {
            g_UrlStatusMsg = "Loi link vui long kiem tra lai";
            g_UrlDownloading = false;
        }
        }).detach();
}

bool DrawRefreshButton(const char* str_id, ImVec2 size = ImVec2(34, 32)) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool clicked = ImGui::Button(str_id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    ImVec2 center(p.x + size.x * 0.5f, p.y + size.y * 0.5f);
    float radius = 7.0f;
    ImU32 iconCol = active ? IM_COL32(255, 255, 255, 255) : (hovered ? IM_COL32(100, 180, 255, 255) : IM_COL32(180, 205, 235, 220));

    float a1_start = -4.7f;
    float a1_end = 0.70f;
    dl->PathClear();
    dl->PathArcTo(center, radius, a1_start, a1_end, 16);
    dl->PathStroke(iconCol, 0, 2.0f);

    ImVec2 tip1(center.x + radius * cosf(a1_end), center.y + radius * sinf(a1_end));
    ImVec2 tan1(-sinf(a1_end), cosf(a1_end));
    ImVec2 norm1(cosf(a1_end), sinf(a1_end));
    ImVec2 b1_1(tip1.x - tan1.x * 5.0f + norm1.x * 3.5f, tip1.y - tan1.y * 5.0f + norm1.y * 3.5f);
    ImVec2 b1_2(tip1.x - tan1.x * 5.0f - norm1.x * 3.5f, tip1.y - tan1.y * 5.0f - norm1.y * 3.5f);
    dl->AddTriangleFilled(tip1, b1_1, b1_2, iconCol);

    return clicked;
}

static const int kAdMaxW = 520;
static void DownscaleRGBA(const unsigned char* src, int sw, int sh, int dw, int dh, std::vector<unsigned char>& dst) {
    dst.assign((size_t)dw * dh * 4, 0);
    for (int dy = 0; dy < dh; dy++) {
        int sy0 = (int)((long long)dy * sh / dh);
        int sy1 = (int)((long long)(dy + 1) * sh / dh);
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > sh) sy1 = sh;
        for (int dx = 0; dx < dw; dx++) {
            int sx0 = (int)((long long)dx * sw / dw);
            int sx1 = (int)((long long)(dx + 1) * sw / dw);
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > sw) sx1 = sw;
            unsigned int r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int sy = sy0; sy < sy1; sy++) {
                const unsigned char* p = src + ((size_t)sy * sw + sx0) * 4;
                for (int sx = sx0; sx < sx1; sx++, p += 4) { r += p[0]; g += p[1]; b += p[2]; a += p[3]; n++; }
            }
            if (n == 0) n = 1;
            unsigned char* d = &dst[((size_t)dy * dw + dx) * 4];
            d[0] = (unsigned char)(r / n); d[1] = (unsigned char)(g / n); d[2] = (unsigned char)(b / n); d[3] = (unsigned char)(a / n);
        }
    }
}

static ID3D11ShaderResourceView* CreateSRVFromRGBA(ID3D11Device* device, const unsigned char* rgba, UINT width, UINT height);

ID3D11ShaderResourceView* LoadTextureFromFileWIC(ID3D11Device* device, const std::wstring& path) {
    if (!std::filesystem::exists(path)) return nullptr;

    IWICImagingFactory* pFactory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory));
    if (FAILED(hr) || !pFactory) return nullptr;

    IWICBitmapDecoder* pDecoder = nullptr;
    hr = pFactory->CreateDecoderFromFilename(path.c_str(), NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &pDecoder);
    if (FAILED(hr) || !pDecoder) { pFactory->Release(); return nullptr; }

    IWICBitmapFrameDecode* pFrame = nullptr;
    pDecoder->GetFrame(0, &pFrame);
    if (!pFrame) { pDecoder->Release(); pFactory->Release(); return nullptr; }

    UINT width = 0, height = 0;
    std::vector<unsigned char> rgba;
    const bool decoded = DecodeWicRgbaBounded(pFactory, pFrame, 1024, 1024, width, height, rgba);
    pFrame->Release();
    pDecoder->Release();
    pFactory->Release();

    if (!decoded) return nullptr;
    return CreateSRVFromRGBA(device, rgba.data(), width, height);
}

static void UpdateDonateTextures(bool visible) {
    static ULONGLONG lastAttempt = 0;
    if (!visible) {
        if (g_TexDonate1) { g_TexDonate1->Release(); g_TexDonate1 = nullptr; }
        if (g_TexDonate2) { g_TexDonate2->Release(); g_TexDonate2 = nullptr; }
        if (g_TexDonate3) { g_TexDonate3->Release(); g_TexDonate3 = nullptr; }
        g_FullPreviewTex = nullptr;
        g_DonatePaypalLocal = g_DonateMomoLocal = g_DonateQr3Local = false;
        lastAttempt = 0;
        return;
    }
    if (g_TexDonate1 && g_TexDonate2 && g_TexDonate3) return;
    const ULONGLONG now = GetTickCount64();
    if (lastAttempt && now - lastAttempt < 1000) return;
    lastAttempt = now;
    if (!g_TexDonate1) {
        g_TexDonate1 = LoadTextureFromFileWIC(g_pd3dDevice, GetAssetPath("memes_data/donate_paypal_v2.png").wstring());
        if (!g_TexDonate1) {
            g_TexDonate1 = LoadTextureFromFileWIC(g_pd3dDevice, GetAssetPath("donate (2).jpg").wstring());
            g_DonatePaypalLocal = g_TexDonate1 != nullptr;
        }
    }
    if (!g_TexDonate2) {
        g_TexDonate2 = LoadTextureFromFileWIC(g_pd3dDevice, GetAssetPath("memes_data/donate_momo_v2.jpg").wstring());
        if (!g_TexDonate2) {
            g_TexDonate2 = LoadTextureFromFileWIC(g_pd3dDevice, GetAssetPath("donate (1).jpg").wstring());
            g_DonateMomoLocal = g_TexDonate2 != nullptr;
        }
    }
    if (!g_TexDonate3)
        g_TexDonate3 = LoadTextureFromFileWIC(g_pd3dDevice, GetAssetPath("memes_data/donate_qr_v3.png").wstring());
    g_DonateQr3Local = g_TexDonate3 != nullptr;
}

ID3D11ShaderResourceView* LoadTextureFromHICON(ID3D11Device* device, HICON hIcon) {
    if (!hIcon) return nullptr;
    IWICImagingFactory* pFactory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory));
    if (FAILED(hr) || !pFactory) return nullptr;

    IWICBitmap* pBitmap = nullptr;
    hr = pFactory->CreateBitmapFromHICON(hIcon, &pBitmap);
    if (FAILED(hr) || !pBitmap) { pFactory->Release(); return nullptr; }

    IWICFormatConverter* pConverter = nullptr;
    pFactory->CreateFormatConverter(&pConverter);
    hr = pConverter->Initialize(pBitmap, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);

    UINT width = 0, height = 0;
    std::vector<unsigned char> rgba;
    if (SUCCEEDED(hr)) {
        pConverter->GetSize(&width, &height);
        rgba.resize((size_t)width * height * 4);
        pConverter->CopyPixels(NULL, width * 4, (UINT)rgba.size(), rgba.data());
    }
    pConverter->Release();
    pBitmap->Release();
    pFactory->Release();
    if (rgba.empty()) return nullptr;
    return CreateSRVFromRGBA(device, rgba.data(), width, height);
}

static ID3D11ShaderResourceView* CreateSRVFromRGBA(ID3D11Device* device, const unsigned char* rgba, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sub = {};
    sub.pSysMem = rgba;
    sub.SysMemPitch = width * 4;

    ID3D11Texture2D* pTex = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, &sub, &pTex)) || !pTex) return nullptr;

    ID3D11ShaderResourceView* pSRV = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    device->CreateShaderResourceView(pTex, &srvDesc, &pSRV);
    pTex->Release();
    return pSRV;
}

struct KeyDef {
    const char* label;
    const char* subLabel;
    float widthUnit;
    bool hasSub;
};

static const UINT KEY_CODES[AudioEngine::MAX_SLOTS] = {
    VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12,
    VK_OEM_3, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', VK_OEM_MINUS, VK_OEM_PLUS, VK_BACK,
    VK_TAB, 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', VK_OEM_4, VK_OEM_6, VK_OEM_5,
    VK_CAPITAL, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', VK_OEM_1, VK_OEM_7, VK_RETURN,
    VK_SHIFT, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_2, VK_SHIFT,
    VK_CONTROL, VK_LWIN, VK_MENU, VK_SPACE, VK_MENU, VK_RWIN, VK_APPS, VK_CONTROL,
    VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_NUMPAD4, VK_NUMPAD5, VK_NUMPAD6,
    VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD0, VK_DECIMAL,
    VK_DIVIDE, VK_MULTIPLY, VK_SUBTRACT, VK_ADD, VK_NUMLOCK,
    VK_INSERT, VK_HOME, VK_PRIOR, VK_DELETE, VK_END, VK_NEXT, VK_UP, VK_LEFT, VK_DOWN, VK_RIGHT
};

static const KeyDef KEY_LAYOUT[AudioEngine::MAX_SLOTS] = {
    {"F1", "", 1.25f, false}, {"F2", "", 1.25f, false}, {"F3", "", 1.25f, false}, {"F4", "", 1.25f, false},
    {"F5", "", 1.25f, false}, {"F6", "", 1.25f, false}, {"F7", "", 1.25f, false}, {"F8", "", 1.25f, false},
    {"F9", "", 1.25f, false}, {"F10", "", 1.25f, false}, {"F11", "", 1.25f, false}, {"F12", "", 1.25f, false},

    {"`", "~", 1.0f, true}, {"1", "!", 1.0f, true}, {"2", "@", 1.0f, true}, {"3", "#", 1.0f, true},
    {"4", "$", 1.0f, true}, {"5", "%", 1.0f, true}, {"6", "^", 1.0f, true}, {"7", "&", 1.0f, true},
    {"8", "*", 1.0f, true}, {"9", "(", 1.0f, true}, {"0", ")", 1.0f, true}, {"-", "_", 1.0f, true},
    {"=", "+", 1.0f, true}, {"Backspace", "", 2.0f, false},

    {"Tab", "", 1.5f, false}, {"Q", "", 1.0f, false}, {"W", "", 1.0f, false}, {"E", "", 1.0f, false},
    {"R", "", 1.0f, false}, {"T", "", 1.0f, false}, {"Y", "", 1.0f, false}, {"U", "", 1.0f, false},
    {"I", "", 1.0f, false}, {"O", "", 1.0f, false}, {"P", "", 1.0f, false}, {"[", "{", 1.0f, true},
    {"]", "}", 1.0f, true}, {"\\", "|", 1.5f, true},

    {"Caps Lock", "", 1.75f, false}, {"A", "", 1.0f, false}, {"S", "", 1.0f, false}, {"D", "", 1.0f, false},
    {"F", "", 1.0f, false}, {"G", "", 1.0f, false}, {"H", "", 1.0f, false}, {"J", "", 1.0f, false},
    {"K", "", 1.0f, false}, {"L", "", 1.0f, false}, {";", ":", 1.0f, true}, {"'", "\"", 1.0f, true},
    {"Enter", "", 2.25f, false},

    {"Shift", "", 2.25f, false}, {"Z", "", 1.0f, false}, {"X", "", 1.0f, false}, {"C", "", 1.0f, false},
    {"V", "", 1.0f, false}, {"B", "", 1.0f, false}, {"N", "", 1.0f, false}, {"M", "", 1.0f, false},
    {",", "<", 1.0f, true}, {".", ">", 1.0f, true}, {"/", "?", 1.0f, true}, {"Shift", "", 2.75f, false},

    {"Ctrl", "", 1.25f, false}, {"Win", "", 1.25f, false}, {"Alt", "", 1.25f, false},
    {"Space", "", 6.25f, false},
    {"Alt", "", 1.25f, false}, {"Win", "", 1.25f, false}, {"Menu", "", 1.25f, false}, {"Ctrl", "", 1.25f, false},
    {"N7","",1,false},{"N8","",1,false},{"N9","",1,false}, {"N4","",1,false},{"N5","",1,false},{"N6","",1,false},
    {"N1","",1,false},{"N2","",1,false},{"N3","",1,false},{"N0","",1,false},{"N.","",1,false},
    {"N/","",1,false},{"N*","",1,false},{"N-","",1,false},{"N+","",1,false},{"Num","",1,false},
    {"Ins","",1,false},{"Home","",1,false},{"PgUp","",1,false},{"Del","",1,false},{"End","",1,false},
    {"PgDn","",1,false},{"Up","",1,false},{"Left","",1,false},{"Down","",1,false},{"Right","",1,false}
};

static std::string OpenAudioFile(HWND owner) {
    wchar_t file[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Media Files\0*.mp3;*.wav;*.flac;*.m4a;*.mp4;*.mkv;*.mov;*.avi;*.webm\0All Files\0*.*\0";
    ofn.lpstrFile = file; ofn.nMaxFile = MAX_PATH * 2;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return WideToUTF8(file);
    }
    return "";
}

enum class ProfileExportResult { Cancelled, SaveError, InvalidExtension, Saved };

static ProfileExportResult ExportProfileJson(HWND hwnd, const std::string& profileName, int* linkedSlotCount = nullptr) {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"JSON (*.json)\0*.json\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    const std::wstring defaultName = UTF8ToWide(profileName.empty() ? "Mic93" : profileName) + L".json";
    wcsncpy_s(file, defaultName.c_str(), MAX_PATH - 1);

    if (!GetSaveFileNameW(&ofn))
        return CommDlgExtendedError() ? ProfileExportResult::SaveError : ProfileExportResult::Cancelled;

    const std::filesystem::path path(file);
    if (_wcsicmp(path.extension().c_str(), L".json") != 0) return ProfileExportResult::InvalidExtension;
    std::string json;
    if (!WriteLinkLibraryJson(path, &json, linkedSlotCount)) return ProfileExportResult::SaveError;
    g_WebAccountBridge.PublishProfile(std::move(json));
    return ProfileExportResult::Saved;
}

static void ImportProfileArchive(HWND hwnd) {
    if (gEngine->listProfiles().size() >= AudioEngine::MAX_PROFILES) {
        MessageBoxW(hwnd, L"Đã có 5 hồ sơ. Xóa một hồ sơ trước khi nhập thêm.", L"Mic93", MB_OK | MB_ICONINFORMATION);
        return;
    }
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Profile files (*.zip;*.rar;*.7z;*.tar;*.gz;*.json)\0*.zip;*.rar;*.7z;*.tar;*.gz;*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        if (_wcsicmp(std::filesystem::path(file).extension().c_str(), L".json") == 0) {
            ImportProfileJson(hwnd, file);
            return;
        }
        std::error_code ec;
        std::filesystem::path tempDir = std::filesystem::absolute("profiles/_temp_import");
        std::filesystem::remove_all(tempDir, ec);
        std::filesystem::create_directories(tempDir, ec);

        std::string archivePath = WideToUTF8(file);

        std::string cmd = "/c tar.exe -x -f \"" + archivePath + "\" -C \"" + tempDir.string() + "\"";
        SHELLEXECUTEINFOA sei = { sizeof(sei) }; sei.fMask = SEE_MASK_NOCLOSEPROCESS; sei.hwnd = hwnd; sei.lpVerb = "open";
        sei.lpFile = "cmd.exe"; sei.lpParameters = cmd.c_str(); sei.nShow = SW_HIDE;
        if (ShellExecuteExA(&sei) && sei.hProcess) {
            WaitForSingleObject(sei.hProcess, INFINITE); CloseHandle(sei.hProcess);
        }

        bool hasSettings = false;
        std::filesystem::path sourcePath;

        if (std::filesystem::exists(tempDir / "settings.dat")) {
            hasSettings = true;
            sourcePath = tempDir;
        }
        else {
            for (const auto& entry : std::filesystem::directory_iterator(tempDir, ec)) {
                if (entry.is_directory() && std::filesystem::exists(entry.path() / "settings.dat")) {
                    hasSettings = true;
                    sourcePath = entry.path();
                    break;
                }
            }
        }

        if (!hasSettings) {
            std::string fallbackCmd = "/c \"\"C:\\Program Files\\WinRAR\\UnRAR.exe\" x -y \"" + archivePath + "\" \"" + tempDir.string() + "\\\" || \"C:\\Program Files\\7-Zip\\7z.exe\" x \"" + archivePath + "\" -o\"" + tempDir.string() + "\" -y\"";
            SHELLEXECUTEINFOA sei2 = { sizeof(sei2) }; sei2.fMask = SEE_MASK_NOCLOSEPROCESS; sei2.hwnd = hwnd; sei2.lpVerb = "open";
            sei2.lpFile = "cmd.exe"; sei2.lpParameters = fallbackCmd.c_str(); sei2.nShow = SW_HIDE;
            if (ShellExecuteExA(&sei2) && sei2.hProcess) {
                WaitForSingleObject(sei2.hProcess, INFINITE); CloseHandle(sei2.hProcess);
            }

            if (std::filesystem::exists(tempDir / "settings.dat")) {
                hasSettings = true;
                sourcePath = tempDir;
            }
            else {
                for (const auto& entry : std::filesystem::directory_iterator(tempDir, ec)) {
                    if (entry.is_directory() && std::filesystem::exists(entry.path() / "settings.dat")) {
                        hasSettings = true;
                        sourcePath = entry.path();
                        break;
                    }
                }
            }
        }

        if (!hasSettings) {
            std::filesystem::remove_all(tempDir, ec);
            MessageBoxW(hwnd, L"Không tìm thấy tệp settings.dat trong hồ sơ đã chọn.", L"Không thể nhập hồ sơ", MB_OK | MB_ICONERROR);
            return;
        }

        std::string baseProfName = WideToUTF8(std::filesystem::path(file).stem().wstring());
        std::string profName = baseProfName;
        std::filesystem::path targetDir = std::filesystem::absolute("profiles") / UTF8ToWide(profName);

        if (std::filesystem::exists(targetDir)) {
            int counter = 1;
            while (std::filesystem::exists(std::filesystem::absolute("profiles") / UTF8ToWide(baseProfName + " (" + std::to_string(counter) + ")"))) {
                counter++;
            }
            profName = baseProfName + " (" + std::to_string(counter) + ")";
            targetDir = std::filesystem::absolute("profiles") / UTF8ToWide(profName);
        }

        if (!gEngine->createProfile(profName)) {
            std::filesystem::remove_all(tempDir, ec);
            MessageBoxW(hwnd, L"Không tạo được hồ sơ để nhập.", L"Mic93", MB_OK | MB_ICONERROR);
            return;
        }
        std::filesystem::copy(sourcePath, targetDir, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
        const bool copied = !ec;
        std::filesystem::remove_all(tempDir, ec);
        if (!copied) {
            gEngine->removeProfile(profName);
            MessageBoxW(hwnd, L"Không sao chép được dữ liệu hồ sơ.", L"Mic93", MB_OK | MB_ICONERROR);
            return;
        }

        gEngine->switchProfile(profName);
        LoadSlotSourceUrls();
        g_NeedSyncRightPanel.store(true);
    }
}

bool DrawToggleButton(const char* str_id, bool* v, const char* text, const char* tooltip = nullptr, float width = 42.0f, float height = 22.0f) {
    text = UiText(text);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float radius = height * 0.5f;

    ImGui::InvisibleButton(str_id, ImVec2(width, height));
    bool hoveredBtn = ImGui::IsItemHovered();
    bool clicked = ImGui::IsItemClicked();
    if (clicked) *v = !*v;

    ImU32 col_bg = *v ? IM_COL32(78, 96, 255, 255) : IM_COL32(28, 33, 48, 255);
    if (hoveredBtn) col_bg = *v ? IM_COL32(95, 112, 255, 255) : IM_COL32(38, 45, 65, 255);

    draw_list->AddRectFilled(p, ImVec2(p.x + width, p.y + height), col_bg, radius);
    draw_list->AddRect(p, ImVec2(p.x + width, p.y + height), IM_COL32(255, 255, 255, 25), radius);

    float circle_x = p.x + radius + (*v ? 1.0f : 0.0f) * (width - radius * 2.0f);
    draw_list->AddCircleFilled(ImVec2(circle_x, p.y + radius), radius - 3.0f, IM_COL32(255, 255, 255, 255));

    ImGui::SameLine(0, 7);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (height - ImGui::GetTextLineHeight()) * 0.5f);
    ImGui::TextColored(ImVec4(0.85f, 0.88f, 0.95f, 1.0f), UiText("%s"), text);
    bool hoveredTxt = ImGui::IsItemHovered();

    if (tooltip && (hoveredBtn || hoveredTxt)) {
        ImGui::SetTooltip(UiText("%s"), UiText(tooltip));
    }
    return clicked;
}

struct ThemeConfig {
    ImVec4 bgApp = ImVec4(.063f, .067f, .078f, 1.0f);
    ImVec4 bgCard = ImVec4(.094f, .102f, .122f, 1.0f);
    ImVec4 bgBorder = ImVec4(.169f, .180f, .212f, 1.0f);
    ImVec4 accentBrand = ImVec4(.72f, .20f, .26f, 1.0f);

    ImVec4 keycapBase = ImVec4(0.08f, 0.11f, 0.16f, 1.0f);
    ImVec4 keycapSurface = ImVec4(0.12f, 0.18f, 0.26f, 1.0f);
    ImVec4 keycapText = ImVec4(0.22f, 0.74f, 0.97f, 1.0f);
    float cornerRadius = 10.0f;
    float rgbSpeed = 1.20f;
};
static ThemeConfig g_Theme;

#include "ui/ModernUI.h"
#include "ui/SharedFonts.h"

static ImVec4 ComputeRGBGlow(float x, float y, float time) {
    float wave = std::sin(time * g_Theme.rgbSpeed * 2.5f + (x + y) * 0.005f);
    float t = (wave + 1.0f) * 0.5f;
    return ImVec4(
        0.024f * (1.0f - t) + 0.925f * t,
        0.714f * (1.0f - t) + 0.282f * t,
        0.831f * (1.0f - t) + 0.600f * t,
        0.75f
    );
}

void SetupDubbingAIStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 18.0f;
    style.FramePadding = ImVec2(10, 7);
    style.GrabRounding = 6.0f;
    style.ScrollbarSize = 5.0f;
    style.ScrollbarRounding = 8.0f;
    style.ItemSpacing = ImVec2(10, 10);
    style.WindowPadding = ImVec2(12, 12);
    style.WindowBorderSize = 0.0f;

    style.Colors[ImGuiCol_WindowBg] = g_Theme.bgApp;
    style.Colors[ImGuiCol_ChildBg] = g_Theme.bgCard;
    style.Colors[ImGuiCol_Border] = g_Theme.bgBorder;
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.075f, 0.090f, 0.140f, 0.98f);
    style.Colors[ImGuiCol_TitleBg] = ImVec4(0.075f, 0.090f, 0.140f, 0.98f);
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.075f, 0.090f, 0.140f, 0.98f);
    style.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.075f, 0.090f, 0.140f, 0.98f);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(.125f, .133f, .161f, 1.0f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(.18f, .19f, .22f, 1.0f);
    style.Colors[ImGuiCol_FrameBgActive] = ImVec4(.22f, .23f, .27f, 1.0f);
    style.Colors[ImGuiCol_Button] = style.Colors[ImGuiCol_FrameBg];
    style.Colors[ImGuiCol_ButtonHovered] = style.Colors[ImGuiCol_FrameBgHovered];
    style.Colors[ImGuiCol_ButtonActive] = style.Colors[ImGuiCol_FrameBgActive];
    style.Colors[ImGuiCol_SliderGrab] = ImVec4(1.0f, .33f, .36f, 1);
    style.Colors[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, .53f, .55f, 1);
    style.Colors[ImGuiCol_CheckMark] = style.Colors[ImGuiCol_SliderGrab];
    style.Colors[ImGuiCol_Header] = ImVec4(.20f, .13f, .15f, 1);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(.29f, .17f, .20f, 1);
    style.Colors[ImGuiCol_HeaderActive] = ImVec4(.34f, .19f, .22f, 1);
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(.21f, .28f, .34f, .8f);
    style.Colors[ImGuiCol_TextSelectedBg] = ImVec4(.38f, .29f, .78f, .45f);
    style.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(.01f, .02f, .03f, .78f);
    style.Colors[ImGuiCol_Text] = ImVec4(0.92f, 0.94f, 0.98f, 1.0f);
    style.Colors[ImGuiCol_TextDisabled] = ImVec4(.64f, .66f, .71f, 1.0f);
    style.Colors[ImGuiCol_Separator] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
}

static bool DrawStudioNavButton(const char* label, const char* icon, bool active) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushID(icon);
    constexpr float height = 36.0f;
    const bool clicked = ImGui::InvisibleButton("##navigation", ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    constexpr ImU32 accent = IM_COL32(255, 85, 92, 255);
    if (active || hovered || ImGui::IsItemFocused())
        dl->AddRectFilled(p, ImVec2(p.x + width, p.y + height), active ? IM_COL32(50, 33, 38, 255) : IM_COL32(37, 39, 46, 255), 6);
    if (active) dl->AddRectFilled(ImVec2(p.x, p.y + 4), ImVec2(p.x + 3, p.y + height - 4), accent, 2);
    const ImU32 color = active ? accent : IM_COL32(183, 188, 200, 255);
    StudioUI::Icon(icon, ImVec2(p.x + 19, p.y + height * .5f), 15, color);
    ImFont* font = g_FontKeySub ? g_FontKeySub : ImGui::GetFont();
    const float textHeight = font->CalcTextSizeA(14.0f, FLT_MAX, 0, label).y;
    dl->AddText(font, 14.0f, ImVec2(p.x + 35, p.y + (height - textHeight) * .5f), active ? StudioUI::Text : color, label);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::PopID();
    return clicked;
}

// ===== SỬA: tray icon tiếng Anh =====
static const UINT WM_TRAYICON = WM_APP + 1;
static const UINT WM_SHOWME = WM_APP + 2;
static const UINT ID_TRAY_OPEN = 1001;
static const UINT ID_TRAY_EXIT = 1002;
static HICON g_hTrayIcon = nullptr;
static bool g_WindowHidden = false;
static bool g_TrayAdded = false;
static bool g_ForceExit = false;
static bool g_ShowCloseModal = false;
static UINT g_TaskbarCreatedMsg = 0;
static ID3D11ShaderResourceView* g_TexLogo = nullptr;
static ID3D11ShaderResourceView* g_TexAccountAvatar = nullptr;
static std::wstring g_TexAccountAvatarPath;

static void AddTrayIcon(HWND hwnd, bool showBalloon) {
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = g_hTrayIcon ? g_hTrayIcon : LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    // ===== SỬA: tooltip tiếng Anh =====
    wcscpy_s(nid.szTip, L"Mic93 - running in background");
    if (!g_TrayAdded) g_TrayAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    else Shell_NotifyIconW(NIM_MODIFY, &nid);
    if (g_TrayAdded && showBalloon) {
        nid.uFlags = NIF_INFO;
        nid.dwInfoFlags = NIIF_INFO;
        // ===== SỬA: balloon tiếng Anh =====
        wcscpy_s(nid.szInfoTitle, L"Mic93 is still running");
        wcscpy_s(nid.szInfo, L"Virtual mic and hotkeys remain active. Click the tray icon to reopen.");
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

static void RemoveTrayIcon(HWND hwnd) {
    if (!g_TrayAdded) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_TrayAdded = false;
}

static void HideToTray(HWND hwnd) {
    AddTrayIcon(hwnd, true);
    ShowWindow(hwnd, SW_HIDE);
    g_WindowHidden = true;
}

static void RestoreFromTray(HWND hwnd) {
    ShowWindow(hwnd, SW_SHOW);
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    g_WindowHidden = false;
    RemoveTrayIcon(hwnd);
}

static void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"Mở Mic93");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Tắt hẳn");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

static void DrawDriverRestartModal() {
    static bool popupOpened = false;
    const bool installing = g_InstallingDriver.load();
    const bool want = installing || g_ShowRestartModal;
    if (want && !popupOpened) { ImGui::OpenPopup("DriverInstallModal"); popupOpened = true; }
    if (!popupOpened) return;

    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(520, 210));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28, 22));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

    if (ImGui::BeginPopupModal("DriverInstallModal", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (!want) {
            ImGui::CloseCurrentPopup();
            popupOpened = false;
        }
        else {
            ImVec2 wp = ImGui::GetWindowPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 ic(wp.x + 66.0f, wp.y + 82.0f);
            const ImU32 white = IM_COL32(255, 255, 255, 255);
            const ImU32 accent = ImColor(g_Theme.accentBrand);

            const char* title = "";
            const char* body = "";
            if (installing) {
                title = "Đang cài đặt Mic ảo VB-CABLE";
                body = "Vui lòng chờ trong giây lát và đừng tắt ứng dụng nhé. Âm thanh có thể tạm ngắt vài giây trong lúc cài.";
                float t = (float)ImGui::GetTime();
                dl->AddCircle(ic, 22.0f, IM_COL32(255, 255, 255, 28), 48, 4.0f);
                float a0 = t * 5.0f;
                dl->PathClear();
                dl->PathArcTo(ic, 22.0f, a0, a0 + 4.2f, 40);
                dl->PathStroke(accent, 0, 4.0f);
            }
            else if (g_RestartKind == 3) {
                title = "Không thể cài đặt";
                body = "Chưa cài được mic ảo. Hãy chạy lại bộ cài Mic93 và đồng ý khi Windows hỏi quyền cài thiết bị.";
                dl->AddCircleFilled(ic, 24.0f, IM_COL32(215, 55, 75, 255), 48);
                dl->AddLine(ImVec2(ic.x - 9, ic.y - 9), ImVec2(ic.x + 9, ic.y + 9), white, 4.0f);
                dl->AddLine(ImVec2(ic.x + 9, ic.y - 9), ImVec2(ic.x - 9, ic.y + 9), white, 4.0f);
            }
            else if (g_RestartKind == 4) {
                title = "Chưa khôi phục được loa mặc định";
                body = "VB-CABLE đã cài, nhưng Windows không cho Mic93 khôi phục thiết bị đầu ra trước đó. Hãy chọn lại loa hoặc tai nghe trong Cài đặt âm thanh Windows.";
                dl->AddCircleFilled(ic, 24.0f, IM_COL32(215, 55, 75, 255), 48);
                dl->AddLine(ImVec2(ic.x - 9, ic.y - 9), ImVec2(ic.x + 9, ic.y + 9), white, 4.0f);
                dl->AddLine(ImVec2(ic.x + 9, ic.y - 9), ImVec2(ic.x - 9, ic.y + 9), white, 4.0f);
            }
            else {
                title = "Cài đặt thành công!";
                body = (g_RestartKind == 1)
                    ? "Mic ảo CABLE đã sẵn sàng. Hãy khởi động lại máy tính để âm thanh hoạt động ổn định trong mọi Game và Discord."
                    : "Driver VB-CABLE đã được nạp. Windows cần khởi động lại để nhận diện thiết bị CABLE Input mới.";
                dl->AddCircleFilled(ic, 24.0f, accent, 48);
                dl->AddLine(ImVec2(ic.x - 11, ic.y + 1), ImVec2(ic.x - 3, ic.y + 9), white, 4.5f);
                dl->AddLine(ImVec2(ic.x - 3, ic.y + 9), ImVec2(ic.x + 11, ic.y - 8), white, 4.5f);
            }

            ImGui::SetCursorPos(ImVec2(112, 30));
            ImGui::PushFont(g_FontDonate ? g_FontDonate : g_FontMainBold);
            ImGui::TextColored(ImVec4(0.40f, 0.70f, 1.0f, 1.0f), "%s", title);
            ImGui::PopFont();

            ImGui::SetCursorPos(ImVec2(112, 76));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.78f, 0.82f, 0.92f, 1.0f));
            ImGui::PushTextWrapPos(490.0f);
            ImGui::TextUnformatted(body);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();

            if (!installing) {
                ImGui::SetCursorPos(ImVec2(112, 150));
                if (g_RestartKind == 3 || g_RestartKind == 4) {
                    if (ImGui::Button("Đóng##drvClose", ImVec2(160, 36))) {
                        g_ShowRestartModal = false;
                    }
                }
                else {
                    ImGui::PushStyleColor(ImGuiCol_Button, g_Theme.accentBrand);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.38f, 0.46f, 1.0f, 1.0f));
                    if (ImGui::Button("Reset PC##drvReboot", ImVec2(150, 36))) {
                        g_ShowRestartModal = false;
                        ShellExecuteA(NULL, "open", "shutdown.exe", "/r /t 3 /c \"Khoi dong lai may tinh de hoan tat cai dat Mic ao Mic93...\"", NULL, SW_HIDE);
                    }
                    ImGui::PopStyleColor(2);
                    ImGui::SameLine(0, 12);
                    if (ImGui::Button("Reset PC later##drvLater", ImVec2(170, 36))) {
                        g_ShowRestartModal = false;
                    }
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
}

struct FxInfo { const char* label; ImVec4 color; };
static const FxInfo FX_INFO[8] = {
    { "Phone",   ImVec4(0.30f, 0.78f, 1.00f, 1.0f) },
    { "Radio",   ImVec4(1.00f, 0.74f, 0.28f, 1.0f) },
    { "Noisy",   ImVec4(0.75f, 0.62f, 1.00f, 1.0f) },
    { "Deep",    ImVec4(0.38f, 0.55f, 1.00f, 1.0f) },
    { "Robot",   ImVec4(0.35f, 0.90f, 0.62f, 1.0f) },
    { "Bass",    ImVec4(1.00f, 0.45f, 0.38f, 1.0f) },
    { "Distort", ImVec4(1.00f, 0.32f, 0.66f, 1.0f) },
    { "8-Bit",   ImVec4(0.68f, 0.93f, 0.30f, 1.0f) },
};

static ImU32 FxColorU32(const ImVec4& c, float mul, float alpha = 1.0f) {
    auto ch = [&](float v) { return (int)std::clamp(v * mul * 255.0f, 0.0f, 255.0f); };
    return IM_COL32(ch(c.x), ch(c.y), ch(c.z), (int)(alpha * 255.0f));
}

static ImU32 WithAlpha(ImU32 c, int a) {
    return (c & 0x00FFFFFFu) | ((ImU32)a << 24);
}

static void DrawInspectorBackdrop(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float time) {
    const float r = 14.0f;
    const float H = pMax.y - pMin.y;
    auto mix = [](int a, int b, float t) { return (int)(a + (b - a) * t); };
    const float tt = r / H, tb = (H - r) / H;
    const ImU32 ct = IM_COL32(mix(30, 13, tt), mix(22, 30, tt), mix(72, 66, tt), 255);
    const ImU32 cb = IM_COL32(mix(30, 13, tb), mix(22, 30, tb), mix(72, 66, tb), 255);

    dl->AddRectFilled(ImVec2(pMin.x, pMin.y + 4.0f), ImVec2(pMax.x, pMax.y + 5.0f), IM_COL32(0, 0, 0, 110), r);
    dl->AddRectFilled(pMin, ImVec2(pMax.x, pMin.y + r * 2.0f), ct, r);
    dl->AddRectFilled(ImVec2(pMin.x, pMax.y - r * 2.0f), pMax, cb, r);
    dl->AddRectFilledMultiColor(ImVec2(pMin.x, pMin.y + r), ImVec2(pMax.x, pMax.y - r), ct, ct, cb, cb);

    ImVec4 g = ComputeRGBGlow(pMin.x, pMin.y, time);
    dl->AddRect(pMin, pMax, ImColor(g.x, g.y, g.z, 0.42f), r, 0, 1.8f);
    dl->AddRect(ImVec2(pMin.x + 1.5f, pMin.y + 1.5f), ImVec2(pMax.x - 1.5f, pMax.y - 1.5f), IM_COL32(255, 255, 255, 16), r - 1.0f, 0, 1.0f);
    dl->AddLine(ImVec2(pMin.x + 18.0f, pMin.y + 2.5f), ImVec2(pMax.x - 18.0f, pMin.y + 2.5f), IM_COL32(255, 255, 255, 38), 1.4f);
}

static bool DrawKeyStyleButton(const char* id, const char* label, const ImVec2& size,
    ImU32 baseCol, ImU32 hoverCol, ImU32 textCol, bool glow, float time,
    float fontSize = 15.0f, float rounding = 8.0f, const char* subLabel = nullptr) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();

    ImVec2 pMin = p, pMax(p.x + size.x, p.y + size.y);
    ImVec2 dMin = pMin, dMax = pMax;
    if (active) { dMin.y += 2.0f; dMax.y += 2.0f; }

    dl->AddRectFilled(ImVec2(pMin.x, pMin.y + 2.0f), ImVec2(pMax.x, pMax.y + 3.0f), IM_COL32(0, 0, 0, 100), rounding);
    if (glow) {
        ImVec4 g = ComputeRGBGlow(p.x, p.y, time);
        dl->AddRect(ImVec2(dMin.x - 1.5f, dMin.y - 1.5f), ImVec2(dMax.x + 1.5f, dMax.y + 1.5f),
            ImColor(g.x, g.y, g.z, hovered ? 0.85f : 0.55f), rounding + 1.5f, 0, 1.8f);
    }
    dl->AddRectFilled(dMin, dMax, hovered ? hoverCol : baseCol, rounding);
    dl->AddRect(dMin, dMax, IM_COL32(255, 255, 255, 22), rounding, 0, 1.0f);
    dl->AddLine(ImVec2(dMin.x + 6.0f, dMin.y + 1.5f), ImVec2(dMax.x - 6.0f, dMin.y + 1.5f), IM_COL32(255, 255, 255, 40), 1.2f);

    float fs = fontSize;
    ImVec2 ts = g_FontKey->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    if (ts.x > size.x - 8.0f) {
        fs *= (size.x - 8.0f) / ts.x;
        ts = g_FontKey->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    }
    if (subLabel && subLabel[0]) {
        float sfs = 12.5f;
        ImVec2 ss = g_FontKeySub->CalcTextSizeA(sfs, FLT_MAX, 0.0f, subLabel);
        if (ss.x > size.x - 8.0f) { sfs *= (size.x - 8.0f) / ss.x; ss = g_FontKeySub->CalcTextSizeA(sfs, FLT_MAX, 0.0f, subLabel); }
        dl->AddText(g_FontKeySub, sfs, ImVec2(dMin.x + (size.x - ss.x) * 0.5f, dMin.y + 5.0f), WithAlpha(textCol, 175), subLabel);
        dl->AddText(g_FontKey, fs, ImVec2(dMin.x + (size.x - ts.x) * 0.5f, dMin.y + size.y - ts.y - 5.0f), textCol, label);
    }
    else {
        dl->AddText(g_FontKey, fs, ImVec2(dMin.x + (size.x - ts.x) * 0.5f, dMin.y + (size.y - ts.y) * 0.5f), textCol, label);
    }
    return pressed;
}

static bool DrawFxChip(int idx, bool on, float w, float h, float time, const char* sub = nullptr) {
    const FxInfo& fi = FX_INFO[idx];
    ImGui::PushID(idx + 100);
    ImU32 base = on ? FxColorU32(fi.color, 0.52f) : IM_COL32(22, 30, 48, 255);
    ImU32 hover = on ? FxColorU32(fi.color, 0.68f) : IM_COL32(36, 47, 72, 255);
    ImU32 text = on ? IM_COL32(255, 255, 255, 255) : IM_COL32(160, 174, 200, 255);
    bool pressed = DrawKeyStyleButton("##fxchip", fi.label, ImVec2(w, h), base, hover, text, on, time, 14.5f, 8.0f, sub);
    ImGui::PopID();
    return pressed;
}

static void DrawCtxIcon(ImDrawList* dl, int icon, ImVec2 c, ImU32 col) {
    if (icon == 0) {
        dl->PathClear();
        dl->PathArcTo(c, 7.5f, 0.6f, 5.4f, 20);
        dl->PathStroke(col, 0, 2.0f);
        const float a = 5.4f;
        ImVec2 p0(c.x + 7.5f * std::cos(a), c.y + 7.5f * std::sin(a));
        ImVec2 n(std::cos(a), std::sin(a));
        ImVec2 t(-std::sin(a), std::cos(a));
        dl->AddTriangleFilled(ImVec2(p0.x + t.x * 5.0f, p0.y + t.y * 5.0f),
            ImVec2(p0.x + n.x * 3.8f, p0.y + n.y * 3.8f),
            ImVec2(p0.x - n.x * 3.8f, p0.y - n.y * 3.8f), col);
    }
    else if (icon == 1) {
        dl->AddLine(ImVec2(c.x - 7.0f, c.y - 3.5f), ImVec2(c.x + 5.0f, c.y - 3.5f), col, 2.0f);
        dl->AddTriangleFilled(ImVec2(c.x + 8.5f, c.y - 3.5f), ImVec2(c.x + 3.5f, c.y - 7.5f), ImVec2(c.x + 3.5f, c.y + 0.5f), col);
        dl->AddLine(ImVec2(c.x + 7.0f, c.y + 3.5f), ImVec2(c.x - 5.0f, c.y + 3.5f), col, 2.0f);
        dl->AddTriangleFilled(ImVec2(c.x - 8.5f, c.y + 3.5f), ImVec2(c.x - 3.5f, c.y - 0.5f), ImVec2(c.x - 3.5f, c.y + 7.5f), col);
    }
    else {
        dl->AddLine(ImVec2(c.x - 7.0f, c.y - 4.5f), ImVec2(c.x + 7.0f, c.y - 4.5f), col, 2.0f);
        dl->AddLine(ImVec2(c.x - 2.5f, c.y - 7.5f), ImVec2(c.x + 2.5f, c.y - 7.5f), col, 2.0f);
        dl->AddRect(ImVec2(c.x - 5.5f, c.y - 3.0f), ImVec2(c.x + 5.5f, c.y + 7.5f), col, 1.5f, 0, 1.8f);
        dl->AddLine(ImVec2(c.x - 1.8f, c.y), ImVec2(c.x - 1.8f, c.y + 5.0f), col, 1.5f);
        dl->AddLine(ImVec2(c.x + 1.8f, c.y), ImVec2(c.x + 1.8f, c.y + 5.0f), col, 1.5f);
    }
}

static bool DrawCtxActionRow(const char* id, const char* title, const char* sub, int icon, ImU32 accent, float w) {
    title = UiText(title);
    sub = UiText(sub);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = 50.0f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();
    ImVec2 pMax(p.x + w, p.y + h);
    if (hovered || active) {
        dl->AddRectFilled(p, pMax, WithAlpha(accent, active ? 70 : 38), 10.0f);
        dl->AddRectFilled(ImVec2(p.x + 1.0f, p.y + 10.0f), ImVec2(p.x + 4.0f, pMax.y - 10.0f), accent, 2.0f);
    }
    ImVec2 c(p.x + 28.0f, p.y + h * 0.5f);
    dl->AddCircleFilled(c, 17.0f, WithAlpha(accent, hovered ? 70 : 42), 32);
    dl->AddCircle(c, 17.0f, WithAlpha(accent, 110), 32, 1.2f);
    DrawCtxIcon(dl, icon, c, accent);
    const float tx = p.x + 56.0f;
    dl->AddText(g_FontKey, 16.0f, ImVec2(tx, p.y + 8.0f), IM_COL32(245, 248, 255, 255), title);
    dl->AddText(g_FontKeySub, 12.5f, ImVec2(tx, p.y + 29.0f), IM_COL32(135, 150, 185, 255), sub);
    return clicked;
}

static void DrawCloseModal(HWND hwnd) {
    if (g_ShowCloseModal && !ImGui::IsPopupOpen("CloseChoiceModal")) ImGui::OpenPopup("CloseChoiceModal");

    const float winW = 580.0f, winH = 196.0f;
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(winW, winH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28, 22));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.050f, 0.062f, 0.105f, 0.99f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.30f, 0.38f, 1.0f, 0.45f));

    if (ImGui::BeginPopupModal("CloseChoiceModal", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (!g_ShowCloseModal) {
            ImGui::CloseCurrentPopup();
        }
        else {
            const float time = (float)ImGui::GetTime();
            ImVec2 wp = ImGui::GetWindowPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            const float logoBox = 96.0f;
            ImVec2 lMin(wp.x + 28.0f, wp.y + 30.0f), lMax(lMin.x + logoBox, lMin.y + logoBox);
            ImVec4 gl = ComputeRGBGlow(lMin.x, lMin.y, time);
            dl->AddRectFilled(ImVec2(lMin.x, lMin.y + 4.0f), ImVec2(lMax.x, lMax.y + 5.0f), IM_COL32(0, 0, 0, 120), 18.0f);
            dl->AddRect(ImVec2(lMin.x - 2.0f, lMin.y - 2.0f), ImVec2(lMax.x + 2.0f, lMax.y + 2.0f), ImColor(gl.x, gl.y, gl.z, 0.85f), 19.0f, 0, 2.4f);
            dl->AddRectFilled(lMin, lMax, ImColor(g_Theme.keycapSurface), 18.0f);
            dl->AddLine(ImVec2(lMin.x + 10.0f, lMin.y + 2.0f), ImVec2(lMax.x - 10.0f, lMin.y + 2.0f), IM_COL32(255, 255, 255, 45), 1.4f);
            if (g_TexLogo) {
                dl->AddImageRounded((ImTextureID)g_TexLogo, ImVec2(lMin.x + 10.0f, lMin.y + 10.0f), ImVec2(lMax.x - 10.0f, lMax.y - 10.0f),
                    ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 255), 10.0f);
            }
            else {
                ImFont* lf = g_FontDonate ? g_FontDonate : g_FontMainBold;
                ImVec2 ts = lf->CalcTextSizeA(30.0f, FLT_MAX, 0.0f, "M93");
                dl->AddText(lf, 30.0f, ImVec2(lMin.x + (logoBox - ts.x) * 0.5f, lMin.y + (logoBox - ts.y) * 0.5f), ImColor(g_Theme.keycapText), "M93");
            }

            {
                const float xs = 30.0f;
                ImGui::SetCursorPos(ImVec2(winW - xs - 14.0f, 12.0f));
                ImVec2 xp = ImGui::GetCursorScreenPos();
                bool xClick = ImGui::InvisibleButton("##closeX", ImVec2(xs, xs));
                bool xHover = ImGui::IsItemHovered();
                ImVec2 xc(xp.x + xs * 0.5f, xp.y + xs * 0.5f);
                dl->AddCircleFilled(xc, xs * 0.5f, xHover ? IM_COL32(220, 62, 80, 255) : IM_COL32(40, 52, 84, 255), 32);
                dl->AddLine(ImVec2(xc.x - 5.0f, xc.y - 5.0f), ImVec2(xc.x + 5.0f, xc.y + 5.0f), IM_COL32(255, 255, 255, 240), 2.0f);
                dl->AddLine(ImVec2(xc.x + 5.0f, xc.y - 5.0f), ImVec2(xc.x - 5.0f, xc.y + 5.0f), IM_COL32(255, 255, 255, 240), 2.0f);
                if (xHover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (xClick) {
                    g_ShowCloseModal = false;
                    ImGui::CloseCurrentPopup();
                }
            }

            const float tx = 28.0f + logoBox + 26.0f;
            const float textW = winW - tx - 28.0f;
            ImGui::SetCursorPos(ImVec2(tx, 34.0f));
            ImGui::PushTextWrapPos(tx + textW);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.88f, 0.70f, 1.0f));
            ImGui::TextUnformatted("Ẩn app:");
            ImGui::PopStyleColor();
            ImGui::SameLine(0, 6);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.78f, 0.82f, 0.92f, 1.0f));
            ImGui::TextUnformatted("Chạy ngầm trong hệ thống");
            ImGui::PopStyleColor();
            ImGui::SetCursorPosX(tx);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.62f, 1.0f));
            ImGui::TextUnformatted("Tắt app:");
            ImGui::PopStyleColor();
            ImGui::SameLine(0, 6);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.78f, 0.82f, 0.92f, 1.0f));
            ImGui::TextUnformatted("Thoát hoàn toàn");
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();

            const float btnGap = 10.0f;
            const float btnH = 44.0f;
            const float btnW = (textW - btnGap) * 0.5f;
            const ImU32 white = IM_COL32(255, 255, 255, 255);
            ImGui::SetCursorPos(ImVec2(tx, winH - 24.0f - btnH));
            if (DrawKeyStyleButton("##closeHide", "Ẩn app", ImVec2(btnW, btnH), IM_COL32(70, 88, 245, 255), IM_COL32(92, 110, 255, 255), white, true, time, 17.0f, 14.0f)) {
                g_ShowCloseModal = false;
                ImGui::CloseCurrentPopup();
                HideToTray(hwnd);
            }
            ImGui::SameLine(0, btnGap);
            if (DrawKeyStyleButton("##closeExit", "Tắt app", ImVec2(btnW, btnH), IM_COL32(204, 56, 71, 255), IM_COL32(230, 80, 95, 255), white, false, time, 17.0f, 14.0f)) {
                g_ShowCloseModal = false;
                ImGui::CloseCurrentPopup();
                g_ForceExit = true;
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

#include "Version.h"
#define APP_VERSION_STR MIC93_VERSION
static const char* kManifestUrl = "https://sephoang93-app-hub.anhqwe.chatgpt.site/uploads/mic93_update.txt";
static const int AD_COUNT = 4;
static const float AD_RATIO = 2.39f;
static const float AD_GAP = 12.0f;

struct RemoteInfo {
    std::string version, installerUrl, notes, adImage, adLink, sha256;
};

static std::mutex g_RemoteMutex;
static RemoteInfo g_Remote;
static std::string g_NotifiedVersion;
static std::atomic<bool> g_UpdateModalRequest{ false };
static std::atomic<bool> g_UpdateDownloading{ false };
static std::atomic<bool> g_AdFileUpdated{ false };
static std::atomic<bool> g_RemoteChecking{ false };


static ULONGLONG g_LastRemoteCheck = 0;
static bool g_ShowUpdateModal = false;
static std::string g_UpdateStatus;
static std::mutex g_UpdateStatusMutex;

static HANDLE g_hSingleInstance = NULL;

struct DecodedAd {
    std::vector<std::vector<unsigned char>> frames;
    std::vector<float> delays;
    int w = 0, h = 0;
};
struct AdSlot {
    std::vector<ID3D11ShaderResourceView*> tex;
    std::vector<float> delay;
    float total = 0.0f;
    int w = 0, h = 0;
};
struct DecodedGroupAd {
    std::string link;
    DecodedAd image;
};
struct GroupAd {
    std::string link;
    AdSlot image;
};
static std::mutex g_GroupAdMutex[AD_COUNT];
static std::vector<DecodedGroupAd> g_GroupAdPending[AD_COUNT];
static std::atomic<bool> g_GroupAdPendingReady[AD_COUNT]{};
static std::vector<GroupAd> g_GroupAds[AD_COUNT];
static std::string LibraryJsonReadField(const std::string& line, const char* field);

static std::string UpdTrim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static bool IsHttpUrl(const std::string& u) {
    return u.rfind("https://", 0) == 0 || u.rfind("http://", 0) == 0;
}

static std::vector<int> ParseVersionParts(const std::string& s) {
    std::vector<int> parts;
    int cur = 0; bool has = false;
    for (char c : s) {
        if (c >= '0' && c <= '9') { cur = cur * 10 + (c - '0'); has = true; }
        else if (c == '.') { parts.push_back(has ? cur : 0); cur = 0; has = false; }
    }
    if (has) parts.push_back(cur);
    return parts;
}

static int CompareVersions(const std::string& a, const std::string& b) {
    std::vector<int> pa = ParseVersionParts(a), pb = ParseVersionParts(b);
    size_t n = std::max(pa.size(), pb.size());
    for (size_t i = 0; i < n; i++) {
        int x = i < pa.size() ? pa[i] : 0;
        int y = i < pb.size() ? pb[i] : 0;
        if (x != y) return x > y ? 1 : -1;
    }
    return 0;
}

static bool ParseManifestFile(const char* path, RemoteInfo& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::string line;
    bool first = true;
    while (std::getline(f, line)) {
        if (first) {
            first = false;
            if (line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) line.erase(0, 3);
        }
        line = UpdTrim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = UpdTrim(line.substr(0, eq));
        std::string val = UpdTrim(line.substr(eq + 1));
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        if (key == "version") out.version = val;
        else if (key == "url") out.installerUrl = val;
        else if (key == "sha256") out.sha256 = val;
        else if (key == "notes") {
            size_t pos = 0;
            while ((pos = val.find("\\n", pos)) != std::string::npos) { val.replace(pos, 2, "\n"); pos += 1; }
            out.notes = val;
        }
        else if (key == "ad_image") out.adImage = val;
        else if (key == "ad_link") out.adLink = val;
    }
    return !out.version.empty();
}

static bool QueryU16(IWICMetadataQueryReader* r, const wchar_t* name, UINT& v) {
    if (!r) return false;
    PROPVARIANT pv; PropVariantInit(&pv);
    bool ok = false;
    if (SUCCEEDED(r->GetMetadataByName(name, &pv))) {
        if (pv.vt == VT_UI2) { v = pv.uiVal; ok = true; }
        else if (pv.vt == VT_UI1) { v = pv.bVal; ok = true; }
    }
    PropVariantClear(&pv);
    return ok;
}

static bool FrameToRGBA(IWICImagingFactory* fac, IWICBitmapFrameDecode* fr, UINT& w, UINT& h, std::vector<unsigned char>& rgba) {
    IWICFormatConverter* cv = nullptr;
    if (FAILED(fac->CreateFormatConverter(&cv)) || !cv) return false;
    bool ok = false;
    if (SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) {
        cv->GetSize(&w, &h);
        if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
            rgba.resize((size_t)w * h * 4);
            ok = SUCCEEDED(cv->CopyPixels(NULL, w * 4, (UINT)rgba.size(), rgba.data()));
        }
    }
    cv->Release();
    return ok;
}

static bool DecodeGifFrames(IWICImagingFactory* fac, IWICBitmapDecoder* dec, UINT count, DecodedAd& out) {
    UINT cw = 0, ch = 0;
    {
        IWICMetadataQueryReader* dq = nullptr;
        if (SUCCEEDED(dec->GetMetadataQueryReader(&dq)) && dq) {
            QueryU16(dq, L"/logscrdesc/Width", cw);
            QueryU16(dq, L"/logscrdesc/Height", ch);
            dq->Release();
        }
    }
    std::vector<unsigned char> canvas, saved;
    const size_t kMaxBytes = 8u * 1024u * 1024u;
    const UINT useCount = std::min<UINT>(count, 400);
    int outW = 0, outH = 0;
    UINT step = 1;
    for (UINT i = 0; i < useCount; i++) {
        IWICBitmapFrameDecode* fr = nullptr;
        if (FAILED(dec->GetFrame(i, &fr)) || !fr) break;
        UINT fw = 0, fh = 0;
        std::vector<unsigned char> px;
        bool got = FrameToRGBA(fac, fr, fw, fh, px);
        UINT left = 0, top = 0, delay = 10, disposal = 0;
        if (got) {
            IWICMetadataQueryReader* mq = nullptr;
            if (SUCCEEDED(fr->GetMetadataQueryReader(&mq)) && mq) {
                QueryU16(mq, L"/imgdesc/Left", left);
                QueryU16(mq, L"/imgdesc/Top", top);
                QueryU16(mq, L"/grctlext/Delay", delay);
                QueryU16(mq, L"/grctlext/Disposal", disposal);
                mq->Release();
            }
        }
        fr->Release();
        if (!got) break;

        if (canvas.empty()) {
            if (cw == 0 || ch == 0) { cw = fw + left; ch = fh + top; }
            if (cw == 0 || ch == 0 || cw > 4096 || ch > 4096) return false;
            canvas.assign((size_t)cw * ch * 4, 0);
            outW = (int)std::min<UINT>(cw, (UINT)kAdMaxW);
            outH = std::max(1, (int)((unsigned long long)ch * outW / cw));
            out.w = outW; out.h = outH;
            size_t frameBytes = (size_t)outW * outH * 4;
            step = (UINT)std::max<size_t>(1, ((size_t)useCount * frameBytes + kMaxBytes - 1) / kMaxBytes);
        }

        if (disposal == 3) saved = canvas;
        for (UINT y = 0; y < fh && top + y < ch; y++) {
            for (UINT x = 0; x < fw && left + x < cw; x++) {
                const unsigned char* sp = &px[((size_t)y * fw + x) * 4];
                if (sp[3] == 0) continue;
                unsigned char* dp = &canvas[((size_t)(top + y) * cw + (left + x)) * 4];
                dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sp[3];
            }
        }
        {
            const float dsec = delay < 2 ? 0.1f : delay * 0.01f;
            if (i % step == 0) {
                std::vector<unsigned char> scaled;
                DownscaleRGBA(canvas.data(), (int)cw, (int)ch, outW, outH, scaled);
                out.frames.push_back(std::move(scaled));
                out.delays.push_back(dsec);
            }
            else if (!out.delays.empty()) {
                out.delays.back() += dsec;
            }
        }

        if (disposal == 2) {
            for (UINT y = 0; y < fh && top + y < ch; y++) {
                for (UINT x = 0; x < fw && left + x < cw; x++) {
                    unsigned char* dp = &canvas[((size_t)(top + y) * cw + (left + x)) * 4];
                    dp[0] = dp[1] = dp[2] = dp[3] = 0;
                }
            }
        }
        else if (disposal == 3 && saved.size() == canvas.size()) {
            canvas = saved;
        }
    }
    return !out.frames.empty();
}

static bool DecodeAdFile(const std::wstring& path, DecodedAd& out) {
    out = DecodedAd();
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) || !fac) return false;
    bool ok = false;
    IWICBitmapDecoder* dec = nullptr;
    if (SUCCEEDED(fac->CreateDecoderFromFilename(path.c_str(), NULL, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) && dec) {
        GUID fmt = {};
        dec->GetContainerFormat(&fmt);
        UINT count = 0;
        dec->GetFrameCount(&count);
        if (IsEqualGUID(fmt, GUID_ContainerFormatGif) && count > 1) {
            ok = DecodeGifFrames(fac, dec, count, out);
        }
        else {
            IWICBitmapFrameDecode* fr = nullptr;
            if (SUCCEEDED(dec->GetFrame(0, &fr)) && fr) {
                UINT w = 0, h = 0;
                std::vector<unsigned char> px;
                if (FrameToRGBA(fac, fr, w, h, px)) {
                    if ((int)w > kAdMaxW) {
                        int nh = std::max(1, (int)((unsigned long long)h * kAdMaxW / w));
                        std::vector<unsigned char> scaled;
                        DownscaleRGBA(px.data(), (int)w, (int)h, kAdMaxW, nh, scaled);
                        px.swap(scaled);
                        w = (UINT)kAdMaxW; h = (UINT)nh;
                    }
                    out.w = (int)w; out.h = (int)h;
                    out.frames.push_back(std::move(px));
                    out.delays.push_back(1.0f);
                    ok = true;
                }
                fr->Release();
            }
        }
        dec->Release();
    }
    fac->Release();
    return ok;
}

static void ClearAdTex(AdSlot& a) {
    for (auto* t : a.tex) if (t) t->Release();
    a.tex.clear(); a.delay.clear();
    a.total = 0.0f; a.w = a.h = 0;
}

static void ReleaseAllAds() {
    for (int i = 0; i < AD_COUNT; i++) {
        for (auto& ad : g_GroupAds[i]) ClearAdTex(ad.image);
        g_GroupAds[i].clear();
    }
}

static void UploadPendingGroupAds() {
    for (int slot = 0; slot < AD_COUNT; ++slot) {
        if (!g_GroupAdPendingReady[slot].exchange(false)) continue;
        std::vector<DecodedGroupAd> pending;
        {
            std::lock_guard<std::mutex> lock(g_GroupAdMutex[slot]);
            pending = std::move(g_GroupAdPending[slot]);
        }
        std::vector<GroupAd> uploaded;
        uploaded.reserve(pending.size());
        for (auto& decoded : pending) {
            GroupAd ad;
            ad.link = std::move(decoded.link);
            for (auto& frame : decoded.image.frames) {
                ID3D11ShaderResourceView* texture = CreateSRVFromRGBA(
                    g_pd3dDevice, frame.data(), (UINT)decoded.image.w, (UINT)decoded.image.h);
                if (!texture) break;
                ad.image.tex.push_back(texture);
            }
            if (ad.image.tex.empty()) continue;
            ad.image.delay.assign(decoded.image.delays.begin(), decoded.image.delays.begin() + ad.image.tex.size());
            for (float delay : ad.image.delay) ad.image.total += delay;
            ad.image.w = decoded.image.w;
            ad.image.h = decoded.image.h;
            uploaded.push_back(std::move(ad));
        }
        if (uploaded.empty()) continue;
        for (auto& ad : g_GroupAds[slot]) ClearAdTex(ad.image);
        g_GroupAds[slot] = std::move(uploaded);
    }
}

static void LoadGroupAds(int slot) {
    if (slot < 0 || slot >= AD_COUNT) return;
    const int groupNumber = slot + 1;
    const std::string groupName = "group" + std::to_string(groupNumber) + "-mic93";
    const std::filesystem::path cacheDir = std::filesystem::absolute("memes_data/ad_group" + std::to_string(groupNumber));
    std::error_code ec;
    std::filesystem::create_directories(cacheDir, ec);
    const std::filesystem::path manifest = cacheDir / "group.json";
    const std::filesystem::path manifestTmp = cacheDir / "group.json.tmp";
    const std::string apiUrl = "https://ads93.anhqwe.chatgpt.site/api/groups?name=" + groupName;
    std::string requestUrl = apiUrl + "&t=" + std::to_string(GetTickCount64());
    DeleteFileA(manifestTmp.string().c_str());
    if (URLDownloadToFileA(nullptr, requestUrl.c_str(), manifestTmp.string().c_str(), 0, nullptr) == S_OK) {
        MoveFileExA(manifestTmp.string().c_str(), manifest.string().c_str(), MOVEFILE_REPLACE_EXISTING);
    } else {
        DeleteFileA(manifestTmp.string().c_str());
    }

    std::ifstream input(manifest, std::ios::binary);
    if (!input.is_open()) return;
    const std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    size_t arrayPos = json.find("\"items\"");
    if (arrayPos == std::string::npos) arrayPos = json.find("\"images\"");
    if (arrayPos == std::string::npos || (arrayPos = json.find('[', arrayPos)) == std::string::npos) return;

    std::vector<DecodedGroupAd> decodedAds;
    size_t pos = arrayPos + 1;
    int index = 0;
    while ((pos = json.find('{', pos)) != std::string::npos) {
        size_t end = pos + 1;
        bool quoted = false, escaped = false;
        for (; end < json.size(); ++end) {
            const char c = json[end];
            if (escaped) { escaped = false; continue; }
            if (quoted && c == '\\') { escaped = true; continue; }
            if (c == '"') { quoted = !quoted; continue; }
            if (!quoted && c == '}') break;
        }
        if (end >= json.size()) break;
        const std::string object = json.substr(pos, end - pos + 1);
        std::string imageUrl = LibraryJsonReadField(object, "downloadUrl");
        if (imageUrl.empty()) imageUrl = LibraryJsonReadField(object, "url");
        const std::string link = LibraryJsonReadField(object, "link");
        pos = end + 1;
        if (imageUrl.rfind("https://ads93.anhqwe.chatgpt.site/", 0) != 0 || !IsHttpUrl(link)) continue;

        const std::filesystem::path imagePath = cacheDir / ("item_" + std::to_string(index) + ".png");
        const std::filesystem::path imageTmp = cacheDir / ("item_" + std::to_string(index) + ".tmp");
        ++index;
        DeleteFileA(imageTmp.string().c_str());
        if (URLDownloadToFileA(nullptr, imageUrl.c_str(), imageTmp.string().c_str(), 0, nullptr) == S_OK) {
            MoveFileExA(imageTmp.string().c_str(), imagePath.string().c_str(), MOVEFILE_REPLACE_EXISTING);
        } else {
            DeleteFileA(imageTmp.string().c_str());
        }

        DecodedGroupAd ad;
        ad.link = link;
        if (std::filesystem::exists(imagePath, ec) && DecodeAdFile(imagePath.wstring(), ad.image))
            decodedAds.push_back(std::move(ad));
    }

    if (!decodedAds.empty()) {
        std::lock_guard<std::mutex> lock(g_GroupAdMutex[slot]);
        g_GroupAdPending[slot] = std::move(decodedAds);
        g_GroupAdPendingReady[slot].store(true);
    }
}

#include "UpdateDownload.h"
enum class UpdateCheck { Idle, Checking, Current, Available, Failed };
static std::atomic<UpdateCheck> g_UpdateCheck{UpdateCheck::Idle};
static void CheckManifestOnce(bool manual = false) {
    if (g_UpdateCheck.exchange(UpdateCheck::Checking) == UpdateCheck::Checking) return;
    std::string url = kManifestUrl;
    url += (url.find('?') == std::string::npos) ? "?t=" : "&t=";
    url += std::to_string(GetTickCount64());

    const char* newPath = "memes_data/remote_manifest.new";
    DeleteFileA(newPath);
    if (!DownloadReleaseFile(url, newPath, 65536)) { g_UpdateCheck = UpdateCheck::Failed; return; }

    RemoteInfo ri;
    if (!ParseManifestFile(newPath, ri)) { g_UpdateCheck = UpdateCheck::Failed; return; }
    MoveFileExA(newPath, "memes_data/remote_manifest.txt", MOVEFILE_REPLACE_EXISTING);

    std::lock_guard<std::mutex> lk(g_RemoteMutex);
    g_Remote = ri;
    if (CompareVersions(ri.version, APP_VERSION_STR) > 0 && IsHttpUrl(ri.installerUrl)) {
        g_UpdateCheck = UpdateCheck::Available;
        if (manual || g_NotifiedVersion != ri.version) {
            g_NotifiedVersion = ri.version;
            g_UpdateModalRequest = true;
        }
    } else g_UpdateCheck = UpdateCheck::Current;
}

static void RemoteConfigWorker() {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    std::error_code ec;
    std::filesystem::create_directories("memes_data", ec);
    CheckManifestOnce();
    CoUninitialize();
    g_RemoteChecking = false;
}

static void StartRemoteCheck() {
    if (g_RemoteChecking.exchange(true)) return;
    g_LastRemoteCheck = GetTickCount64();
    std::thread(RemoteConfigWorker).detach();
}

static void SetUpdateStatus(const std::string& status) {
    std::lock_guard<std::mutex> lock(g_UpdateStatusMutex);
    g_UpdateStatus = status;
}

static bool IsTrustedUpdateUrl(const std::string& url) {
    const std::string prefix = "https://sephoang93-app-hub.anhqwe.chatgpt.site/uploads/";
    if (url.rfind(prefix, 0) != 0 || url.find("..") != std::string::npos) return false;
    const size_t query = url.find_first_of("?#");
    const std::string path = url.substr(0, query);
    return path.size() >= 4 && path.substr(path.size() - 4) == ".exe";
}

static void StartUpdateDownload(HWND hwnd) {
    if (g_UpdateDownloading.exchange(true)) return;

    RemoteInfo info;
    {
        std::lock_guard<std::mutex> lock(g_RemoteMutex);
        info = g_Remote;
    }
    if (!IsTrustedUpdateUrl(info.installerUrl)) {
        SetUpdateStatus("Địa chỉ bộ cập nhật không hợp lệ.");
        g_UpdateDownloading = false;
        return;
    }

    SetUpdateStatus("Đang tải bộ cập nhật…");
    std::thread([hwnd, url = info.installerUrl, expected = info.sha256]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::error_code ec;
        const auto updateDir = std::filesystem::temp_directory_path(ec);
        GUID id{};
        wchar_t unique[40]{};
        bool ready = !ec && SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, unique, 40);
        const auto installer = updateDir / (std::wstring(L"Mic93-") + unique + L".exe");
        bool downloaded = ready && DownloadReleaseFile(url, installer, 256u * 1024u * 1024u,
            [](DWORD done, DWORD total) {
                SetUpdateStatus(total ? "Đang tải " + std::to_string(100ull * done / total) + "%"
                    : "Đã tải " + std::to_string(done / 1024) + " KB");
            });
        bool validInstaller = false;
        if (downloaded && MatchesReleaseHash(installer, expected)) {
            std::ifstream file(installer, std::ios::binary);
            char signature[2] = {};
            file.read(signature, sizeof(signature));
            const auto fileSize = std::filesystem::file_size(installer, ec);
            validInstaller = file.gcount() == 2 && signature[0] == 'M' && signature[1] == 'Z'
                && !ec && fileSize > 1024 * 1024;
        }

        if (!validInstaller) {
            if (ready) DeleteFileW(installer.c_str());
            SetUpdateStatus("Không tải được bộ cài hợp lệ. Bấm Cập nhật ngay để thử lại.");
            g_UpdateDownloading = false;
            CoUninitialize();
            return;
        }

        SHELLEXECUTEINFOW executeInfo = { sizeof(executeInfo) };
        executeInfo.fMask = SEE_MASK_NOCLOSEPROCESS;
        executeInfo.hwnd = hwnd;
        executeInfo.lpVerb = L"open";
        executeInfo.lpFile = installer.c_str();
        wchar_t executable[MAX_PATH]{};
        GetModuleFileNameW(nullptr, executable, MAX_PATH);
        const auto installedDir = std::filesystem::path(executable).parent_path();
        std::wstring installArgs = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS";
        if (std::filesystem::exists(installedDir / L"unins000.exe", ec))
            installArgs += L" /DIR=\"" + installedDir.wstring() + L"\"";
        executeInfo.lpParameters = installArgs.c_str();
        executeInfo.lpDirectory = updateDir.c_str();
        executeInfo.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&executeInfo)) {
            if (executeInfo.hProcess) CloseHandle(executeInfo.hProcess);
            SetUpdateStatus("Đang cài bản mới. Mic93 sẽ tự mở lại.");
            PostMessageW(hwnd, WM_COMMAND, ID_TRAY_EXIT, 0);
        } else {
            SetUpdateStatus("Bộ cài chưa được mở. Bạn có thể bấm cập nhật để thử lại.");
            DeleteFileW(installer.c_str());
        }
        g_UpdateDownloading = false;
        CoUninitialize();
    }).detach();
}

static void DrawUpdateModal(HWND hwnd) {
    if (g_ShowUpdateModal && !ImGui::IsPopupOpen("UpdateAvailableModal")) ImGui::OpenPopup("UpdateAvailableModal");

    const float winW = 600.0f, winH = 340.0f;
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(winW, winH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28, 22));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.050f, 0.062f, 0.105f, 0.99f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.30f, 0.38f, 1.0f, 0.45f));

    if (ImGui::BeginPopupModal("UpdateAvailableModal", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (!g_ShowUpdateModal) {
            ImGui::CloseCurrentPopup();
        }
        else {
            const float time = (float)ImGui::GetTime();
            RemoteInfo ri;
            {
                std::lock_guard<std::mutex> lk(g_RemoteMutex);
                ri = g_Remote;
            }

            ImGui::SetCursorPos(ImVec2(28, 22));
            ImGui::PushFont(g_FontDonate ? g_FontDonate : g_FontMainBold);
            ImGui::TextColored(ImVec4(0.40f, 0.70f, 1.0f, 1.0f), "Có bản cập nhật mới!");
            ImGui::PopFont();

            if (!ri.notes.empty()) {
                ImGui::SetCursorPos(ImVec2(28, 104));
                ImGui::TextDisabled("Có gì mới:");
                ImGui::SetCursorPosX(28);
                ImGui::BeginChild("##updNotes", ImVec2(winW - 56, 108), false);
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(ri.notes.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndChild();
            }

            {
                std::string updateStatus;
                {
                    std::lock_guard<std::mutex> lock(g_UpdateStatusMutex);
                    updateStatus = g_UpdateStatus;
                }
                if (!updateStatus.empty()) {
                    ImGui::SetCursorPos(ImVec2(28, winH - 22.0f - 38.0f - 28.0f));
                    ImGui::PushTextWrapPos(winW - 28.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.35f, 1.0f), "%s", updateStatus.c_str());
                    ImGui::PopTextWrapPos();
                }
                ImGui::SetCursorPos(ImVec2(28, winH - 22.0f - 38.0f));
                const ImU32 white = IM_COL32(255, 255, 255, 255);
                if (DrawKeyStyleButton("##updNow", "Cập nhật ngay", ImVec2(170, 38), IM_COL32(70, 88, 245, 255), IM_COL32(92, 110, 255, 255), white, true, time, 16.0f, 9.0f)) {
                    StartUpdateDownload(hwnd);
                }
                ImGui::SameLine(0, 8);
                if (DrawKeyStyleButton("##updLater", "Để sau", ImVec2(100, 38), IM_COL32(46, 61, 97, 255), IM_COL32(71, 92, 140, 255), white, false, time, 16.0f, 9.0f)) {
                    g_ShowUpdateModal = false;
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

struct KeyboardPalette {
    ImU32 key, assigned, hover, pressed, playing, border, accent;
    ImU32 plate, panel, input, track, switchOn;
};

static const KeyboardPalette& KeyboardColors() {
    static constexpr KeyboardPalette simple = {
        IM_COL32(36, 39, 44, 255), IM_COL32(44, 48, 55, 255), IM_COL32(49, 54, 61, 255),
        IM_COL32(57, 64, 73, 255), IM_COL32(43, 56, 69, 255), IM_COL32(52, 56, 64, 255),
        IM_COL32(160, 187, 215, 255), IM_COL32(26, 28, 32, 255), IM_COL32(32, 35, 40, 255),
        IM_COL32(25, 27, 31, 255), IM_COL32(65, 70, 80, 255), IM_COL32(99, 127, 157, 255)
    };
    static constexpr KeyboardPalette normal = {
        IM_COL32(33, 35, 42, 255), IM_COL32(42, 41, 50, 255), IM_COL32(49, 49, 58, 255),
        IM_COL32(65, 44, 50, 255), IM_COL32(57, 37, 41, 255), IM_COL32(52, 55, 66, 255),
        IM_COL32(255, 111, 120, 255), IM_COL32(24, 26, 31, 255), IM_COL32(31, 33, 39, 255),
        IM_COL32(19, 20, 25, 255), IM_COL32(62, 65, 77, 255), IM_COL32(147, 59, 70, 255)
    };
    static constexpr KeyboardPalette colorful = {
        IM_COL32(47, 37, 81, 255), IM_COL32(64, 47, 111, 255), IM_COL32(69, 51, 121, 255),
        IM_COL32(86, 62, 143, 255), IM_COL32(71, 50, 132, 255), IM_COL32(103, 82, 166, 255),
        IM_COL32(193, 164, 255, 255), IM_COL32(58, 25, 99, 255), IM_COL32(34, 28, 67, 255),
        IM_COL32(26, 23, 51, 255), IM_COL32(76, 63, 128, 255), IM_COL32(103, 74, 215, 255)
    };
    switch (g_KeyboardTheme) {
    case KeyboardTheme::Normal: return normal;
    case KeyboardTheme::Colorful: return colorful;
    default: return simple;
    }
}

static bool DrawSwitchCell(const char* id, const char* label, const char* hkText, bool* v,
    ImVec2 pMin, ImVec2 size, float sc, float time, const char* tooltip) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(pMin);
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool active = ImGui::IsItemActive();
    if (clicked) *v = !*v;

    ImVec2 pMax(pMin.x + size.x, pMin.y + size.y);
    if (g_KeyboardTheme != KeyboardTheme::Colorful) {
        const auto& colors = KeyboardColors();
        const float rounding = 8.0f * sc;
        const float inset = 12.0f * sc;
        const ImU32 surface = active ? colors.pressed : hovered ? colors.hover : colors.key;
        const ImU32 edge = ImGui::IsItemFocused() ? colors.accent : colors.border;
        dl->AddRectFilled(pMin, pMax, surface, rounding);
        dl->AddRect(pMin, pMax, edge, rounding);

        const float pillHeight = 19.0f * sc;
        const float pillWidth = 34.0f * sc;
        const float thumbRadius = 6.5f * sc;
        const float pillX = pMax.x - inset - pillWidth;
        const float centerY = pMin.y + size.y * 0.5f;
        const float pillRadius = pillHeight * 0.5f;
        const ImU32 pillColor = *v ? colors.switchOn : colors.track;
        const ImU32 thumbColor = *v ? IM_COL32(231, 239, 248, 255) : IM_COL32(169, 174, 184, 255);
        dl->AddRectFilled(ImVec2(pillX, centerY - pillRadius),
            ImVec2(pillX + pillWidth, centerY + pillRadius), pillColor, pillRadius);
        const float thumbX = *v ? pillX + pillWidth - pillRadius : pillX + pillRadius;
        dl->AddCircleFilled(ImVec2(thumbX, centerY), thumbRadius, thumbColor);

        const float textX = pMin.x + inset;
        const float textWidth = pillX - textX - 6.0f * sc;
        float fontSize = 15.0f * sc;
        const ImVec2 labelSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
        if (labelSize.x > textWidth) fontSize *= textWidth / labelSize.x;
        dl->AddText(g_FontKey, fontSize, ImVec2(textX, centerY - fontSize * 0.5f),
            IM_COL32(242, 243, 245, 255), label);

        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (tooltip && hkText && hkText[0]) ImGui::SetTooltip("%s\n%s", tooltip, hkText);
            else if (tooltip) ImGui::SetTooltip("%s", tooltip);
            else if (hkText && hkText[0]) ImGui::SetTooltip("%s", hkText);
        }
        return clicked;
    }

    ImVec2 dMin = pMin, dMax = pMax;
    if (active) { dMin.y += 2.0f; dMax.y += 2.0f; }

    dl->AddRectFilled(ImVec2(pMin.x, pMin.y + 3.0f), ImVec2(pMax.x, pMax.y + 4.0f), IM_COL32(0, 0, 0, 110), g_Theme.cornerRadius);
    if (*v || hovered) {
        ImVec4 g = ComputeRGBGlow(pMin.x, pMin.y, time);
        dl->AddRect(ImVec2(dMin.x - 2.0f, dMin.y - 2.0f), ImVec2(dMax.x + 2.0f, dMax.y + 2.0f),
            ImColor(g.x, g.y, g.z, *v ? (active ? 0.95f : 0.8f) : 0.5f), g_Theme.cornerRadius + 2.0f, 0, 2.5f);
    }
    dl->AddRectFilled(dMin, dMax, ImColor(hovered ? g_Theme.keycapSurface : g_Theme.keycapBase), g_Theme.cornerRadius);
    dl->AddRect(dMin, dMax, IM_COL32(255, 255, 255, 20), g_Theme.cornerRadius, 0, 1.2f);
    dl->AddLine(ImVec2(dMin.x + 6.0f, dMin.y + 2.0f), ImVec2(dMax.x - 6.0f, dMin.y + 2.0f), IM_COL32(255, 255, 255, 35), 1.5f);

    float lf = std::max(14.0f, 17.0f * sc);
    ImVec2 ls = g_FontKey->CalcTextSizeA(lf, FLT_MAX, 0.0f, label);
    const float availW = size.x - 10.0f;
    if (ls.x > availW) { lf *= availW / ls.x; ls = g_FontKey->CalcTextSizeA(lf, FLT_MAX, 0.0f, label); }

    const float gapY = 3.0f;
    const float pillH = std::clamp(size.y - ls.y - gapY - 12.0f, 18.0f, 34.0f);
    const float pillW = pillH * 2.1f;
    const float rad = pillH * 0.5f;
    const float total = ls.y + gapY + pillH;
    const float y0 = dMin.y + (size.y - total) * 0.5f;
    const float cx = (dMin.x + dMax.x) * 0.5f;

    dl->AddText(g_FontKey, lf, ImVec2(cx - ls.x * 0.5f, y0), *v ? IM_COL32(125, 220, 255, 255) : IM_COL32(240, 244, 255, 255), label);

    ImVec2 pp(cx - pillW * 0.5f, y0 + ls.y + gapY);
    ImU32 pillCol = *v ? (hovered ? IM_COL32(95, 112, 255, 255) : IM_COL32(78, 96, 255, 255))
        : (hovered ? IM_COL32(48, 56, 80, 255) : IM_COL32(34, 40, 58, 255));
    dl->AddRectFilled(pp, ImVec2(pp.x + pillW, pp.y + pillH), pillCol, rad);
    dl->AddRect(pp, ImVec2(pp.x + pillW, pp.y + pillH), IM_COL32(255, 255, 255, 60), rad, 0, 1.3f);
    float kx = pp.x + rad + (*v ? 1.0f : 0.0f) * (pillW - rad * 2.0f);
    dl->AddCircleFilled(ImVec2(kx, pp.y + rad), rad - 3.0f, IM_COL32(255, 255, 255, 255));

    if (hkText && hkText[0]) {
        float sf = std::max(12.0f, 13.5f * sc);
        ImVec2 hs = g_FontKeySub->CalcTextSizeA(sf, FLT_MAX, 0.0f, hkText);
        if (hs.x > size.x) { sf *= size.x / hs.x; hs = g_FontKeySub->CalcTextSizeA(sf, FLT_MAX, 0.0f, hkText); }
        dl->AddText(g_FontKeySub, sf, ImVec2(cx - hs.x * 0.5f, pMax.y + 9.0f), IM_COL32(165, 198, 235, 235), hkText);
    }

    if (tooltip && hovered) ImGui::SetTooltip("%s", tooltip);
    return clicked;
}

// ===== SỬA: Segmented control cho chế độ RAM (thay combo cũ) =====
static void DrawRamModeSegmented(const char* id, float width) {
    if (!gEngine) return;
    const bool saver = gEngine->getRamSaver();
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = 32.0f;
    const float halfW = width * 0.5f;
    const float rad = 8.0f;

    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), IM_COL32(20, 26, 40, 255), rad);
    dl->AddRect(p, ImVec2(p.x + width, p.y + h), IM_COL32(255, 255, 255, 22), rad);

    float px = saver ? p.x + halfW : p.x;
    ImU32 pillCol = saver ? IM_COL32(70, 140, 90, 255) : IM_COL32(70, 88, 245, 255);
    dl->AddRectFilled(ImVec2(px + 3, p.y + 3), ImVec2(px + halfW - 3, p.y + h - 3), pillCol, rad - 3.0f);

    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("##normal", ImVec2(halfW, h));
    bool hovNormal = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked() && saver) gEngine->setRamSaver(false);

    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton("##saver", ImVec2(halfW, h));
    bool hovSaver = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked() && !saver) gEngine->setRamSaver(true);

    const bool english = UiIsEnglish();
    const char* t1 = english ? "Normal" : "Bình thường";
    const char* t2 = english ? "Memory saver" : "Tiết kiệm";
    ImFont* f = g_FontKeySub ? g_FontKeySub : ImGui::GetFont();
    float fs = 13.5f;
    ImVec2 s1 = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, t1);
    ImVec2 s2 = f->CalcTextSizeA(fs, FLT_MAX, 0.0f, t2);
    dl->AddText(f, fs, ImVec2(p.x + (halfW - s1.x) * 0.5f, p.y + (h - s1.y) * 0.5f),
        saver ? IM_COL32(160, 175, 200, 220) : IM_COL32(255, 255, 255, 255), t1);
    dl->AddText(f, fs, ImVec2(p.x + halfW + (halfW - s2.x) * 0.5f, p.y + (h - s2.y) * 0.5f),
        saver ? IM_COL32(255, 255, 255, 255) : IM_COL32(160, 175, 200, 220), t2);

    if (hovNormal || hovSaver) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (hovNormal) ImGui::SetTooltip("%s", english ? "Preload tracks for immediate playback." : "Nạp sẵn nhạc để phát ngay.");
    if (hovSaver) ImGui::SetTooltip("%s", english ? "Load the rest of long tracks during playback." : "Nạp phần còn lại của bài dài khi đang phát.");

    ImGui::PopID();
}

static void DrawLanguageSelector(const char* id, float width = 88.0f) {
    if (!gEngine) return;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
    const bool english = UiIsEnglish();
    auto drawOption = [&](const char* label, bool active, const char* language) {
        ImGui::PushStyleColor(ImGuiCol_Button, active ? IM_COL32(70, 88, 245, 255) : IM_COL32(28, 35, 52, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? IM_COL32(88, 106, 255, 255) : IM_COL32(48, 58, 82, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(92, 112, 255, 255));
        const bool clicked = ImGui::Button(label, ImVec2(width * 0.5f, 32.0f));
        ImGui::PopStyleColor(3);
        if (clicked && english != (std::strcmp(language, "EN") == 0)) gEngine->setLanguage(language);
        return clicked;
    };
    drawOption("VN", !english, "VI");
    ImGui::SameLine(0, 3.0f);
    drawOption("EN", english, "EN");
    ImGui::PopStyleVar();
    ImGui::PopID();
}

#include "ui/ModernUI.h"
#include "ui/Language.h"
#include "ui/DonatePanel.inl"
#include "ui/DJConsole.inl"
static void DrawKeyboardKeyFace(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 background, ImU32 border) {
    draw->AddRectFilled(min, max, background, g_Theme.cornerRadius);
    draw->AddRect(min, max, border, g_Theme.cornerRadius, 0, 1.2f);
    draw->AddLine(ImVec2(min.x + 6, min.y + 2), ImVec2(max.x - 6, min.y + 2), IM_COL32(255,255,255,35), 1.5f);
}

static constexpr ImU32 kMatteKeyboardText = IM_COL32(242, 243, 245, 255);
static constexpr ImU32 kMatteKeyboardMuted = IM_COL32(184, 189, 198, 255);

static void DrawMatteKey(ImDrawList* draw, ImVec2 min, ImVec2 max, float scale,
    bool hovered = false, bool pressed = false, bool assigned = false, bool selected = false, bool playing = false) {
    const auto& colors = KeyboardColors();
    ImU32 fill = assigned ? colors.assigned : colors.key;
    if (pressed) fill = colors.pressed;
    else if (hovered) fill = colors.hover;
    else if (playing) fill = colors.playing;
    const ImU32 border = selected || playing ? colors.accent : colors.border;
    const float radius = 8.0f * scale;
    draw->AddRectFilled(min, max, fill, radius);
    draw->AddRect(min, max, border, radius);
    if (playing) {
        draw->AddCircleFilled(ImVec2(max.x - 10.0f * scale, min.y + 10.0f * scale),
            2.7f * scale, colors.accent);
    }
}

static const char* KeyboardThemeName(KeyboardTheme theme) {
    const bool english = UiIsEnglish();
    switch (theme) {
    case KeyboardTheme::Normal: return english ? "Normal" : "Bình thường";
    case KeyboardTheme::Colorful: return english ? "Colorful" : "Màu mè";
    default: return english ? "Simple" : "Đơn giản";
    }
}

static void DrawKeyboardThemeButton(ImDrawList* draw, ImVec2 min, ImVec2 max, float scale) {
    ImGui::SetCursorScreenPos(min);
    if (ImGui::InvisibleButton("##keyboardTheme", ImVec2(max.x - min.x, max.y - min.y), ImGuiButtonFlags_EnableNav))
        ImGui::OpenPopup("##keyboardThemeMenu");
    const bool hovered = ImGui::IsItemHovered();
    DrawMatteKey(draw, min, max, scale, hovered, ImGui::IsItemActive(), false, ImGui::IsItemFocused());
    const float x = min.x + 13.0f * scale;
    draw->AddText(g_FontKey, 16.0f * scale, ImVec2(x, min.y + 9.0f * scale),
        kMatteKeyboardText, UiIsEnglish() ? "Change theme" : "Đổi giao diện");
    draw->AddText(g_FontKeySub, 13.0f * scale, ImVec2(x, min.y + 32.0f * scale),
        kMatteKeyboardMuted, KeyboardThemeName(g_KeyboardTheme));

    const float arrowX = max.x - 20.0f * scale;
    const float arrowY = (min.y + max.y) * .5f;
    draw->AddLine(ImVec2(arrowX - 5.0f * scale, arrowY - 2.0f * scale),
        ImVec2(arrowX, arrowY + 3.0f * scale), kMatteKeyboardMuted);
    draw->AddLine(ImVec2(arrowX, arrowY + 3.0f * scale),
        ImVec2(arrowX + 5.0f * scale, arrowY - 2.0f * scale), kMatteKeyboardMuted);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    if (ImGui::BeginPopup("##keyboardThemeMenu")) {
        constexpr KeyboardTheme choices[] = {KeyboardTheme::Simple, KeyboardTheme::Normal, KeyboardTheme::Colorful};
        for (const auto theme : choices) {
            if (ImGui::Selectable(KeyboardThemeName(theme), g_KeyboardTheme == theme))
                SetKeyboardTheme(theme);
        }
        ImGui::EndPopup();
    }
}

static void DrawMatteSoundName(ImDrawList* draw, ImVec2 min, ImVec2 max, float scale, const std::string& name) {
    const float fontSize = 13.0f * scale;
    const float textWidth = max.x - min.x - 10.0f * scale;
    size_t maxChars = 16;
    std::string shown = Utf8Truncate(name, maxChars);
    ImVec2 size = g_FontKeySub->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, shown.c_str());
    while (size.x > textWidth && maxChars > 1) {
        shown = Utf8Truncate(name, --maxChars);
        size = g_FontKeySub->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, shown.c_str());
    }
    if (size.x <= textWidth) {
        draw->AddText(g_FontKeySub, fontSize,
            ImVec2((min.x + max.x - size.x) * 0.5f, max.y - size.y - 6.0f * scale),
            kMatteKeyboardMuted, shown.c_str());
    }
}

static bool DrawMatteSlider(ImDrawList* draw, const char* id, float& value, float minValue, float maxValue,
    const char* format, float width, float height, float scale) {
    const float thumbRadius = 5.0f * scale;
    const ImU32 transparent = IM_COL32(0, 0, 0, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, std::max(0.0f, (height - ImGui::GetFontSize()) * .5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, thumbRadius * 2.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, transparent);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, transparent);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, transparent);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, transparent);
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, transparent);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, transparent);
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::SliderFloat(id, &value, minValue, maxValue, format,
        ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    const bool hot = ImGui::IsItemActive() || ImGui::IsItemHovered();
    const ImVec2 boxMin = ImGui::GetItemRectMin();
    const ImVec2 boxMax = ImGui::GetItemRectMax();
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar(3);

    const float y = (boxMin.y + boxMax.y) * .5f;
    const float left = boxMin.x + thumbRadius + 2.0f;
    const float right = std::max(left, boxMax.x - thumbRadius - 2.0f);
    const float fraction = maxValue > minValue ? std::clamp((value - minValue) / (maxValue - minValue), 0.0f, 1.0f) : 0.0f;
    const float thumbX = left + (right - left) * fraction;
    const float radius = 2.0f * scale;
    const auto& colors = KeyboardColors();
    const ImU32 accent = ImGui::GetColorU32(hot ? IM_COL32(216, 231, 247, 255) : colors.accent);
    draw->AddRectFilled(ImVec2(left, y - radius), ImVec2(right, y + radius),
        ImGui::GetColorU32(colors.track), radius);
    if (fraction > 0.0f)
        draw->AddRectFilled(ImVec2(left, y - radius), ImVec2(thumbX, y + radius), accent, radius);
    draw->AddCircleFilled(ImVec2(thumbX, y), thumbRadius, accent);
    return changed;
}
#include "ui/PianoPanel.inl"
#include "ui/InfoPanel.inl"
#include "ui/LinkLibraryPanel.inl"

static bool IsAppElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD bytes = 0;
    const bool elevated = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes)
        && elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

static void RestartForElevatedGame(HWND hwnd) {
    wchar_t executable[MAX_PATH]{};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (g_hSingleInstance) {
        CloseHandle(g_hSingleInstance);
        g_hSingleInstance = nullptr;
    }
    const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd, L"runas", executable, nullptr,
        std::filesystem::path(executable).parent_path().c_str(), SW_SHOWNORMAL));
    if (result > 32) {
        g_ForceExit = true;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    } else {
        g_hSingleInstance = CreateMutexW(nullptr, FALSE, L"Local\\Mic93_SingleInstance");
        MessageBoxW(hwnd, L"Chưa mở lại Mic93. Bạn có thể thử lại khi cần.", L"Mic93", MB_OK | MB_ICONINFORMATION);
    }
}

static void ApplyDjMix() {
    gEngine->setDjGain(g_DjTracks[0], g_DjGains[0] * std::min(1.0f, 2.0f * (1.0f - g_DjMix)));
    gEngine->setDjGain(g_DjTracks[1], g_DjGains[1] * std::min(1.0f, 2.0f * g_DjMix));
}

static void SelectDjTrack(int deck, int slot) {
    if (g_DjTracks[deck] == slot) return;
    if (g_DjTracks[1 - deck] == slot) {
        std::swap(g_DjTracks[0], g_DjTracks[1]);
    } else {
        gEngine->stopSound(g_DjTracks[deck]);
        gEngine->setDjGain(g_DjTracks[deck], 1.0f);
        g_DjTracks[deck] = slot;
    }
    ApplyDjMix();
}

static void ToggleSoundboardTrack(int slot, int deck = -1) {
    const bool dj = g_ShowDjStudio && StudioAccountConnected();
    const bool preserveTransitionAudio = !dj && GetTickCount64() < g_ModeSwitchAudioGraceUntil;
    if (preserveTransitionAudio && gEngine->getSlot(slot).state == MemeState::PLAYING) return;
    if (dj) {
        const int targetDeck = deck < 0 ? g_DjControlDeck : deck;
        const int otherDeck = 1 - targetDeck;
        if (deck < 0 && g_DjTracks[otherDeck] == slot && g_DjTracks[targetDeck] != slot) {
            // A soundboard key is routed to the deck currently selected by Enter.
            // When that key's track belongs to the other deck, transfer it cleanly
            // so the previous target-deck audio is not left playing on the other side.
            gEngine->stopSound(g_DjTracks[targetDeck]);
            gEngine->stopSound(slot);
            std::swap(g_DjTracks[targetDeck], g_DjTracks[otherDeck]);
            ApplyDjMix();
            gEngine->setAutoCut(false);
            gEngine->playSound(slot);
            return;
        }
        SelectDjTrack(targetDeck, slot);
        gEngine->setAutoCut(false);
    }
    else if (preserveTransitionAudio) gEngine->setAutoCut(false);
    gEngine->toggleSound(slot, dj && g_DjStopEffectEnabled);
    if (preserveTransitionAudio) gEngine->setAutoCut(g_AutoMode);
}

static void ToggleDjDeckPlayback(int deck, const DjSnapshot& snapshot) {
    if (!snapshot.valid) return;
    const int slot = g_DjTracks[deck];
    if (snapshot.playing) gEngine->pauseDj(slot, g_DjStopEffectEnabled);
    else if (snapshot.paused) gEngine->resumeDj(slot);
    else ToggleSoundboardTrack(slot, deck);
}

static void ToggleStopPlayback() {
    if (!gEngine) return;
    gEngine->stopAllSounds();
}

static void RewindCurrentTrack() {
    if (!gEngine) return;
    const int slot = g_ShowDjStudio ? g_DjTracks[g_DjControlDeck] : gEngine->latestPlayingSlot();
    if (slot >= 0) gEngine->seekDjRelative(slot, -static_cast<float>(g_DjBackSeconds));
}

static bool g_DjNumOneHeld = false;
static bool g_DjNumTwoHeld = false;
static ULONGLONG g_DjLastNumOne = 0;
static ULONGLONG g_DjLastClickOne = 0;

static void ClearDjNumpadInput() {
    g_DjNumOneHeld = false;
    g_DjNumTwoHeld = false;
    g_DjLastNumOne = g_DjLastClickOne = 0;
}

static constexpr const char* kDjBackSecondsPath = "memes_data/dj_seek_seconds.txt";
static constexpr const char* kDjPlaybackEffectsPath = "memes_data/dj_playback_effects.txt";
static constexpr int kDjBackSecondsMax = 600;

static void SaveDjPlaybackEffects() {
    std::error_code ec;
    std::filesystem::create_directories("memes_data", ec);
    std::ofstream settings(kDjPlaybackEffectsPath, std::ios::trunc);
    settings << (g_DjStopEffectEnabled ? 1 : 0) << ' '
        << (g_DjRewindEffectEnabled ? 1 : 0) << '\n';
}

static void LoadDjPlaybackEffects() {
    std::ifstream settings(kDjPlaybackEffectsPath);
    int stopEffect = 1, rewindEffect = 1;
    if (settings >> stopEffect >> rewindEffect) {
        g_DjStopEffectEnabled = stopEffect != 0;
        g_DjRewindEffectEnabled = rewindEffect != 0;
    }
}

static void LoadDjBackSeconds() {
    std::ifstream settings(kDjBackSecondsPath);
    int seconds = 0;
    if (settings >> seconds) g_DjBackSeconds = std::clamp(seconds, 1, kDjBackSecondsMax);
}

static void DrawDjBackSecondsMenu() {
    if (!ImGui::BeginPopupContextItem("##djBackSeconds")) return;
    const bool english = UiIsEnglish();
    static int seconds = 0;
    const bool opening = ImGui::IsWindowAppearing();
    if (opening) seconds = g_DjBackSeconds;
    ImGui::TextUnformatted(english ? "Rewind interval (seconds)" : "Số giây tua lùi");
    ImGui::SetNextItemWidth(160.0f);
    if (opening) ImGui::SetKeyboardFocusHere();
    const bool submitted = ImGui::InputInt("##seconds", &seconds, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::Button(english ? "Apply" : "Áp dụng") || submitted) {
        g_DjBackSeconds = std::clamp(seconds, 1, kDjBackSecondsMax);
        std::error_code ec;
        std::filesystem::create_directories("memes_data", ec);
        std::ofstream settings(kDjBackSecondsPath);
        settings << g_DjBackSeconds << '\n';
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

static void AdjustDjNumpadFx(UINT vk) {
    const int slot = g_DjTracks[g_DjControlDeck];
    if (gEngine->getSlot(slot).state == MemeState::EMPTY) return;
    auto levels = gEngine->getSoundEffects(slot);
    const int fx = kFxOrder[g_DjSelectedFx[g_DjControlDeck]];
    const float current = levels[fx];
    constexpr float step = 0.1f;
    const float next = vk == VK_ADD ? std::min(3.0f, current + step)
        : (current <= step + 0.0001f ? 0.0f : current - step);
    if (std::abs(next - current) < 0.0001f) return;
    levels[fx] = next;
    gEngine->setSoundEffects(slot, levels);
}

static void SelectDjFxDigit(int digit, bool fromMouse) {
    const ULONGLONG now = GetTickCount64();
    ULONGLONG& lastOne = fromMouse ? g_DjLastClickOne : g_DjLastNumOne;
    const bool followsOne = lastOne != 0 && now - lastOne <= (fromMouse ? 550 : 350);
    int number = digit == 0 ? 10 : digit;
    if (digit == 1 && followsOne) number = 11;
    if ((digit == 2 && (fromMouse ? followsOne : g_DjNumOneHeld)) ||
        (digit == 1 && !fromMouse && g_DjNumTwoHeld)) number = 12;
    lastOne = digit == 1 && number == 1 ? now : 0;
    g_DjSelectedFx[g_DjControlDeck] = number - 1;
}

static void TriggerDjNumpadKey(UINT vk, bool fromMouse) {
    if (vk == VK_NUMLOCK) {
        g_DjNumpadEnabled = !g_DjNumpadEnabled;
        ClearDjNumpadInput();
        return;
    }
    if (!g_DjNumpadEnabled) return;
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        SelectDjFxDigit(static_cast<int>(vk - VK_NUMPAD0), fromMouse);
        return;
    }
    g_DjLastNumOne = g_DjLastClickOne = 0;
    switch (vk) {
    case BackgroundKeyboard::KeypadEnter: g_DjControlDeck = 1 - g_DjControlDeck; break;
    case VK_ADD:
    case VK_SUBTRACT: AdjustDjNumpadFx(vk); break;
    }
}

static bool HandleDjNumpadKey(UINT vk, bool down, bool repeat) {
    if (!down && vk < 256) g_HeldControlNextRepeat[vk] = 0;
    if (vk == VK_NUMPAD1 && !down) g_DjNumOneHeld = false;
    if (vk == VK_NUMPAD2 && !down) g_DjNumTwoHeld = false;
    const bool isDjPadKey = (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) || vk == VK_NUMLOCK ||
        vk == VK_DIVIDE || vk == VK_MULTIPLY ||
        vk == VK_SUBTRACT || vk == VK_ADD ||
        vk == VK_DECIMAL || vk == BackgroundKeyboard::KeypadEnter;
    if (!g_ShowDjStudio || !isDjPadKey) return false;
    // With FX controls off, let the assigned Soundboard keys handle the keypad again.
    if (!g_DjNumpadEnabled && vk != VK_NUMLOCK && vk != BackgroundKeyboard::KeypadEnter) return false;
    if (down && !repeat) {
        TriggerDjNumpadKey(vk, false);
        if ((vk == VK_ADD || vk == VK_SUBTRACT) && g_DjNumpadEnabled)
            g_HeldControlNextRepeat[vk] = GetTickCount64() + 350;
        if (vk == VK_NUMPAD1 && g_DjNumpadEnabled) g_DjNumOneHeld = true;
        if (vk == VK_NUMPAD2 && g_DjNumpadEnabled) g_DjNumTwoHeld = true;
    }
    return true;
}

static void DrawDjNumpadKey(UINT vk, const char* label, ImVec2 pos, ImVec2 size, float scale) {
    const bool isToggle = vk == VK_NUMLOCK;
    const bool isDigit = vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9;
    const bool enabled = g_DjNumpadEnabled;
    const bool english = UiIsEnglish();
    const char* caption = "";
    const char* tooltip = nullptr;
    char numberCaption[16];
    if (isDigit) {
        const int digit = static_cast<int>(vk - VK_NUMPAD0);
        std::snprintf(numberCaption, sizeof(numberCaption), "FX %d", digit == 0 ? 10 : digit);
        caption = numberCaption;
        if (digit == 1) tooltip = english ? "Double-tap 1 for FX 11. Hold 1 and press 2 for FX 12."
            : "Bấm 1 hai lần để chọn FX 11. Giữ 1 rồi bấm 2 để chọn FX 12.";
        if (digit == 2) tooltip = english ? "Hold 1 and press 2 for FX 12." : "Giữ 1 rồi bấm 2 để chọn FX 12.";
    } else {
        switch (vk) {
        case VK_NUMLOCK:
            tooltip = english ? "Switch between DJ controls and Soundboard keys"
                : "Đổi giữa điều khiển DJ và các phím phát nhạc";
            break;
        case VK_SUBTRACT: caption = "-10%"; break;
        case VK_ADD: caption = "+10%"; break;
        case BackgroundKeyboard::KeypadEnter:
            caption = g_DjControlDeck == 0 ? "Deck A" : "Deck B";
            tooltip = english ? "Switch controlled deck" : "Đổi deck đang điều khiển";
            break;
        }
    }
    ImGui::PushID(static_cast<int>(vk));
    ImGui::SetCursorScreenPos(pos);
    const bool interactive = isToggle || (enabled && vk != VK_DECIMAL);
    ImGui::BeginDisabled(!interactive);
    if (ImGui::InvisibleButton("##djPad", size)) TriggerDjNumpadKey(vk, true);
    const bool hovered = ImGui::IsItemHovered();
    const bool pressed = ImGui::IsItemActive();
    if (hovered && tooltip) ImGui::SetTooltip("%s", tooltip);
    ImGui::EndDisabled();
    ImGui::PopID();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    const int selected = g_DjSelectedFx[g_DjControlDeck] + 1;
    const int digit = isDigit ? static_cast<int>(vk - VK_NUMPAD0) : -1;
    const bool selectedDigit = enabled && (selected == (digit == 0 ? 10 : digit) ||
        (selected == 11 && digit == 1) || (selected == 12 && (digit == 1 || digit == 2)));
    DrawMatteKey(draw, pos, end, scale, hovered, pressed, false, selectedDigit);
    ImU32 captionColor = !interactive ? IM_COL32(114, 122, 136, 255) : kMatteKeyboardMuted;
    if (isToggle) {
        const bool on = g_DjNumpadEnabled;
        const ImU32 fill = on ? IM_COL32(28, 91, 64, 255) : IM_COL32(106, 42, 52, 255);
        captionColor = on ? IM_COL32(149, 238, 189, 255) : IM_COL32(255, 168, 174, 255);
        draw->AddRectFilled(pos, end, fill, 8.0f * scale);
        draw->AddRect(pos, end, captionColor, 8.0f * scale);
        caption = on ? "DJ" : (english ? "Music" : "Nhạc");
    }
    if (vk == BackgroundKeyboard::KeypadEnter) caption = g_DjControlDeck == 0 ? "Deck A" : "Deck B";
    const auto centeredText = [&](ImFont* font, float height, float centerY, ImU32 color, const char* value) {
        const ImVec2 text = font->CalcTextSizeA(height, FLT_MAX, 0.0f, value);
        draw->AddText(font, height, ImVec2(pos.x + (size.x - text.x) * .5f, centerY - text.y * .5f), color, value);
    };
    const float centerY = pos.y + size.y * .5f;
    const bool hasCaption = caption[0] != '\0';
    centeredText(g_FontKey, 17.0f * scale, centerY - (hasCaption ? 9.0f * scale : 0.0f),
        interactive ? kMatteKeyboardText : captionColor, label);
    if (hasCaption) centeredText(g_FontKeySub, 13.0f * scale, centerY + 11.0f * scale, captionColor, caption);
}

static void DrawMixerWaveform(float mixedPeak, float height) {
    constexpr int barCount = 40;
    constexpr double sampleInterval = 0.024;
    static std::array<float, barCount / 2> history{};
    static double nextSample = 0.0;
    static float recentPeak = 0.0f;
    const double now = ImGui::GetTime();
    if (now > nextSample + sampleInterval * history.size()) {
        history.fill(0.0f);
        recentPeak = 0.0f;
        nextSample = now;
    }
    recentPeak = std::max(recentPeak, mixedPeak);
    if (now >= nextSample) {
        std::move_backward(history.begin(), history.end() - 1, history.end());
        // Lift moderate levels without flattening the loudest beats.
        history.front() = 1.0f - std::exp(-3.4f * recentPeak);
        recentPeak = 0.0f;
        nextSample += sampleInterval;
    }

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::Dummy(ImVec2(width, height));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float baseline = pos.y + height - 7.0f;
    draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), IM_COL32(16, 18, 23, 255), 6.0f);
    const char* title = "MIXER";
    const ImVec2 titleSize = ImGui::CalcTextSize(title);
    draw->AddText(ImVec2(pos.x + (width - titleSize.x) * .5f, pos.y + 6.0f),
        IM_COL32(233, 234, 239, 255), title);
    draw->AddLine(ImVec2(pos.x + 7, baseline), ImVec2(pos.x + width - 7, baseline), IM_COL32(106, 128, 146, 75), 1.0f);

    const float barWidth = std::max(2.5f, width / (barCount * 1.7f));
    for (int i = 0; i < barCount; ++i) {
        const float ratio = (i + .5f) / barCount;
        const float distanceFromCenter = std::abs(ratio - .5f) * 2.0f;
        const float envelope = .05f + .95f * std::pow(1.0f - distanceFromCenter, 1.5f);
        const float peak = history[barCount / 2 - 1 - std::min(i, barCount - 1 - i)];
        const float barHeight = 3.5f + peak * envelope * (height - 18.0f);
        const float x = pos.x + ratio * width;
        const ImU32 color = ImColor(.63f - .46f * envelope, .38f + .53f * envelope, .96f - .20f * envelope);
        draw->AddRectFilled(ImVec2(x - barWidth * .5f, baseline - barHeight),
            ImVec2(x + barWidth * .5f, baseline), color, barWidth * .5f);
    }
}

static void RenderDjConsole(float availableHeight) {
    static bool showEffects[2] = {false, false};
    constexpr ImGuiChildFlags cardFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY;
    auto& tracks = g_DjTracks;
    auto& gains = g_DjGains;
    auto& mix = g_DjMix;
    if (!ImGui::BeginChild("##djSection", ImVec2(-4.0f, availableHeight), ImGuiChildFlags_Borders)) {
        ImGui::EndChild();
        return;
    }
    ImGui::PushFont(g_FontMainBold ? g_FontMainBold : ImGui::GetFont());
    const bool english = UiIsEnglish();
    ImGui::TextUnformatted(english ? "DJ Mixer" : "Bàn trộn DJ");
    ImGui::PopFont();
    const int selectedFx = g_DjSelectedFx[g_DjControlDeck];
    const float selectedLevel = gEngine->getSoundEffects(tracks[g_DjControlDeck])[kFxOrder[selectedFx]] * 100.0f;
    ImGui::SameLine(0, 14);
    ImGui::TextDisabled("Deck %c  /  FX %d %s  /  %.0f%%",
        g_DjControlDeck == 0 ? 'A' : 'B', selectedFx + 1, kHotkeyNames[selectedFx], selectedLevel);
    const char* brakeLabel = english ? "Brake effect" : "Hiệu ứng phanh";
    const char* rewindLabel = english ? "Rewind effect" : "Hiệu ứng tua";
    const float optionWidth = ImGui::CalcTextSize(brakeLabel).x + ImGui::CalcTextSize(rewindLabel).x
        + 2.0f * (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x)
        + ImGui::GetStyle().ItemSpacing.x;
    if (ImGui::GetWindowWidth() - optionWidth - 14.0f > ImGui::GetCursorStartPos().x + 380.0f)
        ImGui::SameLine(ImGui::GetWindowWidth() - optionWidth - 14.0f);
    if (ImGui::Checkbox(brakeLabel, &g_DjStopEffectEnabled)) SaveDjPlaybackEffects();
    ImGui::SameLine();
    if (ImGui::Checkbox(rewindLabel, &g_DjRewindEffectEnabled)) SaveDjPlaybackEffects();
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 4));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(9, 5));
    const float width = ImGui::GetContentRegionAvail().x;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const bool stacked = width < 700.0f;
    const float mixerWidth = stacked ? width : std::clamp(width * .21f, 160.0f, 270.0f);
    const float deckWidth = stacked ? width : (width - mixerWidth - 2.0f * spacing) * .5f;
    const float waveHeight = availableHeight < 355.0f ? 62.0f : 82.0f;
    auto applyMix = ApplyDjMix;
    auto deck = [&](int d) {
        ImGui::PushID(d);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, g_Theme.bgCard);
        if (!ImGui::BeginChild("##deck", ImVec2(deckWidth, 0.0f), cardFlags, ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopID();
            return;
        }
        const ImU32 accent = d ? IM_COL32(136,191,253,255) : IM_COL32(255,102,110,255);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(accent), "%s", d ? "Deck B" : "Deck A");
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - 170.0f);
        const auto& selected = gEngine->getSlot(tracks[d]);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##track", selected.state == MemeState::EMPTY ? "Chọn nhạc từ Soundboard" : selected.displayName.c_str())) {
            for (int i=0;i<AudioEngine::MAX_SLOTS;i++) {
                const auto& item = gEngine->getSlot(i);
                if (item.state == MemeState::EMPTY || i == tracks[1-d]) continue;
                ImGui::PushID(i);
                if (ImGui::Selectable(item.displayName.c_str(), tracks[d] == i)) SelectDjTrack(d, i);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        const auto snapshot = gEngine->getDjSnapshot(tracks[d], true);
        const float ww = ImGui::GetContentRegionAvail().x;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        ImVec2 wp = ImGui::GetCursorScreenPos();
        const float waveMid = wp.y + waveHeight * .5f;
        ImGui::InvisibleButton("##wave", ImVec2(ww, waveHeight));
        draw->AddRectFilled(wp, ImVec2(wp.x+ww,wp.y+waveHeight), IM_COL32(16,18,23,255), 6);
        draw->AddLine(ImVec2(wp.x,waveMid), ImVec2(wp.x+ww,waveMid), IM_COL32(85,102,122,65), 1);
        for (int grid=1; grid<8; ++grid) {
            float x=wp.x+ww*grid/8.0f;
            draw->AddLine(ImVec2(x,wp.y+5),ImVec2(x,wp.y+waveHeight-5.0f),IM_COL32(104,120,140,35));
        }
        const auto& peaks = snapshot.waveform;
        const float visibleDuration = snapshot.waveDuration;
        const float windowStart = snapshot.waveStart;
        const float playheadX = visibleDuration > 0
            ? wp.x + std::clamp((snapshot.position - windowStart) / visibleDuration, 0.0f, 1.0f) * ww
            : wp.x;
        const size_t waveBars = peaks.size();
        const float barWidth = std::max(2.5f, ww / (waveBars * 1.85f));
        for (size_t i = 0; i < waveBars; ++i) {
            const float x = wp.x + (static_cast<float>(i) + .5f) * ww / static_cast<float>(waveBars);
            const float h = 2.0f + std::pow(peaks[i], 0.65f) * (waveHeight * .5f - 9.0f);
            const ImU32 color = x <= playheadX ? accent : ((accent & 0x00FFFFFFu) | IM_COL32(0,0,0,150));
            draw->AddRectFilled(ImVec2(x - barWidth * .5f, waveMid - h),
                ImVec2(x + barWidth * .5f, waveMid + h), color, barWidth * .5f);
        }
        draw->AddLine(ImVec2(playheadX,wp.y+2),ImVec2(playheadX,wp.y+waveHeight-2.0f),IM_COL32(255,255,255,245),2);
        static float seekStart[2]{};
        const bool seekPressed = ImGui::IsItemActivated();
        if (seekPressed) seekStart[d] = windowStart;
        if (visibleDuration > 0 && (seekPressed ||
            (ImGui::IsItemActive() && ImGui::GetIO().MouseDelta.x != 0.0f))) {
            const float cursor = std::clamp((ImGui::GetIO().MousePos.x - wp.x) / ww, 0.0f, 1.0f);
            gEngine->seekDj(tracks[d], seekStart[d] + cursor * visibleDuration);
        }
        ImGui::TextDisabled("%02d:%02d  /  %02d:%02d", (int)snapshot.position/60, (int)snapshot.position%60, (int)snapshot.duration/60, (int)snapshot.duration%60);
        if (snapshot.loading) {
            ImGui::SameLine();
            ImGui::TextDisabled("Đang tải...");
        }
        ImVec2 p = ImGui::GetCursorScreenPos();
        const float radius = 14.0f;
        const ImVec2 c(p.x+radius+6,p.y+radius+6);
        if (ImGui::InvisibleButton("##platter", ImVec2(radius*2+12,radius*2+12)))
            gEngine->rewindSound(tracks[d], g_DjRewindEffectEnabled);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Nhấp để tua về đầu");
        draw->AddCircleFilled(c,radius+5,IM_COL32(14,18,25,255),64);
        draw->AddCircleFilled(c,radius,IM_COL32(7,10,15,255),64);
        draw->AddCircle(c,radius,IM_COL32(92,108,124,180),64,2);
        for (float r=radius*.44f;r<radius*.9f;r+=3) draw->AddCircle(c,r,IM_COL32(45,54,64,200),32);
        draw->AddCircle(c,radius*.30f,accent,48,2);
        draw->AddCircleFilled(c,radius*.26f,IM_COL32(21,30,39,255),32);
        draw->AddCircleFilled(c,5,IM_COL32(14,18,25,255),20);
        const float angle=snapshot.playing ? (float)ImGui::GetTime()*2.2f : 0;
        draw->AddLine(ImVec2(c.x+cosf(angle)*radius*.42f,c.y+sinf(angle)*radius*.42f), ImVec2(c.x+cosf(angle)*radius*.75f,c.y+sinf(angle)*radius*.75f),accent,3);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::BeginDisabled(!snapshot.valid);
        const bool inlineTransport = ww >= 310.0f;
        ImGui::PushStyleColor(ImGuiCol_Button, d ? ImVec4(.14f,.20f,.28f,1) : ImVec4(.26f,.14f,.17f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, d ? ImVec4(.23f,.33f,.46f,1) : ImVec4(.41f,.22f,.25f,1));
        if (ImGui::Button(snapshot.playing ? (english ? "Pause" : "Tạm dừng") : (english ? "Play" : "Phát"), ImVec2(0,28))) {
            ToggleDjDeckPlayback(d, snapshot);
        }
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
        if (ImGui::Button(english ? "Restart" : "Về đầu", ImVec2(0,28)))
            gEngine->rewindSound(tracks[d], g_DjRewindEffectEnabled);
        if (inlineTransport) ImGui::SameLine();
        if (ImGui::Button(snapshot.loopEnabled ? (english ? "Disable loop" : "Tắt loop") : "Loop 4 s", ImVec2(0,28))) {
            float start=snapshot.position;
            gEngine->setDjLoop(tracks[d], !snapshot.loopEnabled, start, std::min(snapshot.duration,start+4.0f));
        }
        ImGui::EndDisabled(); ImGui::EndGroup();
        ImGui::Spacing(); ImGui::Separator();
        auto amounts = gEngine->getSoundEffects(tracks[d]);
        const int activeEffects = static_cast<int>(std::count_if(std::begin(amounts), std::end(amounts),
            [](float amount) { return amount > 0.0f; }));
        if (ImGui::Button("FX")) showEffects[d] = !showEffects[d];
        ImGui::SameLine();
        ImGui::TextDisabled(english ? "%d / %d FX on" : "%d / %d FX bật", activeEffects, AudioEngine::FX_COUNT);
        if (!showEffects[d] && ww >= 315.0f) {
            int shown = 0;
            for (int i = 0; i < AudioEngine::FX_COUNT && shown < 2; ++i) {
                const float amount = amounts[kFxOrder[i]];
                if (amount <= 0.0f) continue;
                char summary[32];
                std::snprintf(summary, sizeof(summary), "%s %.0f%%", kHotkeyNames[i], amount * 100.0f);
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(accent), "%s", summary);
                ++shown;
            }
        }

        if (showEffects[d]) {
            ImGui::BeginDisabled(!snapshot.valid);
            ImGui::PushFont(g_FontKeySub, 14.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f, 2.0f));
            char labels[AudioEngine::FX_COUNT][32];
            float labelWidth = 0.0f;
            for (int i = 0; i < AudioEngine::FX_COUNT; ++i) {
                std::snprintf(labels[i], sizeof(labels[i]), "%d. %s", i + 1, kHotkeyNames[i]);
                labelWidth = std::max(labelWidth, ImGui::CalcTextSize(labels[i]).x);
            }
            const int columns = ImGui::GetContentRegionAvail().x >= 2.0f * (labelWidth + 68.0f) ? 4 : 2;
            if (ImGui::BeginTable("##effects", columns, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
                for (int col = 0; col < columns; col += 2) {
                    ImGui::TableSetupColumn("FX", ImGuiTableColumnFlags_WidthFixed, labelWidth);
                    ImGui::TableSetupColumn("Mức", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                }
                for (int i = 0; i < AudioEngine::FX_COUNT; ++i) {
                    ImGui::TableNextColumn();
                    ImGui::PushID(i);
                    const int fx = kFxOrder[i];
                    float percent = amounts[fx] * 100.0f;
                    ImGui::PushStyleColor(ImGuiCol_Text, percent > 0.0f
                        ? ImGui::ColorConvertU32ToFloat4(accent) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::AlignTextToFramePadding();
                    if (ImGui::Selectable(labels[i], g_DjSelectedFx[d] == i)) {
                        g_DjControlDeck = d;
                        g_DjSelectedFx[d] = i;
                        ClearDjNumpadInput();
                    }
                    if (g_Hotkeys[i].vk && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("%s", HotkeyToString(g_Hotkeys[i]).c_str());
                    ImGui::PopStyleColor();
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::SliderFloat("##amount", &percent, 0.0f, 300.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
                        amounts[fx] = percent / 100.0f;
                        gEngine->setSoundEffects(tracks[d], amounts, false);
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) gEngine->saveSettings();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::PopStyleVar();
            ImGui::PopFont();
            if (ImGui::Button("Tắt tất cả FX")) {
                gEngine->setSoundEffects(tracks[d], std::array<float, AudioEngine::FX_COUNT>{});
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild(); ImGui::PopStyleColor(); ImGui::PopID();
    };
    deck(0);
    if (!stacked) ImGui::SameLine();
    ImGui::BeginChild("##mixer", ImVec2(mixerWidth, 0.0f), cardFlags, ImGuiWindowFlags_NoScrollWithMouse);
    DrawMixerWaveform(gEngine->musicLevel(), waveHeight + ImGui::GetFrameHeightWithSpacing());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Deck A"); ImGui::SameLine(68); ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##gainA", &gains[0], 0.0f, AudioEngine::MAX_DJ_GAIN, "%.1fx", ImGuiSliderFlags_AlwaysClamp)) applyMix();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Deck B"); ImGui::SameLine(68); ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##gainB", &gains[1], 0.0f, AudioEngine::MAX_DJ_GAIN, "%.1fx", ImGuiSliderFlags_AlwaysClamp)) applyMix();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("A / B"); ImGui::SameLine(68);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##mix",&mix,0,1,"A      /      B")) applyMix();
    ImGui::EndChild();
    if (!stacked) ImGui::SameLine();
    deck(1);
    ImGui::PopStyleVar(4);
    ImGui::EndChild();
}

constexpr float baseKeyWidth = 85.0f;
constexpr float baseGap = 8.0f;
constexpr float baseSectionGap = 18.0f;
// Both views reserve three full key columns for the panel or Piano navigation.
constexpr float baseNavWidth = 3.0f * baseKeyWidth + 2.0f * baseGap;
constexpr float baseKeyboardW = 19.0f * baseKeyWidth + 17.0f * baseGap
    + baseNavWidth + 2.0f * baseSectionGap;

static float SoundboardScale(float contentWidth) {
    return std::clamp((contentWidth - 38.0f) / baseKeyboardW, 0.25f, 1.25f);
}

static bool IsCompactSoundboard() {
    return gCurrentTab == TAB_SOUNDBOARD && !g_ShowPiano && !g_ShowDjStudio && !g_ShowStartupModal;
}

static void FitSoundboardWindow(HWND hwnd) {
    static bool wasCompact = false;
    static LONG expandedHeight = kAppHeight;
    const bool compact = IsCompactSoundboard();
    if (compact == wasCompact || IsZoomed(hwnd)) return;

    RECT client{}, window{};
    if (!GetClientRect(hwnd, &client) || !GetWindowRect(hwnd, &window)) return;
    const LONG currentHeight = window.bottom - window.top;
    if (compact) expandedHeight = currentHeight;
    wasCompact = compact;

    const float panelWidth = client.right - kMainInset;
    const float keyboardHeight = (6.0f * 56.0f + 5.0f * baseGap) * SoundboardScale(panelWidth);
    const LONG frameHeight = currentHeight - client.bottom;
    const LONG compactHeight = static_cast<LONG>(std::ceil(SoundboardToolbarHeight(panelWidth) + keyboardHeight + 76.0f))
        + frameHeight;
    LONG height = compact ? std::max(kCompactMinHeight, compactHeight) : std::max(kStudioMinHeight, expandedHeight);
    LONG top = window.top;
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
        height = std::min(height, monitor.rcWork.bottom - monitor.rcWork.top);
        top = std::clamp(top, monitor.rcWork.top, monitor.rcWork.bottom - height);
    }
    SetWindowPos(hwnd, nullptr, window.left, top, window.right - window.left, height,
        SWP_NOACTIVATE | SWP_NOZORDER);
}

#include "ui/SettingsPanel.inl"

static void DrawKeyboardDevicePicker(const char* popup, bool piano) {
    if (!ImGui::IsPopupOpen(popup)) return;

    const bool english = UiIsEnglish();
    const int selected = g_BackgroundKeyboard.DeviceIndex();
    const int count = g_BackgroundKeyboard.DeviceCount();
    const float width = std::min(360.0f, ImGui::GetMainViewport()->WorkSize.x - 32.0f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, 420));
    const auto color = [](ImU32 value) { return ImGui::ColorConvertU32ToFloat4(value); };
    ImGui::PushStyleColor(ImGuiCol_PopupBg, color(IM_COL32(25, 28, 35, 255)));
    ImGui::PushStyleColor(ImGuiCol_Border, color(IM_COL32(67, 74, 90, 255)));
    ImGui::PushStyleColor(ImGuiCol_Header, color(IM_COL32(0, 0, 0, 0)));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, color(IM_COL32(0, 0, 0, 0)));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, color(IM_COL32(0, 0, 0, 0)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 12));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 6));
    if (ImGui::BeginPopup(popup)) {
        const auto heading = ImGui::GetCursorScreenPos();
        StudioUI::Icon("grid", ImVec2(heading.x + 8, heading.y + 10), 14, StudioUI::Teal);
        ImGui::Dummy(ImVec2(16, 21));
        ImGui::SameLine();
        StudioUI::Title(english ? "Choose keyboard" : "Chọn bàn phím", 18);
        ImGui::Spacing();
        const auto row = [&](int id, const std::string& name) {
            const bool active = selected == id ||
                (id == -1 && count <= 2 && selected == BackgroundKeyboard::FirstTwoDevices);
            ImGui::PushID(id);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 max(min.x + ImGui::GetContentRegionAvail().x, min.y + 34.0f);
            const bool clicked = ImGui::Selectable("##device", active, ImGuiSelectableFlags_None, ImVec2(0, 34));
            const float mid = (min.y + max.y) * .5f;
            auto* draw = ImGui::GetWindowDrawList();
            const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
            const ImU32 accent = ImGui::GetColorU32(IM_COL32(160, 221, 250, 255));
            const ImU32 fill = active ? IM_COL32(36, 61, 81, 255) :
                ImGui::IsItemHovered() ? IM_COL32(43, 52, 68, 255) : IM_COL32(34, 40, 52, 255);
            draw->AddRectFilled(min, max, ImGui::GetColorU32(fill), 8);
            if (active || ImGui::IsItemFocused()) draw->AddRect(min, max, accent, 8);
            const ImVec2 namePos(min.x + 11, mid - ImGui::GetTextLineHeight() * .5f);
            draw->PushClipRect(ImVec2(namePos.x, min.y), ImVec2(max.x - 30, max.y), true);
            draw->AddText(namePos, textColor, name.c_str());
            draw->PopClipRect();
            if (active) {
                draw->AddLine(ImVec2(max.x - 22, mid), ImVec2(max.x - 18, mid + 4), accent, 2);
                draw->AddLine(ImVec2(max.x - 18, mid + 4), ImVec2(max.x - 11, mid - 4), accent, 2);
            }
            if (ImGui::CalcTextSize(name.c_str()).x > max.x - 30 - namePos.x)
                ImGui::SetItemTooltip("%s", name.c_str());
            ImGui::PopID();
            if (clicked) g_BackgroundKeyboard.SetDeviceIndex(id);
        };
        row(-1, english ? "All keyboards" : "Tất cả bàn phím");
        for (int device = 0; device < count; ++device) {
            const auto name = WideToUTF8(g_BackgroundKeyboard.DeviceName(device));
            row(device, name.empty() ? (english ? "Keyboard" : "Bàn phím") : name);
        }
        if (count > 2)
            row(BackgroundKeyboard::FirstTwoDevices, english ? "First two keyboards" : "Hai bàn phím đầu");
        if (!piano) {
            ImGui::Separator();
            if (StudioUI::AccentButton(english ? "Identify by pressing a key" : "Nhận diện bằng cách bấm phím", ImVec2(-1, 34)))
                g_BackgroundKeyboard.LearnDevice();
            if (g_BackgroundKeyboard.Learning())
                ImGui::TextDisabled("%s", english ? "Press a key on the keyboard you want." : "Hãy bấm một phím trên bàn phím muốn dùng.");
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(5);
}

void RenderUI(HWND hwnd) {
    if (g_NeedReconnectDriver.exchange(false)) {
        int installRes = g_InstallResult.exchange(0);
        if (gEngine && gEngine->running()) gEngine->stop();
        AudioEngine::resetAudioContext();
        RefreshAudioDeviceLists(true);
        UpdateMonitorNotice(true);
        ApplySafeOutputRouting();
        if (gEngine) {
            StartSelectedAudio();
            ApplySafeOutputRouting();
        }
        if (installRes == 1) { g_RestartKind = g_FoundVbCable ? 1 : 2; g_ShowRestartModal = true; }
        else if (installRes == 2) {
            g_RestartKind = 3; g_ShowRestartModal = true;
        }
        else if (installRes == 4) { g_RestartKind = 4; g_ShowRestartModal = true; }
    }

    ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();

    if (g_UpdateModalRequest.exchange(false)) { g_ShowUpdateModal = true; SetUpdateStatus(""); }

    const int pendingSelectedSlot = g_PendingSelectionAfterImport.exchange(-1);
    if (pendingSelectedSlot >= 0 && pendingSelectedSlot < AudioEngine::MAX_SLOTS) {
        g_SelectedKeySlot = pendingSelectedSlot;
    }
    if (g_NeedSyncRightPanel.exchange(false)) {
        SyncRightPanelFromSlot(g_SelectedKeySlot);
    }

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("Mic93Main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);

    if (g_ShowStartupModal) {
        ImGui::OpenPopup("InitialAudioSetup");
        ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        float modalH = g_FoundVirtualOutput ? 465.0f : 505.0f;
        ImGui::SetNextWindowSize(ImVec2(680, modalH));

        if (ImGui::BeginPopupModal("InitialAudioSetup", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::SetCursorPos(ImVec2(28, 18));
            ImGui::TextColored(ImVec4(0.35f, 0.45f, 1.0f, 1.0f), "AUDIO DEVICE SETUP - Mic93");
            ImGui::Spacing();

            ImGui::SetCursorPosX(28);
            ImGui::TextDisabled("1. Input Device (Microphone):");
            ImGui::SetCursorPosX(28);
            ImGui::SetNextItemWidth(540);
            const char* curMic = (g_SelectedMic >= 0 && g_SelectedMic < (int)g_InputDevices.size()) ? g_InputDevices[g_SelectedMic].name.c_str() : "Chua chon";
            if (ImGui::BeginCombo("##initMic", curMic)) {
                for (int n = 0; n < (int)g_InputDevices.size(); n++) {
                    ImGui::PushID(n);
                    bool sel = (g_SelectedMic == n);
                    const char* devName = g_InputDevices[n].name.empty() ? "(Thiet bi khong ten)" : g_InputDevices[n].name.c_str();
                    if (ImGui::Selectable(devName, sel)) g_SelectedMic = n;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0, 8);
            if (DrawRefreshButton("##initRef1")) RefreshAudioDeviceLists();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Quet lai danh sach thiet bi am thanh");

            ImGui::SameLine(0, 6);
            ImGui::Button("?##initMicQ", ImVec2(32, 32));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Chon Micro thu am giong that cua ban.");

            ImGui::SetCursorPosX(28);
            ImDrawList* dlInit = ImGui::GetWindowDrawList();
            ImVec2 dotPos = ImGui::GetCursorScreenPos();
            dotPos.y += 8.0f;
            float currentPeak = gEngine->micLevel.load();
            for (int d = 0; d < 32; d++) {
                float th = (float)d / 32.0f;
                ImU32 col = (currentPeak > th) ? IM_COL32(78, 96, 255, 255) : IM_COL32(28, 33, 48, 200);
                dlInit->AddCircleFilled(ImVec2(dotPos.x + d * 16.0f, dotPos.y), 3.5f, col);
            }
            ImGui::Dummy(ImVec2(540, 16));

            ImGui::SetCursorPosX(28);
            ImGui::TextDisabled("2. Virtual Mic (Output to Game / Discord):");
            ImGui::SetCursorPosX(28);
            ImGui::SetNextItemWidth(540);
            const char* curLine = IsVirtualCableOutputSelected()
                ? g_OutputDevices[g_SelectedLine].name.c_str() : NoVirtualOutputLabel();
            if (ImGui::BeginCombo("##initLine", curLine)) {
                for (int n = 0; n < (int)g_OutputDevices.size(); n++) {
                    if (n > 0 && !IsCableEndpoint(g_OutputDevices[n])) continue;
                    ImGui::PushID(n);
                    bool sel = (g_SelectedLine == n);
                    const char* devName = n == 0 ? NoVirtualOutputLabel() : g_OutputDevices[n].name.c_str();
                    if (ImGui::Selectable(devName, sel)) g_SelectedLine = n;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0, 8);
            if (DrawRefreshButton("##initRef2")) RefreshAudioDeviceLists();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Quet lai danh sach thiet bi am thanh");

            ImGui::SameLine(0, 6);
            ImGui::Button("?##initLineQ", ImVec2(32, 32));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", SettingsText(
                "Chọn Mic93 Virtual Cable Input hoặc CABLE Input. Trong game hoặc Discord, chọn Mic93 Virtual Microphone hoặc CABLE Output tương ứng.",
                "Select Mic93 Virtual Cable Input or CABLE Input. In your game or Discord, select the matching Mic93 Virtual Microphone or CABLE Output."));

            if (!IsVirtualCableOutputSelected()) {
                ImGui::SetCursorPosX(28);
                DrawVirtualOutputHint();
            }

            if (!g_FoundVirtualOutput) {
                ImGui::SetCursorPosX(28);
                ImGui::PushStyleColor(ImGuiCol_Button, g_InstallingDriver.load() ? ImVec4(0.85f, 0.55f, 0.15f, 0.95f) : ImVec4(0.78f, 0.18f, 0.22f, 0.95f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.92f, 0.25f, 0.30f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.95f, 0.85f, 1.0f));
                const char* warnLabel = g_InstallingDriver.load()
                    ? "DANG MO TRINH CAI VB-CABLE... VUI LONG CHO!###btnWarnCable"
                    : "Cài VB-CABLE###btnWarnCable";
                if (ImGui::Button(warnLabel, ImVec2(624, 32))) {
                    InstallVBCableDriver(hwnd);
                }
                ImGui::PopStyleColor(3);
            }

            ImGui::Spacing();

            ImGui::SetCursorPosX(28);
            ImGui::TextDisabled("3. Hear Myself (Headphones / Monitor):");
            ImGui::SetCursorPosX(28);
            ImGui::SetNextItemWidth(540);
            const char* curMon = (g_SelectedMon >= 0 && g_SelectedMon < (int)g_OutputDevices.size()) ? g_OutputDevices[g_SelectedMon].name.c_str() : "Tai nghe đã ngắt kết nối";
            if (ImGui::BeginCombo("##initMon", curMon)) {
                for (int n = 0; n < (int)g_OutputDevices.size(); n++) {
                    ImGui::PushID(n);
                    bool sel = (g_SelectedMon == n);
                    const char* devName = g_OutputDevices[n].name.empty() ? "(Thiet bi khong ten)" : g_OutputDevices[n].name.c_str();
                    if (!IsCableEndpoint(g_OutputDevices[n]) && ImGui::Selectable(devName, sel)) {
                        g_SelectedMon = n ? n : PhysicalDefault(g_OutputDevices);
                        g_DisconnectedMonitorId.clear();
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine(0, 8);
            if (DrawRefreshButton("##initRef3")) RefreshAudioDeviceLists();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Quet lai danh sach thiet bi am thanh");

            ImGui::SameLine(0, 6);
            ImGui::Button("?##initMonQ", ImVec2(32, 32));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Chon Tai nghe / Loa de nghe kiem am am thanh.");

            ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();

            ImGui::SetCursorPosX(28);
            bool prevStartup = g_RunOnStartup;
            DrawToggleButton("##initRunStartup", &g_RunOnStartup, "Start with Windows", "Tu dong khoi dong cung Windows", 38.0f, 20.0f);
            if (prevStartup != g_RunOnStartup) SetRunOnStartup(g_RunOnStartup);

            ImGui::SameLine(0, 22);
            DrawToggleButton("##initAuto", &g_AutoMode, "Auto", "Tu dong ngat am thanh cu khi bam am thanh moi", 38.0f, 20.0f);
            gEngine->setAutoCut(g_AutoMode);

            ImGui::SameLine(0, 22);
            DrawToggleButton("##initHearMeme", &g_HearMeme, "Hear Music", "Nghe lai nhac tren tai nghe cua ban", 38.0f, 20.0f);
            gEngine->setHearMeme(g_HearMeme);

            ImGui::SameLine(0, 22);
            DrawToggleButton("##initKey", &g_KeyboardEnabled, "Keyboard", "Su dung ban phim de phat am thanh khi choi game", 38.0f, 20.0f);

            ImGui::Spacing(); ImGui::Spacing();

            ImGui::SetCursorPosX((680 - 180) * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Button, g_Theme.accentBrand);
            if (ImGui::Button("OK##initOkBtn", ImVec2(180, 38))) {
                SaveMonitorPreference();
                if (gEngine->running()) gEngine->stop();
                ApplySafeOutputRouting();
                StartSelectedAudio();
                ApplySafeOutputRouting();
                g_ShowStartupModal = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopStyleColor();

            DrawDriverRestartModal();
            DrawUpdateModal(hwnd);
            DrawCloseModal(hwnd);
            ImGui::EndPopup();
        }
    }

    if (!g_ShowStartupModal) { DrawDriverRestartModal(); DrawUpdateModal(hwnd); DrawCloseModal(hwnd); }

    const float contentHeight = ImGui::GetWindowHeight() - 20.0f;

    ImGui::SetCursorPos(ImVec2(10, 10));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.09f, .09f, .10f, 1));
    ImGui::BeginChild("Sidebar", ImVec2(kSidebarWidth, contentHeight), ImGuiChildFlags_AlwaysUseWindowPadding, kFixedPanel);
    ImGui::PopStyleColor();
    const bool english = UiIsEnglish();
    int requestedMode = -1;
    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
    if (DrawStudioNavButton("Soundboard", "grid", gCurrentTab == TAB_SOUNDBOARD && !g_ShowDjStudio && !g_ShowPiano))
        requestedMode = 0;
    if (DrawStudioNavButton("DJ", "music", gCurrentTab == TAB_SOUNDBOARD && g_ShowDjStudio))
        requestedMode = 1;
    if (DrawStudioNavButton("Piano", "piano", gCurrentTab == TAB_SOUNDBOARD && g_ShowPiano))
        requestedMode = 2;
    ImGui::BeginDisabled(g_WebAccountBridge.IsOpeningProfileLibrary());
    if (DrawStudioNavButton(english ? "Mic93 library" : "Thư viện Mic93", "library", false))
        g_WebAccountBridge.OpenProfileLibrary(hwnd);
    ImGui::EndDisabled();
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 8.0f, contentHeight - 66.0f));
    ImGui::Separator();
    if (DrawStudioNavButton(english ? "Settings" : "Cài đặt", "settings", gCurrentTab == TAB_SETTINGS)) gCurrentTab = TAB_SETTINGS;
    ImGui::PopStyleVar();

    ImGui::EndChild();
    ImGui::SameLine();

    if (requestedMode >= 0) gCurrentTab = TAB_SOUNDBOARD;
    ImGui::SetCursorPos(ImVec2(kMainInset - 10.0f, 10));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_Theme.bgApp);
    ImGui::BeginChild("MainContentCard", ImVec2(ImGui::GetWindowWidth() - kMainInset, contentHeight), true, kFixedPanel);
    ImGui::PopStyleColor();

    static AppTab lastPianoTab = TAB_SOUNDBOARD;
    if (lastPianoTab == TAB_SOUNDBOARD && gCurrentTab != TAB_SOUNDBOARD && g_ShowPiano) {
        StopPianoPerformance();
        StopPianoUiNotes();
    }
    lastPianoTab = gCurrentTab;

    if (gCurrentTab != TAB_SETTINGS && !(gCurrentTab == TAB_SOUNDBOARD && g_CaptureAction.load() == HK_STOP))
        g_CaptureAction.store(-1);

    if (gCurrentTab == TAB_SOUNDBOARD) {
        const bool wasPiano = g_ShowPiano, wasDj = g_ShowDjStudio;
        if (requestedMode >= 0) {
            if (requestedMode != 0 && !StudioAccountConnected()) {
                ImGui::OpenPopup("Đăng nhập để dùng Piano / DJ");
            } else {
                g_ShowDjStudio = requestedMode == 1;
                g_ShowPiano = requestedMode == 2;
            }
        }
        if (ImGui::BeginPopupModal("Đăng nhập để dùng Piano / DJ", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            const auto account = g_WebAccountBridge.GetStatus();
            if (account.connected) ImGui::CloseCurrentPopup();
            else {
                ImGui::TextUnformatted(account.waiting ? "Đang chờ xác nhận tài khoản…" : "Hãy kết nối tài khoản Mic93 để mở Piano và DJ.");
                if (!account.message.empty()) ImGui::TextUnformatted(account.message.c_str());
                ImGui::BeginDisabled(account.waiting);
                if (ImGui::Button("Đăng nhập")) g_WebAccountBridge.StartLogin(hwnd);
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Đóng")) ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (wasPiano && !g_ShowPiano) {
            StopPianoPerformance();
            StopPianoPractice();
            StopPianoUiNotes();
        }
        if (wasDj != g_ShowDjStudio) {
            ClearDjNumpadInput();
            g_ModeSwitchAudioGraceUntil = gEngine->isAnySoundPlaying() ? GetTickCount64() + 1800 : 0;
            gEngine->setDjProcessing(g_ShowDjStudio);
            gEngine->setAutoCut(g_AutoMode && !g_ShowDjStudio);
            if (g_ShowDjStudio) {
                g_DjControlDeck = 0;
                const int playing = gEngine->latestPlayingSlot();
                if (playing == g_DjTracks[1]) std::swap(g_DjTracks[0], g_DjTracks[1]);
                else if (playing >= 0) g_DjTracks[0] = playing;
                ApplyDjMix();
            } else {
                for (int slot : g_DjTracks) gEngine->setDjGain(slot, 1.0f);
            }
        }
        const float panelWidth = ImGui::GetWindowWidth();
        const float keyboardTop = g_ShowPiano ? kStudioHeadingHeight + 12.0f : SoundboardToolbarHeight(panelWidth);
        const bool twoToolbarRows = SoundboardNeedsTwoToolbarRows(panelWidth);
        const float toolbarRightY = kStudioHeadingHeight + (twoToolbarRows ? 50.0f : 12.0f);
        static std::vector<std::string> profiles;
        static ULONGLONG nextProfileRefresh = 0;
        const ULONGLONG now = GetTickCount64();
        if (now >= nextProfileRefresh) {
            profiles = gEngine->listProfiles();
            nextProfileRefresh = now + 1000;
        }
        const std::string currentProfile = gEngine->getCurrentProfile();
        const char* currentProfileName = currentProfile.empty() ? "Default" : currentProfile.c_str();
        const bool profileBusy = g_JsonImportActive.load() || g_UrlDownloading.load();
        const bool profilesFull = profiles.size() >= AudioEngine::MAX_PROFILES;
        static std::string profileToDelete;
        static bool profileActionFailed = false;
        bool confirmDeleteProfile = false;
        const auto switchSoundboardProfile = [&](const std::string& name) {
            StopPianoPerformance();
            StopPianoPractice();
            StopPianoUiNotes();
            gEngine->switchProfile(name);
            LoadSlotSourceUrls();
            g_ShowPiano = false;
            if (g_ShowPiano && g_ShowDjStudio) {
                g_ShowDjStudio = false;
                ClearDjNumpadInput();
                gEngine->setDjProcessing(false);
                for (int slot : g_DjTracks) gEngine->setDjGain(slot, 1.0f);
                gEngine->setAutoCut(g_AutoMode);
            }
            g_SwapSourceSlot = -1;
            SyncRightPanelFromSlot(g_SelectedKeySlot);
        };
        const char* exportPopup = "###ExportLinksNotice";
        static ProfileExportResult exportResult = ProfileExportResult::Cancelled;
        static int exportedLinkedKeyCount = 0;
        if (!g_ShowPiano) {
        ImGui::SetCursorPos(ImVec2(16, kStudioHeadingHeight + 12.0f));
        ImGui::BeginDisabled(profileBusy);
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::BeginCombo("##profiles", currentProfileName)) {
            for (const std::string& profile : profiles) {
                const bool selected = profile == currentProfile;
                ImGui::PushID(profile.c_str());
                const float button = ImGui::GetFrameHeight();
                const float rowWidth = ImGui::GetContentRegionAvail().x;
                const bool choose = ImGui::Selectable(profile.c_str(), selected, 0,
                    ImVec2(std::max(1.0f, rowWidth - button - ImGui::GetStyle().ItemSpacing.x), button));
                if (selected) ImGui::SetItemDefaultFocus();
                ImGui::SameLine();
                ImGui::BeginDisabled(profiles.size() <= 1);
                const bool remove = ImGui::Button("##DeleteProfile", ImVec2(button, button));
                const auto min = ImGui::GetItemRectMin();
                const ImVec2 center(min.x + button * .5f, min.y + button * .5f);
                const auto color = ImGui::GetColorU32(ImGuiCol_Text);
                auto* draw = ImGui::GetWindowDrawList();
                draw->AddLine(ImVec2(center.x - 6, center.y - 4), ImVec2(center.x + 6, center.y - 4), color, 1.3f);
                draw->AddRect(ImVec2(center.x - 2, center.y - 7), ImVec2(center.x + 2, center.y - 4), color);
                draw->AddRect(ImVec2(center.x - 4, center.y - 3), ImVec2(center.x + 4, center.y + 6), color, 1.0f);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", english ? "Delete profile" : "Xóa hồ sơ");
                ImGui::EndDisabled();
                ImGui::PopID();
                if (choose) {
                    switchSoundboardProfile(profile);
                    nextProfileRefresh = 0;
                    break;
                }
                if (remove) {
                    profileToDelete = profile;
                    confirmDeleteProfile = true;
                    ImGui::CloseCurrentPopup();
                    break;
                }
            }
            ImGui::EndCombo();
        }
        if (confirmDeleteProfile) ImGui::OpenPopup("###DeleteLocalProfile");
        ImGui::SameLine(0, 8);
        ImGui::BeginDisabled(profilesFull);
        if (ImGui::Button(UiText("New"), ImVec2(72, 32))) {
            profileActionFailed = false;
            ImGui::OpenPopup("NewProfilePopup");
        }
        ImGui::EndDisabled();
        if (profilesFull && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", english ? "5/5 profiles. Delete one to add another." : "Đã có 5/5 hồ sơ. Xóa một hồ sơ để thêm mới.");
        ImGui::SameLine(0, 6);
        if (ImGui::Button(UiText("Folder"), ImVec2(76, 32)))
            ShellExecuteA(NULL, "open", std::filesystem::absolute("profiles").string().c_str(), NULL, NULL, SW_SHOWDEFAULT);
        ImGui::SameLine(0, 6);
        if (ImGui::Button(english ? "Share" : "Chia sẻ", ImVec2(78, 32))) {
            exportResult = ProfileExportResult::Cancelled;
            exportedLinkedKeyCount = 0;
            ImGui::OpenPopup(exportPopup);
        }
        ImGui::SameLine(0, 6);
        if (ImGui::Button(UiText("Import"), ImVec2(78, 32))) { ImportProfileArchive(hwnd); profiles = gEngine->listProfiles(); }
        ImGui::EndDisabled();
        }

        static bool resumeHear = true, resumeKeyboard = true;
        if (!g_ShowPiano) {
            ImGui::SetCursorPos(ImVec2(panelWidth - 135.0f, toolbarRightY));
            if (g_HearMeme || g_KeyboardEnabled) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.22f, 0.32f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.30f, 0.40f, 1.0f));
                if (ImGui::Button(UiText("Tạm dừng"), ImVec2(115, 32))) {
                    resumeHear = g_HearMeme;
                    resumeKeyboard = g_KeyboardEnabled;
                    g_HearMeme = g_KeyboardEnabled = false;
                    gEngine->setHearMeme(false);
                }
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, g_Theme.accentBrand);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.38f, 0.46f, 1.0f, 1.0f));
                if (ImGui::Button(UiText("Tiếp tục"), ImVec2(115, 32))) {
                    g_HearMeme = resumeHear;
                    g_KeyboardEnabled = resumeKeyboard;
                    gEngine->setHearMeme(g_HearMeme);
                }
            }
            ImGui::PopStyleColor(2);
        }

        if (ImGui::BeginPopupModal("NewProfilePopup", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("%s", UiText("Enter profile name:"));
            static char newProfileName[64] = "";
            ImGui::InputText("##newprofile", newProfileName, sizeof(newProfileName));
            if (profileActionFailed) ImGui::TextUnformatted(english
                ? "Check the name or delete a profile to make room." : "Kiểm tra tên hoặc xóa một hồ sơ để tạo chỗ trống.");
            ImGui::Spacing();
            if (ImGui::Button("OK", ImVec2(110, 32)) && newProfileName[0]) {
                if (gEngine->createProfile(newProfileName)) {
                    switchSoundboardProfile(newProfileName);
                    profiles = gEngine->listProfiles();
                    newProfileName[0] = '\0';
                    ImGui::CloseCurrentPopup();
                } else {
                    profileActionFailed = true;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button(UiText("Cancel"), ImVec2(110, 32))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        const std::string deleteTitle = english ? "Delete profile###DeleteLocalProfile" : "Xóa hồ sơ###DeleteLocalProfile";
        if (ImGui::BeginPopupModal(deleteTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextWrapped("%s", profileToDelete.c_str());
            ImGui::TextUnformatted(english ? "The profile will be moved to backups." : "Hồ sơ sẽ được chuyển vào thư mục sao lưu.");
            ImGui::BeginDisabled(profileBusy);
            if (ImGui::Button(english ? "Delete" : "Xóa", ImVec2(86, 32))) {
                if (profileToDelete == gEngine->getCurrentProfile()) {
                    const auto fallback = std::find_if(profiles.begin(), profiles.end(),
                        [&](const std::string& name) { return name != profileToDelete; });
                    if (fallback != profiles.end()) switchSoundboardProfile(*fallback);
                }
                if (profileToDelete != gEngine->getCurrentProfile() && gEngine->removeProfile(profileToDelete)) {
                    profiles = gEngine->listProfiles();
                    ImGui::CloseCurrentPopup();
                } else {
                    MessageBoxW(hwnd, L"Không xóa được hồ sơ.", L"Mic93", MB_OK | MB_ICONERROR);
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(english ? "Cancel" : "Hủy", ImVec2(86, 32))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
        if (ImGui::BeginPopupModal(exportPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar)) {
            if (g_TexLogo) {
                ImGui::Image((ImTextureID)g_TexLogo, ImVec2(32, 32));
                ImGui::SameLine(0.0f, 10.0f);
            }
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(english ? "Share profile" : "Chia sẻ hồ sơ");
            ImGui::Spacing();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 350.0f);
            if (exportResult == ProfileExportResult::Saved) {
                using Status = WebAccountBridge::PublishStatus;
                const Status status = g_WebAccountBridge.GetPublishStatus();
                const char* message = english ? "JSON saved. Sharing failed. Try again."
                    : "Đã lưu JSON. Chia sẻ thất bại. Hãy thử lại.";
                switch (status) {
                    case Status::Publishing:
                        message = english ? "JSON saved. Publishing to Mic93…" : "Đã lưu JSON. Đang đăng lên Mic93…";
                        break;
                    case Status::Published:
                        message = english ? "JSON saved and shared on Mic93." : "Đã lưu JSON và chia sẻ lên Mic93.";
                        break;
                    case Status::SignInRequired:
                        message = english ? "JSON saved. Sign in to share online."
                            : "Đã lưu JSON. Đăng nhập để chia sẻ lên web.";
                        break;
                    case Status::LimitReached:
                        message = english ? "JSON saved. Your library is full."
                            : "Đã lưu JSON. Thư viện của bạn đã đầy.";
                        break;
                    case Status::InvalidProfile:
                        message = english ? "JSON saved. Check your audio links and file size."
                            : "Đã lưu JSON. Kiểm tra liên kết âm thanh và dung lượng tệp.";
                        break;
                    default:
                        break;
                }
                ImGui::TextWrapped("%s", message);
                ImGui::TextDisabled(english ? "JSON contains %d linked keys." : "JSON có %d phím được lưu bằng liên kết.", exportedLinkedKeyCount);
                ImGui::Spacing();
                if (status != Status::Publishing) {
                    ImGui::BeginDisabled(g_WebAccountBridge.IsOpeningProfileLibrary());
                    if (ImGui::Button(english ? "Manage profiles" : "Quản lý hồ sơ", ImVec2(148, 32)))
                        g_WebAccountBridge.OpenProfileLibrary(hwnd, true);
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    if (ImGui::Button(english ? "Close" : "Đóng", ImVec2(84, 32))) ImGui::CloseCurrentPopup();
                }
            } else {
                ImGui::TextWrapped("%s", english
                    ? "JSON saves keys with audio links. When signed in, you share it publicly. Mic93 keeps your 5 latest profiles."
                    : "JSON lưu các phím có liên kết âm thanh. Nếu đã đăng nhập, hồ sơ sẽ được chia sẻ công khai. Mic93 giữ 5 hồ sơ mới nhất của bạn.");
                if (exportResult == ProfileExportResult::SaveError)
                    ImGui::TextWrapped("%s", english ? "Could not save the JSON file." : "Không lưu được tệp JSON.");
                else if (exportResult == ProfileExportResult::InvalidExtension)
                    ImGui::TextWrapped("%s", english ? "Use the .json file extension." : "Hãy dùng đuôi tệp .json.");
                ImGui::Spacing();
                if (StudioUI::AccentButton(english ? "Share" : "Chia sẻ", ImVec2(120, 32)))
                    exportResult = ExportProfileJson(hwnd, currentProfile, &exportedLinkedKeyCount);
                ImGui::SameLine();
                if (ImGui::Button(english ? "Cancel" : "Hủy", ImVec2(84, 32))) ImGui::CloseCurrentPopup();
            }
            ImGui::PopTextWrapPos();
            ImGui::EndPopup();
        }

        ImGui::SetCursorPosY(keyboardTop);

        const bool matteKeyboard = g_KeyboardTheme != KeyboardTheme::Colorful;
        const float leftAreaW = ImGui::GetWindowWidth() - 38.0f;
        const float spaceBelowKeyboard = g_ShowPiano ? 350.0f : g_ShowDjStudio ? 330.0f : 54.0f;
        const float maxKeyboardHeight = std::max(112.0f, ImGui::GetWindowHeight() - keyboardTop - spaceBelowKeyboard);
        const float keyboardRows = g_ShowPiano ? 5.0f : 6.0f;
        const float scaleFactor = std::min(SoundboardScale(panelWidth),
            maxKeyboardHeight / (keyboardRows * 56.0f + (keyboardRows - 1.0f) * baseGap));

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        ImVec2 canvasPos = ImGui::GetCursorScreenPos();
        float time = (float)ImGui::GetTime();

        const float unitW = baseKeyWidth * scaleFactor;
        const float gap = baseGap * scaleFactor;
        const float shiftRight = 12.0f + std::max(0.0f, (leftAreaW - baseKeyboardW * scaleFactor) * .5f);

        // Scale both axes together so keycaps retain their proportions.
        const float unitH = 56.0f * scaleFactor;
        const float totalKeyboardW = 15.0f * unitW + 14.0f * gap;
        const float totalKeyboardH = keyboardRows * unitH + (keyboardRows - 1.0f) * gap;
        const float navWidth = baseNavWidth * scaleFactor;
        const float sectionGap = baseSectionGap * scaleFactor;
        const float keyboardLeft = canvasPos.x + shiftRight;
        const float extraX = keyboardLeft + totalKeyboardW + sectionGap;
        const ImVec2 padOrigin(extraX + navWidth + sectionGap, canvasPos.y);
        const float platePadding = 14.0f * scaleFactor;

        const ImVec2 plateMin(keyboardLeft - platePadding, canvasPos.y - platePadding);
        const ImVec2 plateMax(padOrigin.x + 4.0f * unitW + 3.0f * gap + platePadding,
            canvasPos.y + totalKeyboardH + platePadding);

        if (matteKeyboard) {
            const auto& colors = KeyboardColors();
            drawList->AddRectFilled(plateMin, plateMax, colors.plate, 14.0f * scaleFactor);
            drawList->AddRect(plateMin, plateMax, colors.border, 14.0f * scaleFactor);
        } else {
            drawList->AddRectFilledMultiColor(
                plateMin, plateMax,
                IM_COL32(75, 20, 110, 255),
                IM_COL32(40, 15, 95, 255),
                IM_COL32(10, 42, 90, 255),
                IM_COL32(35, 25, 105, 255)
            );
            drawList->AddRect(plateMin, plateMax, IM_COL32(255, 255, 255, 30), 12.0f, 0, 1.5f);
        }

        const float pianoKeysWidth = 12.0f * unitW + 11.0f * gap;
        constexpr int pianoFunctionKeyCount = 12;
        const float pianoKeysLeft = keyboardLeft + totalKeyboardW - pianoKeysWidth;
        const float pianoControlsWidth = pianoKeysLeft - keyboardLeft - gap;
        if (g_ShowPiano) {
            ImGui::SetCursorScreenPos(ImVec2(keyboardLeft, canvasPos.y));
            DrawPianoTransport(pianoControlsWidth, unitH, gap, scaleFactor);

            // The last two note cells in this row are free, just after '/'.
            const ImVec2 pickerPos(pianoKeysLeft + 10.0f * (unitW + gap),
                canvasPos.y + 4.0f * (unitH + gap));
            const int selected = g_BackgroundKeyboard.DeviceIndex();
            const std::string deviceName = WideToUTF8(g_BackgroundKeyboard.DeviceName(selected));
            const std::string pickerLabel = deviceName.empty()
                ? (english ? "Keyboard" : "Bàn phím") : Utf8Truncate(deviceName, 17);
            ImGui::SetCursorScreenPos(pickerPos);
            ImGui::PushFont(g_FontKey, 16.0f * scaleFactor);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scaleFactor);
            const bool openPicker = ImGui::Button((pickerLabel + "##pianoKeyboard").c_str(),
                ImVec2(2.0f * unitW + gap, unitH));
            ImGui::PopStyleVar();
            ImGui::PopFont();
            ImGui::SetItemTooltip("%s", deviceName.empty() ?
                (english ? "Select piano keyboard" : "Chọn bàn phím để chơi Piano") : deviceName.c_str());
            if (openPicker) ImGui::OpenPopup("##pianoKeyboardDevices");
            DrawKeyboardDevicePicker("##pianoKeyboardDevices", true);
        }

        int rowBreaks[] = { 12, 26, 40, 53, 65, 73 };
        constexpr int themeKeySlot = 53; // On-screen left Shift cell.
        int currentRow = 0;
        float currentX = g_ShowPiano ? pianoKeysLeft : keyboardLeft;
        float currentY = canvasPos.y;

        for (int i = 0; i < 73; i++) {
            if (g_ShowPiano && i >= pianoFunctionKeyCount) {
                const int binding = PianoBindingForKey(KEY_CODES[i]);
                if (binding >= 0) {
                    const auto& key = kPianoBindings[binding];
                    DrawPianoComputerKey(binding, ImVec2(pianoKeysLeft + key.column * (unitW + gap),
                        canvasPos.y + (key.row + 1) * (unitH + gap)), ImVec2(unitW, unitH), scaleFactor);
                }
                continue;
            }
            const auto& s = gEngine->getSlot(i);
            const KeyDef& key = KEY_LAYOUT[i];
            bool isEnter = (KEY_CODES[i] == VK_RETURN);
            const bool isVolumeDownKey = (KEY_CODES[i] == VK_OEM_MINUS);
            const bool isVolumeUpKey = (KEY_CODES[i] == VK_OEM_PLUS);
            const bool isVolumeFunctionKey = isVolumeDownKey || isVolumeUpKey;
            const bool isRewindKey = !g_ShowPiano && KEY_CODES[i] == VK_OEM_5;
            const bool isStoreKey = (i == 64);
            const bool isToggleKey = false;
            const bool isSpecial = isEnter || isStoreKey || isToggleKey || isVolumeFunctionKey || isRewindKey;
            const bool audioIsPlaying = isEnter && (g_ShowDjStudio && StudioAccountConnected()
                ? gEngine->getDjSnapshot(g_DjTracks[g_DjControlDeck], false).playing
                : gEngine->isAnySoundPlaying());

            const float keyW = g_ShowPiano ? unitW : key.widthUnit * unitW + (key.widthUnit - 1.0f) * gap;
            ImVec2 pMin(currentX, currentY);
            ImVec2 pMax(currentX + keyW, currentY + unitH);

            if (i == themeKeySlot) {
                DrawKeyboardThemeButton(drawList, pMin, pMax, scaleFactor);
                currentX += keyW + gap;
                continue;
            }

            if ((i >= 65 && i <= 68) || i >= 69) {
                if (i == 65) {
                    const float libraryW = 3.0f * keyW + 2.0f * gap;
                    const ImVec2 libraryMin(currentX, currentY);
                    const ImVec2 libraryMax(currentX + libraryW, currentY + unitH);
                    ImGui::SetCursorScreenPos(libraryMin);
                    ImGui::PushID("libraryShortcut");
                    const bool openLibrary = ImGui::InvisibleButton("##openLibrary", ImVec2(libraryW, unitH));
                    const bool libraryHovered = ImGui::IsItemHovered();
                    if (matteKeyboard) {
                        DrawMatteKey(drawList, libraryMin, libraryMax, scaleFactor, libraryHovered, ImGui::IsItemActive());
                        const float midY = libraryMin.y + unitH * .5f;
                        const float iconX = libraryMin.x + 17.0f * scaleFactor;
                        drawList->AddRect(ImVec2(iconX, midY - 7.0f * scaleFactor),
                            ImVec2(iconX + 24.0f * scaleFactor, midY + 7.0f * scaleFactor), kMatteKeyboardMuted, 3.0f * scaleFactor);
                        for (int col = 0; col < 4; ++col) {
                            drawList->AddCircleFilled(ImVec2(iconX + (5.0f + col * 4.5f) * scaleFactor, midY - 2.0f * scaleFactor),
                                1.0f * scaleFactor, kMatteKeyboardMuted);
                        }
                        drawList->AddLine(ImVec2(iconX + 6.0f * scaleFactor, midY + 3.0f * scaleFactor),
                            ImVec2(iconX + 18.0f * scaleFactor, midY + 3.0f * scaleFactor), kMatteKeyboardMuted);
                        const std::string device = WideToUTF8(g_BackgroundKeyboard.DeviceName(g_BackgroundKeyboard.DeviceIndex()));
                        const char* label = device.empty() ? (UiIsEnglish() ? "Choose keyboard" : "Chọn bàn phím") : device.c_str();
                        const float fontSize = 17.0f * scaleFactor;
                        const float textX = iconX + 38.0f * scaleFactor;
                        drawList->PushClipRect(ImVec2(textX, libraryMin.y), ImVec2(libraryMax.x - 40.0f * scaleFactor, libraryMax.y), true);
                        drawList->AddText(g_FontKey, fontSize, ImVec2(textX, midY - fontSize * .5f), kMatteKeyboardText, label);
                        drawList->PopClipRect();
                        const float arrowX = libraryMax.x - 22.0f * scaleFactor;
                        drawList->AddLine(ImVec2(arrowX - 6.0f * scaleFactor, midY - 2.0f * scaleFactor),
                            ImVec2(arrowX, midY + 4.0f * scaleFactor), kMatteKeyboardMuted);
                        drawList->AddLine(ImVec2(arrowX, midY + 4.0f * scaleFactor),
                            ImVec2(arrowX + 6.0f * scaleFactor, midY - 2.0f * scaleFactor), kMatteKeyboardMuted);
                    } else {
                        const float libraryRadius = g_Theme.cornerRadius;
                        drawList->AddRectFilled(ImVec2(libraryMin.x, libraryMin.y + 3.0f),
                            ImVec2(libraryMax.x, libraryMax.y + 4.0f), IM_COL32(0, 0, 0, 115), libraryRadius);
                        const ImU32 libraryTop = libraryHovered ? IM_COL32(62, 78, 126, 255) : IM_COL32(45, 57, 94, 255);
                        const ImU32 libraryBottom = libraryHovered ? IM_COL32(40, 49, 86, 255) : IM_COL32(29, 38, 67, 255);
                        drawList->AddRectFilledMultiColor(libraryMin, libraryMax,
                            libraryTop, libraryTop, libraryBottom, libraryBottom);
                        drawList->AddRect(libraryMin, libraryMax,
                            libraryHovered ? IM_COL32(137, 164, 255, 220) : IM_COL32(100, 121, 190, 150),
                            libraryRadius, 0, libraryHovered ? 2.0f : 1.2f);
                        drawList->AddLine(ImVec2(libraryMin.x + 9.0f, libraryMin.y + 2.0f),
                            ImVec2(libraryMax.x - 9.0f, libraryMin.y + 2.0f), IM_COL32(255, 255, 255, 48), 1.3f);
                        const ImVec2 bookBase(libraryMin.x + 22.0f, libraryMin.y + unitH * 0.5f);
                        drawList->AddRect(ImVec2(bookBase.x - 12, bookBase.y - 8),
                            ImVec2(bookBase.x + 12, bookBase.y + 8), IM_COL32(164, 187, 255, 255), 3, 0, 1.5f);
                        for (int row = 0; row < 2; ++row) for (int col = 0; col < 5; ++col)
                            drawList->AddRectFilled(ImVec2(bookBase.x - 9 + col * 4, bookBase.y - 5 + row * 4),
                                ImVec2(bookBase.x - 7 + col * 4, bookBase.y - 3 + row * 4), IM_COL32(164, 187, 255, 255));
                        drawList->AddLine(ImVec2(bookBase.x - 6, bookBase.y + 5), ImVec2(bookBase.x + 6, bookBase.y + 5), IM_COL32(164, 187, 255, 255), 2);
                        const std::string keyboardName = WideToUTF8(g_BackgroundKeyboard.DeviceName(g_BackgroundKeyboard.DeviceIndex()));
                        const std::string keyboardCaption = keyboardName.empty() ? "CHỌN BÀN PHÍM" : Utf8Truncate(keyboardName, 23);
                        const char* libraryLabel = keyboardCaption.c_str();
                        const float libraryFontSize = 17.0f * scaleFactor;
                        const ImVec2 libraryLabelSize = g_FontKey->CalcTextSizeA(libraryFontSize, FLT_MAX, 0.0f, libraryLabel);
                        const float textAreaMin = bookBase.x + 17.0f;
                        const float textAreaWidth = libraryMax.x - 12.0f - textAreaMin;
                        drawList->AddText(g_FontKey, libraryFontSize,
                            ImVec2(textAreaMin + (textAreaWidth - libraryLabelSize.x) * 0.5f,
                                libraryMin.y + (unitH - libraryLabelSize.y) * 0.5f),
                            IM_COL32(238, 241, 255, 255), libraryLabel);
                    }
                    if (libraryHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (openLibrary) ImGui::OpenPopup("##keyboardDevice");
                    DrawKeyboardDevicePicker("##keyboardDevice", false);
                    ImGui::PopID();
                }
                else if (i == 68) {
                    const float volW = keyW;
                    ImVec2 vMin(currentX, currentY), vMax(currentX + volW, currentY + unitH);
                    if (matteKeyboard) {
                        DrawMatteKey(drawList, vMin, vMax, scaleFactor);
                        const char* label = UiIsEnglish() ? "Master volume" : "Volume tổng";
                        const float fontSize = 16.0f * scaleFactor;
                        const float midY = vMin.y + unitH * .5f;
                        const float labelX = vMin.x + 16.0f * scaleFactor;
                        const float labelWidth = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label).x;
                        const float sliderX = labelX + labelWidth + 20.0f * scaleFactor;
                        const float valueEndX = vMax.x - 16.0f * scaleFactor;
                        drawList->AddText(g_FontKey, fontSize, ImVec2(labelX, midY - fontSize * .5f),
                            kMatteKeyboardText, label);
                        ImGui::SetCursorScreenPos(ImVec2(sliderX, vMin.y));
                        ImGui::PushFont(g_FontKeySub, fontSize);
                        if (DrawMatteSlider(drawList, "##sbMasterVol", g_OutputVolPercent, 0.0f, 100.0f, "%.0f%%",
                            valueEndX - sliderX - 54.0f * scaleFactor, unitH, scaleFactor)) {
                            ApplySafeOutputRouting();
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master output volume (headphones and game)");
                        ImGui::PopFont();
                        char value[16];
                        std::snprintf(value, sizeof(value), "%.0f%%", g_OutputVolPercent);
                        const float valueW = g_FontKeySub->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, value).x;
                        drawList->AddText(g_FontKeySub, fontSize, ImVec2(valueEndX - valueW, midY - fontSize * .5f),
                            kMatteKeyboardMuted, value);
                    } else {
                        ImVec4 vgl = ComputeRGBGlow(vMin.x, vMin.y, time);
                        drawList->AddRectFilled(ImVec2(vMin.x, vMin.y + 3), ImVec2(vMax.x, vMax.y + 4), IM_COL32(0, 0, 0, 110), g_Theme.cornerRadius);
                        drawList->AddRect(ImVec2(vMin.x - 2, vMin.y - 2), ImVec2(vMax.x + 2, vMax.y + 2), ImColor(vgl.x, vgl.y, vgl.z, 0.45f), g_Theme.cornerRadius + 2.0f, 0, 2.0f);
                        ImGui::SetCursorScreenPos(vMin);
                        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, g_Theme.cornerRadius);
                        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, g_Theme.cornerRadius);
                        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f, std::max(2.0f, (unitH - ImGui::GetFontSize()) * 0.5f)));
                        ImGui::PushStyleColor(ImGuiCol_FrameBg, g_Theme.keycapSurface);
                        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.16f, 0.23f, 0.33f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.19f, 0.27f, 0.38f, 1.0f));
                        ImGui::SetNextItemWidth(volW);
                        if (ImGui::SliderFloat("##sbMasterVol", &g_OutputVolPercent, 0.0f, 100.0f, "Volume: %.0f%%")) {
                            ApplySafeOutputRouting();
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Master output volume (headphones and game)");
                        ImGui::PopStyleColor(3);
                        ImGui::PopStyleVar(3);
                    }
                }
                else if (i == 69) {
                    const float totW = 4.0f * keyW + 3.0f * gap;
                    const float cellW = (totW - 2.0f * gap) / 3.0f;
                    const std::string hkAuto = HotkeyToString(g_Hotkeys[HK_AUTO]);
                    const std::string hkHear = HotkeyToString(g_Hotkeys[HK_HEAR]);
                    const std::string hkKey = HotkeyToString(g_Hotkeys[HK_KEYBOARD]);
                    const ImVec2 cellSz(cellW, unitH);
                    DrawSwitchCell("##swAuto", "Auto", hkAuto.c_str(), &g_AutoMode,
                        ImVec2(currentX, currentY), cellSz, scaleFactor, time,
                        "Auto: tự động ngắt âm thanh cũ khi bấm âm thanh mới.");
                    DrawSwitchCell("##swHear", "Hear Music", hkHear.c_str(), &g_HearMeme,
                        ImVec2(currentX + cellW + gap, currentY), cellSz, scaleFactor, time,
                        "Hear Music: nghe lại nhạc / âm thanh meme trên tai nghe của bạn.");
                    DrawSwitchCell("##swKeyboard", "Keyboard", hkKey.c_str(), &g_KeyboardEnabled,
                        ImVec2(currentX + 2.0f * (cellW + gap), currentY), cellSz, scaleFactor, time,
                        "Keyboard: cho phép dùng bàn phím để phát âm thanh khi đang chơi game.");
                }
                currentX += keyW + gap;
                if (i + 1 == rowBreaks[currentRow]) {
                    currentRow++;
                    currentX = canvasPos.x + shiftRight;
                    currentY += unitH + gap;
                }
                continue;
            }

            ImGui::SetCursorScreenPos(pMin);
            ImGui::PushID(i);

            bool pressed = ImGui::InvisibleButton("##key", ImVec2(keyW, unitH));
            bool hovered = ImGui::IsItemHovered();
            bool active = ImGui::IsItemActive();

            if (isEnter && ImGui::BeginPopupContextItem("##stopKeyMenu")) {
                if (ImGui::MenuItem(UiText("Đổi phím dừng âm"))) {
                    g_CaptureAction.store(HK_STOP);
                }
                if (ImGui::MenuItem(UiText(g_StopShortcutEnabled ? "Tắt phím dừng âm" : "Bật phím dừng âm"))) {
                    if (!g_Hotkeys[HK_STOP].vk) g_CaptureAction.store(HK_STOP);
                    else g_StopShortcutEnabled = !g_StopShortcutEnabled;
                    SaveHotkeys();
                }
                ImGui::EndPopup();
            }
            if (isRewindKey) DrawDjBackSecondsMenu();

            if (!isSpecial && s.state != MemeState::EMPTY) {
                ImGui::SetNextWindowSize(ImVec2(300.0f, 0.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
                ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.050f, 0.062f, 0.105f, 0.99f));
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.30f, 0.38f, 1.0f, 0.45f));
                bool ctxOpen = ImGui::BeginPopupContextItem("##keyCtxMenu");
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar(3);
                if (ctxOpen) {
                    g_SelectedKeySlot = i;
                    SyncRightPanelFromSlot(i);

                    ImDrawList* cdl = ImGui::GetWindowDrawList();
                    const float rowW = 280.0f;
                    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 4.0f));

                    {
                        ImVec2 hp = ImGui::GetCursorScreenPos();
                        const float bs = 40.0f;
                        ImVec2 bMin = hp, bMax(hp.x + bs, hp.y + bs);
                        ImVec4 gl = ComputeRGBGlow(bMin.x, bMin.y, time);
                        cdl->AddRectFilled(ImVec2(bMin.x, bMin.y + 3.0f), ImVec2(bMax.x, bMax.y + 4.0f), IM_COL32(0, 0, 0, 110), 9.0f);
                        cdl->AddRect(ImVec2(bMin.x - 2.0f, bMin.y - 2.0f), ImVec2(bMax.x + 2.0f, bMax.y + 2.0f), ImColor(gl.x, gl.y, gl.z, 0.85f), 10.0f, 0, 2.0f);
                        cdl->AddRectFilled(bMin, bMax, ImColor(g_Theme.keycapSurface), 9.0f);
                        cdl->AddLine(ImVec2(bMin.x + 6.0f, bMin.y + 2.0f), ImVec2(bMax.x - 6.0f, bMin.y + 2.0f), IM_COL32(255, 255, 255, 40), 1.3f);
                        float fs = 20.0f;
                        ImVec2 ts = g_FontKey->CalcTextSizeA(fs, FLT_MAX, 0.0f, key.label);
                        if (ts.x > bs - 8.0f) { fs *= (bs - 8.0f) / ts.x; ts = g_FontKey->CalcTextSizeA(fs, FLT_MAX, 0.0f, key.label); }
                        cdl->AddText(g_FontKey, fs, ImVec2(bMin.x + (bs - ts.x) * 0.5f, bMin.y + (bs - ts.y) * 0.5f), ImColor(g_Theme.keycapText), key.label);

                        std::string nm = Utf8Truncate(s.displayName, 24);
                        cdl->AddText(g_FontKey, 17.0f, ImVec2(hp.x + bs + 12.0f, hp.y + 2.0f), IM_COL32(245, 248, 255, 255), nm.c_str());
                        float clipLen = ((s.endTime > 0.0f) ? s.endTime : s.totalDuration) - s.startTime;
                        if (clipLen < 0.0f) clipLen = 0.0f;
                        char meta[64];
                        snprintf(meta, sizeof(meta), "Phim %s  |  %.1fs", key.label, clipLen);
                        cdl->AddText(g_FontKeySub, 12.5f, ImVec2(hp.x + bs + 12.0f, hp.y + 24.0f), IM_COL32(135, 150, 185, 255), meta);
                        ImGui::Dummy(ImVec2(rowW, bs + 2.0f));

                        ImVec2 dp = ImGui::GetCursorScreenPos();
                        cdl->AddLine(ImVec2(dp.x, dp.y + 1.0f), ImVec2(dp.x + rowW, dp.y + 1.0f), IM_COL32(255, 255, 255, 22), 1.0f);
                        ImGui::Dummy(ImVec2(rowW, 6.0f));
                    }

                    if (DrawCtxActionRow("##ctxChange", "Đổi file nhạc", "Chọn file âm thanh khác", 0, IM_COL32(78, 175, 255, 255), rowW)) {
                        std::string newPath = OpenAudioFile(hwnd);
                        if (!newPath.empty()) {
                            if (gEngine->changeSound(i, newPath)) SetSlotSourceUrl(i, {});
                            SyncRightPanelFromSlot(i);
                        }
                        ImGui::CloseCurrentPopup();
                    }

                    if (DrawCtxActionRow("##ctxSwap", "Hoán đổi vị trí", "Chọn phím khác để đổi nhạc", 1, IM_COL32(255, 190, 60, 255), rowW)) {
                        g_SwapSourceSlot = i;
                        ImGui::CloseCurrentPopup();
                    }

                    {
                        ImVec2 dp = ImGui::GetCursorScreenPos();
                        cdl->AddLine(ImVec2(dp.x, dp.y + 1.0f), ImVec2(dp.x + rowW, dp.y + 1.0f), IM_COL32(255, 255, 255, 22), 1.0f);
                        ImGui::Dummy(ImVec2(rowW, 6.0f));
                    }

                    if (DrawCtxActionRow("##ctxDelete", "Xóa khỏi phím", "Xóa nhạc và file của phím này", 2, IM_COL32(255, 85, 100, 255), rowW)) {
                        gEngine->deleteSound(i, true);
                        SetSlotSourceUrl(i, {});
                        SyncRightPanelFromSlot(i);
                        ImGui::CloseCurrentPopup();
                    }

                    ImGui::PopStyleVar();
                    ImGui::EndPopup();
                }
            }

            ImVec2 drawMin = pMin;
            ImVec2 drawMax = pMax;
            bool toggleOn = false;
            if (isToggleKey) toggleOn = (i == 65) ? g_AutoMode : ((i == 66) ? g_HearMeme : g_KeyboardEnabled);

            if (matteKeyboard) {
                const bool assigned = !isSpecial && s.state != MemeState::EMPTY;
                const bool selected = !isSpecial && (g_SwapSourceSlot == i || (assigned && g_SelectedKeySlot == i));
                DrawMatteKey(drawList, drawMin, drawMax, scaleFactor, hovered, active, assigned,
                    selected, assigned && s.state == MemeState::PLAYING);
                if (isEnter) {
                    drawList->AddRectFilled(drawMin, drawMax, IM_COL32(150, 38, 52, 255), 8.0f * scaleFactor);
                    drawList->AddRect(drawMin, drawMax, IM_COL32(255, 118, 132, 210), 8.0f * scaleFactor);
                }
            } else {
                drawList->AddRectFilled(
                    ImVec2(pMin.x, pMin.y + 3),
                    ImVec2(pMax.x, pMax.y + 4),
                    IM_COL32(0, 0, 0, 110),
                    g_Theme.cornerRadius
                );

                ImVec4 rgbGlow = ComputeRGBGlow(currentX, currentY, time);
                float glowAlpha = 0.0f;
                if (active) glowAlpha = 0.9f;
                else if (hovered) glowAlpha = 0.6f;
                else if (s.state == MemeState::ASSIGNED && s.state != MemeState::PLAYING) glowAlpha = 0.35f;

                if (isToggleKey) {
                    bool tOn = (i == 65) ? g_AutoMode : ((i == 66) ? g_HearMeme : g_KeyboardEnabled);
                    glowAlpha = tOn ? (active ? 0.95f : 0.8f) : (hovered ? 0.5f : 0.0f);
                }
                if (glowAlpha > 0.0f && !isEnter) {
                    ImU32 glowCol = ImColor(rgbGlow.x, rgbGlow.y, rgbGlow.z, glowAlpha);
                    drawList->AddRect(
                        ImVec2(pMin.x - 2, pMin.y - 2),
                        ImVec2(pMax.x + 2, pMax.y + 2),
                        glowCol, g_Theme.cornerRadius + 2.0f, 0, 2.5f
                    );
                }

                ImU32 bgCol = ImColor(g_Theme.keycapBase);
                // ===== SỬA: tách Enter (đỏ đậm) và MyInstants (đỏ nhạt san hô) =====
                if (isEnter) {
                    bgCol = active ? IM_COL32(235, 45, 65, 255)
                        : (hovered ? IM_COL32(215, 38, 58, 255) : IM_COL32(185, 30, 48, 255));
                }
                else if (isStoreKey) {
                    bgCol = active ? IM_COL32(90, 76, 158, 255) : (hovered ? IM_COL32(66, 59, 125, 255) : IM_COL32(43, 42, 87, 255));
                }
                else if (isToggleKey) {
                    bgCol = toggleOn ? (active ? IM_COL32(60, 76, 200, 255) : (hovered ? IM_COL32(52, 66, 185, 255) : IM_COL32(44, 58, 165, 255)))
                        : (hovered ? (ImU32)ImColor(g_Theme.keycapSurface) : (ImU32)ImColor(g_Theme.keycapBase));
                }
                else if (isVolumeFunctionKey) {
                    bgCol = hovered ? IM_COL32(52, 76, 112, 255) : IM_COL32(38, 56, 86, 255);
                }
                else if (s.state == MemeState::ASSIGNED || s.state == MemeState::PLAYING) {
                    bgCol = ImColor(g_Theme.keycapSurface);
                }

                if (active) { drawMin.y += 3.0f; drawMax.y += 3.0f; }

                if (isStoreKey) {
                    drawList->AddRectFilled(ImVec2(drawMin.x, drawMin.y + 3.0f),
                        ImVec2(drawMax.x, drawMax.y + 4.0f), IM_COL32(0, 0, 0, 115), g_Theme.cornerRadius);
                    const ImU32 top = hovered ? IM_COL32(79, 72, 145, 255) : IM_COL32(56, 53, 111, 255);
                    const ImU32 bottom = hovered ? IM_COL32(48, 46, 100, 255) : IM_COL32(35, 36, 76, 255);
                    drawList->AddRectFilledMultiColor(drawMin, drawMax, top, top, bottom, bottom);
                }

                // ===== SỬA: viền cũng đổi theo tông =====
                ImU32 borderCol = isEnter ? IM_COL32(255, 90, 110, hovered ? 180 : 120)
                    : (isStoreKey ? IM_COL32(166, 147, 255, hovered ? 220 : 135)
                        : IM_COL32(255, 255, 255, 20));
                if (isStoreKey) {
                    drawList->AddRect(drawMin, drawMax, borderCol, g_Theme.cornerRadius, 0, 1.2f);
                    drawList->AddLine(ImVec2(drawMin.x + 6, drawMin.y + 2), ImVec2(drawMax.x - 6, drawMin.y + 2), IM_COL32(255,255,255,35), 1.5f);
                } else {
                    DrawKeyboardKeyFace(drawList, drawMin, drawMax, bgCol, borderCol);
                }

                if (isStoreKey) {
                    const float iconX = drawMin.x + 22.0f;
                    const float iconY = drawMin.y + unitH * 0.5f;
                    drawList->AddCircleFilled(ImVec2(iconX - 4.0f, iconY + 5.0f), 3.2f, IM_COL32(202, 187, 255, 255));
                    drawList->AddLine(ImVec2(iconX - 1.0f, iconY + 5.0f), ImVec2(iconX - 1.0f, iconY - 8.0f), IM_COL32(202, 187, 255, 255), 2.2f);
                    drawList->AddLine(ImVec2(iconX - 1.0f, iconY - 8.0f), ImVec2(iconX + 7.0f, iconY - 5.0f), IM_COL32(202, 187, 255, 255), 2.2f);
                    drawList->AddLine(ImVec2(iconX + 10.0f, iconY - 3.0f), ImVec2(iconX + 10.0f, iconY + 4.0f), IM_COL32(220, 209, 255, 220), 1.7f);
                    drawList->AddLine(ImVec2(iconX + 14.0f, iconY - 6.0f), ImVec2(iconX + 14.0f, iconY + 7.0f), IM_COL32(220, 209, 255, 180), 1.7f);
                }

                if (!isSpecial && g_SwapSourceSlot == i) {
                    drawList->AddRect(
                        ImVec2(pMin.x - 3.0f, pMin.y - 3.0f),
                        ImVec2(pMax.x + 3.0f, pMax.y + 3.0f),
                        IM_COL32(255, 190, 0, 255),
                        g_Theme.cornerRadius + 2.0f, 0, 3.0f
                    );
                }
                else if (!isSpecial && g_SelectedKeySlot == i) {
                    drawList->AddRect(
                        ImVec2(pMin.x - 2.5f, pMin.y - 2.5f),
                        ImVec2(pMax.x + 2.5f, pMax.y + 2.5f),
                        IM_COL32(78, 175, 255, 230),
                        g_Theme.cornerRadius + 2.0f, 0, 2.2f
                    );
                }

                if (s.state == MemeState::PLAYING && !isSpecial) {
                    drawList->AddRect(
                        ImVec2(pMin.x - 3.0f, pMin.y - 3.0f),
                        ImVec2(pMax.x + 3.0f, pMax.y + 3.0f),
                        IM_COL32(255, 45, 75, 255),
                        g_Theme.cornerRadius + 2.0f, 0, 3.0f
                    );
                }
            }

            const ImU32 textCol = matteKeyboard ? kMatteKeyboardText : (ImU32)ImColor(g_Theme.keycapText);

            if (isVolumeFunctionKey) {
                const char* volumeLabel = isVolumeDownKey ? "VOL -" : "VOL +";
                ImVec2 labelSize = g_FontKey->CalcTextSizeA(16.0f * scaleFactor, FLT_MAX, 0.0f, volumeLabel);
                ImVec2 labelPos(drawMin.x + (keyW - labelSize.x) * 0.5f, drawMin.y + (unitH - labelSize.y) * 0.5f);
                drawList->AddText(g_FontKey, 16.0f * scaleFactor, labelPos,
                    matteKeyboard ? kMatteKeyboardText : IM_COL32(205, 225, 255, 255), volumeLabel);
            }
            else if (isEnter) {
                std::string binding = g_CaptureAction.load() == HK_STOP ? UiText("Nhấn phím...") : HotkeyToString(g_Hotkeys[HK_STOP]);
                float fontSize = 17.0f * scaleFactor;
                ImVec2 enterSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, binding.c_str());
                if (enterSize.x > keyW - 4) {
                    fontSize *= (keyW - 4) / enterSize.x;
                    enterSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, binding.c_str());
                }
                ImVec2 enterPos(drawMin.x + (keyW - enterSize.x) * 0.5f, drawMin.y + (matteKeyboard ? 8.0f : 12.0f) * scaleFactor);
                drawList->AddText(g_FontKey, fontSize, enterPos, IM_COL32(255, 255, 255, 245), binding.c_str());

                const char* state = g_StopShortcutEnabled
                    ? UiText("Dừng âm")
                    : UiText("Phím tắt đã tắt");
                ImVec2 stopSize = g_FontKeySub->CalcTextSizeA(14.0f * scaleFactor, FLT_MAX, 0.0f, state);
                ImVec2 stopPos(drawMin.x + (keyW - stopSize.x) * 0.5f, drawMin.y + unitH - stopSize.y - (matteKeyboard ? 6.0f : 12.0f) * scaleFactor);
                drawList->AddText(g_FontKeySub, 14.0f * scaleFactor, stopPos,
                    matteKeyboard ? kMatteKeyboardMuted : IM_COL32(255, 215, 215, 240), state);
            }
            else if (isRewindKey) {
                char rewindLabel[24];
                std::snprintf(rewindLabel, sizeof(rewindLabel), "TUA -%ds", g_DjBackSeconds);
                const float fontSize = 14.0f * scaleFactor;
                const ImVec2 labelSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, rewindLabel);
                drawList->AddText(g_FontKey, fontSize,
                    ImVec2(drawMin.x + (keyW - labelSize.x) * .5f, drawMin.y + (unitH - labelSize.y) * .5f),
                    matteKeyboard ? kMatteKeyboardText : IM_COL32(205, 225, 255, 255), rewindLabel);
            }
            else if (isStoreKey) {
                const char* storeLabel = "MyInstants";
                const float fontSize = 18.0f * scaleFactor;
                const ImVec2 labelSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, storeLabel);
                const float textX = matteKeyboard ? drawMin.x + (keyW - labelSize.x) * 0.5f
                    : drawMin.x + 42.0f + (keyW - 50.0f - labelSize.x) * 0.5f;
                drawList->AddText(g_FontKey, fontSize,
                    ImVec2(textX, drawMin.y + (unitH - labelSize.y) * 0.5f),
                    matteKeyboard ? kMatteKeyboardText : IM_COL32(243, 240, 255, 255), storeLabel);
            }
            else if (isToggleKey) {
                const char* tName = (i == 65) ? "Auto" : ((i == 66) ? "Hear Music" : "Keyboard");
                const int hkIdx = (i == 65) ? HK_AUTO : ((i == 66) ? HK_HEAR : HK_KEYBOARD);
                std::string hkText = HotkeyToString(g_Hotkeys[hkIdx]);
                float sf = 13.0f * scaleFactor;
                ImVec2 subSz = g_FontKeySub->CalcTextSizeA(sf, FLT_MAX, 0.0f, hkText.c_str());
                if (subSz.x > keyW - 8.0f) { sf *= (keyW - 8.0f) / subSz.x; subSz = g_FontKeySub->CalcTextSizeA(sf, FLT_MAX, 0.0f, hkText.c_str()); }
                drawList->AddText(g_FontKeySub, sf, ImVec2(drawMin.x + (keyW - subSz.x) * 0.5f, drawMin.y + 6.0f * scaleFactor), IM_COL32(140, 180, 210, 200), hkText.c_str());
                float mf = 16.0f * scaleFactor;
                ImVec2 mSz = g_FontKey->CalcTextSizeA(mf, FLT_MAX, 0.0f, tName);
                if (mSz.x > keyW - 8.0f) { mf *= (keyW - 8.0f) / mSz.x; mSz = g_FontKey->CalcTextSizeA(mf, FLT_MAX, 0.0f, tName); }
                ImU32 tCol = toggleOn ? IM_COL32(120, 255, 170, 255) : IM_COL32(150, 165, 195, 255);
                drawList->AddText(g_FontKey, mf, ImVec2(drawMin.x + (keyW - mSz.x) * 0.5f, drawMin.y + unitH - mSz.y - 10.0f * scaleFactor), tCol, tName);
            }
            else if (s.state == MemeState::EMPTY) {
                ImVec2 textSize = g_FontKey->CalcTextSizeA(18.0f * scaleFactor, FLT_MAX, 0.0f, key.label);
                ImVec2 textPos(drawMin.x + (keyW - textSize.x) * 0.5f, drawMin.y + (unitH - textSize.y) * 0.5f);
                drawList->AddText(g_FontKey, 18.0f * scaleFactor, textPos, textCol, key.label);
            }
            else {
                ImVec2 mainSize = g_FontKey->CalcTextSizeA(18.0f * scaleFactor, FLT_MAX, 0.0f, key.label);
                ImVec2 mainPos(drawMin.x + (keyW - mainSize.x) * 0.5f, drawMin.y + 11.0f * scaleFactor);
                drawList->AddText(g_FontKey, 18.0f * scaleFactor, mainPos, textCol, key.label);

                if (matteKeyboard) {
                    DrawMatteSoundName(drawList, drawMin, drawMax, scaleFactor, s.displayName);
                } else {
                    std::string shortName = Utf8Truncate(s.displayName, 12);
                    ImVec2 nameSize = g_FontKeySub->CalcTextSizeA(13.0f * scaleFactor, FLT_MAX, 0.0f, shortName.c_str());
                    ImVec2 namePos(drawMin.x + (keyW - nameSize.x) * 0.5f, drawMin.y + unitH - nameSize.y - 8.0f * scaleFactor);
                    drawList->AddText(g_FontKeySub, 13.0f * scaleFactor, namePos, IM_COL32(255, 255, 255, 230), shortName.c_str());
                }
            }

            if (KEY_CODES[i] == VK_OEM_MINUS && hovered) {
                ImGui::SetTooltip("Phím -: giảm âm lượng âm thanh đang chọn 10%%.");
            }
            else if (KEY_CODES[i] == VK_OEM_PLUS && hovered) {
                ImGui::SetTooltip("Phím =: tăng âm lượng âm thanh đang chọn 10%%.");
            }
            else if (isEnter && hovered) {
                ImGui::SetTooltip("%s", UiText("Nhấp để tạm dừng / phát tiếp từ đúng vị trí."));
            }
            else if (isRewindKey && hovered) {
                ImGui::SetTooltip("Tua lùi nhạc đang phát %d giây; bấm chuột phải để đổi.", g_DjBackSeconds);
            }
            else if (isStoreKey && hovered) {
                ImGui::SetTooltip(UiText("MyInstants (tìm VALORANT)"));
            }
            else if (isToggleKey && hovered) {
                if (i == 65) ImGui::SetTooltip("Auto: tự động ngắt âm thanh cũ khi bấm âm thanh mới.");
                else if (i == 66) ImGui::SetTooltip("Hear Music: nghe lại nhạc / âm thanh meme trên tai nghe của bạn.");
                else ImGui::SetTooltip("Keyboard: cho phép dùng bàn phím để phát âm thanh khi đang chơi game.");
            }
            else if (!isSpecial && g_SwapSourceSlot != -1 && hovered) {
                ImGui::SetTooltip("Nhan vao phim [%s] de doi/trao nhac voi phim [%s]", key.label, KEY_LAYOUT[g_SwapSourceSlot].label);
            }

            if (pressed) {
                if (isVolumeFunctionKey) {
                    AdjustSelectedSoundVolume(isVolumeDownKey ? -0.1f : 0.1f);
                }
                else if (isEnter) {
                    ToggleStopPlayback();
                }
                else if (isRewindKey) {
                    RewindCurrentTrack();
                }
                else if (isStoreKey) {
                    ShellExecuteA(NULL, "open", "https://www.myinstants.com/en/search/?name=VALORANT", NULL, NULL, SW_SHOWNORMAL);
                }
                else if (isToggleKey) {
                    if (i == 65) g_AutoMode = !g_AutoMode;
                    else if (i == 66) g_HearMeme = !g_HearMeme;
                    else g_KeyboardEnabled = !g_KeyboardEnabled;
                }
                else if (g_SwapSourceSlot != -1) {
                    if (g_SwapSourceSlot != i) {
                        gEngine->swapSlots(g_SwapSourceSlot, i, KEY_CODES[g_SwapSourceSlot], KEY_CODES[i]);
                        SwapSlotSourceUrls(g_SwapSourceSlot, i);
                    }
                    g_SelectedKeySlot = i;
                    g_SwapSourceSlot = -1;
                    SyncRightPanelFromSlot(i);
                }
                else {
                    if (s.state == MemeState::EMPTY) {
                        if (!g_ShowStartupModal) {
                            g_EmptyKeyTargetSlot = i;
                            g_ShowEmptyKeyChoiceModal = true;
                        }
                    }
                    else {
                        g_SelectedKeySlot = i;
                        SyncRightPanelFromSlot(i);
                        ToggleSoundboardTrack(i);
                    }
                }
            }

            ImGui::PopID();
            currentX += keyW + gap;

            if (i + 1 == rowBreaks[currentRow]) {
                currentRow++;
                currentX = canvasPos.x + shiftRight;
                currentY += unitH + gap;
            }
        }

        gEngine->setAutoCut(g_AutoMode && !g_ShowDjStudio);
        gEngine->setHearMeme(g_HearMeme);

        // Keep the navigation cluster and numeric keypad at the same positions in every mode.
        const int numpadSlots[] = {88,84,85,86,73,74,75,87,76,77,78,79,80,81,82,83};
        const char* numpadLabels[] = {"Num","/","*","-","7","8","9","+","4","5","6","1","2","3","0","."};
        const int padRows[] = {0,0,0,0,1,1,1,1,2,2,2,3,3,3,4,4};
        const int padCols[] = {0,1,2,3,0,1,2,3,0,1,2,0,1,2,0,2};
        const auto drawAuxKey = [&](int slot, const char* label, ImVec2 pos, ImVec2 keySize) {
            const int binding = g_ShowPiano ? PianoBindingForKey(KEY_CODES[slot]) : -1;
            if (binding >= 0) {
                DrawPianoComputerKey(binding, pos, keySize, scaleFactor);
                return;
            }
            ImGui::SetCursorScreenPos(pos);
            ImGui::PushID(6000 + slot);
            const bool assigned = gEngine->getSlot(slot).state != MemeState::EMPTY;
            const ImVec2 keyPos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##auxKey", keySize)) {
                g_SelectedKeySlot = slot;
                SyncRightPanelFromSlot(slot);
                if (assigned) ToggleSoundboardTrack(slot);
                else { g_EmptyKeyTargetSlot = slot; g_ShowEmptyKeyChoiceModal = true; }
            }
            const bool keyHovered = ImGui::IsItemHovered();
            const bool keyActive = ImGui::IsItemActive();
            if (ImGui::BeginPopupContextItem("##numpadMenu")) {
                g_SelectedKeySlot = slot;
                if (ImGui::MenuItem(assigned ? "Đổi file nhạc" : "Thêm file nhạc")) {
                    const std::string path = OpenAudioFile(hwnd);
                    if (!path.empty()) {
                        const bool imported = assigned ? gEngine->changeSound(slot, path)
                            : gEngine->importSound(slot, path, KEY_CODES[slot]);
                        if (imported) SetSlotSourceUrl(slot, {});
                        SyncRightPanelFromSlot(slot);
                    }
                }
                if (assigned && ImGui::MenuItem("Xóa nhạc khỏi phím")) {
                    gEngine->deleteSound(slot, true);
                    SetSlotSourceUrl(slot, {});
                }
                ImGui::EndPopup();
            }
            const ImVec2 keyEnd(keyPos.x + keySize.x, keyPos.y + keySize.y);
            if (matteKeyboard) {
                const auto& sound = gEngine->getSlot(slot);
                const bool hasSound = sound.state != MemeState::EMPTY;
                DrawMatteKey(drawList, keyPos, keyEnd, scaleFactor, keyHovered, keyActive, hasSound,
                    hasSound && g_SelectedKeySlot == slot, sound.state == MemeState::PLAYING);
                const float fontSize = 18.0f * scaleFactor;
                const ImVec2 labelSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
                const float y = hasSound ? keyPos.y + 11.0f * scaleFactor : keyPos.y + (keySize.y - labelSize.y) * .5f;
                drawList->AddText(g_FontKey, fontSize, ImVec2(keyPos.x + (keySize.x - labelSize.x) * .5f, y),
                    kMatteKeyboardText, label);
                if (hasSound) DrawMatteSoundName(drawList, keyPos, keyEnd, scaleFactor, sound.displayName);
                ImGui::PopID();
                return;
            }
            const ImVec2 offset(0, keyActive ? 3.0f : 0.0f);
            const ImVec2 capMin(keyPos.x, keyPos.y + offset.y), capMax(keyEnd.x, keyEnd.y + offset.y);
            drawList->AddRectFilled(ImVec2(capMin.x, capMin.y + 3), ImVec2(capMax.x, capMax.y + 4), IM_COL32(0,0,0,110), g_Theme.cornerRadius);
            DrawKeyboardKeyFace(drawList, capMin, capMax, ImColor(assigned ? g_Theme.keycapSurface : g_Theme.keycapBase), IM_COL32(255,255,255,20));
            if (keyHovered || assigned || g_SelectedKeySlot == slot) {
                const ImVec4 glow = ComputeRGBGlow(keyPos.x, keyPos.y, time);
                drawList->AddRect(ImVec2(keyPos.x - 2,keyPos.y - 2), ImVec2(keyEnd.x + 2,keyEnd.y + 2), ImColor(glow.x,glow.y,glow.z,keyHovered ? .8f : .4f), g_Theme.cornerRadius + 2, 0, 2.0f);
            }
            const float labelSize = 18.0f * scaleFactor;
            const ImVec2 ts = g_FontKey->CalcTextSizeA(labelSize, FLT_MAX, 0, label);
            drawList->AddText(g_FontKey, labelSize, ImVec2(capMin.x + (keySize.x-ts.x)*.5f, capMin.y + (keySize.y-ts.y)*.5f), ImColor(g_Theme.keycapText), label);
            if (assigned && keySize.y > 35) {
                const std::string title = Utf8Truncate(gEngine->getSlot(slot).displayName, 8);
                const ImVec2 textSize = g_FontKeySub->CalcTextSizeA(11.0f, keySize.x - 4, 0, title.c_str());
                drawList->AddText(g_FontKeySub, 11.0f, ImVec2(keyPos.x + (keySize.x - textSize.x)*.5f, keyEnd.y - 13), IM_COL32(220,230,245,255), title.c_str());
            }
            ImGui::PopID();
        };
        constexpr int firstNavSlot = 89;
        if (!g_ShowPiano) {
            const int infoSlot = g_ShowDjStudio ? g_DjTracks[g_DjControlDeck] : g_SelectedKeySlot;
            const auto& info = gEngine->getSlot(std::clamp(infoSlot, 0, AudioEngine::MAX_SLOTS - 1));
            const ImVec2 infoMin(extraX, canvasPos.y);
            const ImVec2 infoMax(extraX + navWidth, canvasPos.y + totalKeyboardH);
            const auto& colors = KeyboardColors();
            const ImU32 outline = colors.border;
            const ImU32 mutedText = IM_COL32(184, 189, 198, 255);
            const ImU32 mainText = IM_COL32(242, 243, 245, 255);
            const float radius = 8.0f * scaleFactor;
            drawList->AddRectFilled(infoMin, infoMax, colors.panel, radius);
            drawList->AddRect(infoMin, infoMax, outline, radius);

            const float inset = 16.0f * scaleFactor;
            const float labelFont = 15.0f * scaleFactor;
            const float left = infoMin.x + inset;
            const float right = infoMax.x - inset;
            const float maxDuration = std::max(0.0f, info.totalDuration);
            const bool hasInfoSound = info.state != MemeState::EMPTY;
            static int editInfoSlot = -1;
            static float editStart = 0.0f, editEnd = 0.0f, editVolume = 100.0f;
            if (editInfoSlot != infoSlot || !ImGui::IsAnyItemActive()) {
                editInfoSlot = infoSlot;
                editStart = info.startTime;
                editEnd = info.endTime > 0.0f ? info.endTime : info.totalDuration;
                editVolume = std::clamp(info.volume * 100.0f, 0.0f, 300.0f);
            }
            const float nameY = infoMin.y + totalKeyboardH * 0.055f;
            const char* shownName = hasInfoSound ? info.displayName.c_str() : "Chưa chọn âm thanh";
            drawList->PushClipRect(ImVec2(left, infoMin.y), ImVec2(right, infoMax.y), true);
            const float nameFont = 19.0f * scaleFactor;
            const ImVec2 nameSize = g_FontKey->CalcTextSizeA(nameFont, FLT_MAX, 0.0f, shownName);
            const float pencilX = right - 20.0f * scaleFactor;
            drawList->PushClipRect(ImVec2(left, infoMin.y), ImVec2(pencilX - 10.0f * scaleFactor, infoMax.y), true);
            drawList->AddText(g_FontKey, nameFont, ImVec2(left, nameY),
                hasInfoSound ? mainText : mutedText, shownName);
            drawList->PopClipRect();
            ImGui::SetCursorScreenPos(ImVec2(pencilX - 5.0f * scaleFactor, nameY - 4.0f * scaleFactor));
            ImGui::PushID(infoSlot);
            const bool editName = ImGui::InvisibleButton("##editSoundName", ImVec2(24.0f * scaleFactor, 28.0f * scaleFactor));
            const bool pencilHovered = ImGui::IsItemHovered();
            ImGui::PopID();
            const ImU32 pencilColor = pencilHovered ? colors.accent : mutedText;
            drawList->AddRect(ImVec2(pencilX - 5.0f * scaleFactor, nameY + 4.0f * scaleFactor),
                ImVec2(pencilX + 7.0f * scaleFactor, nameY + 16.0f * scaleFactor), pencilColor, 2.0f * scaleFactor, 0, 1.4f * scaleFactor);
            drawList->AddLine(ImVec2(pencilX - 1.0f * scaleFactor, nameY + 14.0f * scaleFactor),
                ImVec2(pencilX + 8.0f * scaleFactor, nameY + 5.0f * scaleFactor), pencilColor, 2.0f * scaleFactor);
            if (editName && hasInfoSound) {
                g_SelectedKeySlot = infoSlot;
                SyncRightPanelFromSlot(infoSlot);
                ImGui::OpenPopup("##editSoundNamePopup");
            }
            ImGui::SetNextWindowPos(ImVec2(pencilX - 190.0f * scaleFactor, nameY + 24.0f * scaleFactor), ImGuiCond_Appearing);
            if (ImGui::BeginPopup("##editSoundNamePopup")) {
                ImGui::SetNextItemWidth(210.0f * scaleFactor);
                ImGui::InputTextWithHint("##soundNameInput", "Tên âm thanh", g_PanelNameBuf, IM_ARRAYSIZE(g_PanelNameBuf));
                if (ImGui::Button("Lưu", ImVec2(72.0f * scaleFactor, 0))) {
                    gEngine->setSoundName(infoSlot, g_PanelNameBuf);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Hủy", ImVec2(72.0f * scaleFactor, 0))) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            drawList->PopClipRect();
            const float dividerY = infoMin.y + totalKeyboardH * 0.21f;
            drawList->AddLine(ImVec2(left, dividerY), ImVec2(right, dividerY), outline);

            ImGui::PushID(infoSlot);
            ImGui::PushFont(g_FontKeySub, labelFont);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scaleFactor);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, mainText);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, colors.input);
            ImGui::PushStyleColor(ImGuiCol_Border, outline);
            static bool editingValue[3]{};
            const auto drawAdjustableRow = [&](int row, const char* title, float* value, float minValue, float maxValue,
                const char* sliderId, const char* inputId, bool volume) {
                const float y = infoMin.y + totalKeyboardH * (0.26f + row * 0.23f);
                const float controlY = y + 32.0f * scaleFactor;
                const float paddingY = 4.0f * scaleFactor;
                const char* numberFormat = volume ? "%.0f%%" : "%.1f s";
                ImGui::BeginDisabled(!hasInfoSound || (!volume && maxDuration <= 0.0f));
                char number[32];
                std::snprintf(number, sizeof(number), numberFormat, *value);
                const float valueWidth = ImGui::CalcTextSize(number).x;
                drawList->AddText(g_FontKeySub, labelFont, ImVec2(left, y + paddingY), ImGui::GetColorU32(mutedText), title);
                const float valueBoxW = 76.0f * scaleFactor;
                const float valueBoxX = right - valueBoxW;
                ImGui::SetCursorScreenPos(ImVec2(left, controlY));
                const bool sliderChanged = DrawMatteSlider(drawList, sliderId, *value, minValue, maxValue,
                    numberFormat, right - left, ImGui::GetFontSize() + 2.0f * paddingY, scaleFactor);
                const bool sliderFinished = ImGui::IsItemDeactivatedAfterEdit();

                const float paddingX = editingValue[row] ? 4.0f * scaleFactor
                    : std::max(0.0f, (valueBoxW - valueWidth) * .5f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(paddingX, paddingY));
                ImGui::SetCursorScreenPos(ImVec2(valueBoxX, y));
                ImGui::SetNextItemWidth(valueBoxW);
                const bool inputChanged = ImGui::InputFloat(inputId, value, 0.0f, 0.0f, numberFormat,
                    ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll);
                editingValue[row] = ImGui::IsItemActive();
                const bool inputFinished = ImGui::IsItemDeactivatedAfterEdit() || inputChanged;
                ImGui::PopStyleVar();
                ImGui::EndDisabled();
                if (volume && (sliderChanged || inputChanged))
                    gEngine->setSoundVolume(infoSlot, std::clamp(*value, 0.0f, 300.0f) / 100.0f, false);
                return sliderFinished || inputFinished;
            };
            const bool startFinished = drawAdjustableRow(0, "Start", &editStart, 0.0f, maxDuration, "##infoStartSlider", "##infoStartInput", false);
            const bool endFinished = drawAdjustableRow(1, "End", &editEnd, 0.0f, maxDuration, "##infoEndSlider", "##infoEndInput", false);
            if (startFinished || endFinished) {
                editStart = std::clamp(editStart, 0.0f, maxDuration);
                editEnd = std::clamp(editEnd, 0.0f, maxDuration);
                if (editEnd <= editStart) {
                    editStart = std::min(editStart, std::max(0.0f, maxDuration - 0.01f));
                    editEnd = std::min(maxDuration, editStart + 0.01f);
                }
                gEngine->setSoundTrim(infoSlot, editStart, editEnd);
            }
            const bool volumeFinished = drawAdjustableRow(2, "Volume", &editVolume, 0.0f, 300.0f,
                "##infoVolumeSlider", "##infoVolumeInput", true);
            if (volumeFinished) gEngine->saveSettings();
            ImGui::PopStyleColor(3);
            ImGui::PopStyleVar(2);
            ImGui::PopFont();
            ImGui::PopID();
        } else {
            for (int i = 0; i < 10; ++i) {
                const auto& key = kPianoBindings[kPianoKeyCount + i];
                drawAuxKey(firstNavSlot + i, key.label,
                    ImVec2(extraX + key.column * (unitW + gap), canvasPos.y + key.row * (unitH + gap)),
                    ImVec2(unitW, unitH));
            }
        }
        for (int n = 0; n < IM_ARRAYSIZE(numpadSlots); ++n) {
            const ImVec2 pos(padOrigin.x + padCols[n] * (unitW + gap), padOrigin.y + padRows[n] * (unitH + gap));
            const ImVec2 size(n == 14 ? unitW * 2 + gap : unitW, n == 7 ? unitH * 2 + gap : unitH);
            const UINT vk = KEY_CODES[numpadSlots[n]];
            if (g_ShowDjStudio && (g_DjNumpadEnabled || vk == VK_NUMLOCK))
                DrawDjNumpadKey(vk, numpadLabels[n], pos, size, scaleFactor);
            else drawAuxKey(numpadSlots[n], numpadLabels[n], pos, size);
        }
        ImGui::SetCursorScreenPos(ImVec2(padOrigin.x + 3 * (unitW + gap), padOrigin.y + 3 * (unitH + gap)));
        const ImVec2 enterPos = ImGui::GetCursorScreenPos();
        const ImVec2 enterSize(unitW, unitH * 2 + gap);
        if (g_ShowPiano) {
            DrawPianoComputerKey(PianoBindingForKey(BackgroundKeyboard::KeypadEnter), enterPos, enterSize, scaleFactor);
        } else if (g_ShowDjStudio) {
            DrawDjNumpadKey(BackgroundKeyboard::KeypadEnter, "Enter", enterPos, enterSize, scaleFactor);
        } else {
            if (ImGui::InvisibleButton("##numpadEnter", enterSize)) ToggleStopPlayback();
            const ImVec2 enterEnd(enterPos.x + enterSize.x, enterPos.y + enterSize.y);
            if (matteKeyboard) {
                DrawMatteKey(drawList, enterPos, enterEnd, scaleFactor, ImGui::IsItemHovered(), ImGui::IsItemActive());
                drawList->AddRectFilled(enterPos, enterEnd,
                    IM_COL32(150, 38, 52, 255), 8.0f * scaleFactor);
                drawList->AddRect(enterPos, enterEnd,
                    IM_COL32(255, 118, 132, 210), 8.0f * scaleFactor);
            } else {
                DrawKeyboardKeyFace(drawList, enterPos, enterEnd,
                    IM_COL32(185, 30, 48, 255), IM_COL32(255, 90, 110, 110));
            }
            const float fontSize = 17.0f * scaleFactor;
            const ImVec2 textSize = g_FontKey->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "Enter");
            drawList->AddText(g_FontKey, fontSize,
                ImVec2(enterPos.x + (enterSize.x - textSize.x) * .5f, enterPos.y + (enterSize.y - textSize.y) * .5f),
                kMatteKeyboardText, "Enter");
        }

        if (g_ShowPiano) {
            const float pianoTop = keyboardTop + totalKeyboardH + platePadding + 10.0f;
            ImGui::SetCursorPos(ImVec2(16, pianoTop));
            const float pianoHeight = std::max(1.0f, ImGui::GetWindowHeight() - pianoTop - 14.0f);
            ImGui::BeginChild("##pianoSection", ImVec2(-16, pianoHeight), true, kFixedPanel);
            RenderModernPiano();
            ImGui::EndChild();
        }

        if (!g_ShowPiano) {
            ImGui::SetCursorPos(ImVec2(16, keyboardTop + totalKeyboardH + 18.0f));
            ImDrawList* meterDraw = ImGui::GetWindowDrawList();
            const float meterWidth = std::clamp((ImGui::GetWindowWidth() - 550.0f) * .5f, 70.0f, 250.0f);
            const auto drawMeter = [&](const char* icon, const char* tooltip, float peak, ImU32 activeColor) {
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float centerY = pos.y + 11.0f;
                StudioUI::Icon(icon, ImVec2(pos.x + 9.0f, centerY), 14.0f, activeColor);
                constexpr int count = 18;
                const float gapBetweenDots = (meterWidth - 27.0f) / count;
                const float radius = std::min(3.4f, gapBetweenDots * .32f);
                for (int i = 0; i < count; ++i) {
                    const float threshold = static_cast<float>(i) / count;
                    const ImU32 color = peak > threshold ? activeColor : IM_COL32(46, 55, 72, 255);
                    meterDraw->AddCircleFilled(ImVec2(pos.x + 24.0f + i * gapBetweenDots, centerY), radius, color);
                }
                ImGui::Dummy(ImVec2(meterWidth, 22.0f));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
            };
            const float micPeak = gEngine->running() ? gEngine->micLevel.load(std::memory_order_relaxed) : 0.0f;
            drawMeter("mic", UiIsEnglish() ? "Microphone input" : "Tín hiệu mic", micPeak, IM_COL32(123, 156, 255, 255));
            ImGui::SameLine(0, 16.0f);
            drawMeter("music", UiIsEnglish() ? "Soundboard / DJ music" : "Nhạc Soundboard / DJ",
                gEngine->musicLevel(), IM_COL32(76, 213, 190, 255));
            ImGui::SetCursorPos(ImVec2(16.0f, keyboardTop + totalKeyboardH + 20.0f));
            DrawQuickAudioControls();

            if (!g_UrlStatusMsg.empty()) {
                ImGui::SameLine(0, 12);
                if (g_UrlStatusMsg == "Thanh cong") {
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "Thanh cong");
                }
                else if (g_UrlStatusMsg == "Loi link vui long kiem tra lai") {
                    ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Loi link vui long kiem tra lai");
                }
                else {
                    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f), "%s", g_UrlStatusMsg.c_str());
                }
            }
        }

        if (g_ShowDjStudio) {
            const float djTop = keyboardTop + totalKeyboardH + 48.0f;
            ImGui::SetCursorPos(ImVec2(16, djTop));
            RenderDjConsole(std::max(1.0f, ImGui::GetWindowHeight() - djTop - 12.0f));
        }

        // ===== SỬA: popup ô trống — nới rộng 600px, thêm nút MyInstants =====
        if (!g_ShowStartupModal && g_ShowEmptyKeyChoiceModal && g_EmptyKeyTargetSlot >= 0 && g_EmptyKeyTargetSlot < AudioEngine::MAX_SLOTS) {
            ImGui::OpenPopup("EmptyKeyChoiceModal");
            ImVec2 center = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(600, 142));

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 14));
            if (ImGui::BeginPopupModal("EmptyKeyChoiceModal", NULL, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                ImGui::SetCursorPos(ImVec2(20, 16));
                ImGui::TextColored(ImVec4(0.45f, 0.78f, 1.0f, 1.0f), "THÊM NHẠC VÀO PHÍM [ %s ]", KEY_LAYOUT[g_EmptyKeyTargetSlot].label);

                ImGui::SetCursorPos(ImVec2(600 - 42, 11));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.19f, 0.27f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.24f, 0.32f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.95f, 0.98f, 1.0f));
                if (ImGui::Button("X##closeEmptyModal", ImVec2(30, 28))) {
                    g_ShowEmptyKeyChoiceModal = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleColor(3);

                ImGui::SetCursorPos(ImVec2(20, 50));
                ImGui::Separator();

                ImGui::SetCursorPos(ImVec2(20, 66));

                ImGui::PushStyleColor(ImGuiCol_Button, g_Theme.accentBrand);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.40f, 0.48f, 1.0f, 1.0f));
                if (ImGui::Button("Open Folder##openFolderBtn", ImVec2(180, 52))) {
                    int target = g_EmptyKeyTargetSlot;
                    g_ShowEmptyKeyChoiceModal = false;
                    ImGui::CloseCurrentPopup();
                    std::string path = OpenAudioFile(hwnd);
                    if (!path.empty()) {
                        if (gEngine->importSound(target, path, KEY_CODES[target])) {
                            SetSlotSourceUrl(target, {});
                            g_SelectedKeySlot = target;
                            SyncRightPanelFromSlot(target);
                        }
                    }
                }
                ImGui::PopStyleColor(2);

                ImGui::SameLine(0, 14);

                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.22f, 0.35f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.30f, 0.45f, 1.0f));
                if (ImGui::Button("Link##linkBtn", ImVec2(180, 52))) {
                    g_UrlTargetSlot = g_EmptyKeyTargetSlot;
                    g_UrlInputBuf[0] = '\0';
                    g_UrlStatusMsg = "";
                    g_ShowEmptyKeyChoiceModal = false;
                    g_ShowUrlModal = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleColor(2);

                ImGui::SameLine(0, 14);

                // ===== SỬA: nút MyInstants =====
                if (DrawKeyStyleButton("##myInstBtn", "MyInstants", ImVec2(180, 52),
                    IM_COL32(55, 50, 111, 255), IM_COL32(77, 68, 147, 255),
                    IM_COL32(243, 240, 255, 255), true, (float)ImGui::GetTime(), 16.0f, 9.0f)) {
                    ShellExecuteA(NULL, "open",
                        "https://www.myinstants.com/en/search/?name=VALORANT",
                        NULL, NULL, SW_SHOWNORMAL);
                }

                ImGui::EndPopup();
            }
            ImGui::PopStyleVar();
        }

        if (g_ShowUrlModal && g_UrlTargetSlot >= 0 && g_UrlTargetSlot < AudioEngine::MAX_SLOTS) {
            ImGui::OpenPopup("UrlDownloadModal");
            ImVec2 center = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(560, 220));

            if (ImGui::BeginPopupModal("UrlDownloadModal", NULL, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
                ImGui::TextColored(ImVec4(0.35f, 0.55f, 1.0f, 1.0f), "IMPORT AUDIO FROM YOUTUBE / TIKTOK (Key: %s)", KEY_LAYOUT[g_UrlTargetSlot].label);
                ImGui::Spacing();

                ImGui::TextDisabled("Paste YouTube or TikTok video link:");
                ImGui::SetNextItemWidth(520);
                ImGui::InputText("##urlInput", g_UrlInputBuf, 512);
                ImGui::Spacing();

                if (!g_UrlStatusMsg.empty()) {
                    if (g_UrlStatusMsg == "Loi link vui long kiem tra lai") {
                        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Loi link vui long kiem tra lai");
                    }
                    else if (g_UrlStatusMsg == "Thanh cong") {
                        ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "Thanh cong");
                    }
                    else {
                        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f), "%s", g_UrlStatusMsg.c_str());
                    }
                    ImGui::Spacing();
                }

                if (g_UrlDownloading) {
                    ImGui::TextDisabled("Dang ket noi va lay am thanh, vui long cho trong giay lat...");
                }
                else {
                    ImGui::PushStyleColor(ImGuiCol_Button, g_Theme.accentBrand);
                    if (ImGui::Button("Download & Play##dlPlayBtn", ImVec2(180, 34))) {
                        std::string urlStr = TrimSpaces(g_UrlInputBuf);
                        if (!urlStr.empty()) {
                            DownloadAudioFromUrl(g_UrlTargetSlot, urlStr);
                        }
                        else {
                            g_UrlStatusMsg = "Loi link vui long kiem tra lai";
                        }
                    }
                    ImGui::PopStyleColor();

                    ImGui::SameLine(0, 15);
                    if (ImGui::Button("Cancel##urlCancelBtn", ImVec2(110, 34))) {
                        g_ShowUrlModal = false;
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
        }
    }
    else if (gCurrentTab == TAB_SETTINGS) {
        RenderSettingsPanel(hwnd);
    }

    ImGui::EndChild();
    ImGui::End();

    RenderJsonImportProgress();
    DrawMonitorNotice();
    ImGui::Render();
    const float clear_color_with_alpha[4] = { g_Theme.bgApp.x, g_Theme.bgApp.y, g_Theme.bgApp.z, g_Theme.bgApp.w };
    g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
    g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color_with_alpha);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    const bool foreground = GetForegroundWindow() == hwnd;
    g_pSwapChain->Present(foreground ? 1 : 0, foreground ? 0 : DXGI_PRESENT_DO_NOT_WAIT);
}

// Observe background keyboard input with WM_INPUT. Unlike WH_KEYBOARD_LL, Raw Input
// does not suppress or delay keys sent to the foreground game.
static bool IsModifierVirtualKey(UINT vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
        vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
        vk == VK_LWIN || vk == VK_RWIN;
}

static bool AdjustSelectedSoundVolume(float delta) {
    if (!gEngine || g_SelectedKeySlot < 0 || g_SelectedKeySlot >= AudioEngine::MAX_SLOTS) return false;
    const auto& slot = gEngine->getSlot(g_SelectedKeySlot);
    if (slot.state == MemeState::EMPTY) return false;

    const float newVolume = std::clamp(slot.volume + delta, 0.0f, 5.0f);
    if (std::abs(newVolume - slot.volume) < 0.0001f) return true;
    gEngine->setSoundVolume(g_SelectedKeySlot, newVolume, true);
    g_PanelVol = newVolume * 100.0f;
    g_NeedSyncRightPanel.store(true);
    return true;
}

static void ProcessKeyboardEvent(WPARAM input) {
    UINT vk = static_cast<UINT>(input & 0xFF);
    const bool keyDown = (input & (1u << 8)) != 0;
    if (vk >= 256 || vk == 0xFF) return;
    if (!keyDown) g_HeldControlNextRepeat[vk] = 0;
    const bool appForeground = GetForegroundWindow() == g_MainHwnd;
    if (g_ShowPiano && gCurrentTab == TAB_SOUNDBOARD && gEngine &&
        (!keyDown || (g_KeyboardEnabled && g_CaptureAction.load() < 0))) {
        for (int i = 0; i < kPianoBindingCount; ++i) {
            if (kPianoBindings[i].vk != vk || IsModifierVirtualKey(vk)) continue;
            const bool blocked = keyDown && (input & ((1u << 9) | (1u << 11) | (1u << 12)));
            if (keyDown && (blocked || (appForeground && ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput))) return;
            if (g_PianoKeyboardDown[i] != keyDown) {
                g_PianoKeyboardDown[i] = keyDown;
                RefreshPianoNotes();
            }
            g_KeyDownState[vk] = keyDown;
            return;
        }
    }
    if (!keyDown) {
        g_KeyDownState[vk] = false;
        HandleDjNumpadKey(vk, false, false);
        return;
    }

    const bool isRepeat = g_KeyDownState[vk];
    g_KeyDownState[vk] = true;
    if (isRepeat) return;
    // Preserve the physical Enter identity for DJ, but keep the legacy Enter
    // shortcut and key capture behavior outside the DJ keypad.
    const UINT rawVk = vk;
    if (vk == BackgroundKeyboard::KeypadEnter) vk = VK_RETURN;
    g_LastKeyboardKey = vk;
    const bool isModifierKey = IsModifierVirtualKey(vk);
    const bool ctrl = (input & (1u << 9)) != 0;
    const bool shift = (input & (1u << 10)) != 0;
    const bool alt = (input & (1u << 11)) != 0;
    const bool win = (input & (1u << 12)) != 0;

    const int cap = g_CaptureAction.load();
    if (!appForeground && cap >= 0) g_CaptureAction.store(-1);
    if (appForeground && cap >= 0 && cap < HK_COUNT) {
        if (isModifierKey) return;
        if (vk == VK_ESCAPE) {
            g_CaptureAction.store(-1);
            return;
        }
        if (!isRepeat) {
            Hotkey hk;
            hk.vk = NormalizeVk(vk);
            hk.ctrl = ctrl; hk.shift = shift; hk.alt = alt;
            for (int a = 0; a < HK_COUNT; ++a) {
                if (a != cap && SameShortcut(hk, g_Hotkeys[a])) {
                    g_CaptureAction.store(-1);
                    const auto warning = UTF8ToWide(std::string("Phím này đã gán cho ") + kHotkeyNames[a] + ". Hãy chọn phím khác.");
                    MessageBoxW(g_MainHwnd, warning.c_str(), L"Mic93", MB_OK | MB_ICONINFORMATION);
                    return;
                }
            }
            g_Hotkeys[cap] = hk;
            if (cap == HK_STOP) g_StopShortcutEnabled = true;
            SaveHotkeys();
            g_CaptureAction.store(-1);
        }
        return;
    }

    if (!ImGui::GetCurrentContext()) return;
    if (ImGui::GetIO().WantTextInput && appForeground) return;
    if (g_KeyboardEnabled && !ctrl && !alt && !win && HandleDjNumpadKey(rawVk, true, isRepeat)) return;
    if (g_KeyboardEnabled && !g_ShowPiano && rawVk == VK_OEM_5 && !ctrl && !shift && !alt && !win) {
        RewindCurrentTrack();
        return;
    }
    if (gCurrentTab == TAB_SOUNDBOARD && g_ShowPiano) {
        if (!win && SameShortcut({NormalizeVk(vk), ctrl, shift, alt}, g_Hotkeys[HK_KEYBOARD])) {
            TriggerHotkeyAction(HK_KEYBOARD);
            if (!g_KeyboardEnabled && gEngine) ReleasePianoWindowInput();
            return;
        }
        if (ctrl || shift || alt || win || vk < VK_F1 || vk > VK_F12) return;
    }

    // Dedicated keypad and navigation slots have independent sound assignments.
    if (g_KeyboardEnabled && gEngine && !ctrl && !alt && !win) {
        for (int i = 73; i < AudioEngine::MAX_SLOTS; ++i) {
            if (KEY_CODES[i] != vk) continue;
            if (gEngine->getSlot(i).state != MemeState::EMPTY) {
                g_SelectedKeySlot = i;
                g_NeedSyncRightPanel.store(true);
                ToggleSoundboardTrack(i);
                return;
            }
            if (i < 89) return;
            break;
        }
    }

    if (!win && !isModifierKey) {
        const Hotkey chord = { NormalizeVk(vk), ctrl, shift, alt };
        for (int a = HK_AUTO; a < HK_COUNT; ++a) {
            if (!SameShortcut(chord, g_Hotkeys[a])) continue;
            if (a == HK_STOP) {
                if (!g_StopShortcutEnabled || !g_KeyboardEnabled) break;
                ToggleStopPlayback();
            } else TriggerHotkeyAction(a);
            return;
        }
    }

    // Walking/crouching must not turn assigned sound keys into effect shortcuts.
    if (!isModifierKey) {
        const UINT nvk = NormalizeVk(vk);
        for (int a = 0; a < HK_AUTO && g_KeyboardEnabled && !win; a++) {
            const Hotkey& hk = g_Hotkeys[a];
            if (hk.vk != 0 && hk.vk == nvk && hk.ctrl == ctrl && hk.shift == shift && hk.alt == alt) {
                if (!isRepeat) TriggerHotkeyAction(a);
                return;
            }
        }
    }

    // Foreground shortcuts and Alt/Win chords retain their configured behavior.
    if (!ctrl && !shift && !alt && !win) {
        if (vk == VK_OEM_MINUS) {
            AdjustSelectedSoundVolume(-0.1f);
            g_HeldControlNextRepeat[vk] = GetTickCount64() + 350;
            return;
        }
        if (vk == VK_OEM_PLUS) {
            AdjustSelectedSoundVolume(0.1f);
            g_HeldControlNextRepeat[vk] = GetTickCount64() + 350;
            return;
        }

        if (g_KeyboardEnabled) {
            for (int i = 0; i < AudioEngine::MAX_SLOTS; i++) {
                if (i == 64 || (i >= 65 && i <= 68) || i >= 69) continue;
                if (KEY_CODES[i] == vk) {
                    if (gEngine && gEngine->getSlot(i).state != MemeState::EMPTY) {
                        if (g_SelectedKeySlot != i) {
                            g_SelectedKeySlot = i;
                            g_NeedSyncRightPanel.store(true);
                        }
                        ToggleSoundboardTrack(i);
                    }
                    break;
                }
            }
        }
    }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    if (pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == MM_MIM_DATA) {
        if (reinterpret_cast<HMIDIIN>(wParam) == g_PianoMidiDevice) OnPianoMidiInput(lParam);
        return 0;
    }
    if (msg == WM_KILLFOCUS && gEngine && g_ShowPiano) {
        ReleasePianoWindowInput();
    }
    if (msg == WM_ACTIVATEAPP && wParam && g_ShowPiano) {
        g_PianoMonitorNextRetry = GetTickCount64();
        g_PianoMonitorRetryUntil = g_PianoMonitorNextRetry + 3000;
    }
    if (msg == BackgroundKeyboard::Message) {
        ProcessKeyboardEvent(wParam);
        return 0;
    }
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;

    if (g_TaskbarCreatedMsg != 0 && msg == g_TaskbarCreatedMsg) {
        g_TrayAdded = false;
        if (g_WindowHidden) AddTrayIcon(hwnd, false);
        return 0;
    }

    switch (msg) {
    case WM_CLOSE:
        if (g_ForceExit) { DestroyWindow(hwnd); return 0; }
        if (g_InstallingDriver.load() || g_ShowRestartModal) { MessageBeep(MB_ICONASTERISK); return 0; }
        if (g_WindowHidden) RestoreFromTray(hwnd);
        else if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        g_ShowCloseModal = true;
        return 0;
    case WM_TRAYICON:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) RestoreFromTray(hwnd);
        else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) ShowTrayMenu(hwnd);
        return 0;
    case WM_SHOWME:
        if (g_WindowHidden) RestoreFromTray(hwnd);
        else {
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_TRAY_OPEN) { RestoreFromTray(hwnd); return 0; }
        if (LOWORD(wParam) == ID_TRAY_EXIT) { g_ForceExit = true; PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0; }
        break;
    case WM_GETMINMAXINFO: {
        auto* bounds = reinterpret_cast<MINMAXINFO*>(lParam);
        const LONG minimumHeight = IsCompactSoundboard() ? kCompactMinHeight : kStudioMinHeight;
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) {
            bounds->ptMinTrackSize.x = std::min(kAppMinWidth, monitor.rcWork.right - monitor.rcWork.left);
            bounds->ptMinTrackSize.y = std::min(minimumHeight, monitor.rcWork.bottom - monitor.rcWork.top);
        } else {
            bounds->ptMinTrackSize.x = kAppMinWidth;
            bounds->ptMinTrackSize.y = minimumHeight;
        }
        return 0;
    }
    case WM_SIZE: {
        if (g_pd3dDevice && wParam != SIZE_MINIMIZED) {
            g_PendingRenderWidth = LOWORD(lParam);
            g_PendingRenderHeight = HIWORD(lParam);
        }
        return 0;
    }
    case WM_DESTROY:
        DisconnectPianoMidiInput();
        RemoveTrayIcon(hwnd); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd; ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2; sd.BufferDesc.Width = 0; sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60; sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd; sd.SampleDesc.Count = 1; sd.SampleDesc.Quality = 0; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0; D3D_FEATURE_LEVEL featureLevel; const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
    if (D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext) != S_OK) return false;

    CreateRenderTarget();
    return true;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    HANDLE hSingleInstance = CreateMutexW(NULL, FALSE, L"Local\\Mic93_SingleInstance");
    g_hSingleInstance = hSingleInstance;
    if (hSingleInstance && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"Mic93Class", nullptr);
        if (existing) PostMessageW(existing, WM_SHOWME, 0, 0);
        CloseHandle(hSingleInstance);
        return 0;
    }
    g_TaskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    {
        wchar_t exeP[MAX_PATH];
        GetModuleFileNameW(NULL, exeP, MAX_PATH);
        const auto exeDir = std::filesystem::path(exeP).parent_path();
        SetCurrentDirectoryW(exeDir.c_str());
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
            const auto dataDir = std::filesystem::path(local) / L"Mic93";
            CoTaskMemFree(local);
            std::error_code ec;
            std::filesystem::create_directories(dataDir, ec);
            const auto marker = dataDir / L".data-migrated";
            if (!ec && !std::filesystem::exists(marker, ec)) {
                for (const auto* name : {L"profiles", L"memes_data", L"imgui.ini"}) {
                    if (std::filesystem::exists(exeDir / name, ec)) {
                        std::filesystem::copy(exeDir / name, dataDir / name,
                            std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing, ec);
                    }
                    if (ec) break;
                }
                if (!ec) std::ofstream{marker};
            }
            if (!ec) SetCurrentDirectoryW(dataDir.c_str());
        }
    }

    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, hInstance, nullptr, nullptr, nullptr, nullptr, L"Mic93Class", nullptr };

    HICON hAppIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    std::filesystem::path icoPath = GetAssetPath("src/data/logo/logo.ico");
    if (!std::filesystem::exists(icoPath)) icoPath = GetAssetPath("src/data/logo.ico");
    if (!std::filesystem::exists(icoPath)) icoPath = GetAssetPath("memes_data/logo.ico");

    if (!hAppIcon && std::filesystem::exists(icoPath)) {
        hAppIcon = (HICON)LoadImageW(NULL, icoPath.wstring().c_str(), IMAGE_ICON, 32, 32, LR_LOADFROMFILE);
    }
    if (hAppIcon) {
        wc.hIcon = hAppIcon;
        wc.hIconSm = hAppIcon;
    }

    {
        int sm = GetSystemMetrics(SM_CXSMICON);
        g_hTrayIcon = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, sm, sm, LR_DEFAULTCOLOR);
        if (!g_hTrayIcon && std::filesystem::exists(icoPath)) {
            g_hTrayIcon = (HICON)LoadImageW(NULL, icoPath.wstring().c_str(), IMAGE_ICON, sm, sm, LR_LOADFROMFILE);
        }
        if (!g_hTrayIcon) g_hTrayIcon = hAppIcon;
    }

    ::RegisterClassExW(&wc);

    HWND hwnd = ::CreateWindowW(wc.lpszClassName, L"Mic93",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, kAppWidth, kAppHeight, nullptr, nullptr, wc.hInstance, nullptr);
    g_MainHwnd = hwnd;

    const std::string title = "Mic93";
    SetWindowTextW(hwnd, std::wstring(title.begin(), title.end()).c_str());

    if (hAppIcon) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hAppIcon);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hAppIcon);
    }

    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &darkMode, sizeof(darkMode));
    DwmSetWindowAttribute(hwnd, 19, &darkMode, sizeof(darkMode));

    COLORREF captionColor = RGB(11, 14, 19);
    DwmSetWindowAttribute(hwnd, 35, &captionColor, sizeof(captionColor));
    DwmSetWindowAttribute(hwnd, 34, &captionColor, sizeof(captionColor));

    COLORREF textColor = RGB(236, 238, 244);
    DwmSetWindowAttribute(hwnd, 36, &textColor, sizeof(textColor));

    if (!CreateDeviceD3D(hwnd)) return 1;
    ::ShowWindow(hwnd, nCmdShow); ::UpdateWindow(hwnd);

    IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO(); (void)io;

    ImFontConfig cfg;
    cfg.OversampleH = 2; cfg.OversampleV = 1;
    static const ImWchar glyphRanges[] = {
        0x0020, 0x00FF,
        0x0102, 0x0103, 0x0110, 0x0111, 0x0128, 0x0129, 0x0168, 0x0169, 0x01A0, 0x01B0, 0x1EA0, 0x1EF9,
        0x3040, 0x309F,
        0x30A0, 0x30FF,
        0x4E00, 0x9FAF,
        0xAC00, 0xD7A3,
        0,
    };

    static const ImWchar viRanges[] = {
        0x0020, 0x00FF, 0x0100, 0x017F, 0x0180, 0x01FF, 0x0300, 0x036F, 0x1EA0, 0x1EF9, 0x2000, 0x206F, 0x20AB, 0x20AB, 0,
    };
    static const ImWchar cjkRanges[] = {
        0x3040, 0x309F, 0x30A0, 0x30FF, 0,
    };
    ImFontConfig cfgMerge = cfg;
    cfgMerge.MergeMode = true;
    cfgMerge.OversampleH = 1; cfgMerge.OversampleV = 1;

    const auto boldFont = GetAssetPath("src/data/fonts/BeVietnamPro-SemiBold.ttf");
    const auto bodyFont = GetAssetPath("src/data/fonts/BeVietnamPro-Regular.ttf");
    g_FontMainBold = LoadSharedAppFont(io.Fonts, boldFont.c_str(), 21.0f, cfg, viRanges);
    if (!g_FontMainBold) g_FontMainBold = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\seguisb.ttf", 21.0f, cfg, viRanges);
    if (!g_FontMainBold) g_FontMainBold = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\segoeuib.ttf", 21.0f, cfg, viRanges);
    if (g_FontMainBold) {
        LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\msyh.ttc", 21.0f, cfgMerge, cjkRanges);
    }
    else {
        g_FontMainBold = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\msyh.ttc", 21.0f, cfg, glyphRanges);
    }
    if (!g_FontMainBold) g_FontMainBold = io.Fonts->AddFontDefault();

    g_FontKey = LoadSharedAppFont(io.Fonts, boldFont.c_str(), 18.0f, cfg, viRanges);
    if (!g_FontKey) g_FontKey = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\seguisb.ttf", 18.0f, cfg, viRanges);
    if (!g_FontKey) g_FontKey = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\segoeuib.ttf", 18.0f, cfg, viRanges);
    if (!g_FontKey) g_FontKey = g_FontMainBold;

    g_FontKeySub = LoadSharedAppFont(io.Fonts, bodyFont.c_str(), 13.5f, cfg, viRanges);
    if (!g_FontKeySub) g_FontKeySub = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\segoeui.ttf", 13.5f, cfg, viRanges);
    if (!g_FontKeySub) g_FontKeySub = g_FontKey;

    g_FontDonate = LoadSharedAppFont(io.Fonts, boldFont.c_str(), 25.0f, cfg, viRanges);
    if (!g_FontDonate) g_FontDonate = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\seguisb.ttf", 25.0f, cfg, viRanges);
    if (!g_FontDonate) g_FontDonate = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\segoeuib.ttf", 25.0f, cfg, viRanges);
    if (g_FontDonate) {
    }
    else {
        g_FontDonate = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\msyh.ttc", 25.0f, cfg, glyphRanges);
    }
    if (!g_FontDonate) g_FontDonate = g_FontMainBold;

    g_FontBody = LoadSharedAppFont(io.Fonts, bodyFont.c_str(), 16.0f, cfg, viRanges);
    if (!g_FontBody) g_FontBody = LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\segoeui.ttf", 16.0f, cfg, viRanges);
    if (!g_FontBody) g_FontBody = g_FontMainBold;
    if (g_FontBody) {
        io.FontDefault = g_FontBody;
        LoadSharedAppFont(io.Fonts, L"C:\\Windows\\Fonts\\msyh.ttc", 16.0f, cfgMerge, cjkRanges);
    }

    SetupDubbingAIStyle();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    std::filesystem::create_directories("memes_data");
    std::thread([&]() {
        const char* downloads[] = {
            "https://ads93.anhqwe.chatgpt.site/image/img_6737",
            "https://ads93.anhqwe.chatgpt.site/image/1789756566420_130112542375474982_6410038216856147229_03b955be958baee84ffe5375810fff4a",
            "https://ads93.anhqwe.chatgpt.site/image/1795029667622_130112542375474982_6410038216856147229_3b942ed9f5e48703476b3e08af4db9f2"
        };
        const char* targets[] = {
            "memes_data/donate_paypal_v2.png",
            "memes_data/donate_momo_v2.jpg",
            "memes_data/donate_qr_v3.png"
        };
        for (int i = 0; i < 3; ++i) {
            const std::string tempPath = std::string(targets[i]) + ".tmp";
            DeleteFileA(tempPath.c_str());
            if (URLDownloadToFileA(nullptr, downloads[i], tempPath.c_str(), 0, nullptr) == S_OK)
                MoveFileExA(tempPath.c_str(), targets[i], MOVEFILE_REPLACE_EXISTING);
            else
                DeleteFileA(tempPath.c_str());
        }
    }).detach();

    {
        ParseManifestFile("memes_data/remote_manifest.txt", g_Remote);
        StartRemoteCheck();
    }

    {
        const auto avatarPath = GetAssetPath("src/data/logo/avatar.png");
        g_TexLogo = LoadTextureFromFileWIC(g_pd3dDevice, avatarPath.wstring());
        if (!g_TexLogo) {
            HICON embeddedLogo = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, 128, 128, LR_DEFAULTCOLOR);
            if (embeddedLogo) {
                g_TexLogo = LoadTextureFromHICON(g_pd3dDevice, embeddedLogo);
                DestroyIcon(embeddedLogo);
            }
        }
    }

    g_RunOnStartup = IsRunOnStartupEnabled();
    // Startup registration changes only when the user explicitly toggles the setting.

    gEngine = new AudioEngine(GetAssetPath("install-language.txt"));
    g_PianoBankPath = GetAssetPath("GeneralUser-GS.sf2");
    LoadSlotSourceUrls();
    IMMDeviceEnumerator* deviceEvents = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_Mic93DeviceEnumerator, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&deviceEvents)))) {
        if (FAILED(deviceEvents->RegisterEndpointNotificationCallback(&g_OutputNotifications))) {
            deviceEvents->Release();
            deviceEvents = nullptr;
        }
    }
    RefreshAudioDeviceLists(true);
    ReadMonitorPreference();
    UpdateMonitorNotice(true);
    SyncRightPanelFromSlot(g_SelectedKeySlot);

    LoadHotkeys();
    LoadKeyboardTheme();
    LoadPianoKeyMode();
    LoadDjBackSeconds();
    LoadDjPlaybackEffects();
    g_BackgroundKeyboardReady = g_BackgroundKeyboard.Start(hwnd);
    {
        bool startedOk = StartSelectedAudio();
        g_ShowStartupModal = !(startedOk && g_FoundVirtualOutput && g_SelectedMic > 0 &&
            g_SelectedMon > 0 && gEngine->monitorRunning());
        g_AutoStartRetries = startedOk ? 0 : 15;
        g_LastStartTry = GetTickCount64();
    }

    bool done = false;
    while (!done) {
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            ::TranslateMessage(&msg); ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        auto changedAt = g_OutputNotifications.changedAt.load();
        if (changedAt && GetTickCount64() - changedAt >= 450 && !g_InstallingDriver.load() &&
            g_OutputNotifications.changedAt.compare_exchange_strong(changedAt, 0)) {
            if (RefreshAudioDeviceLists()) UpdateMonitorNotice(false);
        }

        if (GetTickCount64() - g_LastRemoteCheck >= 60ull * 60 * 1000) StartRemoteCheck();
        if (gCurrentTab != TAB_SETTINGS) UpdateDonateTextures(false);

        {
            static ULONGLONG lastTrim = 0, lastWs = 0;
            const ULONGLONG nowT = GetTickCount64();
            if (nowT - lastTrim > 5000) {
                lastTrim = nowT;
                if (gEngine) gEngine->trimMemory();
            }
            if (g_WindowHidden && nowT - lastWs > 30000) {
                lastWs = nowT;
                SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
            }
        }

        {
            static ULONGLONG nextPianoWarmupCheck = 0, pianoIdleSince = 0;
            const ULONGLONG nowT = GetTickCount64();
            if (nowT >= nextPianoWarmupCheck) {
                nextPianoWarmupCheck = nowT + 500;
                const bool idle = !g_ShowStartupModal && !g_ShowPiano && !g_ShowDjStudio &&
                    gEngine && !gEngine->isAnySoundPlaying();
                if (!idle) pianoIdleSince = 0;
                else if (!pianoIdleSince) pianoIdleSince = nowT;
                else if (nowT - pianoIdleSince >= 8000) EnsurePianoBankLoaded();
            }
        }

        if (g_AutoStartRetries > 0 && gEngine && !gEngine->running() && !g_InstallingDriver.load()) {
            ULONGLONG nowTick = GetTickCount64();
            if (nowTick - g_LastStartTry > 2000) {
                g_LastStartTry = nowTick;
                g_AutoStartRetries--;
                AudioEngine::resetAudioContext();
                RefreshAudioDeviceLists(true);
                if (StartSelectedAudio()) g_AutoStartRetries = 0;
            }
        }

        g_WebAccountBridge.RestoreIfNeeded();
        if ((g_ShowPiano || g_ShowDjStudio) && !StudioAccountConnected()) {
            if (g_ShowPiano) {
                StopPianoPerformance();
                StopPianoPractice();
                StopPianoUiNotes();
            }
            if (g_ShowDjStudio) {
                ClearDjNumpadInput();
                gEngine->setDjProcessing(false);
                for (int slot : g_DjTracks) {
                    gEngine->stopSound(slot);
                    gEngine->setDjGain(slot, 1.0f);
                }
                gEngine->setAutoCut(g_AutoMode);
            }
            g_ShowPiano = g_ShowDjStudio = false;
        }
        if (const int slot = g_DownloadTrackToPlay.exchange(-1); slot >= 0) ToggleSoundboardTrack(slot);
        if (g_ShowPiano && gCurrentTab == TAB_SOUNDBOARD) {
            static ULONGLONG nextMidiProbe = 0;
            const ULONGLONG now = GetTickCount64();
            if (!g_PianoMidiDevice && now >= nextMidiProbe) {
                ConnectPianoMidiInput();
                nextMidiProbe = now + 2000;
            }
            UpdatePianoPerformance();
            if (now < g_PianoMonitorRetryUntil && now >= g_PianoMonitorNextRetry &&
                gEngine->running() && !gEngine->monitorRunning() && !g_InstallingDriver.load()) {
                g_PianoMonitorNextRetry = now + 500;
                const auto* monitor = EndpointId(g_OutputDevices, g_SelectedMon);
                if (monitor) gEngine->switchMonitor(monitor);
            }
        } else DisconnectPianoMidiInput();

        UpdateHeldControlRepeats();
        if (g_WindowHidden || IsIconic(hwnd)) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
            continue;
        }

        if (g_PendingRenderWidth && g_PendingRenderHeight) {
            const UINT width = std::exchange(g_PendingRenderWidth, 0);
            const UINT height = std::exchange(g_PendingRenderHeight, 0);
            static UINT renderWidth = 0, renderHeight = 0;
            if (width != renderWidth || height != renderHeight || !g_mainRenderTargetView) {
                g_pd3dDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
                CleanupRenderTarget();
                if (SUCCEEDED(g_pSwapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) {
                    renderWidth = width;
                    renderHeight = height;
                }
                CreateRenderTarget();
            }
        }
        if (!g_mainRenderTargetView) {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
            continue;
        }
        RenderUI(hwnd);
        FitSoundboardWindow(hwnd);
        if (GetForegroundWindow() != hwnd) MsgWaitForMultipleObjects(0, NULL, FALSE, 10, QS_ALLINPUT);
    }

    g_BackgroundKeyboard.Stop();
    if (deviceEvents) {
        deviceEvents->UnregisterEndpointNotificationCallback(&g_OutputNotifications);
        deviceEvents->Release();
    }
    RemoveTrayIcon(hwnd);
    if (g_PianoBankLoad.valid()) g_PianoBankLoad.wait();
    if (gEngine) { gEngine->stop(); delete gEngine; }

    if (g_TexDonate1) g_TexDonate1->Release();
    if (g_TexDonate2) g_TexDonate2->Release();
    if (g_TexDonate3) g_TexDonate3->Release();
    if (g_TexLibraryAvatar) g_TexLibraryAvatar->Release();
    ReleaseRemoteLibraryIconTextures();
    if (g_TexLogo) g_TexLogo->Release();
    if (g_TexAccountAvatar) g_TexAccountAvatar->Release();
    ReleaseAllAds();

    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    CleanupRenderTarget();
    if (g_pSwapChain) g_pSwapChain->Release();
    if (g_pd3dDeviceContext) g_pd3dDeviceContext->Release();
    if (g_pd3dDevice) g_pd3dDevice->Release();
    ::DestroyWindow(hwnd); ::UnregisterClassW(wc.lpszClassName, wc.hInstance);

    CoUninitialize();
    return 0;
}

