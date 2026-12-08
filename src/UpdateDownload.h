#pragma once
#include <winhttp.h>
#include <wincrypt.h>
#include <memory>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "advapi32.lib")

// Fetch only from the release host, including after an HTTP redirect.
static bool DownloadReleaseFile(const std::string& url, const std::filesystem::path& file,
    DWORD limit, const std::function<void(DWORD, DWORD)>& progress = {}) {
    constexpr char host[] = "https://sephoang93-app-hub.anhqwe.chatgpt.site";
    if (url.rfind(std::string(host) + "/uploads/", 0) != 0) return false;
    using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Internet session(WinHttpOpen(L"Mic93 Update", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session) return false;
    WinHttpSetTimeouts(session.get(), 10000, 15000, 15000, 30000);
    Internet connection(WinHttpConnect(session.get(), L"sephoang93-app-hub.anhqwe.chatgpt.site",
        INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    if (!connection) return false;
    auto path = UTF8ToWide(url.substr(sizeof(host)-1));
    Internet req(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, nullptr,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH), WinHttpCloseHandle);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!req || !WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect))
        || !WinHttpSendRequest(req.get(), nullptr, 0, nullptr, 0, 0, 0)
        || !WinHttpReceiveResponse(req.get(), nullptr)) return false;
    DWORD code = 0, size = sizeof(code), expected = 0;
    if (!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        nullptr, &code, &size, nullptr) || code != 200) return false;
    size = sizeof(expected);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
        nullptr, &expected, &size, nullptr);
    if (expected > limit) return false;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    std::array<char, 32768> buffer;
    DWORD received = 0, n = 0;
    while (out) {
        if (!WinHttpReadData(req.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &n)) return false;
        if (!n) { out.close(); return out.good() && received && (!expected || received == expected); }
        if (n > limit - received) return false;
        out.write(buffer.data(), n);
        received += n;
        if (progress) progress(received, expected);
    }
    return false;
}

static bool MatchesReleaseHash(const std::filesystem::path& file, const std::string& expected) {
    if (expected.empty()) return true; // Legacy manifests are authenticated by HTTPS.
    if (expected.size() != 64) return false;
    HCRYPTPROV provider{};
    HCRYPTHASH hash{};
    if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return false;
    bool ok = CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash) != FALSE;
    std::ifstream input(file, std::ios::binary);
    std::array<char, 32768> bytes;
    while (ok && input) {
        input.read(bytes.data(), bytes.size());
        if (input.gcount()) ok = CryptHashData(hash, reinterpret_cast<BYTE*>(bytes.data()),
            static_cast<DWORD>(input.gcount()), 0) != FALSE;
    }
    BYTE digest[32]{};
    DWORD len = sizeof(digest);
    ok = ok && input.eof() && CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0);
    if (hash) CryptDestroyHash(hash);
    CryptReleaseContext(provider, 0);
    std::string hex;
    for (auto byte : digest) {
        hex += "0123456789abcdef"[byte >> 4];
        hex += "0123456789abcdef"[byte & 15];
    }
    return ok && _stricmp(hex.c_str(), expected.c_str()) == 0;
}
