// Online sounds from the MIC93 group. Networking runs off the render thread.
#include <future>
#include <memory>
#include <wininet.h>
#include <mmsystem.h>
#define _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "winmm.lib")

namespace Mic93Library {
constexpr int pageSize = 20;
constexpr char origin[] = "https://ads93.anhqwe.chatgpt.site/";
struct Sound { std::string title, metadataUrl; };
struct Page { std::vector<Sound> sounds; int matches = 0; };
struct Clip { std::string title, url, audio; };

static std::string Fetch(const std::string& url, size_t limit) {
    using Handle = std::unique_ptr<void, decltype(&InternetCloseHandle)>;
    Handle internet(InternetOpenW(L"Mic93", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0), InternetCloseHandle);
    if (!internet) throw std::runtime_error("network");
    DWORD timeout = 10000;
    for (DWORD option : { INTERNET_OPTION_CONNECT_TIMEOUT, INTERNET_OPTION_RECEIVE_TIMEOUT })
        InternetSetOptionW(internet.get(), option, &timeout, sizeof(timeout));
    Handle response(InternetOpenUrlW(internet.get(), UTF8ToWide(url).c_str(), nullptr, 0,
        INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_AUTH |
        INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD, 0), InternetCloseHandle);
    DWORD status = 0, size = sizeof(status);
    if (!response || !HttpQueryInfoW(response.get(), HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
            &status, &size, nullptr) || status != 200) throw std::runtime_error("http");
    std::string bytes;
    char buffer[16384];
    DWORD read = 0;
    do {
        if (!InternetReadFile(response.get(), buffer, sizeof(buffer), &read) || bytes.size() + read > limit)
            throw std::runtime_error("read");
        bytes.append(buffer, read);
    } while (read);
    return bytes;
}

static winrt::Windows::Data::Json::JsonObject ParseRecord(const std::string& source) {
    using namespace winrt::Windows::Data::Json;
    // Each network job owns an apartment. Release the parser before that apartment exits.
    auto parser = winrt::try_get_activation_factory<JsonObject, IJsonObjectStatics>();
    if (!parser) throw std::runtime_error("parser");
    return parser.Parse(winrt::to_hstring(source));
}

static Page GetPage(const std::string& query, int page) {
    winrt::init_apartment();
    struct Uninit { ~Uninit() { winrt::uninit_apartment(); } } uninit;
    using namespace winrt::Windows;
    auto encoder = winrt::try_get_activation_factory<Foundation::Uri, Foundation::IUriEscapeStatics>();
    if (!encoder) throw std::runtime_error("uri");
    const auto escaped = encoder.EscapeComponent(winrt::to_hstring(query));
    const auto url = std::string(origin) + "api/json-groups?name=MIC93&limit=20&page=" +
        std::to_string(page) + "&q=" + winrt::to_string(escaped);
    const auto root = ParseRecord(Fetch(url, 1024 * 1024));
    if (!root.GetNamedBoolean(L"success", false)) throw std::runtime_error("group");
    const auto data = root.GetNamedObject(L"data");
    Page result;
    result.matches = static_cast<int>(std::clamp(data.GetNamedNumber(L"count"), 0.0, 100000000.0));
    for (const auto& value : data.GetNamedArray(L"items")) {
        const auto item = value.GetObject();
        const auto link = winrt::to_string(item.GetNamedString(L"url", L""));
        if (link.rfind(origin, 0) != 0) continue;
        // Group item names include a storage directory, e.g. UUID/cartoon-boing.json.
        const auto stem = std::filesystem::path(item.GetNamedString(L"name").c_str()).stem().wstring();
        std::string title = WideToUTF8(stem);
        std::replace(title.begin(), title.end(), '-', ' ');
        result.sounds.push_back({ std::move(title), link });
        if (result.sounds.size() == pageSize) break;
    }
    return result;
}

static Clip GetClip(const Sound& sound) {
    winrt::init_apartment();
    struct Uninit { ~Uninit() { winrt::uninit_apartment(); } } uninit;
    const auto record = ParseRecord(Fetch(sound.metadataUrl, 256 * 1024));
    Clip clip;
    clip.title = winrt::to_string(record.GetNamedString(L"name", winrt::to_hstring(sound.title)));
    clip.url = winrt::to_string(record.GetNamedString(L"mp3"));
    if (clip.url.rfind("https://", 0) != 0) throw std::runtime_error("media url");
    clip.audio = Fetch(clip.url, 32 * 1024 * 1024);
    if (clip.audio.empty()) throw std::runtime_error("empty clip");
    return clip;
}

static void StopPreview() {
    mciSendStringW(L"stop mic93_library_preview", nullptr, 0, nullptr);
    mciSendStringW(L"close mic93_library_preview", nullptr, 0, nullptr);
}

static bool PlayPreview(const std::string& bytes) {
    const std::filesystem::path path = std::filesystem::path("memes_data") / "library_preview.mp3";
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out.good()) return false;
    StopPreview();
    const std::wstring command = L"open \"" + path.wstring() + L"\" type mpegvideo alias mic93_library_preview";
    if (mciSendStringW(command.c_str(), nullptr, 0, nullptr) != 0) return false;
    return mciSendStringW(L"play mic93_library_preview", nullptr, 0, nullptr) == 0;
}

