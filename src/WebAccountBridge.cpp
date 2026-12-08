#define NOMINMAX
#include "WebAccountBridge.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>
#include <wincred.h>
#include <algorithm>
#include <cctype>
#include <memory>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>
#define _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#pragma comment(lib, "advapi32.lib")

namespace {
constexpr char kOrigin[] = "https://sephoang93.com";
constexpr char kFirebaseKey[] = MIC93_FIREBASE_KEY;
constexpr unsigned long long kSessionLifetimeMs = 55ull * 60 * 1000;
constexpr wchar_t kCredential[] = L"Mic93/FirebaseSession";
constexpr wchar_t kLibraryHost[] = L"mic93-library.anhqwe.chatgpt.site";
constexpr wchar_t kLibraryUrl[] = L"https://mic93-library.anhqwe.chatgpt.site/";
constexpr wchar_t kPublishPath[] = L"/api/profiles";

std::filesystem::path AvatarCachePath(const std::string& uid) {
    if (uid.empty() || !std::all_of(uid.begin(), uid.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    })) return {};
    wchar_t localAppData[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    return std::filesystem::path(localAppData) / L"Mic93" / (L"google-avatar-" + std::wstring(uid.begin(), uid.end()) + L".jpg");
}

bool DownloadGoogleAvatar(const std::string& url, const std::string& uid) {
    if (url.empty() || url.size() > 2048) return false;
    const std::wstring wideUrl(url.begin(), url.end());
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) return false;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    if (host.find(L"googleusercontent.com") == std::wstring::npos) return false;
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Handle session(WinHttpOpen(L"Mic93 avatar", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session) return false;
    WinHttpSetTimeouts(session.get(), 3000, 3000, 5000, 5000);
    Handle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0), WinHttpCloseHandle);
    if (!connection) return false;
    Handle request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) ||
        !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return false;
    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) return false;
    if (status != 200) return false;
    std::vector<char> image;
    char buffer[4096]; DWORD count = 0;
    do {
        if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &count) || image.size() + count > 2 * 1024 * 1024) return false;
        image.insert(image.end(), buffer, buffer + count);
    } while (count);
    if (image.size() < 16) return false;
    const auto cachePath = AvatarCachePath(uid);
    if (cachePath.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(cachePath.parent_path(), ec);
    if (ec) return false;
    const auto tempPath = cachePath.wstring() + L".tmp";
    { std::ofstream file(tempPath, std::ios::binary | std::ios::trunc); if (!file) return false;
      file.write(image.data(), static_cast<std::streamsize>(image.size())); if (!file) return false; }
    std::filesystem::remove(cachePath, ec); ec.clear();
    std::filesystem::rename(tempPath, cachePath, ec);
    if (ec) { std::filesystem::remove(tempPath, ec); return false; }
    return true;
}

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return value;
}

std::string RandomState() {
    unsigned char bytes[16]{};
    if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(32);
    for (unsigned char byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

void Reply(SOCKET client, int status, const char* body, bool allowOrigin) {
    const std::string payload = body;
    std::string response = "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : status == 204 ? " No Content" : " Error") + "\r\n"
        "Content-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\n"
        "Content-Length: " + std::to_string(payload.size()) + "\r\n";
    if (allowOrigin) response += std::string("Access-Control-Allow-Origin: ") + kOrigin + "\r\n"
        "Access-Control-Allow-Methods: POST, OPTIONS\r\nAccess-Control-Allow-Headers: content-type\r\n"
        "Access-Control-Allow-Private-Network: true\r\nVary: Origin\r\n";
    response += "\r\n" + payload;
    for (size_t sent = 0; sent < response.size();) {
        const int count = send(client, response.data() + sent, int(response.size() - sent), 0);
        if (count <= 0) break;
        sent += size_t(count);
    }
}

bool ReadRequest(SOCKET client, std::string& method, std::string& host, std::string& origin, std::string& body) {
    DWORD timeout = 3000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    std::string request;
    char buffer[2048];
    size_t headerEnd = std::string::npos;
    while (request.size() < 8192 && (headerEnd = request.find("\r\n\r\n")) == std::string::npos) {
        const int count = recv(client, buffer, sizeof(buffer), 0);
        if (count <= 0) return false;
        request.append(buffer, count);
    }
    if (headerEnd == std::string::npos) return false;
    std::istringstream lines(request.substr(0, headerEnd));
    std::string line;
    if (!std::getline(lines, line) || line.size() > 100) return false;
    std::istringstream first(line);
    std::string path;
    first >> method >> path;
    if (path != "/complete") return false;
    size_t length = 0;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = Lower(line.substr(0, colon));
        std::string value = line.substr(colon + 1);
        value.erase(0, value.find_first_not_of(" \t"));
        if (key == "host") host = value;
        if (key == "origin") origin = value;
        if (key == "content-length") {
            try { length = std::stoul(value); } catch (...) { return false; }
        }
    }
    if (method == "OPTIONS") return true;
    if (method != "POST" || length == 0 || length > 6000 || headerEnd + 4 + length > 8192) return false;
    body = request.substr(headerEnd + 4);
    while (body.size() < length) {
        const int count = recv(client, buffer, int(std::min(sizeof(buffer), length - body.size())), 0);
        if (count <= 0) return false;
        body.append(buffer, count);
    }
    body.resize(length);
    return true;
}

DWORD PostHttps(const wchar_t* host, const wchar_t* path, const wchar_t* headers,
    const std::string& body, std::string* response = nullptr) {
    using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Handle session(WinHttpOpen(L"Mic93/2.2.11", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session) return 0;
    WinHttpSetTimeouts(session.get(), 3000, 3000, 5000, 5000);
    Handle connection(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    if (!connection) return 0;
    Handle request(WinHttpOpenRequest(connection.get(), L"POST", path, nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) ||
        !WinHttpSendRequest(request.get(), headers, static_cast<DWORD>(-1),
        const_cast<char*>(body.data()), DWORD(body.size()), DWORD(body.size()), 0) || !WinHttpReceiveResponse(request.get(), nullptr)) return 0;
    DWORD status = 0, statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) return 0;
    if (!response || status < 200 || status >= 300) return status;
    char buffer[2048];
    DWORD count = 0;
    while (true) {
        if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &count)) return 0;
        if (!count) return status;
        if (response->size() + count > 16384) return 0;
        response->append(buffer, count);
    }
}

