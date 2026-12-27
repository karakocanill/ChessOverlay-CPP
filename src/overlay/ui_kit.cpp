#include "overlay/ui_kit.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace ui {
namespace {

float g_scale = 1.0f;
ImFont* g_text = nullptr;
ImFont* g_semi = nullptr;
ImFont* g_display = nullptr;

ImFont* loadFirst(std::initializer_list<const char*> paths, float size) {
    for (const char* p : paths) {
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) continue;
        if (ImFont* f = ImGui::GetIO().Fonts->AddFontFromFileTTF(p, size)) return f;
    }
    return nullptr;
}

ImU32 mix(ImU32 a, ImU32 b, float t) {
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a);
    ImVec4 y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(
        x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t));
}

const char* labelEnd(const char* s) {
    const char* e = std::strstr(s, "##");
    return e ? e : s + std::strlen(s);
}

float fullWidth(float w) {
    return w > 0.0f ? px(w) : ImGui::GetContentRegionAvail().x;
}

} // namespace

float px(float v) { return v * g_scale; }
ImFont* fontText() { return g_text; }
ImFont* fontSemi() { return g_semi; }
ImFont* fontDisplay() { return g_display; }

void loadTheme(float dpiScale) {
    g_scale = dpiScale;

    g_text = loadFirst({"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf"}, px(16.0f));
    if (!g_text) g_text = ImGui::GetIO().Fonts->AddFontDefault();
    g_semi = loadFirst({"C:\\Windows\\Fonts\\seguisb.ttf", "C:\\Windows\\Fonts\\segoeuib.ttf"}, px(16.0f));
    if (!g_semi) g_semi = g_text;
    g_display = loadFirst({"C:\\Windows\\Fonts\\bahnschrift.ttf"}, px(26.0f));
    if (!g_display) g_display = g_semi;

    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.FontSizeBase = px(16.0f);
    st.WindowRounding = px(14.0f);
    st.ChildRounding = px(10.0f);
    st.FrameRounding = px(7.0f);
    st.PopupRounding = px(8.0f);
    st.ScrollbarRounding = px(4.0f);
    st.ScrollbarSize = px(9.0f);
    st.GrabRounding = px(7.0f);
    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 0.0f;
    st.FrameBorderSize = 0.0f;
    st.PopupBorderSize = 1.0f;
    st.WindowPadding = ImVec2(px(16.0f), px(14.0f));
    st.FramePadding = ImVec2(px(12.0f), px(8.0f));
    st.ItemSpacing = ImVec2(px(8.0f), px(8.0f));
    st.ItemInnerSpacing = ImVec2(px(6.0f), px(6.0f));

    auto set = [&](ImGuiCol idx, ImU32 c) { st.Colors[idx] = ImGui::ColorConvertU32ToFloat4(c); };
    set(ImGuiCol_WindowBg, kFelt);
    set(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    set(ImGuiCol_PopupBg, IM_COL32(9, 16, 13, 250));
    set(ImGuiCol_Border, kLine);
    set(ImGuiCol_Text, kText);
    set(ImGuiCol_TextDisabled, kMuted);
    set(ImGuiCol_TextSelectedBg, IM_COL32(222, 172, 95, 90));
    set(ImGuiCol_InputTextCursor, kIvory);
    set(ImGuiCol_FrameBg, kFeltDeep);
    set(ImGuiCol_FrameBgHovered, kFeltDeep);
    set(ImGuiCol_FrameBgActive, kFeltDeep);
    set(ImGuiCol_Button, kControl);
    set(ImGuiCol_ButtonHovered, kControlHot);
    set(ImGuiCol_ButtonActive, kFeltSquare);
    set(ImGuiCol_Header, kControl);
    set(ImGuiCol_HeaderHovered, kControlHot);
    set(ImGuiCol_HeaderActive, kControlHot);
    set(ImGuiCol_ScrollbarBg, IM_COL32(0, 0, 0, 0));
    set(ImGuiCol_ScrollbarGrab, kControl);
    set(ImGuiCol_ScrollbarGrabHovered, kControlHot);
    set(ImGuiCol_ScrollbarGrabActive, kMuted);
    set(ImGuiCol_Separator, kLine);
}

ImU32 col(ImU32 c, float alpha) {
    return ImGui::GetColorU32(c, alpha);
}

float anim(const char* key, float target, float speed) {
    float* v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(key), target);
    *v += (target - *v) * std::min(1.0f, ImGui::GetIO().DeltaTime * speed);
    if (std::abs(target - *v) < 0.002f) *v = target;
    return *v;
}

