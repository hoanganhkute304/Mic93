static const char* SettingsText(const char* vi, const char* en) {
    return UiIsEnglish() ? en : vi;
}

static void BeginSettingsCard(const char* id, const char* title, const char* hint = nullptr) {
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_Theme.bgCard);
    ImGui::PushStyleColor(ImGuiCol_Border, g_Theme.bgBorder);
    ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
        ImGuiWindowFlags_NoScrollWithMouse);
    StudioUI::SectionHeading(title, hint);
}

static void EndSettingsCard() {
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

enum class AudioDeviceRole { Microphone, VirtualOutput, Monitor };

static const char* NoVirtualOutputLabel();

template <typename OnSelection>
static void DrawQuickAudioPicker(const char* id, const char* icon, const std::vector<AudioEndpoint>& devices,
    int& selected, AudioDeviceRole role, const char* tooltip, OnSelection onSelection) {
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f, 3.0f));
    const float iconHeight = ImGui::GetFrameHeight();
    const ImVec2 iconStart = ImGui::GetCursorScreenPos();
    StudioUI::Icon(icon, ImVec2(iconStart.x + 9.0f, iconStart.y + iconHeight * .5f),
        15.0f, IM_COL32(190, 207, 235, 255));
    ImGui::Dummy(ImVec2(18.0f, iconHeight));
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::SetNextItemWidth(120.0f);
    const char* selectedName = role == AudioDeviceRole::VirtualOutput && selected == 0
        ? NoVirtualOutputLabel()
        : selected >= 0 && selected < static_cast<int>(devices.size())
        ? devices[selected].name.c_str() : SettingsText("Chưa chọn", "Not selected");
    if (ImGui::BeginCombo("##device", selectedName)) {
        for (int i = 0; i < static_cast<int>(devices.size()); ++i) {
            if (role == AudioDeviceRole::VirtualOutput && i > 0 && !IsCableEndpoint(devices[i])) continue;
            if (role == AudioDeviceRole::Monitor && i > 0 && IsCableEndpoint(devices[i])) continue;
            ImGui::PushID(i);
            const char* label = role == AudioDeviceRole::VirtualOutput && i == 0
                ? NoVirtualOutputLabel() : devices[i].name.c_str();
            if (ImGui::Selectable(label, selected == i)) {
                onSelection(i);
            }
            if (selected == i) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    ImGui::PopStyleVar();
    ImGui::PopID();
}

static void DrawQuickAudioControls() {
    ImGui::SetCursorPosX(std::max(16.0f, ImGui::GetWindowWidth() - 440.0f));
    DrawQuickAudioPicker("quickMic", "mic", g_InputDevices, g_SelectedMic, AudioDeviceRole::Microphone,
        SettingsText("Chọn micro", "Select microphone"), [](int device) {
            g_SelectedMic = device;
            if (gEngine->running()) { gEngine->stop(); StartSelectedAudio(); }
        });
    ImGui::SameLine(0, 5.0f);
    DrawQuickAudioPicker("quickVirtualMic", "music", g_OutputDevices, g_SelectedLine, AudioDeviceRole::VirtualOutput,
        SettingsText("Chọn mic ảo", "Select virtual microphone"), [](int device) {
            g_SelectedLine = device;
            if (gEngine->running()) gEngine->stop();
            StartSelectedAudio();
        });
    ImGui::SameLine(0, 5.0f);
    DrawQuickAudioPicker("quickMonitor", "speaker", g_OutputDevices, g_SelectedMon, AudioDeviceRole::Monitor,
        SettingsText("Chọn tai nghe hoặc loa", "Select headphones or speakers"), [](int device) {
            g_MonitorChangeFailed = !SelectMonitor(device);
        });
}

static const char* NoVirtualOutputLabel() {
    return SettingsText("Tắt đầu ra mic ảo", "Virtual mic output off");
}

static void DrawVirtualOutputHint() {
    if (!g_FoundVirtualOutput && !g_InactiveVirtualOutput.empty()) {
        ImGui::TextWrapped(SettingsText(
            "Đầu phát %s chưa hoạt động. Hãy bật thiết bị trong Âm thanh Windows → Phát lại.",
            "Playback device %s is unavailable. Enable it in Windows Sound → Playback."),
            g_InactiveVirtualOutput.c_str());
    } else if (!g_FoundVirtualOutput && !g_VirtualCaptureName.empty()) {
        ImGui::TextWrapped(SettingsText(
            "Windows thấy đầu thu %s, nhưng Mic93 chưa thấy đầu phát tương thích. Hãy kiểm tra mục Phát lại trong Âm thanh Windows.",
            "Windows sees the recording device %s, but Mic93 found no compatible playback device. Check Windows Sound → Playback."),
            g_VirtualCaptureName.c_str());
    } else if (!IsVirtualCableOutputSelected()) {
        StudioUI::Muted(SettingsText("Chọn Mic93 Virtual Cable Input hoặc CABLE Input.",
            "Select Mic93 Virtual Cable Input or CABLE Input."));
    } else if (!g_ShowStartupModal && !gEngine->isLineOutput(EndpointId(g_OutputDevices, g_SelectedLine))) {
        StudioUI::Muted(SettingsText("Chưa mở được đầu phát mic ảo. Hãy quét lại rồi chọn lại thiết bị.",
            "Could not open the virtual mic playback device. Rescan and select the device again."));
    } else if (IsMic93CableOutputSelected()) {
        StudioUI::Muted(IsMic93CaptureOpen()
            ? SettingsText("Chọn mic vật lý ở mục Micro để gửi giọng nói qua cáp Mic93.",
                "Select a physical microphone to send your voice through the Mic93 cable.")
            : SettingsText("Trong game hoặc Discord, chọn Mic93 Virtual Microphone.",
                "In your game or Discord, select Mic93 Virtual Microphone."));
    }
}

template <typename OnSelection>
static void DrawSettingsDevice(const char* id, const std::vector<AudioEndpoint>& devices,
    int selected, AudioDeviceRole role, OnSelection onSelection) {
    ImGui::PushID(id);
    ImGui::TextDisabled("%s", SettingsText("Thiết bị", "Device"));
    const bool virtualOutput = role == AudioDeviceRole::VirtualOutput;
    const char* current = virtualOutput && selected == 0 ? NoVirtualOutputLabel()
        : selected >= 0 && selected < static_cast<int>(devices.size())
        ? devices[selected].name.c_str() : SettingsText("Chưa chọn thiết bị", "No device selected");
    const float refreshWidth = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-refreshWidth - ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::BeginCombo("##device", current)) {
        for (int n = 0; n < static_cast<int>(devices.size()); ++n) {
            const auto& endpoint = devices[n];
            if (n > 0 && virtualOutput && !IsCableEndpoint(endpoint)) continue;
            if (role == AudioDeviceRole::Monitor && IsCableEndpoint(endpoint)) continue;
            const char* label = virtualOutput && n == 0 ? NoVirtualOutputLabel()
                : endpoint.name.empty() ? SettingsText("Thiết bị không tên", "Unnamed device") : endpoint.name.c_str();
            ImGui::PushID(n);
            if (ImGui::Selectable(label, selected == n)) onSelection(n);
            if (selected == n) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (DrawRefreshButton("##refresh", ImVec2(refreshWidth, refreshWidth))) RefreshAudioDeviceLists();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", SettingsText("Quét lại thiết bị", "Rescan devices"));
    ImGui::PopID();
}

static bool DrawSettingsVolume(const char* id, float& volume, float maximum = 100.0f) {
    ImGui::TextDisabled("%s", SettingsText("Âm lượng", "Volume"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::SliderFloat(id, &volume, 0.0f, maximum, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
}

static void DrawSettingsAudio(HWND hwnd) {
    const auto reconnectAudio = [] {
        if (gEngine->running()) gEngine->stop();
        StartSelectedAudio();
    };

    BeginSettingsCard("##audioDevicesCard", SettingsText("Thiết bị âm thanh", "Audio devices"));
    const bool columns = ImGui::GetContentRegionAvail().x >= 710.0f &&
        ImGui::BeginTable("##audioDevices", 3, ImGuiTableFlags_SizingStretchSame);
    const auto nextDeviceColumn = [] {
        ImGui::TableNextColumn();
        // Start each device on a fresh text line so controls in the previous cell cannot shift it.
        ImGui::Spacing();
    };
    if (columns) nextDeviceColumn();
    ImGui::TextUnformatted(SettingsText("Micro", "Microphone"));
    DrawSettingsDevice("microphone", g_InputDevices, g_SelectedMic, AudioDeviceRole::Microphone, [&](int device) {
        g_SelectedMic = device;
        reconnectAudio();
    });
    if (DrawSettingsVolume("##micVolume", g_InputVolPercent, 300.0f))
        gEngine->setMicVolume(g_InputVolPercent / 100.0f);
    ImGui::ProgressBar(std::clamp(gEngine->micLevel.load(std::memory_order_relaxed), 0.0f, 1.0f),
        ImVec2(-FLT_MIN, 5), "");
    if (DrawToggleButton("##hearOwnMic", &g_HearVoice, SettingsText("Nghe giọng mình", "Hear my voice")))
        gEngine->setHearVoice(g_HearVoice);
    if (columns) nextDeviceColumn();
    else { ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); }

    ImGui::TextUnformatted(SettingsText("Mic ảo", "Virtual mic"));
    DrawSettingsDevice("virtualMic", g_OutputDevices, g_SelectedLine, AudioDeviceRole::VirtualOutput, [&](int device) {
        g_SelectedLine = device;
        reconnectAudio();
    });
    if (DrawSettingsVolume("##lineVolume", g_OutputVolPercent)) ApplySafeOutputRouting();
    const bool installing = g_InstallingDriver.load();
    ImGui::BeginDisabled(installing);
    if (ImGui::Button(installing ? SettingsText("Đang cài…", "Installing…") :
        SettingsText("Cài VB-CABLE", "Install VB-CABLE"))) InstallVBCableDriver(hwnd);
    ImGui::EndDisabled();
    DrawVirtualOutputHint();
    if (columns) nextDeviceColumn();
    else { ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); }

    ImGui::TextUnformatted(SettingsText("Tai nghe / Loa", "Headphones / Speakers"));
    DrawSettingsDevice("headphones", g_OutputDevices, g_SelectedMon, AudioDeviceRole::Monitor, [](int device) {
        g_MonitorChangeFailed = !SelectMonitor(device);
    });
    if (DrawSettingsVolume("##headphoneVolume", g_MonitorVolPercent))
        gEngine->setMonitorVolume(g_MonitorVolPercent / 100.0f);
    if (g_MonitorChangeFailed)
        StudioUI::Muted(SettingsText("Chưa mở được tai nghe. Hãy chọn lại thiết bị.", "Could not open headphones. Select a device again."));
    if (columns) ImGui::EndTable();
    EndSettingsCard();
}

static void DrawSettingsShortcutRows(int first, int end) {
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp
        | ImGuiTableFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(9, 5));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, ImVec4(.12f, .12f, .19f, .85f));
    if (ImGui::BeginTable("##shortcuts", 3, flags)) {
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 1);
        ImGui::TableSetupColumn("Binding", ImGuiTableColumnFlags_WidthFixed,
            std::clamp(ImGui::GetContentRegionAvail().x * .36f, 88.0f, 190.0f));
        ImGui::TableSetupColumn("Clear", ImGuiTableColumnFlags_WidthFixed, 52);
        for (int action = first; action < end; ++action) {
            ImGui::PushID(action);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextWrapped("%s", UiText(kHotkeyNames[action]));
            ImGui::TableSetColumnIndex(1);
            const bool capturing = g_CaptureAction.load() == action;
            const std::string binding = capturing ? SettingsText("Nhấn phím…", "Press a key…")
                : g_Hotkeys[action].vk ? HotkeyToString(g_Hotkeys[action]) : SettingsText("Chưa gán", "Unassigned");
            if (capturing) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.38f, .26f, .63f, 1));
            if (ImGui::Button((binding + "###binding").c_str(), ImVec2(-FLT_MIN, 0)))
                g_CaptureAction.store(capturing ? -1 : action);
            if (capturing) ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(2);
            ImGui::BeginDisabled(!g_Hotkeys[action].vk);
            if (ImGui::Button(SettingsText("Xóa", "Clear"), ImVec2(-FLT_MIN, 0))) {
                g_Hotkeys[action] = Hotkey{};
                if (action == HK_STOP) g_StopShortcutEnabled = false;
                if (capturing) g_CaptureAction.store(-1);
                SaveHotkeys();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

static void DrawSettingsShortcuts(HWND hwnd) {
    StudioUI::Muted(SettingsText("Bấm vào tổ hợp phím để đổi. Nhấn Esc để hủy.", "Select a shortcut to edit it. Press Esc to cancel."));
    const bool grid = ImGui::GetContentRegionAvail().x >= 620.0f &&
        ImGui::BeginTable("##shortcutCards", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings);
    if (grid) ImGui::TableNextColumn();
    BeginSettingsCard("##fxShortcuts", SettingsText("Hiệu ứng giọng", "Voice effects"));
    DrawSettingsShortcutRows(HK_FX0, HK_AUTO);
    EndSettingsCard();
    if (grid) ImGui::TableNextColumn();
    BeginSettingsCard("##appShortcuts", SettingsText("Điều khiển Mic93", "Mic93 controls"));
    DrawSettingsShortcutRows(HK_AUTO, HK_COUNT);
    if (ImGui::Button(SettingsText("Khôi phục phím mặc định", "Restore default shortcuts"))) {
        SetDefaultHotkeys();
        SaveHotkeys();
        g_CaptureAction.store(-1);
    }
    EndSettingsCard();
    if (grid) ImGui::EndTable();

    BeginSettingsCard("##backgroundShortcuts", SettingsText("Phím tắt trong game", "In-game shortcuts"));
    StudioUI::StatusPill(g_BackgroundKeyboardReady ? SettingsText("Bàn phím nền sẵn sàng", "Background hotkeys ready")
        : SettingsText("Bàn phím nền chưa sẵn sàng", "Background hotkeys unavailable"), g_BackgroundKeyboardReady);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s · %s", g_BackgroundKeyboard.RawInputReady() ? "Raw Input" : SettingsText("Chế độ dự phòng", "Fallback mode"),
        g_LastKeyboardKey ? KeyNameFromVk(g_LastKeyboardKey).c_str() : "—");
    static const bool elevated = IsAppElevated();
    if (!elevated && ImGui::Button(SettingsText("Mở lại với quyền quản trị", "Restart as administrator")))
        RestartForElevatedGame(hwnd);
    EndSettingsCard();
}

static void DrawSettingsGeneral() {
    StudioUI::SectionHeading(SettingsText("Tùy chọn chung", "General"));
    const float controlsX = ImGui::GetCursorPosX() + 100.0f;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", SettingsText("Ngôn ngữ", "Language"));
    ImGui::SameLine(controlsX);
    DrawLanguageSelector("##settingsLanguage", 120.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", SettingsText("Chế độ RAM", "Memory mode"));
    ImGui::SameLine(controlsX);
    DrawRamModeSegmented("##ramModeSet", std::min(220.0f, ImGui::GetContentRegionAvail().x));
    if (DrawToggleButton("##runonstartup", &g_RunOnStartup, SettingsText("Khởi động cùng Windows", "Start with Windows")))
        SetRunOnStartup(g_RunOnStartup);
}

static void DrawSettingsUpdates(HWND hwnd) {
    StudioUI::SectionHeading(SettingsText("Phiên bản & cập nhật", "Version & updates"));
    const auto update = g_UpdateCheck.load();
    ImGui::BeginDisabled(update == UpdateCheck::Checking || g_UpdateDownloading);
    if (StudioUI::AccentButton(SettingsText("Kiểm tra cập nhật", "Check for updates"), ImVec2(0, 0)))
        std::thread([] { CheckManifestOnce(true); }).detach();
    ImGui::EndDisabled();
    if (ImGui::Button(SettingsText("Gỡ cài đặt qua Windows", "Uninstall in Windows")))
        ShellExecuteW(hwnd, L"open", L"ms-settings:appsfeatures", nullptr, nullptr, SW_SHOWNORMAL);
    if (update == UpdateCheck::Checking) ImGui::TextWrapped("%s", SettingsText("Đang kiểm tra…", "Checking for updates…"));
    if (update == UpdateCheck::Current) ImGui::TextWrapped("%s", SettingsText("Bạn đang dùng phiên bản mới nhất.", "You are using the latest version."));
    if (update == UpdateCheck::Failed) ImGui::TextWrapped("%s", SettingsText("Chưa kết nối được máy chủ cập nhật.", "Could not reach the update server."));
}

static void RenderSettingsPanel(HWND hwnd) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_Theme.bgApp);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 6));
    const bool visible = ImGui::BeginChild("##settingsPage", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (visible) {
        DrawSettingsAudio(hwnd);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
        ImGui::BeginChild("##preferencesCard", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
            ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();
        const bool columns = ImGui::GetContentRegionAvail().x >= 690.0f &&
            ImGui::BeginTable("##settingsOverview", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings);
        if (columns) {
            ImGui::TableSetupColumn("General", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableSetupColumn("Updates", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableNextColumn();
        }
        DrawSettingsGeneral();
        if (columns) ImGui::TableNextColumn();
        DrawSettingsUpdates(hwnd);
        if (columns) ImGui::EndTable();
        ImGui::EndChild();
        DrawSettingsAccount();
        ImGui::TextUnformatted(SettingsText("Phím tắt", "Shortcuts"));
        DrawSettingsShortcuts(hwnd);
    }
    ImGui::EndChild();
}
