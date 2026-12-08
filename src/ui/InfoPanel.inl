static void DrawSettingsAccount() {
    const bool english = UiIsEnglish();
    const auto tr = [english](const char* vi, const char* en) { return english ? en : vi; };
    const auto account = g_WebAccountBridge.GetStatus();
    if (!account.avatarPath.empty() && account.avatarPath != g_TexAccountAvatarPath) {
        if (g_TexAccountAvatar) { g_TexAccountAvatar->Release(); g_TexAccountAvatar = nullptr; }
        g_TexAccountAvatar = LoadTextureFromFileWIC(g_pd3dDevice, account.avatarPath);
        g_TexAccountAvatarPath = account.avatarPath;
    }
    const bool columns = ImGui::GetContentRegionAvail().x >= 780.0f &&
        ImGui::BeginTable("##accountAndSupport", 2,
            ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings);
    if (columns) {
        ImGui::TableSetupColumn("##account", ImGuiTableColumnFlags_WidthFixed, 268.0f);
        ImGui::TableSetupColumn("##support", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();
    }
    BeginAccountSection();
    const ImVec2 avatarMin = ImGui::GetCursorScreenPos();
    constexpr float avatarSize = 48.0f;
    ImGui::Dummy(ImVec2(avatarSize, avatarSize));
    const ImVec2 avatarMax(avatarMin.x + avatarSize, avatarMin.y + avatarSize);
    ID3D11ShaderResourceView* avatarTexture = account.connected && !account.avatarPath.empty() && g_TexAccountAvatar
        ? g_TexAccountAvatar : g_TexLogo;
    const ImVec2 avatarCenter(avatarMin.x + avatarSize * .5f, avatarMin.y + avatarSize * .5f);
    ImGui::GetWindowDrawList()->AddCircleFilled(avatarCenter, avatarSize * .5f, ImGui::GetColorU32(ImGuiCol_FrameBg));
    if (avatarTexture) ImGui::GetWindowDrawList()->AddImageRounded((ImTextureID)avatarTexture,
        avatarMin, avatarMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, avatarSize * 0.5f);
    else StudioUI::Icon("profile", avatarCenter, 22.0f, StudioUI::Subtle);
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (account.connected) {
        if (!account.email.empty()) ImGui::TextWrapped("%s", account.email.c_str());
        if (ImGui::Button(tr("Đăng xuất", "Sign out"))) g_WebAccountBridge.Disconnect();
    } else {
        if (StudioUI::AccentButton(account.waiting ? tr("Mở lại trang kết nối", "Reopen sign-in")
            : tr("Đăng nhập", "Sign in"), ImVec2(0, 30))) g_WebAccountBridge.StartLogin(g_MainHwnd);
        if (ImGui::Button(tr("Đăng ký", "Register"), ImVec2(0, 30)))
            g_WebAccountBridge.StartLogin(g_MainHwnd, true);
    }
    ImGui::EndGroup();
    if (!account.message.empty()) ImGui::TextWrapped("%s", account.message.c_str());
    ImGui::Spacing();
    ImGui::Separator();
    StudioUI::Title(tr("Liên kết", "Links"), 17);
    constexpr const char* labels[] = {"Discord", "TikTok"};
    constexpr const wchar_t* urls[] = {L"https://discord.gg/Re2vjRKHW5", L"https://www.tiktok.com/@neon_9393"};
    const float linkWidth = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
    for (int i = 0; i < IM_ARRAYSIZE(labels); ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::Button(labels[i], ImVec2(linkWidth, 30.0f)))
            ShellExecuteW(nullptr, L"open", urls[i], nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::Spacing();
    constexpr const char* contacts[][2] = {
        {"SEPHOANG_93", "SEPHOANG_93"},
        {"Discord · hoanganhkute304", "hoanganhkute304"},
        {"Telegram · hoanganhhentai", "hoanganhhentai"},
    };
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, .5f));
    for (const auto& contact : contacts) {
        if (ImGui::Button(contact[0], ImVec2(-1.0f, 26.0f))) ImGui::SetClipboardText(contact[1]);
        ImGui::SetItemTooltip("%s", tr("Bấm để sao chép", "Click to copy"));
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (columns) ImGui::TableNextColumn();
    RenderDonateSection();
    if (columns) ImGui::EndTable();
}
