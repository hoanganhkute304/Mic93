// Soundboard detail panel. Included after the application helpers in main.cpp.
static bool InspectorAction(const char* id, const char* label, ImVec2 size,
    ImU32 accent = IM_COL32(166, 181, 200, 255), bool filled = false) {
    label = UiText(label);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    ImU32 bg = filled ? WithAlpha(accent, hovered ? 65 : 42)
        : (hovered ? IM_COL32(40, 53, 68, 255) : IM_COL32(27, 36, 49, 255));
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bg, 8.0f);
    dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y),
        filled ? WithAlpha(accent, 90) : IM_COL32(255, 255, 255, hovered ? 34 : 16), 8.0f);
    ImFont* font = g_FontMainBold ? g_FontMainBold : ImGui::GetFont();
    float fs = 13.0f;
    ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    if (ts.x > size.x - 12.0f) {
        fs *= std::max(0.65f, (size.x - 12.0f) / ts.x);
        ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    }
    dl->AddText(font, fs, ImVec2(p.x + (size.x - ts.x) * 0.5f,
        p.y + (size.y - ts.y) * 0.5f), accent, label);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}

static void InspectorDivider(float width) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 1.0f),
        ImVec2(p.x + width, p.y + 1.0f), IM_COL32(255, 255, 255, 16));
    ImGui::Dummy(ImVec2(width, 4.0f));
}

static bool InspectorAssignableSlot(int slot) {
    if (slot < 0 || slot >= AudioEngine::MAX_SLOTS) return false;
    const UINT key = KEY_CODES[slot];
    // The keyboard uses these cells for volume, stop, store and system controls.
    return key != VK_OEM_MINUS && key != VK_OEM_PLUS && key != VK_RETURN
        && slot != 64 && !(slot >= 65 && slot <= 67) && slot < 69;
}