static void Render() {
    static char search[192]{};
    static int page = 1, runningPage = 0, targetSlot = -1;
    static double readyAt = 0;
    static bool reload = true, failed = false;
    static Page result;
    static std::future<Page> request;
    static std::future<Clip> download;
    static std::string runningQuery, status, targetProfile;
    static bool previewDownload = false;
    ImGui::TextColored(ImVec4(.78f, .78f, 1, 1), "Âm thanh cộng đồng");
    ImGui::SetNextItemWidth(std::max(150.0f, ImGui::GetContentRegionAvail().x - 120.0f));
    if (ImGui::InputTextWithHint("##community-search", "Tìm âm thanh…", search, sizeof(search))) {
        page = 1;
        reload = true;
        readyAt = ImGui::GetTime() + .30;
    }
    ImGui::SameLine();
    if (ImGui::Button("Làm mới##community")) { reload = true; readyAt = 0; }
    if (request.valid() && request.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            Page loaded = request.get();
            if (!reload && search == runningQuery && page == runningPage) {
                result = std::move(loaded);
                failed = false;
                int last = std::max(1, (result.matches + pageSize - 1) / pageSize);
                if (page > last) { page = last; reload = true; }
            }
        } catch (...) { if (!reload) { failed = true; result = {}; } }
    }
    if (reload && !request.valid() && ImGui::GetTime() >= readyAt) {
        reload = failed = false;
        runningQuery = search;
        runningPage = page;
        request = std::async(std::launch::async, GetPage, runningQuery, page);
    }
    if (download.valid() && download.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto clip = download.get();
            if (previewDownload) {
                previewDownload = false;
                status = PlayPreview(clip.audio) ? "Đang phát thử âm thanh." : "Không thể phát thử âm thanh.";
                goto download_done;
            }
            if (targetProfile != gEngine->getCurrentProfile() || targetSlot < 0 ||
                gEngine->getSlot(targetSlot).state != MemeState::EMPTY) {
                status = "Hồ sơ hoặc phím đã thay đổi. Hãy chọn lại phím trống.";
            } else {
                const std::filesystem::path path = std::filesystem::path("memes_data") /
                    ("community_" + std::to_string(GetCurrentProcessId()) + ".mp3");
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out.write(clip.audio.data(), static_cast<std::streamsize>(clip.audio.size()));
                out.close();
                bool imported = out.good() && gEngine->importSound(targetSlot, path.string(), KEY_CODES[targetSlot], clip.title);
                std::error_code ec;
                std::filesystem::remove(path, ec);
                if (imported) {
                    SetSlotSourceUrl(targetSlot, clip.url);
                    g_NeedSyncRightPanel.store(true);
                    status = "Đã thêm âm thanh vào phím " + std::string(KEY_LAYOUT[targetSlot].label) + ".";
                } else status = "Không thể thêm âm thanh. Hãy thử lại.";
            }
        } catch (...) { previewDownload = false; status = "Không tải được âm thanh. Hãy làm mới thư viện và thử lại."; }