// ---------------------------------------------------------------- text

ImVec2 measure(ImFont* f, float size, const char* s) {
    return f->CalcTextSizeA(px(size), FLT_MAX, 0.0f, s, labelEnd(s));
}

void drawText(ImDrawList* dl, ImFont* f, float size, ImVec2 pos, ImU32 c, const char* s) {
    dl->AddText(f, px(size), ImVec2(std::floor(pos.x), std::floor(pos.y)), col(c), s, labelEnd(s));
}

void drawTextRight(ImDrawList* dl, ImFont* f, float size, ImVec2 topRight, ImU32 c, const char* s) {
    drawText(dl, f, size, ImVec2(topRight.x - measure(f, size, s).x, topRight.y), c, s);
}

void drawTextFit(ImDrawList* dl, ImFont* f, float size, ImVec2 pos, float maxW, ImU32 c, const std::string& s) {
    if (maxW <= 0.0f) return;
    if (measure(f, size, s.c_str()).x <= maxW) {
        drawText(dl, f, size, pos, c, s.c_str());
        return;
    }
    static const char* kDots = "…";
    float room = maxW - measure(f, size, kDots).x;
    const char* end = s.c_str();
    f->CalcTextSizeA(px(size), room, 0.0f, s.c_str(), nullptr, &end);
    std::string cut(s.c_str(), end);
    while (!cut.empty() && cut.back() == ' ') cut.pop_back();
    drawText(dl, f, size, pos, c, (cut + kDots).c_str());
}

float drawMove(ImDrawList* dl, float size, ImVec2 pos, ImU32 c, const std::string& uci) {
    if (uci.size() < 4) return 0.0f;
    std::string from = uci.substr(0, 2);
    std::string to = uci.substr(2, 2);
    if (uci.size() > 4) to += std::string("=") + static_cast<char>(std::toupper(static_cast<unsigned char>(uci[4])));
    ImVec2 fs = measure(g_display, size, from.c_str());
    drawText(dl, g_display, size, pos, c, from.c_str());

    float pad = px(size) * 0.28f;
    float arrowW = px(size) * 0.62f;
    float x0 = pos.x + fs.x + pad;
    float x1 = x0 + arrowW;
    float y = std::floor(pos.y + fs.y * 0.54f);
    float th = std::max(1.5f, px(size) * 0.055f);
    float h = px(size) * 0.17f;
    ImU32 ac = col(c, 0.62f);
    dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), ac, th);
    ImVec2 head[3] = {ImVec2(x1 - h, y - h), ImVec2(x1, y), ImVec2(x1 - h, y + h)};
    dl->AddPolyline(head, 3, ac, th);

    float x2 = x1 + pad;
    drawText(dl, g_display, size, ImVec2(x2, pos.y), c, to.c_str());
    return x2 + measure(g_display, size, to.c_str()).x - pos.x;
}

void label(ImFont* f, float size, ImU32 c, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    ImGui::PushFont(f, px(size));
    ImGui::TextColoredV(ImGui::ColorConvertU32ToFloat4(c), fmt, args);
    ImGui::PopFont();
    va_end(args);
}

void heading(const char* s) {
    label(g_semi, 17.0f, kText, "%s", s);
}

void hint(const char* s) { note(kMuted, s); }

