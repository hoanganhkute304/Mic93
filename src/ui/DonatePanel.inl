// Included by main.cpp after the shared StudioUI helpers.
static ImVec2 DonateTextureSize(ID3D11ShaderResourceView* view) {
    ID3D11Resource* resource = nullptr;
    if (view) view->GetResource(&resource);
    if (!resource) return ImVec2(1, 1);

    ID3D11Texture2D* texture = nullptr;
    const HRESULT result = resource->QueryInterface(IID_PPV_ARGS(&texture));
    resource->Release();
    if (FAILED(result) || !texture) return ImVec2(1, 1);

    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    texture->Release();
    return ImVec2(static_cast<float>(desc.Width), static_cast<float>(desc.Height));
}

static void DrawDonateQr(ID3D11ShaderResourceView* texture, ImVec2 pos, float side) {
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, ImVec2(pos.x + side, pos.y + side), IM_COL32(253, 252, 255, 255), 12);
    if (!texture) {
        const char* waiting = UiIsEnglish() ? "QR unavailable" : "Chưa có mã QR";
        const auto size = ImGui::CalcTextSize(waiting);
        if (side >= size.x + 12.0f)
            draw->AddText(ImVec2(pos.x + (side - size.x) * .5f, pos.y + (side - size.y) * .5f),
                IM_COL32(78, 73, 100, 255), waiting);
        return;
    }

    // Keep the complete image and its quiet zone inside the square.
    const ImVec2 source = DonateTextureSize(texture);
    const float padding = std::max(8.0f, side * .045f);
    const float scale = (side - 2.0f * padding) / std::max(source.x, source.y);
    const ImVec2 size(source.x * scale, source.y * scale);
    const ImVec2 topLeft(pos.x + (side - size.x) * .5f, pos.y + (side - size.y) * .5f);
    draw->AddImage((ImTextureID)texture, topLeft, ImVec2(topLeft.x + size.x, topLeft.y + size.y));
}

static void BeginAccountSection() {
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 14));
    ImGui::BeginChild("##mic93Account", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
        ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
}

static void RenderDonateSection() {
    const bool english = UiIsEnglish();
    static int selected = 0;
    UpdateDonateTextures(true);
    constexpr const char* methods[] = {"PayPal", "MoMo", "Techcombank"};
    ID3D11ShaderResourceView* textures[] = {g_TexDonate1, g_TexDonate2, g_TexDonate3};
    constexpr float gap = 12.0f;
    const float width = ImGui::GetContentRegionAvail().x;
    const float side = std::floor(std::clamp((width - gap * 2.0f) / 3.0f, 1.0f, 276.0f));
    const float gridStart = ImGui::GetCursorPosX() + std::max(0.0f, (width - side * 3.0f - gap * 2.0f) * .5f);
    bool openQr = false;
    for (int i = 0; i < IM_ARRAYSIZE(methods); ++i) {
        if (i) ImGui::SameLine(0.0f, gap);
        ImGui::SetCursorPosX(gridStart + i * (side + gap));
        ImGui::BeginGroup();
        ImGui::PushID(i);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##donateQr", ImVec2(side, side))) { selected = i; openQr = true; }
        DrawDonateQr(textures[i], pos, side);
        if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) {
            ImGui::GetWindowDrawList()->AddRect(pos, ImVec2(pos.x + side, pos.y + side),
                StudioUI::Teal, 12.0f, 0, 2.0f);
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        const float labelWidth = ImGui::CalcTextSize(methods[i]).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (side - labelWidth) * 0.5f));
        ImGui::TextDisabled("%s", methods[i]);
        ImGui::PopID();
        ImGui::EndGroup();
    }
    if (openQr) ImGui::OpenPopup("##donateQr");

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
    if (ImGui::BeginPopupModal("##donateQr", nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        const auto display = ImGui::GetIO().DisplaySize;
        const float modalSide = std::clamp(std::min(display.x - 64.0f, display.y - 144.0f), 104.0f, 440.0f);
        StudioUI::Title(methods[selected], 22);
        DrawDonateQr(textures[selected], ImGui::GetCursorScreenPos(), modalSide);
        ImGui::Dummy(ImVec2(modalSide, modalSide));
        if (ImGui::Button(english ? "Close" : "Đóng", ImVec2(modalSide, 32)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