bool PostAuth(const wchar_t* host, const wchar_t* endpoint, const wchar_t* contentType,
    const std::string& body, std::string& response) {
    if (kFirebaseKey[0] == '\0') return false;
    const std::wstring path = endpoint + std::wstring(kFirebaseKey, kFirebaseKey + sizeof(kFirebaseKey) - 1);
    return PostHttps(host, path.c_str(), contentType, body, &response) == 200;
}

std::wstring BearerJsonHeaders(const std::string& token) {
    return L"Content-Type: application/json\r\nAuthorization: Bearer " +
        std::wstring(token.begin(), token.end()) + L"\r\n";
}

bool VerifyToken(const std::string& token, std::string& email, std::string& uid, std::string* avatarUrl = nullptr) {
    if (token.size() < 100 || token.size() > 4096 ||
        !std::all_of(token.begin(), token.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '_' || c == '-'; })) return false;
    std::string response;
    if (!PostAuth(L"identitytoolkit.googleapis.com", L"/v1/accounts:lookup?key=",
        L"Content-Type: application/json\r\n", "{\"idToken\":\"" + token + "\"}", response)) return false;
    try {
        using namespace winrt::Windows::Data::Json;
        const auto root = JsonObject::Parse(winrt::to_hstring(response));
        const auto users = root.GetNamedArray(L"users");
        if (users.Size() != 1) return false;
        const auto user = users.GetObjectAt(0);
        if (!user.GetNamedBoolean(L"emailVerified", false) || user.GetNamedBoolean(L"disabled", false)) return false;
        email = winrt::to_string(user.GetNamedString(L"email", L""));
        uid = winrt::to_string(user.GetNamedString(L"localId", L""));
        if (avatarUrl) *avatarUrl = winrt::to_string(user.GetNamedString(L"photoUrl", L""));
        return !email.empty() && email.size() <= 254 && !uid.empty();
    } catch (...) { return false; }
}

bool RefreshSession(const std::string& token, std::string& rotated, std::string& email, std::string& uid, std::string& idToken) {
    if (token.empty() || token.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) return false;
    std::string body = "grant_type=refresh_token&refresh_token=";
    constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned char c : token) {
        body += '%';
        body += hex[c >> 4];
        body += hex[c & 15];
    }
    std::string response;
    if (!PostAuth(L"securetoken.googleapis.com", L"/v1/token?key=",
        L"Content-Type: application/x-www-form-urlencoded\r\n", body, response)) return false;
    try {
        const auto json = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(response));
        rotated = winrt::to_string(json.GetNamedString(L"refresh_token", L""));
        idToken = winrt::to_string(json.GetNamedString(L"id_token", L""));
        return !rotated.empty() && VerifyToken(idToken, email, uid);
    } catch (...) { return false; }
}