void note(ImU32 c, const char* s) {
    ImGui::PushFont(g_text, px(15.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(s);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void gap(float h) {
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(h) - ImGui::GetStyle().ItemSpacing.y);
}

void labelValue(const char* name, const char* value, ImU32 valueCol) {
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    drawText(dl, g_text, 15.0f, p, kMuted, name);
    float used = measure(g_text, 15.0f, name).x + px(12.0f);
    float vw = std::min(measure(g_semi, 15.0f, value).x, w - used);
    drawTextFit(dl, g_semi, 15.0f, ImVec2(p.x + w - vw, p.y), w - used + 1.0f, valueCol, value);
    ImGui::Dummy(ImVec2(w, px(20.0f)));
}

// ---------------------------------------------------------------- containers

bool beginCard(const char* id, float w, float h) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
    ImGuiChildFlags flags = ImGuiChildFlags_AlwaysUseWindowPadding;
    if (h <= 0.0f) flags |= ImGuiChildFlags_AutoResizeY;
    bool open = ImGui::BeginChild(id, ImVec2(px(w), px(h)), flags);
    ImGui::PopStyleColor();
    return open;
}

void endCard() { ImGui::EndChild(); }

// ---------------------------------------------------------------- controls

void keycap(ImDrawList* dl, ImVec2 rc, const char* key, ImU32 ink) {
    ImVec2 ts = measure(g_text, 12.5f, key);
    float w = ts.x + px(10.0f);
    float h = px(20.0f);
    ImVec2 a(rc.x - w, rc.y - h * 0.5f);
    ImVec2 b(rc.x, rc.y + h * 0.5f);
    dl->AddRect(a, b, col(ink, 0.32f), px(4.0f), 1.0f);
    drawText(dl, g_text, 12.5f, ImVec2(a.x + px(5.0f), rc.y - ts.y * 0.5f), ink, key);
}

bool button(const char* lbl, Btn kind, float w, const char* key, float h) {
    ImVec2 ts = measure(g_semi, 15.0f, lbl);
    float keyW = key && *key ? measure(g_text, 12.5f, key).x + px(18.0f) : 0.0f;
    ImVec2 size(w > 0.0f ? px(w) : ts.x + keyW + px(30.0f), px(h));
    bool pressed = ImGui::InvisibleButton(lbl, size);
    bool hot = ImGui::IsItemHovered();
    bool held = ImGui::IsItemActive();
    ImGui::PushID(lbl);
    float t = anim("h", hot ? 1.0f : 0.0f);
    ImGui::PopID();

    ImVec2 a = ImGui::GetItemRectMin();
    ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bg = kControl, bgHot = kControlHot, fg = kText;
    switch (kind) {
        case Btn::Primary: bg = kIvory; bgHot = kIvoryHot; fg = kInk; break;
        case Btn::Quiet:   bg = IM_COL32(40, 71, 59, 0); bgHot = kControl; fg = mix(kMuted, kText, t); break;
        case Btn::Danger:  bg = IM_COL32(244, 125, 110, 24); bgHot = IM_COL32(244, 125, 110, 56); fg = kBad; break;
        case Btn::Normal:  break;
    }
    dl->AddRectFilled(a, b, col(mix(bg, bgHot, t), held ? 0.82f : 1.0f), px(7.0f));

    float cy = (a.y + b.y) * 0.5f;
    if (key) {
        drawText(dl, g_semi, 15.0f, ImVec2(a.x + px(13.0f), cy - ts.y * 0.5f), fg, lbl);
        if (*key) keycap(dl, ImVec2(b.x - px(9.0f), cy), key, kind == Btn::Primary ? kInk : kMuted);
    } else {
        drawText(dl, g_semi, 15.0f, ImVec2((a.x + b.x - ts.x) * 0.5f, cy - ts.y * 0.5f), fg, lbl);
    }
    return pressed;
}

bool smallButton(const char* lbl, bool selected) {
    ImVec2 ts = measure(g_text, 14.5f, lbl);
    bool pressed = ImGui::InvisibleButton(lbl, ImVec2(ts.x + px(20.0f), px(28.0f)));
    bool hot = ImGui::IsItemHovered();
    ImVec2 a = ImGui::GetItemRectMin();
    ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, col(selected ? kIvory : hot ? kControlHot : kControl), px(6.0f));
    drawText(dl, g_text, 14.5f, ImVec2(a.x + px(10.0f), (a.y + b.y - ts.y) * 0.5f), selected ? kInk : kText, lbl);
    return pressed;
}

void alignSmall() {
    float pad = std::max(0.0f, (px(28.0f) - ImGui::GetFontSize()) * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, pad));
    ImGui::AlignTextToFramePadding();
    ImGui::PopStyleVar();
}

