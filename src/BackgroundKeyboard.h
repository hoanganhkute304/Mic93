#pragma once

#include <windows.h>
#include <array>
#include <atomic>
#include <future>
#include <thread>
#include <vector>
#include <mutex>
#include <algorithm>
#include <cfgmgr32.h>
#include <devpkey.h>
#pragma comment(lib, "cfgmgr32.lib")

class KeyboardEdgeState {
public:
    bool Update(UINT vk, bool down) {
        if (vk >= keys_.size() || keys_[vk] == down) return false;
        keys_[vk] = down;
        return true;
    }

private:
    std::array<bool, 256> keys_{};
};

inline UINT KeyboardNumpadKey(UINT scan) {
    switch (scan) {
    case 0x47: return VK_NUMPAD7; case 0x48: return VK_NUMPAD8; case 0x49: return VK_NUMPAD9;
    case 0x4b: return VK_NUMPAD4; case 0x4c: return VK_NUMPAD5; case 0x4d: return VK_NUMPAD6;
    case 0x4f: return VK_NUMPAD1; case 0x50: return VK_NUMPAD2; case 0x51: return VK_NUMPAD3;
    case 0x52: return VK_NUMPAD0; case 0x53: return VK_DECIMAL;
    default: return 0;
    }
}

class BackgroundKeyboard {
public:
    static constexpr UINT Message = WM_APP + 93;
    static constexpr UINT KeypadEnter = 0xE8; // Internal key code for extended Return.
    static constexpr int FirstTwoDevices = -3;

    ~BackgroundKeyboard() { Stop(); }
    BackgroundKeyboard() = default;
    BackgroundKeyboard(const BackgroundKeyboard&) = delete;
    BackgroundKeyboard& operator=(const BackgroundKeyboard&) = delete;

    bool Start(HWND target) {
        Stop();
        if (!IsWindow(target)) return false;
        target_ = target;
        edges_ = KeyboardEdgeState{};
        rawDown_.fill(false);
        rawAlias_.fill(0);
        rawTicks_.fill(0);
        pairDown_.fill(0);
        inputSelection_ = selectedDevice_.load();
        std::promise<bool> ready;
        auto result = ready.get_future();
        try {
            worker_ = std::thread(&BackgroundKeyboard::Run, this, std::move(ready));
            const bool started = result.get();
            if (!started) Stop();
            return started;
        } catch (...) {
            Stop();
            return false;
        }
    }

    void Stop() {
        const HWND window = window_.load();
        if (window) PostMessageW(window, WM_CLOSE, 0, 0);
        if (worker_.joinable()) worker_.join();
    }

