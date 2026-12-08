#define NOMINMAX
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <setupapi.h>
#include <devguid.h>
#include <array>
#include <filesystem>
#include <string>
#include <cstring>
#include "DefaultRender.h"

// Hardware ID from the VB-CABLE INF. Renaming the endpoints in Sound settings
// must not cause a second driver installation on the next Mic93 update.
static bool CablePresent() {
    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_MEDIA, nullptr, nullptr, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) return false;
    SP_DEVINFO_DATA info{sizeof(info)};
    bool found = false;
    for (DWORD i = 0; !found && SetupDiEnumDeviceInfo(devices, i, &info); ++i) {
        wchar_t ids[2048]{};
        if (SetupDiGetDeviceRegistryPropertyW(devices, &info, SPDRP_HARDWAREID, nullptr,
            reinterpret_cast<BYTE*>(ids), sizeof(ids) - sizeof(wchar_t), nullptr)) {
            for (auto id = ids; *id; id += wcslen(id) + 1)
                if (!_wcsicmp(id, L"VBAudioVACWDM")) { found = true; break; }
        }
    }
    SetupDiDestroyDeviceInfoList(devices);
    return found;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR args, int) {
    if (!strcmp(args, "--detect")) return CablePresent() ? 0 : 1;
    const bool uninstall = strcmp(args, "--uninstall") == 0;
    if (!uninstall && strcmp(args, "--install") != 0) return 2;
    if (!uninstall && CablePresent()) return 0;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    const auto before = CaptureDefaultRenderEndpoints();
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const auto dir = std::filesystem::path(path).parent_path();
    const auto vendor = dir / L"VBCABLE_Setup_x64.exe";
    auto command = L"\"" + vendor.wstring() + L"\" " + std::wstring(uninstall ? L"-u" : L"-i");
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    int result = 2;
    if (CreateProcessW(vendor.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &startup, &process)) {
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
        for (int i = 0; i < 10 && !CablePresent(); ++i) Sleep(500);
        Sleep(2000); // Core Audio publishes default changes after PnP reports the device.
        result = uninstall ? (CablePresent() ? 2 : 0)
            : (CablePresent() ? 0 : ((code == 1 || code == 3010) ? 3010 : 2));
        if (!uninstall && CaptureDefaultRenderEndpoints() != before && !RestoreDefaultRenderEndpoints(before)) result = 4;
    }
    CoUninitialize();
    return result;
}
