static bool PianoBlackKey(int midi) {
    const int key = midi % 12;
    return key == 1 || key == 3 || key == 6 || key == 8 || key == 10;
}

static ImU32 PianoPitchColor(int midi) {
    static constexpr ImU32 colors[] = {
        IM_COL32(92, 220, 255, 255), IM_COL32(255, 180, 89, 255),
        IM_COL32(113, 180, 255, 255), IM_COL32(255, 203, 99, 255),
        IM_COL32(157, 169, 255, 255), IM_COL32(196, 145, 255, 255),
        IM_COL32(248, 178, 103, 255), IM_COL32(229, 151, 241, 255),
        IM_COL32(255, 192, 111, 255), IM_COL32(101, 222, 203, 255),
        IM_COL32(241, 209, 116, 255), IM_COL32(146, 224, 177, 255),
    };
    return colors[std::max(0, midi) % 12];
}

static ImU32 PianoMixColor(ImU32 base, ImU32 tint, float strength) {
    const ImVec4 a = ImGui::ColorConvertU32ToFloat4(base);
    const ImVec4 b = ImGui::ColorConvertU32ToFloat4(tint);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * strength,
        a.y + (b.y - a.y) * strength, a.z + (b.z - a.z) * strength, 1.0f));
}

static ImU32 PianoKeyAccent(int midi) {
    const bool sharp = PianoBlackKey(midi);
    if (g_KeyboardTheme == KeyboardTheme::Simple)
        return sharp ? IM_COL32(222, 202, 154, 255) : IM_COL32(174, 200, 226, 255);
    return sharp ? IM_COL32(255, 226, 135, 255) : IM_COL32(100, 220, 255, 255);
}

static void DrawPianoCaption(ImDrawList* draw, ImVec2 center, int midi, float font, ImU32 color) {
    char label[8];
    PianoNoteName(midi, label);
    const ImVec2 size = g_FontKeySub->CalcTextSizeA(font, FLT_MAX, 0, label);
    draw->AddText(g_FontKeySub, font, ImVec2(center.x - size.x * .5f, center.y - size.y * .5f), color, label);
}

static std::string PianoCueLabel(int midi, UINT sourceScan, bool currentGroup) {
    const UINT vk = PianoUsesEopKeys() && sourceScan ? PianoSongVirtualKey(sourceScan) : 0;
    int binding = vk && PianoSongUsesKey(vk) ? PianoBindingForKey(vk) : -1;
    if (currentGroup && binding >= 0 && PianoMidi(binding) != midi) binding = -1;
    if (binding < 0) {
        for (int key = 0; key < kPianoBindingCount; ++key) {
            if (!PianoSongUsesKey(kPianoBindings[key].vk)) continue;
            if (PianoMidi(key, currentGroup) == midi) { binding = key; break; }
        }
    }
    if (binding >= 0) {
        const auto& key = kPianoBindings[binding];
        const bool numpad = (key.vk >= VK_NUMPAD0 && key.vk <= VK_DIVIDE) || key.vk == BackgroundKeyboard::KeypadEnter;
        return numpad ? std::string("Num ") + key.label : key.label;
    }
    char note[8];
    PianoNoteName(midi, note);
    return std::string("Đàn ") + note;
}

static void DrawPianoCueCard(ImDrawList* draw, const ImVec2& min, const ImVec2& max,
    const std::string& label, ImU32 accent, bool current) {
    draw->AddRectFilled(min, max, current ? IM_COL32(46,70,99,255) : IM_COL32(27,41,60,255), 5);
    draw->AddRect(min, max, accent, 5, 0, current ? 2.0f : 1.0f);
    const float span = current ? max.x - min.x : std::min(max.x - min.x, 100.0f);
    const float fontSize = current ? 25.0f : 20.0f;
    const float fullWidth = g_FontKeySub->CalcTextSizeA(fontSize, FLT_MAX, 0, label.c_str()).x;
    const float font = std::clamp(fontSize * (span - 8.0f) / std::max(1.0f, fullWidth), 10.0f, fontSize);
    const auto size = g_FontKeySub->CalcTextSizeA(font, FLT_MAX, 0, label.c_str());
    draw->PushClipRect(min, max, true);
    draw->AddText(g_FontKeySub, font, ImVec2(min.x + (span - size.x) * .5f,
        min.y + (max.y - min.y - size.y) * .5f), IM_COL32(245,248,255,255), label.c_str());
    draw->PopClipRect();
}

