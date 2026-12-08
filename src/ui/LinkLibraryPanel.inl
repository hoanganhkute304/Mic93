#include "LibrarySounds.inl"
// Persistent URL library, exported as named JSON records.
struct LinkLibraryItem { std::string name; std::string url; };
static std::vector<LinkLibraryItem> g_LinkLibraryItems;
static bool g_LinkLibraryLoaded = false;
static char g_LinkLibraryInput[1024] = "";
static char g_LinkLibraryName[256] = "";
static void SaveLinkLibrary();
static std::atomic<bool> g_JsonImportActive{ false };
static bool g_JsonImportShow = false;
static std::atomic<int> g_JsonImportCurrent{ 0 };
static std::atomic<int> g_JsonImportTotal{ 0 };
static std::atomic<int> g_JsonImportFailed{ 0 };
static std::mutex g_JsonImportStatusMutex;
static std::string g_JsonImportStatus;

struct JsonImportSound {
    int slot = -1;
    std::string name, file, sourceUrl;
    float volume = 1.0f, startTime = 0.0f, endTime = 0.0f;
    UINT hotkey = 0;
    std::array<float, AudioEngine::FX_COUNT> fx{};
};
struct RemoteLibraryJson {
    std::string groupName, name, url, iconUrl, iconCachePath, updatedAt;
    long long size = 0;
};
static std::mutex g_RemoteLibraryMutex;
static std::vector<RemoteLibraryJson> g_RemoteLibraryFiles;
static std::atomic<bool> g_RemoteLibraryLoading{ false };
static std::atomic<bool> g_RemoteLibraryRequested{ false };
static std::vector<std::pair<std::string, ID3D11ShaderResourceView*>> g_RemoteLibraryIconTextures;
static RemoteLibraryJson g_RemoteLibraryPendingImport;
static bool g_RemoteLibraryOpenConfirm = false;
static std::atomic<int> g_RemoteDownloadState{ 0 }; // idle, downloading, ready, importing, done, failed
static std::mutex g_RemoteDownloadedPathMutex;
static std::string g_RemoteDownloadedJsonPath;

static void ReleaseRemoteLibraryIconTextures() {
    for (auto& item : g_RemoteLibraryIconTextures) if (item.second) item.second->Release();
    g_RemoteLibraryIconTextures.clear();
}
static std::string g_RemoteLibraryStatus = "Chưa tải danh sách";

static void SetJsonImportStatus(const std::string& status) {
    std::lock_guard<std::mutex> lock(g_JsonImportStatusMutex);
    g_JsonImportStatus = status;
}
static std::string LibraryJsonReadField(const std::string& line, const char* field);

static double LibraryJsonReadNumber(const std::string& line, const char* field, double fallback = 0.0) {
    const std::string key = std::string("\"") + field + "\"";
    size_t p = line.find(key);
    if (p == std::string::npos || (p = line.find(':', p + key.size())) == std::string::npos) return fallback;
    try { return std::stod(line.substr(p + 1)); } catch (...) { return fallback; }
}

static bool DownloadRemoteLibraryGroup(const std::string& groupName, std::vector<RemoteLibraryJson>& parsed) {
    std::error_code ec;
    const std::string safeGroupName = groupName == "WALLPAPER" ? "wallpaper" : "pip";
    const std::string manifestPath = "memes_data/remote_json_manifest_" + safeGroupName + ".tmp";
    std::filesystem::remove(manifestPath, ec);
    const std::string url = "https://ads93.anhqwe.chatgpt.site/api/json-groups?name=" + groupName;
    const HRESULT result = URLDownloadToFileA(nullptr, url.c_str(), manifestPath.c_str(), 0, nullptr);
    if (result != S_OK) return false;

    std::ifstream in(manifestPath, std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::filesystem::remove(manifestPath, ec);
    if (json.find("\"success\":true") == std::string::npos) return false;

    size_t pos = json.find("\"items\"");
    pos = pos == std::string::npos ? pos : json.find('[', pos);
    if (pos == std::string::npos) return false;
    ++pos;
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
        RemoteLibraryJson item;
        item.groupName = groupName;
        item.name = LibraryJsonReadField(object, "name");
        item.url = LibraryJsonReadField(object, "url");
        item.iconUrl = LibraryJsonReadField(object, "iconUrl");
        item.updatedAt = LibraryJsonReadField(object, "updatedAt");
        item.size = (long long)LibraryJsonReadNumber(object, "size", 0);
        if (item.iconUrl.rfind("/", 0) == 0)
            item.iconUrl = "https://ads93.anhqwe.chatgpt.site" + item.iconUrl;
        if (!item.name.empty() && item.url.rfind("https://ads93.anhqwe.chatgpt.site/", 0) == 0)
            parsed.push_back(std::move(item));
        pos = end + 1;
    }
    return true;
}