download_done:;
    }
    if (download.valid()) ImGui::TextDisabled("Đang tải âm thanh cho phím %s…", KEY_LAYOUT[targetSlot].label);
    else if (!status.empty()) ImGui::TextWrapped("%s", status.c_str());
    if (reload || request.valid()) { ImGui::TextDisabled("Đang tải danh sách…"); return; }
    if (failed) { ImGui::TextWrapped("Không tải được thư viện. Bấm Làm mới để thử lại."); return; }
    if (result.matches == 0) { ImGui::TextDisabled("Không tìm thấy âm thanh."); return; }
    const int pages = (result.matches + pageSize - 1) / pageSize;
    ImGui::TextDisabled("%d âm thanh  ·  Trang %d / %d", result.matches, page, pages);
    const int first = std::max(1, std::min(page - 1, pages - 3));
    for (int p = 1; p <= pages;) {
        if (p != 1) ImGui::SameLine();
        if (p != 1 && p != pages && (p < first || p >= first + 4)) {
            ImGui::TextDisabled("…");
            p = p < first ? first : pages;
            continue;
        }
        ImGui::BeginDisabled(p == page);
        if (ImGui::SmallButton(std::to_string(p).c_str())) { page = p; reload = true; }
        ImGui::EndDisabled();
        ++p;
    }
    static Sound selected;
    ImGui::BeginChild("##community-sounds", ImVec2(0, 350), true);
    const float cardWidth = 176.0f;
    int column = 0;
    for (const auto& sound : result.sounds) {
        ImGui::PushID(sound.metadataUrl.c_str());
        ImGui::BeginDisabled(download.valid());
        ImGui::BeginGroup();
        if (ImGui::Button(("▶##play" + sound.metadataUrl).c_str(), ImVec2(cardWidth, 66))) {
            previewDownload = true;
            download = std::async(std::launch::async, GetClip, sound);
        }
        std::string shortTitle = sound.title;
        if (shortTitle.size() > 24) shortTitle.resize(21), shortTitle += "...";
        ImGui::TextWrapped("%s", shortTitle.c_str());
        if (ImGui::SmallButton(("＋ Thêm##add" + sound.metadataUrl).c_str())) selected = sound;
        ImGui::EndGroup();
        ImGui::EndDisabled();
        if (++column < 4) ImGui::SameLine(0, 12); else column = 0;
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (!selected.metadataUrl.empty() && !ImGui::IsPopupOpen("Thêm âm thanh"))
        ImGui::OpenPopup("Thêm âm thanh");
    if (ImGui::BeginPopupModal("Thêm âm thanh", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(selected.title.c_str());
        static int slot = -1;
        if (ImGui::IsWindowAppearing()) {
            slot = -1;
            for (int i = 0; i < 64; ++i) {
                if (KEY_CODES[i] == VK_RETURN || KEY_CODES[i] == VK_OEM_MINUS || KEY_CODES[i] == VK_OEM_PLUS) continue;
                if (gEngine->getSlot(i).state == MemeState::EMPTY && (slot < 0 || i == g_SelectedKeySlot)) slot = i;
            }
        }
        if (ImGui::BeginCombo("Phím trống", slot < 0 ? "Chưa có phím trống" : KEY_LAYOUT[slot].label)) {
            for (int i = 0; i < 64; ++i) {
                if (KEY_CODES[i] == VK_RETURN || KEY_CODES[i] == VK_OEM_MINUS || KEY_CODES[i] == VK_OEM_PLUS ||
                    gEngine->getSlot(i).state != MemeState::EMPTY) continue;
                if (ImGui::Selectable(KEY_LAYOUT[i].label, i == slot)) slot = i;
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(slot < 0);
        if (ImGui::Button("Thêm vào Soundboard")) {
            targetSlot = slot;
            targetProfile = gEngine->getCurrentProfile();
            download = std::async(std::launch::async, GetClip, selected);
            selected = {};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Hủy")) { selected = {}; ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}
}