bool SaveSession(const std::string& token) {
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t*>(kCredential);
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.CredentialBlobSize = static_cast<DWORD>(token.size());
    credential.CredentialBlob = reinterpret_cast<BYTE*>(const_cast<char*>(token.data()));
    return CredWriteW(&credential, 0) != FALSE;
}

bool RecordActivity(const std::string& token, const std::string& uid, const std::string& email, bool login) {
    if (uid.empty() || uid.size() > 128 || !std::all_of(uid.begin(), uid.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    })) return false;
    using namespace winrt::Windows::Data::Json;
    auto quote = [](const std::string& s) { return winrt::to_string(JsonValue::CreateStringValue(winrt::to_hstring(s)).Stringify()); };
    const std::string document = "projects/centering-app-m71nt/databases/ai-studio-khotiappandroida-be91ec60-2238-4b8e-ad35-0bfa842aa290/documents/app_account_activity/mic93_" + uid;
    std::string body = "{\"writes\":[{\"update\":{\"name\":" + quote(document) +
        ",\"fields\":{\"uid\":{\"stringValue\":" + quote(uid) + "},\"app\":{\"stringValue\":\"mic93\"},\"email\":{\"stringValue\":" + quote(email) +
        "}}},\"updateMask\":{\"fieldPaths\":[\"uid\",\"app\",\"email\"]},\"updateTransforms\":[{\"fieldPath\":\"lastSeenAt\",\"setToServerValue\":\"REQUEST_TIME\"}";
    if (login) body += ",{\"fieldPath\":\"lastLoginAt\",\"setToServerValue\":\"REQUEST_TIME\"}";
    body += "]}]}";
    using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Handle session(WinHttpOpen(L"Mic93 activity", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session) return false;
    WinHttpSetTimeouts(session.get(), 3000, 3000, 5000, 5000);
    Handle connection(WinHttpConnect(session.get(), L"firestore.googleapis.com", INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    if (!connection) return false;
    Handle req(WinHttpOpenRequest(connection.get(), L"POST", L"/v1/projects/centering-app-m71nt/databases/ai-studio-khotiappandroida-be91ec60-2238-4b8e-ad35-0bfa842aa290/documents:commit", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    const std::wstring headers = std::wstring(L"Content-Type: application/json\r\nAuthorization: Bearer ") + winrt::to_hstring(token).c_str() + L"\r\n";
    if (!req || !WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) ||
        !WinHttpSendRequest(req.get(), headers.c_str(), static_cast<DWORD>(-1), const_cast<char*>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) return false;
    DWORD status = 0, statusSize = sizeof(status);
    return WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) && status == 200;
}
}

WebAccountBridge::~WebAccountBridge() {
    Stop();
    if (publishWorker_.joinable()) publishWorker_.join();
    if (libraryWorker_.joinable()) libraryWorker_.join();
}

WebAccountBridge::PublishStatus WebAccountBridge::GetPublishStatus() const {
    return publishStatus_.load();
}

void WebAccountBridge::PublishProfile(std::string json) {
    if (GetPublishStatus() == PublishStatus::Publishing) return;
    if (publishWorker_.joinable()) publishWorker_.join();
    if (json.empty() || json.size() > 1024 * 1024) {
        publishStatus_.store(PublishStatus::InvalidProfile);
        return;
    }
    std::string token;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (GetTickCount64() < expiresAt_) token = idToken_;
    }
    if (token.empty()) {
        publishStatus_.store(PublishStatus::SignInRequired);
        return;
    }
    publishStatus_.store(PublishStatus::Publishing);
    try {
        publishWorker_ = std::thread([this, token = std::move(token), json = std::move(json)] {
            PublishStatus result = PublishStatus::Failed;
            try {
                const auto headers = BearerJsonHeaders(token);
                const DWORD status = PostHttps(kLibraryHost, kPublishPath, headers.c_str(), json);
                if (status >= 200 && status < 300) result = PublishStatus::Published;
                else if (status == 401 || status == 403) result = PublishStatus::SignInRequired;
                else if (status == 409) result = PublishStatus::LimitReached;
                else if (status == 400 || status == 413 || status == 422) result = PublishStatus::InvalidProfile;
            } catch (...) {}
            publishStatus_.store(result);
        });
    } catch (...) {
        publishStatus_.store(PublishStatus::Failed);
    }
}

bool WebAccountBridge::IsOpeningProfileLibrary() const {
    return libraryOpening_.load();
}

void WebAccountBridge::OpenProfileLibrary(HWND owner, bool manageProfiles) {
    if (IsOpeningProfileLibrary()) return;
    if (libraryWorker_.joinable()) libraryWorker_.join();
    const std::wstring url = std::wstring(kLibraryUrl) + (manageProfiles ? L"?mine=1" : L"");
    std::string token, uid;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (GetTickCount64() < expiresAt_) { token = idToken_; uid = uid_; }
    }
    if (token.empty()) {
        ShellExecuteW(owner, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    libraryOpening_.store(true);
    try {
        libraryWorker_ = std::thread([this, token = std::move(token), uid = std::move(uid), browserUrl = url]() mutable {
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            try {
                const auto headers = BearerJsonHeaders(token);
                std::string response;
                const DWORD status = PostHttps(kLibraryHost, L"/api/session/link", headers.c_str(), "{}", &response);
                if (status >= 200 && status < 300) {
                    const auto json = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(response));
                    const auto code = json.GetNamedString(L"code", L"");
                    const bool validCode = code.size() == 64 && std::all_of(code.begin(), code.end(), [](wchar_t c) {
                        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
                    });
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (validCode && uid == uid_ && GetTickCount64() < expiresAt_) {
                        browserUrl += L"#connect=";
                        browserUrl += code.c_str();
                    }
                }
            } catch (...) {}
            ShellExecuteW(nullptr, L"open", browserUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (SUCCEEDED(apartment)) CoUninitialize();
            libraryOpening_.store(false);
        });
    } catch (...) {
        libraryOpening_.store(false);
        ShellExecuteW(owner, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void WebAccountBridge::Stop() {
    const SOCKET listener = listener_.exchange(INVALID_SOCKET);
    if (listener != INVALID_SOCKET) closesocket(listener);
    if (worker_.joinable()) worker_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    waiting_ = false;
}

void WebAccountBridge::Disconnect() {
    Stop();
    CredDeleteW(kCredential, CRED_TYPE_GENERIC, 0);
    std::lock_guard<std::mutex> lock(mutex_);
    email_.clear();
    avatarPath_.clear();
    message_.clear();
    expiresAt_ = 0;
    idToken_.clear(); uid_.clear(); nextActivity_ = 0; activityLoginPending_ = false;
}

void WebAccountBridge::RestoreIfNeeded() {
    const auto now = GetTickCount64();
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!waiting_ && expiresAt_ > now + 5ull * 60 * 1000 && !idToken_.empty() && now >= nextActivity_) {
            const auto token = idToken_, uid = uid_, email = email_;
            const bool login = activityLoginPending_;
            waiting_ = true;
            nextActivity_ = now + 2ull * 60 * 1000;
            lock.unlock();
            if (worker_.joinable()) worker_.join();
            worker_ = std::thread([this, token, uid, email, login] {
                winrt::init_apartment();
                const bool ok = RecordActivity(token, uid, email, login);
                { std::lock_guard<std::mutex> guard(mutex_); if (ok && login) activityLoginPending_ = false; waiting_ = false; }
                winrt::uninit_apartment();
            });
            return;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (waiting_ || now < nextRestore_ || expiresAt_ > now + 5ull * 60 * 1000) return;
        nextRestore_ = now + 60 * 1000;
    }
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(kCredential, CRED_TYPE_GENERIC, 0, &credential)) return;
    std::string token;
    if (credential->CredentialBlobSize)
        token.assign(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
    CredFree(credential);
    Stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waiting_ = true;
    }
    worker_ = std::thread([this, token = std::move(token)] {
        winrt::init_apartment();
        std::string rotated, email, uid, idToken, avatarUrl;
        const bool ok = RefreshSession(token, rotated, email, uid, idToken);
        if (ok) {
            std::string ignoredEmail, ignoredUid;
            VerifyToken(idToken, ignoredEmail, ignoredUid, &avatarUrl);
            if (!avatarUrl.empty()) DownloadGoogleAvatar(avatarUrl, uid);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (ok) {
                email_ = email;
                const auto avatarPath = AvatarCachePath(uid_);
                avatarPath_ = !avatarUrl.empty() && std::filesystem::exists(avatarPath) ? avatarPath.wstring() : L"";
                const bool restored = uid_.empty();
                uid_ = uid; idToken_ = idToken;
                if (restored) { activityLoginPending_ = true; nextActivity_ = 0; }
                expiresAt_ = GetTickCount64() + kSessionLifetimeMs;
                message_.clear();
                SaveSession(rotated);
            } else if (GetTickCount64() >= expiresAt_) {
                message_ = "Chưa khôi phục được phiên. Kiểm tra kết nối hoặc đăng nhập lại.";
            }
            waiting_ = false;
        }
        winrt::uninit_apartment();
    });
}

WebAccountBridge::Status WebAccountBridge::GetStatus() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool connected = !email_.empty() && GetTickCount64() < expiresAt_;
    return {connected ? email_ : "", connected ? avatarPath_ : L"", message_, connected, waiting_};
}

bool WebAccountBridge::StartLogin(HWND owner, bool registerMode) {
    Stop();
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return false;
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    int addressSize = sizeof(address);
    if (listener == INVALID_SOCKET || bind(listener, reinterpret_cast<sockaddr*>(&address), addressSize) != 0 ||
        listen(listener, 4) != 0 || getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressSize) != 0) {
        if (listener != INVALID_SOCKET) closesocket(listener);
        WSACleanup();
        return false;
    }
    const std::string state = RandomState();
    if (state.empty()) { closesocket(listener); WSACleanup(); return false; }
    const unsigned short port = ntohs(address.sin_port);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        email_.clear();
        avatarPath_.clear();
        idToken_.clear(); uid_.clear(); nextActivity_ = 0; activityLoginPending_ = false;
        expiresAt_ = 0;
        message_ = "Đang chờ xác nhận trên web...";
        waiting_ = true;
    }
    listener_.store(listener);
    worker_ = std::thread(&WebAccountBridge::Serve, this, port, state);
    const std::string url = std::string("https://sephoang93.com/?auth=") + (registerMode ? "register" : "connect") +
        "&mic93_port=" + std::to_string(port) + "&mic93_state=" + state + "&mic93_session=2";
    const std::wstring wideUrl(url.begin(), url.end());
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", wideUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
        Stop();
        std::lock_guard<std::mutex> lock(mutex_);
        message_ = "Không mở được trình duyệt.";
        return false;
    }
    return true;
}

