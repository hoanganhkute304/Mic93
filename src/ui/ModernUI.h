#pragma once

// Shared drawing primitives for the studio panels. All dimensions are logical pixels.
namespace StudioUI {
static constexpr ImU32 Text = IM_COL32(233, 241, 247, 255);
static constexpr ImU32 Subtle = IM_COL32(139, 158, 176, 255);
static constexpr ImU32 Teal = IM_COL32(74, 195, 248, 255);
static constexpr ImU32 Line = IM_COL32(255, 255, 255, 18);

static void TextAt(ImDrawList* dl, ImVec2 p, const char* text, float size, ImU32 color, bool bold = false) {
    ImFont* font = bold ? g_FontMainBold : ImGui::GetFont();
    dl->AddText(font, size, p, color, UiText(text));
}

static bool BeginCard(const char* id, ImVec2 size,
    ImVec4 bg = ImVec4(.085f, .065f, .155f, 1), bool border = true) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(.51f, .38f, .85f, .27f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 16.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 18));
    return ImGui::BeginChild(id, size, border, ImGuiWindowFlags_NoScrollbar);
}

static void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

static void Eyebrow(const char* text) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    TextAt(ImGui::GetWindowDrawList(), p, text, 12.0f, Teal, true);
    ImGui::Dummy(ImVec2(1, 16));
}

static void Title(const char* text, float size = 30) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    TextAt(ImGui::GetWindowDrawList(), p, text, size, Text, true);
    ImGui::Dummy(ImVec2(1, size + 3));
}

static void Muted(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.55f, .62f, .69f, 1));
    ImGui::TextWrapped("%s", UiText(text));
    ImGui::PopStyleColor();
}

static void StatusPill(const char* text, bool active) {
    text = UiText(text);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImFont* f = g_FontKeySub ? g_FontKeySub : ImGui::GetFont();
    float w = f->CalcTextSizeA(12.5f, FLT_MAX, 0, text).x + 34;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + 27), active ? IM_COL32(40, 33, 77, 255) : IM_COL32(30, 27, 49, 255), 13.5f);
    dl->AddCircleFilled(ImVec2(p.x + 12, p.y + 13.5f), 3, active ? Teal : Subtle);
    dl->AddText(f, 12.5f, ImVec2(p.x + 22, p.y + 6), active ? Teal : Subtle, text);
    ImGui::Dummy(ImVec2(w, 27));
}

static void SectionHeading(const char* title, const char* subtitle = nullptr) {
    Title(title, 20);
    if (subtitle) Muted(subtitle);
}

static bool AccentButton(const char* label, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.43f, .32f, .85f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.54f, .43f, .96f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.35f, .24f, .73f, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.96f, .95f, 1, 1));
    bool clicked = ImGui::Button(UiText(label), size);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::PopStyleColor(4);
    return clicked;
}

