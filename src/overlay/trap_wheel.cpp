#include "overlay/trap_wheel.h"
#include "overlay/hud_shared.h"
#include "overlay/ui_kit.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

namespace overlay {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kHalfPi = 0.5f * kPi;

ImU32 scaleAlpha(ImU32 c, float alpha) {
    const int a = static_cast<int>(std::clamp(((c >> 24) & 0xFF) * alpha, 0.0f, 255.0f));
    return (c & 0x00FFFFFFu) | (static_cast<ImU32>(a) << 24);
}

ImU32 mixColor(ImU32 a, ImU32 b, float t) {
    const ImVec4 ca = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 cb = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(
        ca.x + (cb.x - ca.x) * t,
        ca.y + (cb.y - ca.y) * t,
        ca.z + (cb.z - ca.z) * t,
        ca.w + (cb.w - ca.w) * t
    ));
}

// Wraps UTF-8 text into at most `maxLines` lines so every line fits within `maxW` pixels.
std::vector<std::string> wrapLines(ImFont* font, float fontPx, const std::string& text, float maxW, int maxLines) {
    std::vector<std::string> lines;
    if (text.empty() || maxW <= 4.0f || maxLines <= 0) return lines;

    auto widthOf = [&](const std::string& s) -> float {
        return font->CalcTextSizeA(fontPx, FLT_MAX, 0.0f, s.c_str()).x;
    };

    auto fitWithEllipsis = [&](const std::string& s) -> std::string {
        if (widthOf(s) <= maxW) return s;
        const std::string dots = "…";
        const float room = maxW - widthOf(dots);
        if (room <= 2.0f) return dots;
        const char* end = s.c_str();
        font->CalcTextSizeA(fontPx, room, 0.0f, s.c_str(), nullptr, &end);
        std::string cut(s.c_str(), end);
        while (!cut.empty() && cut.back() == ' ') cut.pop_back();
        return cut + dots;
    };

    // Split on spaces
    std::vector<std::string> words;
    size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && text[pos] == ' ') ++pos;
        if (pos >= text.size()) break;
        size_t end = text.find(' ', pos);
        if (end == std::string::npos) end = text.size();
        words.push_back(text.substr(pos, end - pos));
        pos = end;
    }
    if (words.empty()) return lines;

    std::string cur;
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string candidate = cur.empty() ? words[i] : (cur + " " + words[i]);
        if (widthOf(candidate) <= maxW) {
            cur = candidate;
            continue;
        }
        if (static_cast<int>(lines.size()) + 1 >= maxLines) {
            // Last allowed line: append remaining words and clip cleanly with ellipsis
            std::string rest = candidate;
            for (size_t j = i + 1; j < words.size(); ++j) {
                rest += " " + words[j];
            }
            lines.push_back(fitWithEllipsis(rest));
            cur.clear();
            break;
        }
        if (!cur.empty()) {
            lines.push_back(cur);
            cur = words[i];
            if (widthOf(cur) > maxW) {
                cur = fitWithEllipsis(cur);
            }
        } else {
            lines.push_back(fitWithEllipsis(words[i]));
        }
    }
    if (!cur.empty() && static_cast<int>(lines.size()) < maxLines) {
        lines.push_back(fitWithEllipsis(cur));
    }
    return lines;
}

void drawRingSector(ImDrawList* dl, ImVec2 center, float rIn, float rOut, float a0, float a1,
                    ImU32 fillCol, ImU32 borderCol, float borderThickness, int segments = 24) {
    if (rOut <= rIn || a1 <= a0) return;
    std::vector<ImVec2> outerPts;
    std::vector<ImVec2> innerPts;
    outerPts.reserve(static_cast<size_t>(segments) + 1);
    innerPts.reserve(static_cast<size_t>(segments) + 1);

    for (int i = 0; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        const float a = a0 + (a1 - a0) * t;
        const float cs = std::cos(a);
        const float sn = std::sin(a);
        outerPts.emplace_back(center.x + cs * rOut, center.y + sn * rOut);
        innerPts.emplace_back(center.x + cs * rIn, center.y + sn * rIn);
    }

    // Smoothed edges between neighbouring quads would show as thin rays; the border smooths the outline instead.
    const ImDrawListFlags oldFlags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (int i = 0; i < segments; ++i) {
        dl->AddQuadFilled(innerPts[i], outerPts[i], outerPts[i + 1], innerPts[i + 1], fillCol);
    }
    dl->Flags = oldFlags;

    if ((borderCol >> 24) > 0 && borderThickness > 0.0f) {
        dl->AddPolyline(outerPts.data(), static_cast<int>(outerPts.size()), borderCol, 0, borderThickness);
        dl->AddPolyline(innerPts.data(), static_cast<int>(innerPts.size()), borderCol, 0, borderThickness * 0.8f);
        dl->AddLine(innerPts.front(), outerPts.front(), borderCol, borderThickness * 0.8f);
        dl->AddLine(innerPts.back(), outerPts.back(), borderCol, borderThickness * 0.8f);
    }
}