static void RefreshRemoteLibraryList() {
    bool expected = false;
    if (!g_RemoteLibraryLoading.compare_exchange_strong(expected, true)) return;
    g_RemoteLibraryRequested.store(true);
    {
        std::lock_guard<std::mutex> lock(g_RemoteLibraryMutex);
        g_RemoteLibraryStatus = "Đang tải danh sách…";
    }
    std::thread([]() {
        std::error_code ec;
        std::filesystem::create_directories("memes_data", ec);
        std::vector<RemoteLibraryJson> parsed;
        std::vector<std::string> failedGroups;
        for (const char* group : { "WALLPAPER", "PIP93" })
            if (!DownloadRemoteLibraryGroup(group, parsed)) failedGroups.emplace_back(group);
        const std::filesystem::path iconDir = std::filesystem::absolute("memes_data/remote_json/icons");
        std::filesystem::create_directories(iconDir, ec);
        const std::string iconPrefix = "https://ads93.anhqwe.chatgpt.site/";
        for (auto& item : parsed) {
            if (item.iconUrl.rfind(iconPrefix, 0) != 0) continue;
            const size_t hash = std::hash<std::string>{}(item.iconUrl);
            item.iconCachePath = (iconDir / (std::to_string(hash) + ".webp")).string();
            if (!std::filesystem::exists(item.iconCachePath, ec))
                URLDownloadToFileA(nullptr, item.iconUrl.c_str(), item.iconCachePath.c_str(), 0, nullptr);
        }
        {
            std::lock_guard<std::mutex> lock(g_RemoteLibraryMutex);
            g_RemoteLibraryFiles = std::move(parsed);
            if (failedGroups.empty()) g_RemoteLibraryStatus.clear();
            else {
                g_RemoteLibraryStatus = "Không tải được nhóm: ";
                for (size_t i = 0; i < failedGroups.size(); ++i) {
                    if (i) g_RemoteLibraryStatus += ", ";
                    g_RemoteLibraryStatus += failedGroups[i];
                }
                g_RemoteLibraryStatus += ".";
            }
        }
        g_RemoteLibraryLoading.store(false);
    }).detach();
}

static std::string LibraryJsonEscape(const std::string& value) {
    std::string out;
    for (char c : value) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20) out.push_back(c);
                break;
        }
    }
    return out;
}

static std::string LibraryJsonReadField(const std::string& line, const char* field) {
    const std::string key = std::string("\"") + field + "\"";
    size_t p = line.find(key);
    if (p == std::string::npos || (p = line.find(':', p + key.size())) == std::string::npos) return {};
    ++p;
    while (p < line.size() && std::isspace((unsigned char)line[p])) ++p;
    if (p >= line.size() || line[p] != '"') return {};
    std::string out;
    for (++p; p < line.size(); ++p) {
        if (line[p] == '"') break;
        if (line[p] == '\\' && p + 1 < line.size()) {
            const char escaped = line[++p];
            switch (escaped) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                default: out.push_back(escaped); break;
            }
        } else out.push_back(line[p]);
    }
    return out;
}

static std::string LibraryUrlFromLine(std::string line) {
    line = TrimSpaces(line);
    const size_t md = line.find("](");
    if (md != std::string::npos) {
        const size_t end = line.find(')', md + 2);
        if (end != std::string::npos) line = line.substr(md + 2, end - md - 2);
    }
    else if (!line.empty() && line.front() == '<' && line.back() == '>') {
        line = line.substr(1, line.size() - 2);
    }
    return TrimSpaces(line);
}

static void LoadLinkLibrary() {
    g_LinkLibraryItems.clear();
    std::error_code ec;
    std::filesystem::create_directories("memes_data", ec);
    std::ifstream in("memes_data/library.json", std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        std::string name = LibraryJsonReadField(line, "name");
        std::string url = LibraryJsonReadField(line, "url");
        // Migrate the old one-URL-per-line TXT library when JSON does not exist yet.
        if (url.empty() && !in.is_open()) url = LibraryUrlFromLine(line);
        if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
            if (name.empty()) name = url;
            if (std::none_of(g_LinkLibraryItems.begin(), g_LinkLibraryItems.end(), [&](const LinkLibraryItem& item) { return item.url == url; }))
                g_LinkLibraryItems.push_back({ name, url });
        }
    }
    g_LinkLibraryLoaded = true;
    // One-time migration from the earlier TXT file.
    if (g_LinkLibraryItems.empty()) {
        std::ifstream legacy("memes_data/library.txt", std::ios::binary);
        while (std::getline(legacy, line)) {
            std::string url = LibraryUrlFromLine(line);
            if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0)
                g_LinkLibraryItems.push_back({ url, url });
        }
        if (!g_LinkLibraryItems.empty()) SaveLinkLibrary();
    }
    g_LinkLibraryLoaded = true;
}

