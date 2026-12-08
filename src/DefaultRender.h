#pragma once
// Windows exposes no documented API for setting the default render endpoint;
// this COM interface is used only to undo VB-CABLE's installer default change.
struct __declspec(uuid("F8679F50-850A-41CF-9C72-430F290290C8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(LPCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(LPCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(LPCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(LPCWSTR, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(LPCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(LPCWSTR, AUDCLNT_SHAREMODE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(LPCWSTR, AUDCLNT_SHAREMODE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(LPCWSTR, const PROPERTYKEY, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(LPCWSTR, const PROPERTYKEY, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(LPCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(LPCWSTR, BOOL) = 0;
};

static const CLSID CLSID_PolicyConfigClient =
    { 0x870AF99C, 0x171D, 0x4F9E, { 0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9 } };
static const CLSID CLSID_Mic93DeviceEnumerator =
    { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };

static std::array<std::wstring, 3> CaptureDefaultRenderEndpoints() {
    std::array<std::wstring, 3> ids;
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(CLSID_Mic93DeviceEnumerator, nullptr, CLSCTX_ALL,
        IID_PPV_ARGS(&enumerator)))) return ids;
    for (int role = eConsole; role <= eCommunications; ++role) {
        IMMDevice* device = nullptr;
        LPWSTR id = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, static_cast<ERole>(role), &device)) && device) {
            if (SUCCEEDED(device->GetId(&id)) && id) ids[role] = id;
            if (id) CoTaskMemFree(id);
            device->Release();
        }
    }
    enumerator->Release();
    return ids;
}

static bool RestoreDefaultRenderEndpoints(const std::array<std::wstring, 3>& ids) {
    IPolicyConfig* policy = nullptr;
    if (FAILED(CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL,
        __uuidof(IPolicyConfig), reinterpret_cast<void**>(&policy))) || !policy) return false;

    bool restored = true;
    for (int role = eConsole; role <= eCommunications; ++role) {
        if (!ids[role].empty() && FAILED(policy->SetDefaultEndpoint(ids[role].c_str(), static_cast<ERole>(role))))
            restored = false;
    }
    policy->Release();
    return restored;
}
