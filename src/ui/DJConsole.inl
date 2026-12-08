static void RenderDJConsole(ImVec2 position, float width, float height) {
    ImGui::SetCursorPos(position);
    ImGui::BeginChild("##DJWorkbench", ImVec2(width, height), true);
    const float section = std::max(210.0f, (width - 32) / 3);
    static int deckSlots[2] = {0, 1};
    for (int deck = 0; deck < 2; ++deck) {
        ImGui::PushID(deck);
        ImGui::SetCursorPos(ImVec2(deck ? section * 2 + 24 : 8, 8));
        ImGui::BeginGroup();
        const ImVec4 accent = deck ? ImVec4(1,.62f,.18f,1) : ImVec4(.1f,.85f,.85f,1);
        ImGui::TextColored(accent, "%s", deck ? "DECK B / SAMPLER" : "DECK A / SAMPLER");
        int& index = deckSlots[deck];
        const auto& sound = gEngine->getSlot(index);
        ImGui::SetNextItemWidth(section - 16);
        if (ImGui::BeginCombo("##track", sound.state == MemeState::EMPTY ? "Chọn âm thanh…" : sound.displayName.c_str())) {
            for (int i = 0; i < 64; ++i) {
                const auto& slot = gEngine->getSlot(i);
                if (slot.state == MemeState::EMPTY) continue;
                ImGui::PushID(i);
                if (ImGui::Selectable(slot.displayName.c_str(), i == index)) index = i;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        const ImVec2 p = ImGui::GetCursorScreenPos();
        auto* dl = ImGui::GetWindowDrawList();
        const ImVec2 c(p.x + 52, p.y + 55);
        dl->AddCircleFilled(c, 49, IM_COL32(16,19,23,255), 64);
        for (int ring = 0; ring < 6; ++ring)
            dl->AddCircle(c, 20.0f + ring * 5, IM_COL32(57,63,69,255), 64);
        dl->AddCircle(c, 50, ImColor(accent), 64, 2);
        dl->AddCircleFilled(c, 13, ImColor(accent), 32);
        const float angle = sound.state == MemeState::PLAYING ? (float)ImGui::GetTime() * 2 : 0;
        dl->AddLine(ImVec2(c.x + cosf(angle)*24,c.y + sinf(angle)*24),
            ImVec2(c.x + cosf(angle)*42,c.y + sinf(angle)*42), ImColor(accent), 3);
        if (ImGui::InvisibleButton("##vinyl", ImVec2(108,110))) gEngine->rewindSound(index);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextDisabled("%s", sound.state == MemeState::PLAYING ? "ĐANG PHÁT" : "SẴN SÀNG");
        ImGui::Text("%.1f giây", sound.totalDuration);
        ImGui::BeginDisabled(sound.state == MemeState::EMPTY);
        if (ImGui::Button("PHÁT / DỪNG", ImVec2(110,32))) gEngine->toggleSound(index);
        if (ImGui::Button("VỀ ĐẦU", ImVec2(110,28))) { gEngine->stopSound(index); gEngine->playSound(index); }
        ImGui::EndDisabled();
        ImGui::EndGroup();
        ImGui::TextDisabled("PAD / F1–F4");
        for (int pad = 0; pad < 4; ++pad) {
            if (pad) ImGui::SameLine();
            const int slot = deck * 4 + pad;
            ImGui::PushID(pad);
            ImGui::BeginDisabled(gEngine->getSlot(slot).state == MemeState::EMPTY);
            if (ImGui::Button(KEY_LAYOUT[slot].label, ImVec2(42,30))) gEngine->toggleSound(slot);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::SetCursorPos(ImVec2(section + 16, 8));
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(.85f,.89f,.94f,1), "MIC93 / MIXER");
    const char* names[] = {"NHẠC / MASTER", "TAI NGHE / CUE", "MICROPHONE"};
    float* values[] = {&g_OutputVolPercent, &g_MonitorVolPercent, &g_InputVolPercent};
    for (int i = 0; i < 3; ++i) {
        ImGui::TextDisabled("%s", names[i]);
        ImGui::SetNextItemWidth(section - 24);
        ImGui::PushID(i);
        if (ImGui::SliderFloat("##fader", values[i], 0, 100, "%.0f%%")) ApplySafeOutputRouting();
        ImGui::PopID();
    }
    if (ImGui::Button(g_HearMeme ? "CUE: BẬT" : "CUE: TẮT")) {
        g_HearMeme = !g_HearMeme;
        gEngine->setHearMeme(g_HearMeme);
    }
    ImGui::SameLine();
    if (ImGui::Button("DỪNG TẤT CẢ")) gEngine->stopAllSounds();
    ImGui::EndGroup();
    ImGui::EndChild();
}