static bool WriteLinkLibraryJson(const std::filesystem::path& path, std::string* linkedProfileJson, int* linkedSlotCount) {
    const bool linkedSlotsOnly = linkedProfileJson != nullptr;
    if (linkedSlotCount) *linkedSlotCount = 0;
    std::ostringstream out;
    out << "{\r\n  \"profile\":\"" << LibraryJsonEscape(gEngine ? gEngine->getCurrentProfile() : "Default") << "\",\r\n";
    out << "  \"library\":[\r\n";
    if (!linkedSlotsOnly) {
        for (size_t i = 0; i < g_LinkLibraryItems.size(); ++i) {
            const auto& item = g_LinkLibraryItems[i];
            out << "  {\"name\":\"" << LibraryJsonEscape(item.name) << "\",\"url\":\"" << LibraryJsonEscape(item.url) << "\"}"
                << (i + 1 < g_LinkLibraryItems.size() ? "," : "") << "\r\n";
        }
    }
    out << "  ],\r\n  \"slots\":[\r\n";
    bool firstSlot = true;
    if (gEngine) {
        std::array<std::string, AudioEngine::MAX_SLOTS> sourceUrls;
        {
            std::lock_guard<std::mutex> lock(g_SlotSourceUrlsMutex);
            sourceUrls = g_SlotSourceUrls;
        }
        for (int i = 0; i < AudioEngine::MAX_SLOTS; ++i) {
            const auto& slot = gEngine->getSlot(i);
            if (slot.state == MemeState::EMPTY) continue;
            std::string sourceUrl = sourceUrls[i];
            bool hasLinkSource = sourceUrl.rfind("http://", 0) == 0 || sourceUrl.rfind("https://", 0) == 0;
            // Older profiles may have moved a sound without moving its link mapping.
            // Link downloads use slot_<original-slot>_<id> filenames, so recover the
            // source URL from that original slot if the current slot has no mapping.
            if (linkedSlotsOnly && !hasLinkSource) {
                const std::string filename = std::filesystem::path(slot.filePath).filename().string();
                if (filename.rfind("slot_", 0) == 0) {
                    const size_t separator = filename.find('_', 5);
                    if (separator != std::string::npos) {
                        try {
                            const int originalSlot = std::stoi(filename.substr(5, separator - 5));
                            if (originalSlot >= 0 && originalSlot < AudioEngine::MAX_SLOTS) {
                                const std::string& originalUrl = sourceUrls[originalSlot];
                                if (originalUrl.rfind("http://", 0) == 0 || originalUrl.rfind("https://", 0) == 0) {
                                    sourceUrl = originalUrl;
                                    hasLinkSource = true;
                                }
                            }
                        } catch (...) {}
                    }
                }
            }
            if (linkedSlotsOnly && !hasLinkSource) continue;
            if (linkedSlotsOnly && linkedSlotCount) ++*linkedSlotCount;
            if (!firstSlot) out << ",\r\n";
            firstSlot = false;
            out << "    {\"slot\":" << i
                << ",\"key\":\"" << LibraryJsonEscape(KEY_LAYOUT[i].label)
                << "\",\"name\":\"" << LibraryJsonEscape(slot.displayName)
                << "\",\"file\":\"" << LibraryJsonEscape(linkedSlotsOnly ? std::string() : slot.filePath)
                << "\",\"sourceUrl\":\"" << LibraryJsonEscape(sourceUrl)
                << "\",\"volume\":" << slot.volume
                << ",\"hotkey\":" << slot.hotkey
                << ",\"startTime\":" << slot.startTime
                << ",\"endTime\":" << slot.endTime
                << ",\"fxPhone\":" << slot.fxPhone
                << ",\"fxMegaphone\":" << slot.fxMegaphone
                << ",\"fxStatic\":" << slot.fxStatic
                << ",\"fxUnderwater\":" << slot.fxUnderwater
                << ",\"fxRobot\":" << slot.fxRobotSlot
                << ",\"fxBass\":" << slot.fxBass
                << ",\"fxDistort\":" << slot.fxDistort
                << ",\"fxCrush\":" << slot.fxCrush
                << ",\"fxTremolo\":" << slot.fxTremolo
                << ",\"fxEcho\":" << slot.fxEcho
                << ",\"fxFlanger\":" << slot.fxFlanger
                << ",\"fxGate\":" << slot.fxGate << "}";
        }
    }
    out << "\r\n  ]\r\n}\r\n";
    std::string json = out.str();
    if (!path.empty()) {
        std::error_code ec;
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(json.data(), static_cast<std::streamsize>(json.size()));
        file.close();
        if (!file) return false;
    }
    if (linkedProfileJson && !firstSlot) *linkedProfileJson = std::move(json);
    else if (linkedProfileJson) linkedProfileJson->clear();
    return true;
}

static void SaveLinkLibrary() {
    if (!g_LinkLibraryLoaded) LoadLinkLibrary();
    WriteLinkLibraryJson("memes_data/library.json");
}

static void ExportLinkLibraryJson() {
    wchar_t file[MAX_PATH] = L"Mic93_Library.json";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = L"JSON Files (*.json)\0*.json\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) WriteLinkLibraryJson(std::filesystem::path(file));
}

static std::vector<std::string> ExtractJsonArrayObjects(const std::string& json, const char* arrayName) {
    const std::string key = std::string("\"") + arrayName + "\"";
    size_t pos = json.find(key);
    if (pos == std::string::npos || (pos = json.find('[', pos + key.size())) == std::string::npos) return {};
    std::vector<std::string> objects;
    int depth = 0;
    size_t objectStart = std::string::npos;
    bool quoted = false, escaped = false;
    for (++pos; pos < json.size(); ++pos) {
        const char c = json[pos];
        if (escaped) { escaped = false; continue; }
        if (quoted && c == '\\') { escaped = true; continue; }
        if (c == '"') { quoted = !quoted; continue; }
        if (quoted) continue;
        if (c == '{') {
            if (depth++ == 0) objectStart = pos;
        } else if (c == '}') {
            if (depth > 0 && --depth == 0 && objectStart != std::string::npos)
                objects.emplace_back(json.substr(objectStart, pos - objectStart + 1));
        } else if (c == ']' && depth == 0) {
            break;
        }
    }
    return objects;
}