bool iconButton(const char* id, Icon icon, const char* tip, float size) {
    bool pressed = ImGui::InvisibleButton(id, ImVec2(px(size), px(size)));
    bool hot = ImGui::IsItemHovered();
    if (tip) ImGui::SetItemTooltip("%s", tip);
    ImVec2 a = ImGui::GetItemRectMin();
    ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hot && icon != Icon::Play && icon != Icon::Pause) dl->AddRectFilled(a, b, col(kControl), px(7.0f));

    ImVec2 c(std::floor((a.x + b.x) * 0.5f), std::floor((a.y + b.y) * 0.5f));
    float r = px(size) * 0.16f;
    float th = px(1.7f);
    ImU32 ink = col(hot ? kIvory : kMuted);
    auto tri = [&](float cx, float dir) {
        ImVec2 p0(cx - dir * r * 0.7f, c.y - r);
        ImVec2 p1(cx + dir * r * 0.8f, c.y);
        ImVec2 p2(cx - dir * r * 0.7f, c.y + r);
        if (dir > 0) dl->AddTriangleFilled(p0, p1, p2, ink); else dl->AddTriangleFilled(p2, p1, p0, ink);
    };
    auto bar = [&](float cx) { dl->AddRectFilled(ImVec2(cx - th * 0.5f, c.y - r), ImVec2(cx + th * 0.5f, c.y + r), ink); };
    switch (icon) {
        case Icon::Close:
            dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ink, th);
            dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), ink, th);
            break;
        case Icon::Compact:
        case Icon::Expand: {
            float e = r * 1.25f;
            dl->AddRect(ImVec2(c.x - e, c.y - e), ImVec2(c.x + e, c.y + e), ink, px(2.5f), th);
            if (icon == Icon::Compact) dl->AddRectFilled(ImVec2(c.x, c.y), ImVec2(c.x + e, c.y + e), ink, px(1.5f));
            else dl->AddRectFilled(ImVec2(c.x - e, c.y - e), ImVec2(c.x - e * 0.3f, c.y + e), ink, px(1.5f));
            break;
        }
        case Icon::First: bar(c.x - r); tri(c.x + r * 0.3f, -1.0f); break;
        case Icon::Prev:  tri(c.x, -1.0f); break;
        case Icon::Play:
        case Icon::Pause:
            // The one solid button of the strip
            dl->AddCircleFilled(c, px(size) * 0.46f, col(hot ? kIvoryHot : kIvory));
            ink = col(kInk);
            if (icon == Icon::Play) tri(c.x + px(1.0f), 1.0f);
            else { bar(c.x - r * 0.5f); bar(c.x + r * 0.5f); }
            break;
        case Icon::Next:  tri(c.x, 1.0f); break;
        case Icon::Last:  tri(c.x - r * 0.3f, 1.0f); bar(c.x + r); break;
        case Icon::Flip: {
            for (float d : {-1.0f, 1.0f}) {
                float x = c.x + d * r * 0.7f;
                dl->AddLine(ImVec2(x, c.y - r), ImVec2(x, c.y + r), ink, th);
                ImVec2 h[3] = {ImVec2(x - r * 0.5f, c.y + d * r * 0.4f), ImVec2(x, c.y + d * r), ImVec2(x + r * 0.5f, c.y + d * r * 0.4f)};
                dl->AddPolyline(h, 3, ink, th);
            }
            break;
        }
    }
    return pressed;
}

bool segmented(const char* id, const char* const* items, int count, int* index, float w) {
    float total = fullWidth(w);
    float h = px(38.0f);
    float inset = px(3.0f);
    float cell = (total - inset * 2.0f) / count;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool changed = false;

    ImGui::PushID(id);
    float at = anim("pos", static_cast<float>(*index), 18.0f);
    dl->AddRectFilled(p, ImVec2(p.x + total, p.y + h), col(kFeltDeep), px(8.0f));
    dl->AddRectFilled(ImVec2(p.x + inset + at * cell, p.y + inset),
                      ImVec2(p.x + inset + (at + 1.0f) * cell, p.y + h - inset), col(kIvory), px(6.0f));
    for (int i = 0; i < count; ++i) {
        ImVec2 a(p.x + inset + i * cell, p.y);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("seg", ImVec2(cell, h)) && *index != i) {
            *index = i;
            changed = true;
        }
        bool hot = ImGui::IsItemHovered();
        ImGui::PopID();
        float on = std::clamp(1.0f - std::abs(at - i), 0.0f, 1.0f);
        ImVec2 ts = measure(g_semi, 15.0f, items[i]);
        drawText(dl, g_semi, 15.0f, ImVec2(a.x + (cell - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f),
                 mix(hot ? kText : kMuted, kInk, on), items[i]);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(total, h));
    return changed;
}