static void RenderModernSoundInspector(HWND hwnd, float rightColWidth, float rightPanelH) {
    const ImVec4 teal(0.30f, 0.76f, 0.98f, 1.0f);
    const ImU32 teal32 = IM_COL32(77, 195, 250, 255);
    const ImU32 muted32 = IM_COL32(136, 155, 177, 255);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7.0f, 7.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 5.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 7.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 7.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 5.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.075f, 0.055f, 0.14f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.16f, 0.20f, 0.25f, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.095f, 0.125f, 0.16f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.13f, 0.17f, 0.21f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.15f, 0.20f, 0.25f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, teal);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.55f, 0.70f, 1.0f, 1.0f));
    if (ImGui::BeginChild("RightKeyInspector", ImVec2(rightColWidth, rightPanelH), true)) {
        if (!InspectorAssignableSlot(g_SelectedKeySlot)) {
            StudioUI::Eyebrow("PHÍM ĐIỀU KHIỂN");
            ImGui::TextWrapped("%s", UiText("Phím này dành cho điều khiển ứng dụng. Chọn một phím âm thanh để chỉnh sửa."));
            ImGui::EndChild();
            ImGui::PopStyleColor(7);
            ImGui::PopStyleVar(7);
            return;
        }
        const auto& slot = gEngine->getSlot(g_SelectedKeySlot);
        const KeyDef& key = KEY_LAYOUT[g_SelectedKeySlot];
        const bool hasSound = slot.state != MemeState::EMPTY;
        const bool playing = slot.state == MemeState::PLAYING;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float w = ImGui::GetContentRegionAvail().x;
        const float x = ImGui::GetCursorPosX();
        ImVec2 p = ImGui::GetCursorScreenPos();
        StudioUI::TextAt(dl, p, "CHI TIẾT ÂM THANH", 11.0f, muted32, true);
        const char* stateLabel = UiText(playing ? "ĐANG PHÁT" : (hasSound ? "SẴN SÀNG" : "CHƯA CÓ NHẠC"));
        ImFont* sf = g_FontKeySub ? g_FontKeySub : ImGui::GetFont();
        ImVec2 ss = sf->CalcTextSizeA(10.0f, FLT_MAX, 0.0f, stateLabel);
        const float sx = p.x + w - ss.x;
        dl->AddCircleFilled(ImVec2(sx - 7.0f, p.y + 5.0f), 2.5f,
            hasSound ? teal32 : muted32);
        dl->AddText(sf, 10.0f, ImVec2(sx, p.y), hasSound ? teal32 : muted32, stateLabel);
        ImGui::Dummy(ImVec2(w, 15.0f));

        p = ImGui::GetCursorScreenPos();
        const float badge = 43.0f;
        dl->AddRectFilled(p, ImVec2(p.x + badge, p.y + badge), IM_COL32(47, 31, 81, 255), 10.0f);
        dl->AddRect(p, ImVec2(p.x + badge, p.y + badge), IM_COL32(77, 195, 250, 65), 10.0f);
        ImFont* kf = g_FontKey ? g_FontKey : ImGui::GetFont();
        float keySize = 20.0f;
        ImVec2 ks = kf->CalcTextSizeA(keySize, FLT_MAX, 0.0f, key.label);
        if (ks.x > badge - 10.0f) {
            keySize *= (badge - 10.0f) / ks.x;
            ks = kf->CalcTextSizeA(keySize, FLT_MAX, 0.0f, key.label);
        }
        dl->AddText(kf, keySize, ImVec2(p.x + (badge - ks.x) * 0.5f,
            p.y + (badge - ks.y) * 0.5f), teal32, key.label);
        ImGui::SetCursorScreenPos(ImVec2(p.x + badge + 10.0f, p.y));
        ImGui::SetNextItemWidth(std::max(48.0f, w - badge - 10.0f));
        ImGui::BeginDisabled(!hasSound);
        bool commitName = ImGui::InputTextWithHint("##panelNameTop", UiText("Tên âm thanh..."), g_PanelNameBuf,
            sizeof(g_PanelNameBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        commitName |= ImGui::IsItemDeactivatedAfterEdit();
        if (commitName) {
            std::string name = TrimSpaces(g_PanelNameBuf);
            if (!name.empty()) gEngine->setSoundName(g_SelectedKeySlot, name);
        }
        ImGui::EndDisabled();
        char duration[64];
        const float clipEnd = slot.endTime > 0.0f ? slot.endTime : slot.totalDuration;
        const float clipDuration = std::max(0.0f, clipEnd - slot.startTime);
        if (hasSound) snprintf(duration, sizeof(duration), UiText("%.1f giây  /  %.1f giây gốc"), clipDuration, slot.totalDuration);
        else strcpy_s(duration, UiText("Chọn tệp hoặc dán liên kết"));
        StudioUI::TextAt(dl, ImVec2(p.x + badge + 10.0f, p.y + 31.0f), duration, 11.0f, muted32);
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + badge + 8.0f));

        const float half = (w - 7.0f) * 0.5f;
        ImGui::BeginDisabled(!hasSound);
        if (InspectorAction("##inspectorPlay", playing ? "Dừng phát" : "Nghe thử", ImVec2(half, 32), teal32, true)) {
            if (playing) gEngine->stopSound(g_SelectedKeySlot);
            else gEngine->playSound(g_SelectedKeySlot);
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, 7);
        if (InspectorAction("##inspectorImport", hasSound ? "Thay tệp" : "Thêm tệp", ImVec2(half, 32))) {
            std::string file = OpenAudioFile(hwnd);
            if (!file.empty()) {
                bool imported = hasSound ? gEngine->changeSound(g_SelectedKeySlot, file)
                    : gEngine->importSound(g_SelectedKeySlot, file, KEY_CODES[g_SelectedKeySlot]);
                if (imported) {
                    SetSlotSourceUrl(g_SelectedKeySlot, {});
                    SyncRightPanelFromSlot(g_SelectedKeySlot);
                }
            }
        }

        if (g_SwapSourceSlot != -1) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.98f, 0.75f, 0.38f, 1.0f));
            ImGui::TextWrapped(UiText("Chọn phím khác để đổi với [%s]."), KEY_LAYOUT[g_SwapSourceSlot].label);
            ImGui::PopStyleColor();
        }
        InspectorDivider(w);

        ImGui::BeginDisabled(!hasSound);
        p = ImGui::GetCursorScreenPos();
        StudioUI::TextAt(dl, p, "Âm lượng", 12.0f, muted32);
        char volume[24];
        snprintf(volume, sizeof(volume), "%.0f%%", g_PanelVol);
        ImVec2 vs = sf->CalcTextSizeA(12.0f, FLT_MAX, 0.0f, volume);
        dl->AddText(sf, 12.0f, ImVec2(p.x + w - vs.x, p.y), teal32, volume);
        ImGui::Dummy(ImVec2(w, 13));
        ImGui::SetNextItemWidth(w);
        if (ImGui::SliderFloat("##panelVol", &g_PanelVol, 0, 500, "")) {
            gEngine->setSoundVolume(g_SelectedKeySlot, g_PanelVol / 100.0f, false);
            if (slot.state != MemeState::PLAYING) gEngine->playSound(g_SelectedKeySlot);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) gEngine->saveSettings();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 2.0f);
        StudioUI::Muted("CẮT ĐOẠN  /  GIÂY");
        const float maxDur = std::max(0.0f, slot.totalDuration);
        ImGui::SetNextItemWidth(half);
        ImGui::SliderFloat("##panelStart", &g_PanelStart, 0, maxDur, UiText("Từ %.1fs"));
        if (ImGui::IsItemActivated()) gEngine->stopSound(g_SelectedKeySlot);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            g_PanelEnd = std::max(g_PanelStart, g_PanelEnd);
            gEngine->setSoundTrim(g_SelectedKeySlot, g_PanelStart, g_PanelEnd);
            gEngine->playSound(g_SelectedKeySlot);
        }
        ImGui::SameLine(0, 7);
        ImGui::SetNextItemWidth(half);
        ImGui::SliderFloat("##panelEnd", &g_PanelEnd, g_PanelStart, maxDur, UiText("Đến %.1fs"));
        if (ImGui::IsItemActivated()) gEngine->stopSound(g_SelectedKeySlot);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            gEngine->setSoundTrim(g_SelectedKeySlot, g_PanelStart, g_PanelEnd);
            gEngine->playSound(g_SelectedKeySlot);
        }
        ImGui::EndDisabled();

        if (g_PanelConfirmDeleteSlot == g_SelectedKeySlot && hasSound) {
            ImGui::TextColored(ImVec4(1.0f, 0.48f, 0.54f, 1.0f), "%s", UiText("Xóa âm thanh này?"));
            if (InspectorAction("##panelYes", "Xác nhận xóa", ImVec2(half, 30), IM_COL32(255, 128, 145, 255), true)) {
                gEngine->deleteSound(g_SelectedKeySlot, true);
                SetSlotSourceUrl(g_SelectedKeySlot, {});
                SyncRightPanelFromSlot(g_SelectedKeySlot);
            }
            ImGui::SameLine(0, 7);
            if (InspectorAction("##panelNo", "Hủy", ImVec2(half, 30))) g_PanelConfirmDeleteSlot = -1;
        }
        else {
            const float bw = (w - 3.0f * 6.0f) * 0.25f;
            ImGui::BeginDisabled(!hasSound);
            if (InspectorAction("##panelSave", "Lưu", ImVec2(bw, 30), teal32, true)) {
                std::string name = TrimSpaces(g_PanelNameBuf);
                if (!name.empty()) gEngine->setSoundName(g_SelectedKeySlot, name);
                gEngine->setSoundVolume(g_SelectedKeySlot, g_PanelVol / 100.0f, true);
                gEngine->setSoundTrim(g_SelectedKeySlot, g_PanelStart, g_PanelEnd);
                ApplyPanelFxToEngine(g_SelectedKeySlot, true);
                SyncRightPanelFromSlot(g_SelectedKeySlot);
            }
            ImGui::EndDisabled();
            ImGui::SameLine(0, 6);
            bool swapping = g_SwapSourceSlot == g_SelectedKeySlot;
            if (InspectorAction("##panelChg", swapping ? "Hủy đổi" : "Đổi phím", ImVec2(bw, 30),
                swapping ? IM_COL32(250, 192, 97, 255) : IM_COL32(166, 181, 200, 255), swapping)) {
                g_SwapSourceSlot = swapping ? -1 : g_SelectedKeySlot;
            }
            ImGui::SameLine(0, 6);
            if (InspectorAction("##panelLink", "Liên kết", ImVec2(bw, 30))) {
                g_UrlTargetSlot = g_SelectedKeySlot;
                g_UrlInputBuf[0] = '\0';
                g_UrlStatusMsg.clear();
                g_ShowUrlModal = true;
            }
            ImGui::SameLine(0, 6);
            ImGui::BeginDisabled(!hasSound);
            if (InspectorAction("##panelDel", "Xóa", ImVec2(bw, 30), IM_COL32(242, 126, 143, 255))) {
                g_PanelConfirmDeleteSlot = g_SelectedKeySlot;
            }
            ImGui::EndDisabled();
        }
        InspectorDivider(w);

        int activeCount = 0;
        for (float amount : g_PanelFx) if (amount > 0.5f) ++activeCount;
        p = ImGui::GetCursorScreenPos();
        StudioUI::TextAt(dl, p, "HIỆU ỨNG", 11.0f, muted32, true);
        char count[20];
        snprintf(count, sizeof(count), UiText("%d đang bật"), activeCount);
        ImVec2 cs = sf->CalcTextSizeA(11.0f, FLT_MAX, 0.0f, count);
        dl->AddText(sf, 11.0f, ImVec2(p.x + w - cs.x, p.y), activeCount ? teal32 : muted32, count);
        ImGui::Dummy(ImVec2(w, 14));

        bool fxChanged = false, fxLive = false, fxCommit = false;
        const float chipW = (w - 3.0f * 5.0f) * 0.25f;
        for (int i = 0; i < 8; ++i) {
            if (i % 4 != 0) ImGui::SameLine(0, 5);
            const int f = FX_ORDER[i];
            bool on = g_PanelFx[f] > 0.5f;
            ImGui::PushID(4700 + f);
            if (InspectorAction("##fxchip", FX_INFO[f].label, ImVec2(chipW, 29),
                on ? FxColorU32(FX_INFO[f].color, 1.0f) : muted32, on)) {
                g_PanelFx[f] = on ? 0.0f : 100.0f;
                fxChanged = true;
            }
            if (ImGui::IsItemHovered()) {
                std::string hk = HotkeyToString(g_Hotkeys[i]);
                ImGui::SetTooltip("%s  ·  %s", UiText(FX_INFO[f].label), hk.c_str());
            }
            ImGui::PopID();
        }

        const float fxH = std::max(62.0f, ImGui::GetContentRegionAvail().y);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 4));
        if (ImGui::BeginChild("##fxRows", ImVec2(w, fxH), false, ImGuiWindowFlags_NoBackground)) {
            const float rowsW = ImGui::GetContentRegionAvail().x;
            for (int i = 0; i < 8; ++i) {
                const int f = FX_ORDER[i];
                if (g_PanelFx[f] <= 0.5f) continue;
                ImGui::PushID(f);
                ImGui::AlignTextToFramePadding();
                ImGui::PushFont(g_FontKeySub);
                ImGui::TextColored(FX_INFO[f].color, "%s", UiText(FX_INFO[f].label));
                ImGui::PopFont();
                const float fxLabelWidth = std::min(86.0f, rowsW * .38f);
                ImGui::SameLine(fxLabelWidth);
                ImGui::SetNextItemWidth(std::max(40.0f, rowsW - fxLabelWidth));
                ImGui::PushStyleColor(ImGuiCol_SliderGrab, FX_INFO[f].color);
                if (ImGui::SliderFloat("##amt", &g_PanelFx[f], 1.0f, 300.0f, "%.0f%%")) {
                    g_PanelFx[f] = std::clamp(g_PanelFx[f], 1.0f, 300.0f);
                    fxLive = true;
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) fxCommit = true;
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
            if (!activeCount) {
                ImGui::SetCursorPosY(12.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.41f, 0.48f, 0.57f, 1));
                ImGui::PushTextWrapPos(x + rowsW - 5.0f);
                ImGui::TextUnformatted(UiText("Bật hiệu ứng để tinh chỉnh cường độ. Kết hợp nhiều hiệu ứng theo cách của bạn."));
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        if ((fxChanged || fxLive || fxCommit) && hasSound) {
            ApplyPanelFxToEngine(g_SelectedKeySlot, fxChanged || fxCommit);
            if ((fxChanged || fxCommit) && slot.state != MemeState::PLAYING) gEngine->playSound(g_SelectedKeySlot);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(7);
}