void drawCenteredLines(ImDrawList* dl, ImFont* font, float fontPx, const std::vector<std::string>& lines,
                       float centerX, float startY, float lineGap, ImU32 col) {
    float y = startY;
    const float lineH = fontPx * 1.15f;
    for (const auto& line : lines) {
        const ImVec2 sz = font->CalcTextSizeA(fontPx, FLT_MAX, 0.0f, line.c_str());
        dl->AddText(font, fontPx, ImVec2(std::floor(centerX - sz.x * 0.5f), std::floor(y)), col, line.c_str());
        y += lineH + lineGap;
    }
}

} // namespace

int pickSlice(float dx, float dy, int count, float deadZone) {
    if (count <= 0) return -1;
    const float r2 = dx * dx + dy * dy;
    if (r2 <= deadZone * deadZone) return -1;

    // Clockwise angle from top (-Y axis): 0 at top, +pi/2 at right, pi at bottom, -pi/2 at left.
    float angle = std::atan2(dx, -dy);
    if (angle < 0.0f) angle += kTwoPi;

    const float span = kTwoPi / static_cast<float>(count);
    float shifted = angle + span * 0.5f;
    if (shifted >= kTwoPi) shifted -= kTwoPi;

    int idx = static_cast<int>(std::floor(shifted / span)) % count;
    if (idx < 0) idx += count;
    return idx;
}

void drawWheelPreview(ImDrawList* dl, ImVec2 center, float radius, const std::vector<const trap::Trap*>& traps,
                      const std::string& selectedId, int hovered, const std::array<void*, 12>& pieceTextures) {
    const int count = static_cast<int>(traps.size());
    if (count <= 0) return;
    const float inner = radius * 0.27f;
    const float span = kTwoPi / static_cast<float>(count);
    const float gap = ui::px(1.6f) / radius;
    for (int i = 0; i < count; ++i) {
        const trap::Trap* t = traps[static_cast<size_t>(i)];
        const bool on = selectedId == t->id;
        const float mid = -kHalfPi + span * static_cast<float>(i);
        const ImU32 fill = on ? ui::kIvory : i == hovered ? ui::kControl : (i % 2) ? ui::kFeltDeep : ui::kFeltSquare;
        drawRingSector(dl, center, inner, radius, mid - span * 0.5f + gap, mid + span * 0.5f - gap,
                       ui::col(fill), ui::col(on ? ui::kIvoryHot : ui::kLine), ui::px(1.0f));

        const float r = radius * 0.67f;
        const ImVec2 c(center.x + std::cos(mid) * r, center.y + std::sin(mid) * r);
        const float textPx = ui::px(12.5f);
        const float icon = radius * 0.17f;
        const float maxW = std::min(2.0f * r * std::sin(std::min(span, kPi) * 0.5f) * 0.86f, radius * 0.62f);
        const auto lines = wrapLines(ui::fontSemi(), textPx, t->name, maxW, 2);
        const float textH = static_cast<float>(lines.size()) * textPx * 1.15f;
        const float top = c.y - (icon + textH) * 0.5f;
        const int tex = hud::pieceCharToTexIdx(t->icon);
        if (tex >= 0 && pieceTextures[tex]) {
            dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(pieceTextures[tex]))),
                         ImVec2(c.x - icon * 0.5f, top), ImVec2(c.x + icon * 0.5f, top + icon),
                         ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), ui::col(IM_COL32_WHITE));
        }
        drawCenteredLines(dl, ui::fontSemi(), textPx, lines, c.x, top + icon, 0.0f, ui::col(on ? ui::kInk : ui::kText));
    }
}

void TrapWheel::forceClose() {
    open_ = false;
}