    bool RawInputReady() const { return rawReady_.load(); }
    int DeviceCount() const { std::lock_guard<std::mutex> lock(deviceMutex_); return static_cast<int>(devices_.size()); }
    std::wstring DeviceName(int index) const { std::lock_guard<std::mutex> lock(deviceMutex_); return index >= 0 && index < (int)devices_.size() ? devices_[index].label : L""; }
    void SetDeviceIndex(int index) { learning_.store(false); selectedDevice_.store(index); }
    void LearnDevice() { learning_.store(true); }
    bool Learning() const { return learning_.load(); }
    int DeviceIndex() const { return selectedDevice_.load(); }

private:
    void RefreshDevices() {
        UINT count = 0;
        if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1)) return;
        std::vector<RAWINPUTDEVICELIST> list(count);
        if (GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST)) == UINT(-1)) return;
        std::lock_guard<std::mutex> lock(deviceMutex_);
        std::wstring selectedName;
        int selected = selectedDevice_.load();
        if (selected >= 0 && selected < (int)devices_.size()) selectedName = devices_[selected].name;
        devices_.clear();
        for (UINT i = 0; i < count; ++i) {
            const auto& item = list[i];
            if (item.dwType != RIM_TYPEKEYBOARD) continue;
            UINT chars = 0;
            GetRawInputDeviceInfoW(item.hDevice, RIDI_DEVICENAME, nullptr, &chars);
            std::wstring path(chars, L'\0');
            if (!chars || GetRawInputDeviceInfoW(item.hDevice, RIDI_DEVICENAME, path.data(), &chars) == UINT(-1)) continue;
            path.resize(wcslen(path.c_str()));
            std::wstring instance = path.substr(4, path.rfind(L"#{") - 4);
            std::replace(instance.begin(), instance.end(), L'#', L'\\');
            DEVINST node = 0;
            GUID container{};
            DEVPROPTYPE type = 0;
            ULONG bytes = sizeof(container);
            const DEVPROPKEY containerKey = {{0x8c7ed206,0x3f8a,0x4827,{0xb3,0xab,0xae,0x9e,0x1f,0xae,0xfc,0x6c}},2};
            if (CM_Locate_DevNodeW(&node, instance.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
                CM_Get_DevNode_PropertyW(node, &containerKey, &type,
                    reinterpret_cast<PBYTE>(&container), &bytes, 0) != CR_SUCCESS) continue;
            // ROOT HID devices are software keyboards, not a plugged-in keyboard.
            DEVINST parent = 0;
            wchar_t parentId[MAX_DEVICE_ID_LEN]{};
            if (CM_Get_Parent(&parent, node, 0) == CR_SUCCESS &&
                CM_Get_Device_IDW(parent, parentId, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS &&
                wcsncmp(parentId, L"ROOT\\", 5) == 0) continue;
            wchar_t identity[64]{};
            std::wstring product;
            DEVINST productNode = node;
            const DEVPROPKEY productKey = {{0x540b947e,0x8b40,0x45bc,{0xa8,0xa2,0x6a,0x0b,0x89,0x4c,0xbd,0xa2}},4};
            for (int depth = 0; depth < 4; ++depth) {
                wchar_t text[512]{};
                ULONG length = sizeof(text);
                if (CM_Get_DevNode_PropertyW(productNode, &productKey, &type,
                    reinterpret_cast<PBYTE>(text), &length, 0) == CR_SUCCESS && type == DEVPROP_TYPE_STRING) {
                    product = text;
                    break;
                }
                DEVINST next = 0;
                if (CM_Get_Parent(&next, productNode, 0) != CR_SUCCESS) break;
                productNode = next;
            }
            std::wstring lower = product;
            std::transform(lower.begin(), lower.end(), lower.begin(), towlower);
            // Gaming mice can expose keyboard interfaces for their macro buttons.
            if (lower.find(L"mouse") != std::wstring::npos) continue;
            if (product.empty()) product = L"Bàn phím HID";
            StringFromGUID2(container, identity, 64);
            std::wstring name(identity);
            auto found = std::find_if(devices_.begin(), devices_.end(), [&](const Device& d) { return d.name == name; });
            if (found == devices_.end()) devices_.push_back({ { item.hDevice }, name, product });
            else found->handles.push_back(item.hDevice);
        }
        if (selected >= 0) {
            selectedDevice_.store(-2);
            for (int i = 0; i < (int)devices_.size(); ++i)
                if (devices_[i].name == selectedName) selectedDevice_.store(i);
        }
    }
    static bool IsPolledKey(UINT vk) {
        return vk >= 8 && vk < 255 && vk != VK_SHIFT && vk != VK_CONTROL && vk != VK_MENU;
    }

    void ResetRawState() {
        rawDown_.fill(false);
        rawAlias_.fill(0);
        rawTicks_.fill(0);
        pairDown_.fill(0);
        for (UINT vk = 8; vk < 255; ++vk) Emit(vk, false);
    }

    int SyncInputSelection() {
        const int selected = selectedDevice_.load();
        if (selected != inputSelection_) {
            inputSelection_ = selected;
            ResetRawState();
        }
        return selected;
    }

    void Emit(UINT vk, bool down) {
        if (!IsPolledKey(vk) || !edges_.Update(vk, down)) return;
        WPARAM encoded = vk | (down ? 1u << 8 : 0);
        const ULONGLONG now = GetTickCount64();
        const auto modifierDown = [&](UINT key) {
            if (GetAsyncKeyState(key) & 0x8000) return true;
            // Raw input can arrive before async state updates. An old unmatched make must not block later notes.
            return rawDown_[key] && now - rawTicks_[key] < 35;
        };
        if (modifierDown(VK_LCONTROL) || modifierDown(VK_RCONTROL)) encoded |= 1u << 9;
        if (modifierDown(VK_LSHIFT) || modifierDown(VK_RSHIFT)) encoded |= 1u << 10;
        if (modifierDown(VK_LMENU) || modifierDown(VK_RMENU)) encoded |= 1u << 11;
        if (modifierDown(VK_LWIN) || modifierDown(VK_RWIN)) encoded |= 1u << 12;
        if (GetForegroundWindow() == target_) encoded |= 1u << 13;
        PostMessageW(target_, Message, encoded, 0);
    }

    void ReadRaw(HRAWINPUT handle) {
        RAWINPUT input{};
        UINT size = sizeof(input);
        const UINT read = GetRawInputData(handle, RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER));
        if (read == UINT(-1) || read < sizeof(RAWINPUTHEADER) + sizeof(RAWKEYBOARD) ||
            input.header.dwType != RIM_TYPEKEYBOARD) return;
        if (learning_.load() && !(input.data.keyboard.Flags & RI_KEY_BREAK)) {
            std::lock_guard<std::mutex> lock(deviceMutex_);
            for (int i = 0; i < (int)devices_.size(); ++i)
                if (std::find(devices_[i].handles.begin(), devices_[i].handles.end(), input.header.hDevice) != devices_[i].handles.end()) {
                    selectedDevice_.store(i);
                    learning_.store(false);
                    break;
                }
            return;
        }
        const int selected = SyncInputSelection();
        unsigned sourceBit = 0;
        if (selected != -1) {
            std::lock_guard<std::mutex> lock(deviceMutex_);
            const auto matchesDevice = [&](int index) {
                if (index < 0 || index >= static_cast<int>(devices_.size())) return false;
                const auto& handles = devices_[index].handles;
                return std::find(handles.begin(), handles.end(), input.header.hDevice) != handles.end();
            };
            if (selected == FirstTwoDevices) {
                sourceBit = matchesDevice(0) ? 1u : matchesDevice(1) ? 2u : 0u;
                if (!sourceBit) return;
            } else if (!matchesDevice(selected)) return;
        }
        const auto& key = input.data.keyboard;
        UINT vk = key.VKey;
        if (vk == VK_RETURN && (key.Flags & RI_KEY_E0)) {
            vk = KeypadEnter;
        }
        // With Num Lock off Windows reports navigation keys for the keypad.
        // The non-extended scan codes identify the physical keypad reliably.
        if (!(key.Flags & RI_KEY_E0)) {
            if (const UINT numpad = KeyboardNumpadKey(key.MakeCode)) vk = numpad;
        }
        if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) {
            UINT scan = key.MakeCode;
            if (key.Flags & RI_KEY_E0) scan |= 0xE000;
            vk = MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
        }
        if (!IsPolledKey(vk)) return;
        rawTicks_[vk] = GetTickCount64();
        bool down = (key.Flags & RI_KEY_BREAK) == 0;
        if (sourceBit) {
            auto& sources = pairDown_[vk];
            if (down) sources |= sourceBit;
            else sources &= ~sourceBit;
            down = sources != 0;
        }
        if (vk != key.VKey && IsPolledKey(key.VKey)) {
            rawTicks_[key.VKey] = rawTicks_[vk];
            if (down) rawAlias_[vk] = key.VKey;
        }
        if (!down) {
            if (rawAlias_[vk]) rawTicks_[rawAlias_[vk]] = rawTicks_[vk];
            rawAlias_[vk] = 0;
        }
        rawDown_[vk] = down;
        // The edge state also deduplicates raw input if polling already recovered a missing break.
        Emit(vk, down);
    }

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto self = reinterpret_cast<BackgroundKeyboard*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self && message == WM_INPUT) self->ReadRaw(reinterpret_cast<HRAWINPUT>(lParam));
        if (self && message == WM_INPUT_DEVICE_CHANGE) {
            self->RefreshDevices();
            if (self->selectedDevice_.load() == FirstTwoDevices) self->ResetRawState();
        }
        if (message == WM_DESTROY) PostQuitMessage(0);
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void Run(std::promise<bool> ready) noexcept {
        bool signalled = false;
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        const wchar_t* className = L"Mic93BackgroundKeyboard";
        bool registered = false;
        HWND window = nullptr;
        try {
            WNDCLASSW windowClass{};
            windowClass.lpfnWndProc = WindowProc;
            windowClass.hInstance = instance;
            windowClass.lpszClassName = className;
            registered = RegisterClassW(&windowClass) != 0;
            if (registered) window = CreateWindowExW(0, className, L"", 0, 0, 0, 0, 0,
                                                     HWND_MESSAGE, nullptr, instance, this);
            window_.store(window);
            {
                UINT count = 0;
                GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
                std::vector<RAWINPUTDEVICELIST> list(count);
                if (count && GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST)) != UINT(-1)) {
                    std::lock_guard<std::mutex> lock(deviceMutex_);
                    devices_.clear();
                    std::vector<std::wstring> seen;
                    for (const auto& item : list) if (item.dwType == RIM_TYPEKEYBOARD) {
                        UINT chars = 0;
                        GetRawInputDeviceInfoW(item.hDevice, RIDI_DEVICENAME, nullptr, &chars);
                        std::wstring name(chars, L'\0');
                        if (chars) GetRawInputDeviceInfoW(item.hDevice, RIDI_DEVICENAME, name.data(), &chars);
                        // One physical keyboard often exposes separate HID collections
                        // (keys, media controls, etc.). Keep one entry per device path.
                        for (;;) {
                            size_t cut = name.find(L"&MI_");
                            if (cut == std::wstring::npos) cut = name.find(L"&mi_");
                            if (cut == std::wstring::npos) cut = name.find(L"&COL");
                            if (cut == std::wstring::npos) cut = name.find(L"&col");
                            if (cut == std::wstring::npos || cut + 6 > name.size()) break;
                            name.erase(cut, 6);
                        }
                        if (std::find(seen.begin(), seen.end(), name) != seen.end()) continue;
                        seen.push_back(name);
                        devices_.push_back({ {item.hDevice}, std::move(name) });
                    }
                }
            }
            RefreshDevices();
            RAWINPUTDEVICE keyboard{0x01, 0x06, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, window};
            rawReady_.store(window && RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard)));
            ready.set_value(window != nullptr);
            signalled = true;
            bool done = window == nullptr;
            while (!done) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    if (message.message == WM_QUIT) { done = true; break; }
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                if (done) break;
                const ULONGLONG now = GetTickCount64();
                std::array<bool, 256> heldAliases{};
                for (UINT alias : rawAlias_) heldAliases[alias] = true;
                const bool pollAllKeys = SyncInputSelection() == -1 && !learning_.load();
                for (UINT vk = 8; vk < 255; ++vk) {
                    if (!IsPolledKey(vk) || heldAliases[vk] || now - rawTicks_[vk] <= 150) continue;
                    // These keys share the Windows async code with another physical key.
                    if (vk == KeypadEnter || rawAlias_[vk]) continue;
                    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
                    if (!down) {
                        rawDown_[vk] = false;
                        pairDown_[vk] = 0;
                    }
                    if (pollAllKeys || !down) Emit(vk, down);
                }
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
            }
        } catch (...) {
            if (!signalled) {
                try { ready.set_value(false); } catch (...) {}
            }
        }
        if (rawReady_.exchange(false)) {
            RAWINPUTDEVICE keyboard{0x01, 0x06, RIDEV_REMOVE, nullptr};
            RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard));
        }
        window_.store(nullptr);
        if (window && IsWindow(window)) DestroyWindow(window);
        if (registered) UnregisterClassW(className, instance);
    }

    HWND target_ = nullptr;
    std::atomic<HWND> window_{nullptr};
    std::atomic<bool> rawReady_{false};
    KeyboardEdgeState edges_;
    std::array<bool, 256> rawDown_{};
    std::array<UINT, 256> rawAlias_{};
    std::array<ULONGLONG, 256> rawTicks_{};
    std::array<unsigned, 256> pairDown_{};
    int inputSelection_ = -1;
    struct Device { std::vector<HANDLE> handles; std::wstring name; std::wstring label; };
    mutable std::mutex deviceMutex_;
    std::vector<Device> devices_;
    std::atomic<int> selectedDevice_{-1};
    std::atomic<bool> learning_{false};
    std::thread worker_;
};