void WebAccountBridge::Serve(unsigned short port, std::string state) {
    winrt::init_apartment();
    const unsigned long long deadline = GetTickCount64() + 5ull * 60 * 1000;
    bool verified = false;
    while (listener_.load() != INVALID_SOCKET && GetTickCount64() < deadline && !verified) {
        fd_set readers{};
        FD_ZERO(&readers);
        FD_SET(listener_.load(), &readers);
        timeval timeout{1, 0};
        if (select(0, &readers, nullptr, nullptr, &timeout) <= 0) continue;
        SOCKET client = accept(listener_.load(), nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        std::string method, host, origin, body;
        const bool readable = ReadRequest(client, method, host, origin, body);
        const bool trusted = readable && origin == kOrigin && host == "127.0.0.1:" + std::to_string(port);
        if (!trusted) Reply(client, 403, "Forbidden", false);
        else if (method == "OPTIONS") Reply(client, 204, "", true);
        else {
            try {
                const auto request = winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(body));
                const std::string sentState = winrt::to_string(request.GetNamedString(L"state", L""));
                const std::string token = winrt::to_string(request.GetNamedString(L"idToken", L""));
                std::string email, uid, avatarUrl;
                verified = sentState == state && VerifyToken(token, email, uid, &avatarUrl);
                if (verified) {
                    if (!avatarUrl.empty()) DownloadGoogleAvatar(avatarUrl, uid);
                    const auto refresh = winrt::to_string(request.GetNamedString(L"refreshToken", L""));
                    std::string rotated, refreshedEmail, refreshedUid, refreshedIdToken;
                    const bool remember = RefreshSession(refresh, rotated, refreshedEmail, refreshedUid, refreshedIdToken) && uid == refreshedUid;
                    std::lock_guard<std::mutex> lock(mutex_);
                    email_ = email;
                    const auto avatarPath = AvatarCachePath(uid_);
                    avatarPath_ = !avatarUrl.empty() && std::filesystem::exists(avatarPath) ? avatarPath.wstring() : L"";
                    uid_ = uid; idToken_ = token; activityLoginPending_ = true; nextActivity_ = 0;
                    CredDeleteW(kCredential, CRED_TYPE_GENERIC, 0);
                    message_ = remember && SaveSession(rotated) ? "" : "Phiên hiện tại sẽ hết hạn khi đóng Mic93.";
                    expiresAt_ = GetTickCount64() + kSessionLifetimeMs;
                }
            } catch (...) { verified = false; }
            Reply(client, verified ? 200 : 401, verified ? "Connected" : "Unauthorized", true);
        }
        closesocket(client);
    }
    const SOCKET listener = listener_.exchange(INVALID_SOCKET);
    if (listener != INVALID_SOCKET) closesocket(listener);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waiting_ = false;
        if (!verified && message_ == "Đang chờ xác nhận trên web...") message_ = "Hết thời gian kết nối. Hãy thử lại.";
    }
    winrt::uninit_apartment();
    WSACleanup();
}
