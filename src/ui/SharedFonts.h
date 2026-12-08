#pragma once
#include <climits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// ImGui 1.92+ retains font source data for the entire atlas lifetime. Map each
// installed font once instead of keeping a private copy for every font size.
class AppMappedFont {
    void* data_ = nullptr;
    int size_ = 0;
public:
    explicit AppMappedFont(const wchar_t* path) {
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER length{};
        if (GetFileSizeEx(file, &length) && length.QuadPart > 0 && length.QuadPart <= INT_MAX) {
            HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
            if (mapping) {
                data_ = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
                if (data_) size_ = static_cast<int>(length.QuadPart);
                CloseHandle(mapping);
            }
        }
        CloseHandle(file);
    }
    ~AppMappedFont() { if (data_) UnmapViewOfFile(data_); }
    AppMappedFont(const AppMappedFont&) = delete;
    AppMappedFont& operator=(const AppMappedFont&) = delete;
    void* data() const { return data_; }
    int size() const { return size_; }
};

static auto& SharedFontSources() {
    // Static storage outlives every ImGui context used by this application.
    static std::vector<std::pair<std::wstring, std::unique_ptr<AppMappedFont>>> sources;
    return sources;
}

static ImFont* LoadSharedAppFont(ImFontAtlas* atlas, const wchar_t* path, float size,
    const ImFontConfig& config, const ImWchar* ranges) {
    auto& sources = SharedFontSources();
    AppMappedFont* source = nullptr;
    for (auto& item : sources) if (item.first == path) { source = item.second.get(); break; }
    if (!source) {
        auto mapped = std::make_unique<AppMappedFont>(path);
        if (!mapped->data()) return nullptr;
        source = mapped.get();
        sources.emplace_back(path, std::move(mapped));
    }
    ImFontConfig shared = config;
    shared.FontDataOwnedByAtlas = false;
    return atlas->AddFontFromMemoryTTF(source->data(), source->size(), size, &shared, ranges);
}