static void DrawPianoKeybed() {
    constexpr int first = 21, last = 108;
    const float width = ImGui::GetContentRegionAvail().x;
    const float whiteWidth = width / 52.0f;
    const float panelHeight = std::clamp(ImGui::GetContentRegionAvail().y, 120.0f, 417.0f);
    const float height = std::clamp(panelHeight * .28f, 42.0f, 115.0f);
    const float cueHeight = panelHeight - height;
    const float rollHeight = cueHeight - 8.0f;
    const ImVec2 widgetStart = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##piano88", ImVec2(width, height + cueHeight));
    const ImVec2 start(widgetStart.x, widgetStart.y + cueHeight);
    const bool dragging = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    ImVec2 minPos[128], maxPos[128];
    int whiteCount = 0;
    for (int note = first; note <= last; ++note) {
        const bool black = PianoBlackKey(note);
        const float x = start.x + whiteCount * whiteWidth - (black ? whiteWidth * .31f : 0);
        minPos[note] = ImVec2(x, start.y);
        maxPos[note] = ImVec2(x + whiteWidth * (black ? .62f : 1.0f) - 1, start.y + height * (black ? .62f : 1.0f));
        if (!black) ++whiteCount;
    }
    int hit = -1;
    if (dragging) {
        for (int pass = 0; pass < 2 && hit < 0; ++pass) {
            for (int note = first; note <= last; ++note) {
                if (PianoBlackKey(note) != (pass == 0)) continue;
                const auto& min = minPos[note];
                const auto& max = maxPos[note];
                if (mouse.x >= min.x && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y) { hit = note; break; }
            }
        }
    }
    if (hit != g_PianoMouseMidi) {
        g_PianoMouseMidi = hit;
        RefreshPianoNotes();
    }
    auto* draw = ImGui::GetWindowDrawList();

    // Piano roll: upcoming notes travel from right to the red play line.
    struct RollNote { int midi; uint32_t at, duration; UINT sourceScan; };
    std::array<RollNote, 512> rollNotes{};
    size_t rollCount = 0;
    constexpr double lookAheadMs = 3000.0;
    constexpr double historyMs = 60000.0;
    const auto& song = g_PianoPerformance;
    const bool practicing = g_PianoPracticeMode;
    const double rollPosition = practicing ? g_PianoPracticeGroupAt : std::max(0.0, song.position);
    if (!song.events.empty() && (!practicing || g_PianoPracticeGroupActive)) {
        const double historyStart = std::max(0.0, rollPosition - historyMs);
        const auto event = practicing ? song.events.begin() + g_PianoPracticeNextCursor :
            std::lower_bound(song.events.begin(), song.events.end(), historyStart,
                [](const PianoEvent& item, double time) { return item.ms < time; });
        for (auto onset = event; onset != song.events.end() && onset->ms <= rollPosition + lookAheadMs && rollCount < rollNotes.size(); ++onset) {
            if ((onset->status & 0xf0) != 0x90 || !onset->b || (onset->status & 15) == 9 ||
                onset->a >= 128 || (practicing && onset->visualOnly))
                continue;
            const uint32_t duration = onset->durationMs ? onset->durationMs : 120;
            if (!practicing && onset->ms + duration <= rollPosition) continue;
            rollNotes[rollCount++] = {onset->a, onset->ms, duration, onset->sourceScan};
        }
    }

    const ImVec2 rollMin(widgetStart.x, widgetStart.y);
    const ImVec2 rollMax(widgetStart.x + width, widgetStart.y + rollHeight);
    draw->AddRectFilled(rollMin, rollMax, IM_COL32(17,23,37,255), 4);
    draw->AddRect(rollMin, rollMax, IM_COL32(63,79,105,190), 4);
    const float hitX = rollMin.x + (practicing ? std::min(width * .33f, 220.0f) : width * .18f);
    constexpr int laneCount = 5;
    std::array<float, laneCount> laneEnd;
    laneEnd.fill(-FLT_MAX);
    const float headerHeight = practicing ? 28.0f : 4.0f;
    const float lanePitch = (rollHeight - headerHeight - 6.0f) / laneCount;
    const float cardHeight = lanePitch - std::min(7.0f, lanePitch * .2f);
    const float previewStart = hitX + (practicing ? 12.0f : 0.0f);
    const float pixelsPerSecond = std::max(1.0f, (rollMax.x - previewStart - 18.0f) / 3.0f);
    const ULONGLONG now = GetTickCount64();
    const bool missed = practicing && now < g_PianoPracticeErrorUntil;
    const float shake = missed
        ? std::sin(static_cast<float>(now - g_PianoPracticeErrorUntil + 240) * .09f) * 5.0f : 0.0f;
    if (practicing) {
        draw->AddRectFilled(rollMin, ImVec2(hitX, rollMax.y), IM_COL32(25,34,53,255), 4);
        draw->AddText(ImVec2(rollMin.x + 10, rollMin.y + 6), IM_COL32(242,247,255,255), "Bấm ngay");
        draw->AddText(ImVec2(previewStart, rollMin.y + 6), IM_COL32(161,181,209,255), "Sắp tới");
        std::array<int, 128> remaining{};
        int remainingCount = 0;
        for (int midi = 0; midi < 128; ++midi)
            if (g_PianoPracticeExpected[midi] && !g_PianoPracticePressed[midi]) remaining[remainingCount++] = midi;
        const int columns = std::max(1, (remainingCount + laneCount - 1) / laneCount);
        const float step = (hitX - rollMin.x - 14.0f) / columns;
        for (int i = 0; i < remainingCount; ++i) {
            const int midi = remaining[i];
            const ImVec2 min(rollMin.x + 8.0f + (i / laneCount) * step + shake,
                rollMin.y + headerHeight + (i % laneCount) * lanePitch);
            const ImVec2 max(min.x + step - 5.0f, min.y + cardHeight);
            DrawPianoCueCard(draw, min, max, PianoCueLabel(midi, 0, true), PianoKeyAccent(midi), true);
        }
    }
    for (int lane = 0; lane < laneCount; ++lane) {
        const float y = rollMin.y + headerHeight + (lane + 1) * lanePitch - 3.0f;
        draw->AddLine(ImVec2(practicing ? previewStart : rollMin.x + 1, y),
            ImVec2(rollMax.x - 1, y), IM_COL32(53,66,86,100), 1.0f);
    }
    for (size_t i = 0; i < rollCount; ++i) {
        const auto& cue = rollNotes[i];
        const double timeToHit = (static_cast<double>(cue.at) - rollPosition) / 1000.0;
        const float onsetX = previewStart + static_cast<float>(timeToHit) * pixelsPerSecond;
        const float finishX = onsetX + std::max(45.0f, cue.duration / 1000.0f * pixelsPerSecond);
        const float x = std::max(rollMin.x + 1.0f, onsetX);
        const float noteEndX = std::min(rollMax.x - 1.0f, finishX);
        if (noteEndX <= x || onsetX >= rollMax.x) continue;
        int lane = 0;
        while (lane < laneCount && x < laneEnd[lane] + 5.0f) ++lane;
        if (lane == laneCount) continue;
        laneEnd[lane] = noteEndX;
        const float y = rollMin.y + headerHeight + lane * lanePitch;
        DrawPianoCueCard(draw, ImVec2(x, y), ImVec2(noteEndX, y + cardHeight),
            PianoCueLabel(cue.midi, cue.sourceScan, false), PianoKeyAccent(cue.midi), false);
    }
    draw->AddLine(ImVec2(hitX, rollMin.y + 2), ImVec2(hitX, rollMax.y - 2), IM_COL32(255,54,67,255), 3.0f);
    if (!practicing)
        draw->AddText(g_FontKeySub, 9.0f, ImVec2(hitX + 4, rollMin.y + 1), IM_COL32(255,105,112,255), "ĐÁNH");
    if (missed)
        draw->AddText(g_FontKeySub, 13.0f, ImVec2(rollMax.x - 105, rollMin.y + 4), IM_COL32(255,95,105,255), "Sai phím!");
    for (int pass = 0; pass < 2; ++pass) {
        for (int note = first; note <= last; ++note) {
            const bool black = PianoBlackKey(note);
            if (black != (pass == 1)) continue;
            const bool left = g_PianoSampleDown[0][note] || g_PianoPlaybackDown[0][note];
            const bool right = g_PianoSampleDown[1][note] || g_PianoPlaybackDown[1][note];
            ImU32 fill = left ? IM_COL32(115,213,255,255) : right ? IM_COL32(190,157,255,255)
                : black ? IM_COL32(28,34,48,255) : IM_COL32(231,236,243,255);
            ImU32 outline = IM_COL32(70, 81, 100, 200);
            if (g_KeyboardTheme == KeyboardTheme::Simple) {
                fill = left ? IM_COL32(169, 194, 216, 255) : right ? IM_COL32(204, 191, 207, 255)
                    : black ? IM_COL32(38, 40, 45, 255) : IM_COL32(232, 234, 236, 255);
                outline = IM_COL32(72, 75, 82, 200);
            } else if (g_KeyboardTheme == KeyboardTheme::Colorful) {
                const ImU32 tint = PianoPitchColor(note);
                const ImU32 base = black ? IM_COL32(28, 26, 45, 255) : IM_COL32(243, 244, 249, 255);
                fill = left || right ? tint : PianoMixColor(base, tint, black ? .18f : .23f);
                outline = PianoMixColor(IM_COL32(54, 51, 72, 255), tint, .35f);
            }
            const auto& min = minPos[note];
            const auto& max = maxPos[note];
            const bool expected = g_PianoPracticeMode && g_PianoPracticeExpected[note]
                && !g_PianoPracticePressed[note];
            draw->AddRectFilled(min, max, fill, 3);
            draw->AddRect(min, max, expected ? IM_COL32(255, 160, 90, 255) : outline, 3, 0, expected ? 2.0f : 1.0f);
            if (whiteWidth >= 14 || note % 12 == 0 || left || right || expected) {
                draw->PushClipRect(min, max, true);
                DrawPianoCaption(draw, ImVec2((min.x + max.x) * .5f, max.y - 13), note,
                    std::clamp(whiteWidth * .48f, 8.0f, 13.0f), black && !left && !right ? IM_COL32(220,231,245,255) : IM_COL32(24,39,61,255));
                draw->PopClipRect();
            }
        }
    }
}