bool toggleRow(const char* id, const char* title, const char* desc, bool* v, const char* key, bool divider) {
    float w = ImGui::GetContentRegionAvail().x;
    float swW = px(42.0f), swH = px(24.0f);
    float textW = w - swW - px(20.0f);
    ImVec2 ds(0.0f, 0.0f);
    if (desc) ds = g_text->CalcTextSizeA(px(14.5f), FLT_MAX, textW, desc);
    float h = px(desc ? 12.0f : 10.0f) * 2.0f + px(21.0f) + (desc ? ds.y + px(1.0f) : 0.0f);

    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (pressed) *v = !*v;
    bool hot = ImGui::IsItemHovered();
    ImGui::PushID(id);
    float t = anim("on", *v ? 1.0f : 0.0f);
    ImGui::PopID();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float y = p.y + px(desc ? 12.0f : 10.0f);
    drawText(dl, g_semi, 16.0f, ImVec2(p.x, y), hot ? kIvoryHot : kText, title);
    if (key) {
        float x = p.x + measure(g_semi, 16.0f, title).x + px(12.0f) + measure(g_text, 12.5f, key).x + px(10.0f);
        keycap(dl, ImVec2(x, y + px(11.0f)), key, kMuted);
    }
    if (desc) {
        dl->AddText(g_text, px(14.5f), ImVec2(p.x, y + px(22.0f)), col(kMuted), desc, nullptr, textW);
    }

    ImVec2 a(p.x + w - swW, p.y + (h - swH) * 0.5f);
    ImVec2 b(a.x + swW, a.y + swH);
    dl->AddRectFilled(a, b, col(mix(hot ? kControlHot : kControl, kGood, t)), swH * 0.5f);
    dl->AddCircleFilled(ImVec2(a.x + swH * 0.5f + t * (swW - swH), a.y + swH * 0.5f), swH * 0.36f, col(mix(kMuted, kInk, t)));
    if (divider) dl->AddLine(ImVec2(p.x, p.y + h + px(3.5f)), ImVec2(p.x + w, p.y + h + px(3.5f)), col(kLine));
    return pressed;
}

bool slider(const char* id, float* v, float lo, float hi, float w) {
    float total = fullWidth(w);
    float h = px(28.0f);
    float r = px(9.0f);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(total, h));
    bool active = ImGui::IsItemActive();
    bool hot = active || ImGui::IsItemHovered();
    bool changed = false;
    if (active) {
        float f = std::clamp((ImGui::GetIO().MousePos.x - p.x - r) / (total - r * 2.0f), 0.0f, 1.0f);
        float nv = lo + f * (hi - lo);
        if (nv != *v) {
            *v = nv;
            changed = true;
        }
    }
    float f = std::clamp((*v - lo) / (hi - lo), 0.0f, 1.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cy = p.y + h * 0.5f;
    float x = p.x + r + f * (total - r * 2.0f);
    float t = px(2.5f);
    dl->AddRectFilled(ImVec2(p.x, cy - t), ImVec2(p.x + total, cy + t), col(kFeltDeep), t);
    dl->AddRectFilled(ImVec2(p.x, cy - t), ImVec2(x, cy + t), col(kBoxwood), t);
    dl->AddCircleFilled(ImVec2(x, cy), hot ? r * 1.12f : r, col(hot ? kIvoryHot : kIvory));
    return changed;
}

bool input(const char* id, const char* hintText, char* buf, size_t len, float w) {
    ImGui::SetNextItemWidth(px(w));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
        ImVec2(px(12.0f), std::floor((px(36.0f) - ImGui::GetFontSize()) * 0.5f)));
    bool enter = ImGui::InputTextWithHint(id, hintText, buf, len, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopStyleVar();
    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
        col(ImGui::IsItemActive() ? kBoxwood : kLine), px(7.0f), 1.0f);
    return enter;
}

void progress(float frac, const char* text, float w) {
    float total = fullWidth(w);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    drawTextFit(dl, g_text, 14.5f, p, total - px(52.0f), kMuted, text);
    char pct[16];
    std::snprintf(pct, sizeof(pct), "%%%d", static_cast<int>(std::lround(std::clamp(frac, 0.0f, 1.0f) * 100.0f)));
    drawTextRight(dl, g_display, 14.5f, ImVec2(p.x + total, p.y), kText, pct);
    float y = p.y + px(25.0f);
    dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + total, y + px(5.0f)), col(kFeltDeep), px(2.5f));
    float fill = std::max(px(5.0f), total * std::clamp(frac, 0.0f, 1.0f));
    dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + fill, y + px(5.0f)), col(kBoxwood), px(2.5f));
    ImGui::Dummy(ImVec2(total, px(32.0f)));
}

} // namespace ui