static void Icon(const char* kind, ImVec2 c, float size, ImU32 color) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = size * .5f, t = std::max(1.4f, size * .065f);
    if (std::strcmp(kind, "heart") == 0) {
        ImVec2 pts[36];
        for (int i = 0; i < 36; ++i) {
            float a = i * 6.2831853f / 36;
            float sn = std::sin(a);
            pts[i] = ImVec2(c.x + r * sn * sn * sn,
                c.y - r * (13 * std::cos(a) - 5 * std::cos(2*a) - 2 * std::cos(3*a) - std::cos(4*a)) / 16);
        }
        dl->AddPolyline(pts, 36, color, ImDrawFlags_Closed, t);
    } else if (std::strcmp(kind, "grid") == 0 || std::strcmp(kind, "soundboard") == 0) {
        for (int y=0;y<2;++y) for (int x=0;x<2;++x) {
            ImVec2 p(c.x-r+x*r*1.15f,c.y-r+y*r*1.15f);
            dl->AddRect(p,ImVec2(p.x+r*.8f,p.y+r*.8f),color,2,0,t);
        }
    } else if (std::strcmp(kind, "mic") == 0 || std::strcmp(kind, "microphone") == 0) {
        dl->AddRect(ImVec2(c.x-r*.35f,c.y-r),ImVec2(c.x+r*.35f,c.y+r*.25f),color,r*.35f,0,t);
        dl->PathArcTo(ImVec2(c.x,c.y+r*.05f),r*.7f,0,3.14159265f,20); dl->PathStroke(color,0,t);
        dl->AddLine(ImVec2(c.x,c.y+r*.75f),ImVec2(c.x,c.y+r*1.15f),color,t);
        dl->AddLine(ImVec2(c.x-r*.4f,c.y+r*1.15f),ImVec2(c.x+r*.4f,c.y+r*1.15f),color,t);
    } else if (std::strcmp(kind, "music") == 0) {
        const ImVec2 left(c.x - r * .6f, c.y + r * .65f);
        const ImVec2 right(c.x + r * .55f, c.y + r * .4f);
        const ImVec2 leftStem(left.x + r * .26f, c.y - r * .55f);
        const ImVec2 rightStem(right.x + r * .26f, c.y - r * .8f);
        dl->AddCircleFilled(left, r * .28f, color);
        dl->AddCircleFilled(right, r * .28f, color);
        dl->AddLine(ImVec2(leftStem.x, left.y), leftStem, color, t);
        dl->AddLine(ImVec2(rightStem.x, right.y), rightStem, color, t);
        dl->AddLine(leftStem, rightStem, color, t * 1.5f);
    } else if (std::strcmp(kind, "speaker") == 0) {
        dl->AddRectFilled(ImVec2(c.x - r * .86f, c.y - r * .34f),
            ImVec2(c.x - r * .42f, c.y + r * .34f), color, r * .08f);
        dl->PathLineTo(ImVec2(c.x - r * .42f, c.y - r * .34f));
        dl->PathLineTo(ImVec2(c.x + r * .28f, c.y - r * .82f));
        dl->PathLineTo(ImVec2(c.x + r * .28f, c.y + r * .82f));
        dl->PathLineTo(ImVec2(c.x - r * .42f, c.y + r * .34f));
        dl->PathFillConvex(color);
        dl->PathArcTo(ImVec2(c.x + r * .12f, c.y), r * .68f, -.82f, .82f, 16);
        dl->PathStroke(color, 0, t);
        dl->PathArcTo(ImVec2(c.x + r * .12f, c.y), r * 1.02f, -.76f, .76f, 16);
        dl->PathStroke(color, 0, t);
    } else if (std::strcmp(kind,"piano")==0) {
        dl->AddRect(ImVec2(c.x-r,c.y-r*.8f), ImVec2(c.x+r,c.y+r*.8f),color,2,0,t);
        for (int i = 1; i < 4; ++i) {
            float x = c.x-r+i*size*.25f;
            dl->AddLine(ImVec2(x,c.y-r*.8f),ImVec2(x,c.y+r*.8f),color,t*.7f);
            dl->AddRectFilled(ImVec2(x-1.5f,c.y-r*.8f),ImVec2(x+1.5f,c.y),color,1);
        }
    } else if (std::strcmp(kind,"library")==0) {
        dl->AddLine(ImVec2(c.x,c.y-r*.65f), ImVec2(c.x,c.y+r*.75f), color, t);
        dl->AddLine(ImVec2(c.x-r*.9f,c.y-r*.55f), ImVec2(c.x-r*.12f,c.y-r*.28f), color, t);
        dl->AddLine(ImVec2(c.x-r*.9f,c.y-r*.55f), ImVec2(c.x-r*.9f,c.y+r*.55f), color, t);
        dl->AddLine(ImVec2(c.x-r*.9f,c.y+r*.55f), ImVec2(c.x-r*.12f,c.y+r*.8f), color, t);
        dl->AddLine(ImVec2(c.x+r*.9f,c.y-r*.55f), ImVec2(c.x+r*.12f,c.y-r*.28f), color, t);
        dl->AddLine(ImVec2(c.x+r*.9f,c.y-r*.55f), ImVec2(c.x+r*.9f,c.y+r*.55f), color, t);
        dl->AddLine(ImVec2(c.x+r*.9f,c.y+r*.55f), ImVec2(c.x+r*.12f,c.y+r*.8f), color, t);
        dl->AddLine(ImVec2(c.x-r*.62f,c.y-r*.12f), ImVec2(c.x-r*.18f,c.y+.02f), color, t*.7f);
        dl->AddLine(ImVec2(c.x+r*.62f,c.y-r*.12f), ImVec2(c.x+r*.18f,c.y+.02f), color, t*.7f);
    } else if (std::strcmp(kind,"profile")==0) {
        dl->AddCircle(ImVec2(c.x, c.y - r * .36f), r * .36f, color, 20, t);
        dl->PathArcTo(ImVec2(c.x, c.y + r * .8f), r * .84f, 3.14159265f, 6.2831853f, 20);
        dl->PathStroke(color, 0, t);
    } else if (std::strcmp(kind,"info")==0) {
        dl->AddCircle(c,r,color,24,t);
        dl->AddCircleFilled(ImVec2(c.x,c.y-r*.4f),t*.65f,color);
        dl->AddLine(ImVec2(c.x,c.y-r*.05f),ImVec2(c.x,c.y+r*.48f),color,t);
    } else if (std::strcmp(kind,"settings")==0 || std::strcmp(kind,"sliders")==0) {
        for(int i=0;i<3;++i) {
            float x=c.x-r+i*r, y=c.y+(i==1?r*.4f:-r*.3f);
            dl->AddLine(ImVec2(x,c.y-r),ImVec2(x,c.y+r),color,t);
            dl->AddRectFilled(ImVec2(x-3,y-3),ImVec2(x+3,y+3),color,2);
        }
    } else if (std::strcmp(kind,"arrow")==0) {
        dl->AddLine(ImVec2(c.x-r*.6f,c.y+r*.6f),ImVec2(c.x+r*.6f,c.y-r*.6f),color,t);
        dl->AddLine(ImVec2(c.x-r*.3f,c.y-r*.6f),ImVec2(c.x+r*.6f,c.y-r*.6f),color,t);
        dl->AddLine(ImVec2(c.x+r*.6f,c.y-r*.6f),ImVec2(c.x+r*.6f,c.y+r*.3f),color,t);
    } else {
        for(int i=0;i<5;++i) {
            float x=c.x-r+i*r*.5f, h=r*(i==2?1.0f:(i%2?.65f:.3f));
            dl->AddLine(ImVec2(x,c.y-h),ImVec2(x,c.y+h),color,t);
        }
    }
}
} // namespace StudioUI