static void ImportProfileJson(HWND hwnd, const std::wstring& jsonPath) {
    if (g_JsonImportActive.load()) return;
    const auto profiles = gEngine->listProfiles();
    if (profiles.size() >= AudioEngine::MAX_PROFILES) {
        MessageBoxW(hwnd, L"Đã có 5 hồ sơ. Xóa một hồ sơ trước khi nhập thêm.", L"Mic93", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::ifstream in(std::filesystem::path(jsonPath), std::ios::binary);
    if (!in.is_open()) {
        MessageBoxW(hwnd, L"Không mở được tệp thư viện.", L"Nhập thư viện", MB_OK | MB_ICONERROR);
        return;
    }

    std::vector<JsonImportSound> sounds;
    std::vector<LinkLibraryItem> importedLinks;
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (const std::string& object : ExtractJsonArrayObjects(json, "library")) {
        const std::string url = LibraryJsonReadField(object, "url");
        if (!url.empty()) {
            const std::string name = LibraryJsonReadField(object, "name");
            if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0)
                importedLinks.push_back({ name.empty() ? url : name, url });
        }
    }
    for (const std::string& object : ExtractJsonArrayObjects(json, "slots")) {
        JsonImportSound item;
        item.slot = (int)LibraryJsonReadNumber(object, "slot", -1);
        item.name = LibraryJsonReadField(object, "name");
        item.file = LibraryJsonReadField(object, "file");
        item.sourceUrl = CleanMediaUrl(LibraryJsonReadField(object, "sourceUrl"));
        item.volume = (float)LibraryJsonReadNumber(object, "volume", 1.0);
        item.hotkey = (UINT)LibraryJsonReadNumber(object, "hotkey", 0);
        item.startTime = (float)LibraryJsonReadNumber(object, "startTime", 0.0);
        item.endTime = (float)LibraryJsonReadNumber(object, "endTime", 0.0);
        item.fx[0] = (float)LibraryJsonReadNumber(object, "fxPhone");
        item.fx[1] = (float)LibraryJsonReadNumber(object, "fxMegaphone");
        item.fx[2] = (float)LibraryJsonReadNumber(object, "fxStatic");
        item.fx[3] = (float)LibraryJsonReadNumber(object, "fxUnderwater");
        item.fx[4] = (float)LibraryJsonReadNumber(object, "fxRobot");
        item.fx[5] = (float)LibraryJsonReadNumber(object, "fxBass");
        item.fx[6] = (float)LibraryJsonReadNumber(object, "fxDistort");
        item.fx[7] = (float)LibraryJsonReadNumber(object, "fxCrush");
        item.fx[8] = (float)LibraryJsonReadNumber(object, "fxTremolo");
        item.fx[9] = (float)LibraryJsonReadNumber(object, "fxEcho");
        item.fx[10] = (float)LibraryJsonReadNumber(object, "fxFlanger");
        item.fx[11] = (float)LibraryJsonReadNumber(object, "fxGate");
        if (item.slot >= 0 && item.slot < AudioEngine::MAX_SLOTS) sounds.push_back(std::move(item));
    }

    std::string baseName = WideToUTF8(std::filesystem::path(jsonPath).stem().wstring());
    if (baseName.empty()) baseName = "ImportedProfile";
    std::string profileName = baseName;
    for (int suffix = 1; std::find(profiles.begin(), profiles.end(), profileName) != profiles.end(); ++suffix)
        profileName = baseName + " (" + std::to_string(suffix) + ")";
    if (!gEngine->createProfile(profileName)) {
        MessageBoxW(hwnd, L"Không tạo được hồ sơ để nhập.", L"Mic93", MB_OK | MB_ICONERROR);
        return;
    }
    if (!g_LinkLibraryLoaded) LoadLinkLibrary();
    for (const auto& item : importedLinks) {
        if (std::none_of(g_LinkLibraryItems.begin(), g_LinkLibraryItems.end(), [&](const LinkLibraryItem& existing) { return existing.url == item.url; }))
            g_LinkLibraryItems.push_back(item);
    }
    SaveLinkLibrary();
    gEngine->switchProfile(profileName);
    LoadSlotSourceUrls();
    g_NeedSyncRightPanel.store(true);

    std::vector<JsonImportSound> downloadable;
    for (const auto& item : sounds) {
        if (item.sourceUrl.rfind("http://", 0) == 0 || item.sourceUrl.rfind("https://", 0) == 0)
            downloadable.push_back(item);
    }
    g_JsonImportShow = true;
    g_JsonImportCurrent.store(0);
    g_JsonImportTotal.store((int)downloadable.size());
    g_JsonImportFailed.store(0);
    if (downloadable.empty()) {
        g_JsonImportActive.store(false);
        SetJsonImportStatus("Đã nhập thư viện. Bộ này không có liên kết nguồn để tải âm thanh.");
        return;
    }

    SetJsonImportStatus("Đang chuẩn bị tải âm thanh theo từng phím...");
    g_JsonImportActive.store(true);
    std::thread([downloadable = std::move(downloadable)]() {
        int succeeded = 0, failed = 0;
        for (size_t i = 0; i < downloadable.size(); ++i) {
            const JsonImportSound item = downloadable[i];
            std::string keyName = item.slot < AudioEngine::MAX_SLOTS ? KEY_LAYOUT[item.slot].label : "?";
            SetJsonImportStatus("Đang tải " + std::to_string(i + 1) + "/" + std::to_string(downloadable.size()) +
                " — phím " + keyName + ": " + (item.name.empty() ? item.sourceUrl : item.name));
            while (g_UrlDownloading.load()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
            g_UrlStatusMsg.clear();
            DownloadAudioFromUrl(item.slot, item.sourceUrl, false);
            while (g_UrlDownloading.load()) std::this_thread::sleep_for(std::chrono::milliseconds(250));
            if (g_UrlStatusMsg == "Thanh cong") {
                if (!item.name.empty()) gEngine->setSoundName(item.slot, item.name);
                gEngine->setSoundVolume(item.slot, item.volume, false);
                gEngine->setSoundHotkey(item.slot, item.hotkey ? item.hotkey : KEY_CODES[item.slot], false);
                gEngine->setSoundTrim(item.slot, item.startTime, item.endTime);
                gEngine->setSoundEffects(item.slot, item.fx, false);
                SetSlotSourceUrl(item.slot, item.sourceUrl);
                gEngine->saveSettings();
                ++succeeded;
            } else {
                ++failed;
                g_JsonImportFailed.store(failed);
            }
            g_JsonImportCurrent.store((int)i + 1);
        }
        SetJsonImportStatus("Hoàn tất: tải thành công " + std::to_string(succeeded) + "/" + std::to_string(downloadable.size()) +
            (failed ? ", lỗi " + std::to_string(failed) + " link." : " link."));
        g_JsonImportActive.store(false);
    }).detach();
}

static void ImportRemoteLibraryJson(const RemoteLibraryJson& remote) {
    const std::string allowedPrefix = "https://ads93.anhqwe.chatgpt.site/";
    if (remote.url.rfind(allowedPrefix, 0) != 0) return;
    std::string safeName = std::filesystem::path(remote.name).filename().string();
    if (safeName.empty() || safeName.find(".json") == std::string::npos) return;
    for (char& c : safeName) if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    std::error_code ec;
    const std::filesystem::path cacheDir = std::filesystem::absolute("memes_data/remote_json");
    std::filesystem::create_directories(cacheDir, ec);
    const std::filesystem::path localPath = cacheDir / safeName;
    const std::string localPathA = localPath.string();
    if (URLDownloadToFileA(nullptr, remote.url.c_str(), localPathA.c_str(), 0, nullptr) != S_OK) {
        MessageBoxW(GetActiveWindow(), L"Không tải được nội dung thư viện.", L"Thư viện", MB_OK | MB_ICONERROR);
        return;
    }
    ImportProfileJson(GetActiveWindow(), localPath.wstring());
}

static void RenderJsonImportProgress() {
    if (!g_JsonImportShow) return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
    ImGui::SetNextWindowSize(ImVec2(520, 150), ImGuiCond_Appearing);
    if (ImGui::Begin("##JsonImportProgress", &g_JsonImportShow, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextColored(ImVec4(.82f, .75f, 1.0f, 1.0f), "%s", UiText("Đang nhập profile"));
        ImGui::Spacing();
        const int total = g_JsonImportTotal.load();
        const int current = g_JsonImportCurrent.load();
        const float withinCurrent = g_UrlDownloading.load() ? std::clamp(g_UrlDownloadPercent.load(), 0.0f, 99.0f) / 100.0f : 0.0f;
        const float percent = total > 0 ? std::clamp(((float)current + withinCurrent) / (float)total, 0.0f, 1.0f) : 1.0f;
        std::string status;
        { std::lock_guard<std::mutex> lock(g_JsonImportStatusMutex); status = g_JsonImportStatus; }
        ImGui::TextWrapped("%s", status.c_str());
        ImGui::Spacing();
        ImGui::ProgressBar(percent, ImVec2(-1, 24), (std::to_string((int)(percent * 100)) + "%").c_str());
        if (!g_JsonImportActive.load() && ImGui::Button("Đóng", ImVec2(100, 32))) g_JsonImportShow = false;
    }
    ImGui::End();
}

static void RenderLinkLibrary() {
    if (!g_LinkLibraryLoaded) LoadLinkLibrary();
    if (!g_TexLibraryAvatarAttempted && g_pd3dDevice) {
        g_TexLibraryAvatarAttempted = true;
        g_TexLibraryAvatar = LoadTextureFromFileWIC(g_pd3dDevice, GetAssetPath("src/data/library_avatar.png").wstring());
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24, 22));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##LinkLibraryScroll", ImVec2(0, 0), false);
    Mic93Library::Render();
    ImGui::Spacing();
    const bool showGroups = ImGui::CollapsingHeader("Wallpaper và PIP");
    if (showGroups && !g_RemoteLibraryRequested.load()) RefreshRemoteLibraryList();
    std::vector<RemoteLibraryJson> remoteFiles;
    std::string remoteStatus;
    {
        std::lock_guard<std::mutex> lock(g_RemoteLibraryMutex);
        remoteFiles = g_RemoteLibraryFiles;
        remoteStatus = g_RemoteLibraryStatus;
    }
    if (showGroups && ImGui::Button("Làm mới nhóm", ImVec2(140, 28)) && !g_RemoteLibraryLoading.load()) {
        g_RemoteLibraryRequested.store(false);
        RefreshRemoteLibraryList();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Làm mới danh sách file");
    if (showGroups && !remoteStatus.empty()) ImGui::TextDisabled("%s", remoteStatus.c_str());
    constexpr float cardW = 140.0f, imageButtonSize = 132.0f, cardGap = 12.0f, logoSize = 116.0f;
    constexpr int cardsPerRow = 3;
    static std::vector<float> hoverAmount;
    if (hoverAmount.size() != remoteFiles.size()) hoverAmount.resize(remoteFiles.size(), 0.0f);
    auto renderRemoteSection = [&](const char* groupName, const char* title, int sectionId) {
        std::vector<size_t> sectionFiles;
        for (size_t i = 0; i < remoteFiles.size(); ++i)
            if (remoteFiles[i].groupName == groupName) sectionFiles.push_back(i);

        ImGui::Spacing();
        ImGui::TextColored(ImVec4(.75f, .70f, 1.0f, 1.0f), "%s", title);
        ImGui::SameLine();
        ImGui::TextDisabled("(%d)", (int)sectionFiles.size());
        if (sectionFiles.empty()) {
            ImGui::TextDisabled("Nhóm này chưa có nội dung.");
            ImGui::Separator();
            return;
        }

        const int cardRows = ((int)sectionFiles.size() + cardsPerRow - 1) / cardsPerRow;
        const float remoteHeight = std::min(300.0f, cardRows * 160.0f + 8.0f);
        const std::string childId = std::string("##remoteJsonFiles_") + groupName;
        ImGui::BeginChild(childId.c_str(), ImVec2(0, remoteHeight), false);
        for (size_t sectionIndex = 0; sectionIndex < sectionFiles.size(); ++sectionIndex) {
            const size_t i = sectionFiles[sectionIndex];
            if (sectionIndex % cardsPerRow != 0) ImGui::SameLine(0, cardGap);
            ImGui::PushID(sectionId);
            ImGui::PushID((int)i + 7000);
            ImGui::BeginGroup();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::InvisibleButton("##remoteJsonLogo", ImVec2(imageButtonSize, imageButtonSize));
            const bool hovered = ImGui::IsItemHovered();
            const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
            const float target = hovered ? 1.0f : 0.0f;
            hoverAmount[i] += (target - hoverAmount[i]) * std::min(1.0f, dt * 12.0f);
            const float lift = hoverAmount[i] * 5.0f;
            const ImVec2 imgMin(p.x + (imageButtonSize - logoSize) * .5f - lift,
                p.y + (imageButtonSize - logoSize) * .5f - lift);
            const ImVec2 imgMax(imgMin.x + logoSize + lift * 2.0f, imgMin.y + logoSize + lift * 2.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ID3D11ShaderResourceView* remoteIcon = nullptr;
            if (!remoteFiles[i].iconCachePath.empty() && g_pd3dDevice) {
                for (const auto& cached : g_RemoteLibraryIconTextures) {
                    if (cached.first == remoteFiles[i].iconUrl) { remoteIcon = cached.second; break; }
                }
                if (!remoteIcon && std::filesystem::exists(remoteFiles[i].iconCachePath)) {
                    remoteIcon = LoadTextureFromFileWIC(g_pd3dDevice, std::filesystem::path(remoteFiles[i].iconCachePath).wstring());
                    g_RemoteLibraryIconTextures.push_back({ remoteFiles[i].iconUrl, remoteIcon });
                }
            }
            if (!remoteIcon && g_TexLibraryAvatar) remoteIcon = g_TexLibraryAvatar;
            if (remoteIcon == g_TexLibraryAvatar && g_TexLibraryAvatar) {
                dl->AddImageRounded((ImTextureID)remoteIcon, imgMin, imgMax,
                    ImVec2(.32f, 0.0f), ImVec2(.78f, .26f), IM_COL32(255, 255, 255, 255), 5.0f);
            } else if (remoteIcon) {
                dl->AddImageRounded((ImTextureID)remoteIcon, imgMin, imgMax,
                    ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 255), 5.0f);
            } else {
                dl->AddRectFilled(imgMin, imgMax, IM_COL32(45, 41, 75, 255), 9.0f);
                const char* fallback = "Mic93";
                ImVec2 fs = ImGui::CalcTextSize(fallback);
                dl->AddText(ImVec2(imgMin.x + (imgMax.x - imgMin.x - fs.x) * .5f, imgMin.y + (imgMax.y - imgMin.y - fs.y) * .5f), IM_COL32(192, 184, 255, 255), fallback);
            }
            const ImU32 imageOutline = hovered
                ? IM_COL32(174, 153, 255, 245)
                : IM_COL32(114, 124, 160, 210);
            dl->AddRect(ImVec2(imgMin.x - 1.0f, imgMin.y - 1.0f), ImVec2(imgMax.x + 1.0f, imgMax.y + 1.0f),
                imageOutline, 6.0f, 0, hovered ? 1.8f : 1.0f);
            std::string displayName = WideToUTF8(std::filesystem::path(UTF8ToWide(remoteFiles[i].name)).filename().wstring());
            if (displayName.size() >= 5 && _stricmp(displayName.c_str() + displayName.size() - 5, ".json") == 0)
                displayName.resize(displayName.size() - 5);
            const std::string label = Utf8Truncate(displayName, 20);
            const ImVec2 labelSize = ImGui::CalcTextSize(label.c_str());
            ImGui::SetCursorScreenPos(ImVec2(p.x + (cardW - labelSize.x) * .5f, p.y + imageButtonSize + 2.0f));
            ImGui::TextUnformatted(label.c_str());
            ImGui::EndGroup();
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (clicked) {
                g_RemoteLibraryPendingImport = remoteFiles[i];
                g_RemoteLibraryOpenConfirm = true;
            }
            ImGui::PopID();
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::Separator();
    };
    if (showGroups) {
        renderRemoteSection("WALLPAPER", "Wallpaper", 0);
        renderRemoteSection("PIP93", "PIP", 1);
    }
    if (g_RemoteLibraryOpenConfirm) {
        ImGui::OpenPopup("ConfirmRemoteJsonImport");
        g_RemoteLibraryOpenConfirm = false;
        g_RemoteDownloadState.store(0);
    }
    if (g_RemoteDownloadState.load() == 2) {
        std::string jsonPath;
        { std::lock_guard<std::mutex> lock(g_RemoteDownloadedPathMutex); jsonPath = g_RemoteDownloadedJsonPath; }
        g_RemoteDownloadState.store(3);
        ImportProfileJson(GetActiveWindow(), std::filesystem::path(jsonPath).wstring());
        if (!g_JsonImportActive.load()) g_RemoteDownloadState.store(4);
    }
    if (g_RemoteDownloadState.load() == 3 && !g_JsonImportActive.load())
        g_RemoteDownloadState.store(4);

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
    if (ImGui::BeginPopupModal("ConfirmRemoteJsonImport", nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar)) {
        const int state = g_RemoteDownloadState.load();
        if (state == 0) {
            std::string confirmName = WideToUTF8(std::filesystem::path(UTF8ToWide(g_RemoteLibraryPendingImport.name)).filename().wstring());
            if (confirmName.size() >= 5 && _stricmp(confirmName.c_str() + confirmName.size() - 5, ".json") == 0)
                confirmName.resize(confirmName.size() - 5);
            const ImVec2 confirmIconPos = ImGui::GetCursorScreenPos();
            ImDrawList* confirmDraw = ImGui::GetWindowDrawList();
            ID3D11ShaderResourceView* confirmIcon = g_TexLibraryAvatar;
            for (const auto& cached : g_RemoteLibraryIconTextures)
                if (!g_RemoteLibraryPendingImport.iconUrl.empty() && cached.first == g_RemoteLibraryPendingImport.iconUrl) { confirmIcon = cached.second; break; }
            if (confirmIcon)
                confirmDraw->AddImageRounded((ImTextureID)confirmIcon, confirmIconPos, ImVec2(confirmIconPos.x + 50, confirmIconPos.y + 50),
                    confirmIcon == g_TexLibraryAvatar ? ImVec2(.32f, 0) : ImVec2(0, 0),
                    confirmIcon == g_TexLibraryAvatar ? ImVec2(.78f, .26f) : ImVec2(1, 1), IM_COL32(255,255,255,255), 7.0f);
            else {
                confirmDraw->AddRectFilled(confirmIconPos, ImVec2(confirmIconPos.x + 50, confirmIconPos.y + 50), IM_COL32(45,41,75,255), 7.0f);
                confirmDraw->AddText(ImVec2(confirmIconPos.x + 7, confirmIconPos.y + 18), IM_COL32(220,210,255,255), "Mic93");
            }
            ImGui::SetCursorScreenPos(ImVec2(confirmIconPos.x + 62, confirmIconPos.y + 6));
            ImGui::BeginGroup();
            ImGui::TextWrapped("Bạn có muốn tải:");
            ImGui::TextWrapped("%s", confirmName.c_str());
            ImGui::EndGroup();
            ImGui::SetCursorScreenPos(ImVec2(confirmIconPos.x, confirmIconPos.y + 58));
            ImGui::Dummy(ImVec2(0, 8));
            ImGui::Spacing();
            if (ImGui::Button(UiText("T\u1ea3i xu\u1ed1ng"), ImVec2(120, 34))) {
                const RemoteLibraryJson selected = g_RemoteLibraryPendingImport;
                g_RemoteDownloadState.store(1);
                std::thread([selected]() {
                    const std::string allowedPrefix = "https://ads93.anhqwe.chatgpt.site/";
                    if (selected.url.rfind(allowedPrefix, 0) != 0) { g_RemoteDownloadState.store(5); return; }
                    const std::string safeName = std::filesystem::path(selected.name).filename().string();
                    if (safeName.empty() || safeName.find(".json") == std::string::npos) { g_RemoteDownloadState.store(5); return; }
                    std::error_code ec;
                    const std::filesystem::path cacheDir = std::filesystem::absolute("memes_data/remote_json");
                    std::filesystem::create_directories(cacheDir, ec);
                    const std::filesystem::path localPath = cacheDir / safeName;
                    const HRESULT result = URLDownloadToFileA(nullptr, selected.url.c_str(), localPath.string().c_str(), 0, nullptr);
                    if (result != S_OK) { g_RemoteDownloadState.store(5); return; }
                    { std::lock_guard<std::mutex> lock(g_RemoteDownloadedPathMutex); g_RemoteDownloadedJsonPath = localPath.string(); }
                    g_RemoteDownloadState.store(2);
                }).detach();
            }
            ImGui::SameLine();
            if (ImGui::Button(UiText("H\u1ee7y"), ImVec2(100, 34))) ImGui::CloseCurrentPopup();
        } else if (state == 1) {
            ImGui::TextWrapped("Đang tải nội dung…");
            const float pulse = .15f + .18f * (.5f + .5f * sinf((float)ImGui::GetTime() * 4.0f));
            ImGui::ProgressBar(pulse, ImVec2(440, 22), UiText("Đang tải"));
        } else if (state == 3) {
            std::string status;
            { std::lock_guard<std::mutex> lock(g_JsonImportStatusMutex); status = g_JsonImportStatus; }
            const int total = g_JsonImportTotal.load();
            const int current = g_JsonImportCurrent.load();
            const float within = g_UrlDownloading.load() ? std::clamp(g_UrlDownloadPercent.load(), 0.0f, 99.0f) / 100.0f : 0.0f;
            const float progress = total > 0 ? std::clamp((current + within) / (float)total, 0.0f, 1.0f) : 1.0f;
            ImGui::TextWrapped("%s", status.c_str());
            ImGui::ProgressBar(progress, ImVec2(440, 22), (std::to_string((int)(progress * 100)) + "%").c_str());
        } else if (state == 4) {
            std::string status;
            { std::lock_guard<std::mutex> lock(g_JsonImportStatusMutex); status = g_JsonImportStatus; }
            const bool hasDownloadErrors = g_JsonImportFailed.load() > 0;
            const ImVec2 iconPos = ImGui::GetCursorScreenPos();
            const ImU32 iconColor = hasDownloadErrors ? IM_COL32(235, 166, 55, 255) : IM_COL32(55, 205, 115, 255);
            ImDrawList* statusDrawList = ImGui::GetWindowDrawList();
            statusDrawList->AddCircleFilled(ImVec2(iconPos.x + 13.0f, iconPos.y + 13.0f), 11.0f, iconColor);
            if (hasDownloadErrors) {
                statusDrawList->AddLine(ImVec2(iconPos.x + 13.0f, iconPos.y + 7.0f), ImVec2(iconPos.x + 13.0f, iconPos.y + 14.0f), IM_COL32(255, 255, 255, 255), 2.2f);
                statusDrawList->AddCircleFilled(ImVec2(iconPos.x + 13.0f, iconPos.y + 18.0f), 1.3f, IM_COL32(255, 255, 255, 255));
            } else {
                statusDrawList->AddLine(ImVec2(iconPos.x + 7.0f, iconPos.y + 13.0f), ImVec2(iconPos.x + 11.0f, iconPos.y + 17.0f), IM_COL32(255, 255, 255, 255), 2.4f);
                statusDrawList->AddLine(ImVec2(iconPos.x + 11.0f, iconPos.y + 17.0f), ImVec2(iconPos.x + 19.0f, iconPos.y + 8.0f), IM_COL32(255, 255, 255, 255), 2.4f);
            }
            ImGui::SetCursorScreenPos(ImVec2(iconPos.x + 32.0f, iconPos.y + 4.0f));
            if (g_JsonImportTotal.load() == 0)
                ImGui::TextColored(ImVec4(.42f, .92f, .62f, 1.0f), "%s", "Nh\u1eadp xong");
            else if (hasDownloadErrors)
                ImGui::TextColored(ImVec4(.96f, .72f, .34f, 1.0f), "%s", "Ho\u00e0n t\u1ea5t, c\u00f3 link l\u1ed7i");
            else
                ImGui::TextColored(ImVec4(.42f, .92f, .62f, 1.0f), "%s", "T\u1ea3i th\u00e0nh c\u00f4ng");
            ImGui::SetCursorScreenPos(ImVec2(iconPos.x, iconPos.y + 30.0f));
            ImGui::TextWrapped("%s", status.empty() ? UiText("Đã tải và nhập xong.") : status.c_str());
            ImGui::ProgressBar(1.0f, ImVec2(440, 22), "100%");
            if (ImGui::Button(UiText("Đóng"), ImVec2(100, 34))) {
                g_RemoteDownloadState.store(0);
                ImGui::CloseCurrentPopup();
            }
        } else {
            ImGui::TextWrapped("Không tải được nội dung. Hãy thử lại.");
            if (ImGui::Button(UiText("Thử lại"), ImVec2(100, 34))) g_RemoteDownloadState.store(0);
            ImGui::SameLine();
            if (ImGui::Button(UiText("Đóng"), ImVec2(100, 34))) {
                g_RemoteDownloadState.store(0);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    if (!g_LinkLibraryItems.empty()) ImGui::Separator();
    for (int i = 0; i < (int)g_LinkLibraryItems.size(); ++i) {
        ImGui::PushID(i);
        ImGui::Text("%s", g_LinkLibraryItems[i].name.c_str());
        ImGui::TextWrapped("%s", g_LinkLibraryItems[i].url.c_str());
        if (ImGui::SmallButton("Mở##open")) ShellExecuteA(NULL, "open", g_LinkLibraryItems[i].url.c_str(), NULL, NULL, SW_SHOWDEFAULT);
        ImGui::SameLine();
        if (ImGui::SmallButton("Tải/gán vào phím đang chọn##assign")) {
            if (!g_UrlDownloading) DownloadAudioFromUrl(g_SelectedKeySlot, g_LinkLibraryItems[i].url);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Xóa##remove")) {
            g_LinkLibraryItems.erase(g_LinkLibraryItems.begin() + i);
            SaveLinkLibrary();
            ImGui::PopID();
            break;
        }
        ImGui::Separator();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