TrapWheelOutput TrapWheel::updateAndDraw(
    bool triggerHeld,
    bool canOpen,
    const std::vector<const trap::Trap*>& traps,
    const trap::TrapSession& session,
    HWND overlayHwnd,
    float dpiScale,
    const std::array<void*, 12>& pieceTextures,
    const TrapWheelLook& look
) {
    TrapWheelOutput out;
    ImGuiIO& io = ImGui::GetIO();
    const float dt = std::clamp(io.DeltaTime, 0.001f, 0.1f);
    const ImVec2 disp = io.DisplaySize;
    const float outerR = std::min(290.0f * dpiScale * look.size, disp.y * 0.42f);
    const float deadZone = outerR * (96.0f / 290.0f);

    const int count = std::min(static_cast<int>(traps.size()), trap::kMaxWheelSlices);

    auto cursor = [&]() {
        POINT p{};
        if (!GetCursorPos(&p)) return io.MousePos;
        if (overlayHwnd) ScreenToClient(overlayHwnd, &p);
        return ImVec2(static_cast<float>(p.x), static_cast<float>(p.y));
    };
    // Slice under the live cursor. Read before a release is handled, so a fast flick counts too.
    auto pickUnderCursor = [&]() {
        const ImVec2 m = cursor();
        const float dx = m.x - openedAt_.x, dy = m.y - openedAt_.y;
        const float start = 8.0f * dpiScale;
        if (dx * dx + dy * dy >= start * start) moved_ = true;
        return moved_ ? pickSlice(m.x - center_.x, m.y - center_.y, count, deadZone) : -1;
    };

    // Handle open / close transitions
    if (!open_) {
        if (triggerHeld && canOpen && count > 0) {
            open_ = true;
            moved_ = false;
            lastHovered_ = -1;
            hoverAnim_.fill(0.0f);
            openedAt_ = cursor();
            // Around the cursor, but always whole on the screen
            const float room = outerR + 14.0f * dpiScale;
            auto fit = [room](float v, float size) {
                return size <= room * 2.0f ? size * 0.5f : std::clamp(v, room, size - room);
            };
            center_ = ImVec2(fit(openedAt_.x, disp.x), fit(openedAt_.y, disp.y));
        }
    } else {
        const bool escDown = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        const bool rmbDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (!canOpen || escDown || rmbDown) {
            open_ = false;
            out.cancelled = true;
            swallowRight_ = rmbDown;
        } else if (!triggerHeld) {
            // Released: commit hovered slice if reachable or active
            lastHovered_ = pickUnderCursor();
            if (lastHovered_ >= 0 && lastHovered_ < count) {
                const trap::Trap* chosen = traps[static_cast<size_t>(lastHovered_)];
                if (session.activeId() == chosen->id || session.isReachable(chosen->id)) {
                    out.committed = true;
                    out.selectedId = chosen->id;
                }
            }
            open_ = false;
        }
    }
    const ImVec2 center = center_;

    // Animate open (0.14 s) and close (0.10 s) to exact endpoints 1.0f / 0.0f
    if (open_) {
        anim_ = std::min(1.0f, anim_ + dt / 0.14f);
    } else {
        anim_ = std::max(0.0f, anim_ - dt / 0.10f);
    }

    if (swallowRight_ && !(GetAsyncKeyState(VK_RBUTTON) & 0x8000)) swallowRight_ = false;
    out.open = open_ || swallowRight_;
    out.visible = open_ || anim_ > 0.0f;
    if (!out.visible) {
        hoverAnim_.fill(0.0f);
        lastHovered_ = -1;
        return out;
    }

    if (count <= 0) return out;

    // Pick hovered slice using live cursor position while open
    if (open_) {
        lastHovered_ = pickUnderCursor();
    }

    for (int i = 0; i < count; ++i) {
        const float target = (open_ && i == lastHovered_) ? 1.0f : 0.0f;
        if (hoverAnim_[i] < target) {
            hoverAnim_[i] = std::min(target, hoverAnim_[i] + dt / 0.09f);
        } else if (hoverAnim_[i] > target) {
            hoverAnim_[i] = std::max(target, hoverAnim_[i] - dt / 0.09f);
        }
    }

    // Eased scale (0.94 -> 1.00) and fade
    const float ease = 1.0f - (1.0f - anim_) * (1.0f - anim_);
    const float scale = 0.94f + 0.06f * ease;
    const float alpha = anim_;

    const float rOut = outerR * scale;
    const float rIn = deadZone * scale;
    const float ringIn = rIn + 4.0f * dpiScale;
    const float span = kTwoPi / static_cast<float>(count);
    const float midR = (ringIn + rOut) * 0.5f;
    const float gapHalfRad = (3.5f * dpiScale) / std::max(midR, 1.0f);

    ImDrawList* dl = ImGui::GetForegroundDrawList();

    // Light screen dim
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), disp, IM_COL32(6, 12, 9, static_cast<int>(255.0f * look.dim * alpha)));

    // Soft wheel shadow
    for (int s = 1; s <= 6; ++s) {
        const float spread = static_cast<float>(s) * 4.5f * dpiScale;
        dl->AddCircleFilled(
            ImVec2(center.x, center.y + 4.0f * dpiScale),
            rOut + spread,
            IM_COL32(0, 0, 0, static_cast<int>(13.0f * alpha)),
            72
        );
    }

    ImFont* fSemi = ui::fontSemi() ? ui::fontSemi() : ImGui::GetFont();
    ImFont* fText = ui::fontText() ? ui::fontText() : ImGui::GetFont();
    const float namePx = std::clamp(outerR * 0.052f, 12.0f, 18.0f * dpiScale);
    const float tagPx = std::clamp(outerR * 0.043f, 10.5f, 15.0f * dpiScale);
    const float iconSz = std::clamp(outerR * 0.135f, 22.0f, 40.0f * dpiScale);

    // Draw each slice
    for (int i = 0; i < count; ++i) {
        const trap::Trap* t = traps[static_cast<size_t>(i)];
        const bool isActive = (session.activeId() == t->id);
        const bool reachable = isActive || session.isReachable(t->id);
        const float hv = hoverAnim_[i];

        const float midAngle = -kHalfPi + static_cast<float>(i) * span;
        const float a0 = midAngle - span * 0.5f + gapHalfRad;
        const float a1 = midAngle + span * 0.5f - gapHalfRad;
        const float sliceGrow = hv * (8.0f * dpiScale);
        const float sliceOut = rOut + sliceGrow;

        // Slice fill & border colours
        ImU32 baseFill = (i % 2 == 0) ? ui::kFeltSquare : ui::kFelt;
        if (!reachable) {
            baseFill = ui::kFeltDeep;
        }
        ImU32 hotFill = reachable ? ui::kIvory : ui::kControl;
        ImU32 fillCol = scaleAlpha(mixColor(baseFill, hotFill, hv), reachable ? (0.96f * alpha) : (0.72f * alpha));

        ImU32 borderCol = scaleAlpha(ui::kLine, alpha);
        float borderW = 1.2f * dpiScale;
        if (isActive) {
            borderCol = scaleAlpha(ui::kBoxwood, alpha);
            borderW = 2.8f * dpiScale;
        } else if (reachable && hv > 0.3f) {
            borderCol = scaleAlpha(ui::kIvoryHot, alpha * hv);
            borderW = 1.8f * dpiScale;
        }

        drawRingSector(dl, center, ringIn, sliceOut, a0, a1, fillCol, borderCol, borderW);

        // Slice content centre
        const float contentR = (ringIn + sliceOut) * 0.50f;
        const ImVec2 sc(center.x + std::cos(midAngle) * contentR, center.y + std::sin(midAngle) * contentR);
        // Safe horizontal width strictly inside the wedge
        const float maxTextW = std::max(54.0f * dpiScale, (contentR - 18.0f * dpiScale) * (count > 6 ? 0.64f : 0.78f));

        const auto nameLines = wrapLines(fSemi, namePx, t->name, maxTextW, 2);
        const auto tagLines = look.tags ? wrapLines(fText, tagPx, t->tagline, maxTextW, 2) : decltype(nameLines){};

        const float nameH = static_cast<float>(nameLines.size()) * (namePx * 1.15f);
        const float tagH = static_cast<float>(tagLines.size()) * (tagPx * 1.15f);
        const float gap1 = 3.0f * dpiScale;
        const float gap2 = 2.0f * dpiScale;
        const float totalH = iconSz + gap1 + nameH + gap2 + tagH;

        float curY = sc.y - totalH * 0.5f;

        // Piece icon
        const ImVec2 iconPos(sc.x - iconSz * 0.5f, curY);
        const int texIdx = hud::pieceCharToTexIdx(t->icon);
        if (texIdx >= 0 && pieceTextures[texIdx] != nullptr) {
            const float iconAlpha = (reachable ? 1.0f : 0.38f) * alpha;
            ImTextureID tid = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(pieceTextures[texIdx]));
            const float pad = iconSz * 0.04f;
            dl->AddImage(
                ImTextureRef(tid),
                ImVec2(iconPos.x + pad, iconPos.y + pad),
                ImVec2(iconPos.x + iconSz - pad, iconPos.y + iconSz - pad),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                IM_COL32(255, 255, 255, static_cast<int>(255.0f * iconAlpha))
            );
        } else {
            hud::drawPieceSprite(dl, iconPos, iconSz, t->icon, pieceTextures);
        }
        curY += iconSz + gap1;

        const ImU32 nameBase = !reachable ? ui::kMuted : (isActive ? ui::kBoxwood : ui::kText);
        const ImU32 tagBase = !reachable ? ui::kMuted : ui::kMuted;
        const ImU32 nameCol = scaleAlpha(
            reachable ? mixColor(nameBase, ui::kInk, hv) : nameBase,
            (reachable ? 1.0f : 0.45f) * alpha
        );
        const ImU32 tagCol = scaleAlpha(
            reachable ? mixColor(tagBase, ui::kInk, hv * 0.85f) : tagBase,
            (reachable ? 0.90f : 0.38f) * alpha
        );

        drawCenteredLines(dl, fSemi, namePx, nameLines, sc.x, curY, 0.0f, nameCol);
        curY += nameH + gap2;
        drawCenteredLines(dl, fText, tagPx, tagLines, sc.x, curY, 0.0f, tagCol);
    }

    // Centre hub disc
    const float hubR = std::max(24.0f * dpiScale, rIn - 2.0f * dpiScale);
    dl->AddCircleFilled(center, hubR, scaleAlpha(ui::kFeltDeep, 0.97f * alpha), 56);
    const bool hoveredActive = (lastHovered_ >= 0 && lastHovered_ < count &&
                                session.activeId() == traps[static_cast<size_t>(lastHovered_)]->id);
    dl->AddCircle(center, hubR, scaleAlpha(hoveredActive ? ui::kBoxwood : ui::kLine, alpha), 56,
                  (hoveredActive ? 2.2f : 1.4f) * dpiScale);

    // Centre hub text
    const float hubTextW = std::max(64.0f * dpiScale, hubR * 1.62f);
    const float hubTitlePx = std::clamp(outerR * 0.054f, 12.5f, 17.5f * dpiScale);
    const float hubBodyPx = std::clamp(outerR * 0.043f, 10.5f, 14.5f * dpiScale);

    std::string hubTitle;
    std::string hubBody;
    ImU32 hubTitleCol = ui::kIvory;
    ImU32 hubBodyCol = ui::kMuted;

    if (lastHovered_ >= 0 && lastHovered_ < count) {
        const trap::Trap* ht = traps[static_cast<size_t>(lastHovered_)];
        const bool isActive = (session.activeId() == ht->id);
        std::string reason;
        const bool reachable = isActive || session.isReachable(ht->id, &reason);

        hubTitle = ht->name;
        if (isActive) {
            hubTitleCol = ui::kBoxwood;
            hubBody = "Bırakınca kapanır";
            hubBodyCol = ui::kIvory;
        } else if (!reachable) {
            hubTitleCol = ui::kMuted;
            hubBody = reason.empty() ? "Bu konumdan oynanamaz." : reason;
            hubBodyCol = ui::kBoxwood;
        } else {
            hubTitleCol = ui::kIvory;
            hubBody = ht->goal;
            hubBodyCol = ui::kMuted;
        }
    } else {
        hubTitle = "Tuzak seç";
        hubBody = "İptal için burada bırak";
    }

    const auto titleLines = wrapLines(fSemi, hubTitlePx, hubTitle, hubTextW, 2);
    const auto bodyLines = wrapLines(fText, hubBodyPx, hubBody, hubTextW, 3);
    const float tH = static_cast<float>(titleLines.size()) * (hubTitlePx * 1.15f);
    const float bH = static_cast<float>(bodyLines.size()) * (hubBodyPx * 1.15f);
    const float hubGap = 5.0f * dpiScale;
    const float hubTotalH = tH + (bodyLines.empty() ? 0.0f : (hubGap + bH));
    float hy = center.y - hubTotalH * 0.5f;

    drawCenteredLines(dl, fSemi, hubTitlePx, titleLines, center.x, hy, 0.0f, scaleAlpha(hubTitleCol, alpha));
    hy += tH + hubGap;
    drawCenteredLines(dl, fText, hubBodyPx, bodyLines, center.x, hy, 0.0f, scaleAlpha(hubBodyCol, alpha));

    return out;
}

} // namespace overlay
