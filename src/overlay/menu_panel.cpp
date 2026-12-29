// The F9 menu: a chess file as navigation (one square and piece per page) and eight pages.
#include "overlay/hud_renderer.h"
#include "overlay/hud_shared.h"
#include "overlay/ui_kit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace hud;
using ui::px;

namespace {

constexpr float kPanelW = 820.0f;
constexpr float kPanelH = 656.0f;
constexpr float kRailW = 92.0f;
constexpr float kHeaderH = 66.0f;
constexpr float kFooterH = 46.0f;
constexpr float kPad = 24.0f;
constexpr float kCompactW = 420.0f;

enum Page { kLive, kCoach, kEngine, kReview, kView, kVision, kFun, kProfiles };
constexpr int kPageCount = 8;

struct PageInfo {
    const char* rail;
    const char* title;
    int pieceIdx; // offset inside P N B R Q K
};

// Back rank order: rook, knight, bishop, queen, king, bishop, knight, rook
const PageInfo kPages[kPageCount] = {
    {"Oyun",     "Oyun",            3},
    {"Koç",      "Koç",             1},
    {"Motor",    "Motor",           2},
    {"Analiz",   "Maç analizi",     4},
    {"Görünüm",  "Görünüm",         5},
    {"Tarama",   "Tahta taraması",  2},
    {"Mola",     "Mola",            1},
    {"Profil",   "Profiller",       3},
};

const int kScopeCounts[5] = {10, 20, 50, 100, 0};

float contentW() { return ImGui::GetContentRegionAvail().x / px(1.0f); }

void image(ImDrawList* dl, void* tex, ImVec2 a, float size, ImU32 tint) {
    if (!tex) return;
    ImTextureID tid = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(tex));
    dl->AddImage(ImTextureRef(tid), a, ImVec2(a.x + size, a.y + size), ImVec2(0, 0), ImVec2(1, 1), ui::col(tint));
}

bool isPiece(char p) { return (p >= 'A' && p <= 'Z') || (p >= 'a' && p <= 'z'); }

char pieceOnFrom(const OverlayStatus& status, const std::string& uci) {
    int r = 0, c = 0;
    if (uci.size() < 4 || !uciToBoardRC(uci.substr(0, 2), r, c)) return 0;
    char p = status.detectedBoard[r][c];
    return isPiece(p) ? p : 0;
}

bool isMyTurn(const OverlayConfig& cfg, const OverlayStatus& status) {
    switch (cfg.myColor) {
        case 0:  return status.sideToMove == (cfg.flipped ? 'b' : 'w');
        case 1:  return status.sideToMove == 'w';
        case 2:  return status.sideToMove == 'b';
        default: return true;
    }
}

// Row of equally wide buttons
float share(int count) {
    float gap = ImGui::GetStyle().ItemSpacing.x;
    return (ImGui::GetContentRegionAvail().x - gap * (count - 1)) / count / px(1.0f);
}

bool eloSteppers(int* elo, int lo, int hi, bool withMax) {
    bool changed = false;
    static const struct { const char* name; int delta; } kSteps[4] = {{"−100", -100}, {"−50", -50}, {"+50", 50}, {"+100", 100}};
    float w = share(withMax ? 5 : 4);
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (ui::button(kSteps[i].name, ui::Btn::Normal, w)) {
            *elo = std::clamp(*elo + kSteps[i].delta, lo, hi);
            changed = true;
        }
    }
    if (withMax) {
        ImGui::SameLine();
        if (ui::button("Tam güç", ui::Btn::Normal, w)) { *elo = hi; changed = true; }
    }
    return changed;
}

bool eloSlider(const char* id, int* elo, int lo, int hi) {
    float v = static_cast<float>(*elo);
    if (!ui::slider(id, &v, static_cast<float>(lo), static_cast<float>(hi))) return false;
    int snapped = std::clamp(static_cast<int>(std::lround(v / 50.0f)) * 50, lo, hi);
    bool changed = snapped != *elo;
    *elo = snapped;
    return changed;
}

// Win / draw / loss as one bar, white's share on the left
void wdlBar(ImDrawList* dl, ImVec2 p, float w, float white, float draw) {
    float h = px(8.0f);
    float x1 = p.x + w * white;
    float x2 = p.x + w * (white + draw);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ui::col(ui::kFeltDeep), h * 0.5f);
    if (white + draw > 0.01f) dl->AddRectFilled(p, ImVec2(x2, p.y + h), ui::col(IM_COL32(104, 128, 116, 255)), h * 0.5f);
    if (white > 0.01f) dl->AddRectFilled(p, ImVec2(x1, p.y + h), ui::col(ui::kIvory), h * 0.5f);
}

} // namespace

// ================================================================ frame

void HudRenderer::drawControlPanel(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions,
                                   InteractiveRect& outPanelRect, float dt, const std::array<void*, 12>& pieceTextures) {
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const float margin = px(12.0f);
    ImVec2 size = compact_
        ? ImVec2(px(kCompactW), std::min(compactHeight_, disp.y - margin * 2.0f))
        : ImVec2(std::min(px(kPanelW), disp.x - margin * 2.0f), std::min(px(kPanelH), disp.y - margin * 2.0f));

    ImGui::SetNextWindowPos(ImVec2(px(24.0f), px(24.0f)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(panelAnim_, 0.05f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    bool open = ImGui::Begin("ChessOverlay##menu", nullptr, flags);
    ImGui::PopStyleVar();
    if (!open) {
        outPanelRect.active = false;
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    ImVec2 pos = ImGui::GetWindowPos();
    if (sizeChanged_) {
        // Keep the whole panel reachable after switching between compact and full size
        sizeChanged_ = false;
        pos.x = std::clamp(pos.x, margin, std::max(margin, disp.x - size.x - margin));
        pos.y = std::clamp(pos.y, margin, std::max(margin, disp.y - size.y - margin));
        ImGui::SetWindowPos(pos);
    }
    outPanelRect = {pos.x, pos.y, size.x, size.y, cfg.showPanel};

    // Soft shadow so the panel separates from the browser underneath
    ImDrawList* back = ImGui::GetBackgroundDrawList();
    for (int i = 1; i <= 9; ++i) {
        float g = px(2.2f) * i;
        back->AddRectFilled(ImVec2(pos.x - g, pos.y - g + px(6.0f)), ImVec2(pos.x + size.x + g, pos.y + size.y + g + px(6.0f)),
            ui::col(IM_COL32(0, 0, 0, 13)), px(14.0f) + g);
    }

    if (compact_) {
        drawHeader(cfg, status, size.x);
        ImGui::SetCursorPos(ImVec2(px(14.0f), px(52.0f)));
        ImGui::BeginChild("##compact", ImVec2(size.x - px(28.0f), 0.0f), ImGuiChildFlags_AutoResizeY);
        drawLiveHero(cfg, status, actions, pieceTextures);
        ImGui::EndChild();
        compactHeight_ = px(52.0f) + ImGui::GetItemRectSize().y + px(14.0f);
    } else {
        drawRail(pos, size.y, pieceTextures);
        float x = px(kRailW);
        float w = size.x - x;
        ImGui::SetCursorPos(ImVec2(x, 0.0f));
        drawHeader(cfg, status, w);

        ImGui::SetCursorPos(ImVec2(x, px(kHeaderH)));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(kPad), px(2.0f)));
        ImGui::PushID(page_); // separate scroll position per page
        ImGui::BeginChild("##page", ImVec2(w, size.y - px(kHeaderH + kFooterH)), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        switch (page_) {
            case kLive:     drawLivePage(cfg, status, actions, pieceTextures); break;
            case kCoach:    drawCoachPage(cfg, status, actions); break;
            case kEngine:   drawEnginePage(cfg, status, actions); break;
            case kReview:   drawReviewPage(status, actions, dt, pieceTextures); break;
            case kView:     drawViewPage(cfg, actions); break;
            case kVision:   drawVisionPage(cfg, status, pieceTextures); break;
            case kFun:
                actions.suppressEnterHotkey = true;
                funGames_.render(dt, px(1.0f), ImGui::GetContentRegionAvail().x + px(44.0f));
                break;
            case kProfiles: drawProfilesPage(cfg, status, actions); break;
        }
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        ImGui::EndChild();
        ImGui::PopID();

        drawFooter(cfg, status, actions, ImVec2(pos.x + x, pos.y + size.y - px(kFooterH)), ImVec2(w, px(kFooterH)));
    }

    ImGui::GetWindowDrawList()->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ui::col(ui::kLine), px(14.0f), 1.0f);
    ImGui::End();
    ImGui::PopStyleVar();
}

void HudRenderer::drawRail(ImVec2 pos, float height, const std::array<void*, 12>& pieceTextures) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = px(kRailW);
    float h = height / kPageCount;
    float round = px(14.0f);
    auto corners = [](float idx) {
        ImDrawFlags f = 0;
        if (idx < 0.5f) f |= ImDrawFlags_RoundCornersTopLeft;
        if (idx > kPageCount - 1.5f) f |= ImDrawFlags_RoundCornersBottomLeft;
        return f ? f : static_cast<ImDrawFlags>(ImDrawFlags_RoundCornersNone);
    };
    auto cell = [&](float idx, ImU32 c) {
        ImVec2 a(pos.x, std::floor(pos.y + idx * h));
        ImVec2 b(pos.x + w, std::floor(pos.y + (idx + 1.0f) * h));
        dl->AddRectFilled(a, b, ui::col(c), round, corners(idx));
    };
    for (int i = 0; i < kPageCount; ++i) cell(static_cast<float>(i), (i % 2) ? ui::kFeltSquare : ui::kFeltDeep);
    float at = ui::anim("rail", static_cast<float>(page_), 17.0f);
    cell(at, ui::kIvory);

    for (int i = 0; i < kPageCount; ++i) {
        ImVec2 a(pos.x, pos.y + i * h);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##nav", ImVec2(w, h))) page_ = i;
        bool hot = ImGui::IsItemHovered();
        float lift = ui::anim("lift", hot || page_ == i ? 1.0f : 0.0f);
        ImGui::PopID();

        // White pieces wait on the dark squares; on the ivory square the black piece takes over
        float on = std::clamp(1.0f - std::abs(at - i), 0.0f, 1.0f);
        float sz = px(38.0f + 4.0f * lift);
        ImVec2 ip(a.x + (w - sz) * 0.5f, a.y + h * 0.5f - px(12.0f) - sz * 0.5f);
        int whiteAlpha = static_cast<int>((150.0f + 90.0f * lift) * (1.0f - on));
        image(dl, pieceTextures[kPages[i].pieceIdx], ip, sz, IM_COL32(255, 255, 255, whiteAlpha));
        image(dl, pieceTextures[kPages[i].pieceIdx + 6], ip, sz, IM_COL32(255, 255, 255, static_cast<int>(255.0f * on)));

        ImFont* f = page_ == i ? ui::fontSemi() : ui::fontText();
        ImVec2 ts = ui::measure(f, 14.0f, kPages[i].rail);
        ui::drawText(dl, f, 14.0f, ImVec2(a.x + (w - ts.x) * 0.5f, a.y + h * 0.5f + px(12.0f)),
            on > 0.5f ? ui::kInk : hot ? ui::kText : ui::kMuted, kPages[i].rail);
    }
}

void HudRenderer::drawHeader(OverlayConfig& cfg, const OverlayStatus& status, float width) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float h = px(compact_ ? 52.0f : kHeaderH);
    float cy = p.y + h * 0.5f;
    float padL = px(compact_ ? 16.0f : kPad);

    const char* state = "Tahta aranıyor";
    ImU32 dot = ui::kBoxwood;
    if (status.boardLocked && status.boardVisible) { state = "Tahta bulundu"; dot = ui::kGood; }
    else if (status.boardLocked) state = "Tahta görünmüyor";

    float x = p.x + padL;
    if (!compact_) {
        const char* title = kPages[page_].title;
        ImVec2 ts = ui::measure(ui::fontDisplay(), 26.0f, title);
        ui::drawText(dl, ui::fontDisplay(), 26.0f, ImVec2(x, cy - ts.y * 0.5f), ui::kIvory, title);
    } else {
        dl->AddCircleFilled(ImVec2(x + px(4.0f), cy), px(4.0f), ui::col(dot));
        ImVec2 ts = ui::measure(ui::fontText(), 15.0f, state);
        ui::drawText(dl, ui::fontText(), 15.0f, ImVec2(x + px(16.0f), cy - ts.y * 0.5f), ui::kMuted, state);
    }

    float btn = px(34.0f);
    float bx = p.x + width - px(compact_ ? 12.0f : 18.0f) - btn;
    if (!compact_) {
        ImVec2 ts = ui::measure(ui::fontText(), 15.0f, state);
        float sx = bx - btn - px(20.0f) - ts.x;
        ui::drawText(dl, ui::fontText(), 15.0f, ImVec2(sx, cy - ts.y * 0.5f), ui::kMuted, state);
        dl->AddCircleFilled(ImVec2(sx - px(12.0f), cy), px(4.0f), ui::col(dot));
    }
    ImGui::SetCursorScreenPos(ImVec2(bx - btn, cy - btn * 0.5f));
    if (ui::iconButton("##compact_btn", compact_ ? ui::Icon::Expand : ui::Icon::Compact,
                       compact_ ? "Tam menü" : "Küçük pencere: sadece hamle")) {
        compact_ = !compact_;
        sizeChanged_ = true;
    }
    ImGui::SetCursorScreenPos(ImVec2(bx, cy - btn * 0.5f));
    if (ui::iconButton("##close_btn", ui::Icon::Close, "Menüyü gizle (F9)")) cfg.showPanel = false;
}

void HudRenderer::drawFooter(const OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, ImVec2 pos, ImVec2 size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(pos.x + px(kPad), pos.y), ImVec2(pos.x + size.x - px(kPad), pos.y), ui::col(ui::kLine));
    float cy = pos.y + size.y * 0.5f;
    float x = pos.x + px(kPad);
    auto part = [&](ImU32 c, const char* s) {
        ImVec2 ts = ui::measure(ui::fontText(), 14.0f, s);
        ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(x, cy - ts.y * 0.5f), c, s);
        x += ts.x + px(22.0f);
    };
    char buf[96];
    if (!status.stockfishRunning) {
        part(ui::kBad, "Stockfish çalışmıyor");
    } else {
        if (cfg.coachMode) std::snprintf(buf, sizeof(buf), "Koç, %d Elo", cfg.coachTargetElo);
        else std::snprintf(buf, sizeof(buf), "Stockfish, %d Elo", cfg.targetElo);
        part(ui::kMuted, buf);
    }
    std::snprintf(buf, sizeof(buf), "%.0f kare/sn", status.captureHz);
    part(ui::kMuted, buf);
    part(cfg.antiObs ? ui::kMuted : ui::kBoxwood, cfg.antiObs ? "Ekran kaydında gizli" : "Ekran kaydında görünür");

    ImGui::SetCursorScreenPos(ImVec2(pos.x + size.x - px(18.0f + 162.0f), cy - px(15.0f)));
    if (ui::button("Programı kapat", ui::Btn::Quiet, 162.0f, "F10", 30.0f)) actions.exitRequested = true;
}

// ================================================================ Oyun

void HudRenderer::drawLiveHero(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, const std::array<void*, 12>& pieceTextures) {
    const CoachDecision& cd = status.coachDecision;
    const bool coach = cfg.coachMode;
    const bool fresh = status.analysis.fen == status.currentFen;

    if (status.hint.enabled && status.hint.stage < 3 && status.hint.ready) {
        ui::beginCard("##hero");
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        const bool hasEval = fresh && !status.analysis.lines.empty();

        const char* stageLabel = (status.hint.stage == 0) ? "İpucu merdiveni · gizli"
                               : (status.hint.stage == 1) ? "İpucu merdiveni · fikir"
                                                          : "İpucu merdiveni · taş işaretli";
        float evalW = 0.0f;
        float topH = px(22.0f);
        if (hasEval) {
            const PvLine& best = status.analysis.lines.front();
            std::string ev = formatScore(best, status.analysis.sideToMove);
            int whiteCp = (status.analysis.sideToMove == 'w' ? 1 : -1) *
                          (best.isMate ? (best.mateIn > 0 ? 9999 : -9999) : best.scoreCp);
            const char* who = whiteCp > 40 ? "Beyaz önde" : whiteCp < -40 ? "Siyah önde" : "Dengede";
            float es = compact_ ? 22.0f : 26.0f;
            evalW = std::max(ui::measure(ui::fontDisplay(), es, ev.c_str()).x,
                             ui::measure(ui::fontText(), 14.0f, who).x);
            ui::drawTextRight(dl, ui::fontText(), 14.0f, ImVec2(p.x + w, p.y), ui::kMuted, who);
            ui::drawTextRight(dl, ui::fontDisplay(), es, ImVec2(p.x + w, p.y + px(20.0f)), ui::kText, ev.c_str());
            topH = px(20.0f + es * 1.05f);
        }

        float textW = std::max(px(100.0f), w - evalW - px(14.0f));
        ui::drawTextFit(dl, ui::fontText(), 14.5f, p, textW,
                        status.hint.stage == 2 ? ui::kBoxwood : ui::kMuted, stageLabel);
        const char* body = (status.hint.stage == 0)
            ? "Hamle gizli. Önce kendin bulmayı dene, takılırsan ipucu iste."
            : status.hint.idea.c_str();
        float bodySize = compact_ ? 16.0f : 18.0f;
        ImVec2 bodySz = ui::fontSemi()->CalcTextSizeA(px(bodySize), FLT_MAX, textW, body);
        dl->AddText(ui::fontSemi(), px(bodySize), ImVec2(p.x, p.y + px(24.0f)),
                    ui::col(status.hint.stage == 0 ? ui::kText : ui::kIvory), body, nullptr, textW);
        ImGui::Dummy(ImVec2(w, std::max(topH, px(24.0f) + bodySz.y)));

        if (coach && !cd.threatWarning.empty()) {
            ui::gap(8.0f);
            ui::note(ui::kBad, cd.threatWarning.c_str());
        }

        ui::gap(12.0f);
        const char* nextBtn = (status.hint.stage == 0) ? "İpucu göster##hint_next"
                            : (status.hint.stage == 1) ? "Taşı göster##hint_next"
                                                       : "Hamleyi göster##hint_next";
        if (ui::button(nextBtn, ui::Btn::Primary, 0.0f, "F4")) {
            actions.advanceHintRequested = true;
        }

        if (hasEval && status.analysis.lines.front().hasWdl) {
            const PvLine& l0 = status.analysis.lines.front();
            int win = l0.wdlWin, loss = l0.wdlLoss;
            if (status.analysis.sideToMove == 'b') std::swap(win, loss);
            ui::gap(14.0f);
            ImVec2 bp = ImGui::GetCursorScreenPos();
            wdlBar(dl, bp, w, win / 1000.0f, l0.wdlDraw / 1000.0f);
            char a[40], b[40], c[40];
            std::snprintf(a, sizeof(a), "Beyaz %%%.0f", win / 10.0f);
            std::snprintf(b, sizeof(b), "Berabere %%%.0f", l0.wdlDraw / 10.0f);
            std::snprintf(c, sizeof(c), "Siyah %%%.0f", loss / 10.0f);
            float ty = bp.y + px(14.0f);
            ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(bp.x, ty), ui::kText, a);
            ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(bp.x + (w - ui::measure(ui::fontText(), 14.0f, b).x) * 0.5f, ty), ui::kMuted, b);
            ui::drawTextRight(dl, ui::fontText(), 14.0f, ImVec2(bp.x + w, ty), ui::kMuted, c);
            ImGui::Dummy(ImVec2(w, px(32.0f)));
        }

        ui::endCard();
        return;
    }

    std::string uci;
    std::string caption;
    if (coach) {
        if (cd.active) { uci = cd.recommendedUci; caption = cd.headline; }
    } else if (fresh && !status.displayLines.empty()) {
        uci = status.displayLines.front().uciMove;
        if (!isMyTurn(cfg, status)) caption = "Rakibin olası hamlesi";
        else if (cfg.targetElo >= 3000) caption = "En iyi hamle";
        else caption = std::to_string(cfg.targetElo) + " Elo için hamle";
    }

    ui::beginCard("##hero");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float tile = px(compact_ ? 72.0f : 92.0f);

    // The piece to move, on its own square
    char piece = pieceOnFrom(status, uci);
    int fr = 0, fc = 0;
    bool light = uci.size() < 4 || !uciToBoardRC(uci.substr(0, 2), fr, fc) || ((fr + fc) % 2 == 0);
    ImU32 sq = uci.empty() ? ui::kFeltDeep : light ? IM_COL32(236, 236, 208, 255) : IM_COL32(115, 149, 82, 255);
    dl->AddRectFilled(p, ImVec2(p.x + tile, p.y + tile), ui::col(sq), px(8.0f));
    int tex = pieceCharToTexIdx(piece);
    if (tex >= 0) image(dl, pieceTextures[tex], ImVec2(p.x + tile * 0.06f, p.y + tile * 0.06f), tile * 0.88f, IM_COL32_WHITE);
    else image(dl, pieceTextures[5], ImVec2(p.x + tile * 0.2f, p.y + tile * 0.2f), tile * 0.6f, IM_COL32(255, 255, 255, 70));

    float tx = p.x + tile + px(18.0f);
    float moveSize = compact_ ? 32.0f : 42.0f;
    float top = p.y + (tile - px(20.0f + moveSize * 1.2f + 22.0f)) * 0.5f;

    // Evaluation, always from the full-strength search and White's point of view
    float evalW = 0.0f;
    const bool hasEval = fresh && !status.analysis.lines.empty();
    if (hasEval && !uci.empty()) {
        const PvLine& best = status.analysis.lines.front();
        std::string ev = formatScore(best, status.analysis.sideToMove);
        int whiteCp = (status.analysis.sideToMove == 'w' ? 1 : -1) * (best.isMate ? (best.mateIn > 0 ? 9999 : -9999) : best.scoreCp);
        const char* who = whiteCp > 40 ? "Beyaz önde" : whiteCp < -40 ? "Siyah önde" : "Dengede";
        float es = compact_ ? 24.0f : 30.0f;
        evalW = std::max(ui::measure(ui::fontDisplay(), es, ev.c_str()).x, ui::measure(ui::fontText(), 14.5f, who).x);
        ui::drawTextRight(dl, ui::fontText(), 14.5f, ImVec2(p.x + w, top), ui::kMuted, who);
        ui::drawTextRight(dl, ui::fontDisplay(), es, ImVec2(p.x + w, top + px(23.0f)), ui::kText, ev.c_str());
    }

    float textW = w - (tx - p.x) - evalW - px(14.0f);
    if (uci.empty()) {
        bool waiting = status.boardLocked && status.boardVisible;
        const char* t = waiting ? "Hamle hesaplanıyor" : "Tahta bekleniyor";
        const char* d = waiting ? "Arama bitince ok ve hamle burada görünür."
                                : "Satranç tahtası ekranda görünür olsun, gerisi kendiliğinden gelir.";
        ImVec2 ds = ui::fontText()->CalcTextSizeA(px(15.0f), FLT_MAX, textW, d);
        float y = p.y + (tile - px(30.0f) - ds.y) * 0.5f;
        ui::drawTextFit(dl, ui::fontDisplay(), 22.0f, ImVec2(tx, y), textW, ui::kText, t);
        dl->AddText(ui::fontText(), px(15.0f), ImVec2(tx, y + px(30.0f)), ui::col(ui::kMuted), d, nullptr, textW);
    } else {
        ui::drawTextFit(dl, ui::fontText(), 15.0f, ImVec2(tx, top), textW, coach && cd.isTrapTest ? ui::kBoxwood : ui::kMuted, caption);
        ui::drawMove(dl, moveSize, ImVec2(tx, top + px(20.0f)), ui::kIvory, uci);
        char sub[96];
        std::snprintf(sub, sizeof(sub), "%s, derinlik %d%s", piece ? turkishPieceName(piece) : "Hamle",
            status.analysis.maxDepth, status.analysis.searching ? ", hesaplanıyor" : "");
        ui::drawTextFit(dl, ui::fontText(), 14.5f, ImVec2(tx, top + px(22.0f + moveSize * 1.2f)), textW, ui::kMuted, sub);
    }
    ImGui::Dummy(ImVec2(w, tile));

    if (hasEval && status.analysis.lines.front().hasWdl) {
        const PvLine& l0 = status.analysis.lines.front();
        int win = l0.wdlWin, loss = l0.wdlLoss;
        if (status.analysis.sideToMove == 'b') std::swap(win, loss);
        ui::gap(14.0f);
        ImVec2 bp = ImGui::GetCursorScreenPos();
        wdlBar(dl, bp, w, win / 1000.0f, l0.wdlDraw / 1000.0f);
        char a[40], b[40], c[40];
        std::snprintf(a, sizeof(a), "Beyaz %%%.0f", win / 10.0f);
        std::snprintf(b, sizeof(b), "Berabere %%%.0f", l0.wdlDraw / 10.0f);
        std::snprintf(c, sizeof(c), "Siyah %%%.0f", loss / 10.0f);
        float ty = bp.y + px(14.0f);
        ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(bp.x, ty), ui::kText, a);
        ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(bp.x + (w - ui::measure(ui::fontText(), 14.0f, b).x) * 0.5f, ty), ui::kMuted, b);
        ui::drawTextRight(dl, ui::fontText(), 14.0f, ImVec2(bp.x + w, ty), ui::kMuted, c);
        ImGui::Dummy(ImVec2(w, px(32.0f)));
    }

    if (coach && cd.active) {
        ui::gap(10.0f);
        if (!cd.threatWarning.empty()) ui::note(ui::kBad, cd.threatWarning.c_str());
        ui::note(ui::kText, cd.coachNote.c_str());
        if (cfg.coachArrowCount >= 2 && cd.secondUci.size() >= 4 && !cd.isTrapTest) {
            ImVec2 q = ImGui::GetCursorScreenPos();
            ui::drawText(dl, ui::fontText(), 15.0f, q, ui::kMuted, "İkinci seçenek");
            ui::drawMove(dl, 16.0f, ImVec2(q.x + px(110.0f), q.y), toCol32(rankBaseColor(1), 1.0f), cd.secondUci);
            ImGui::Dummy(ImVec2(w, px(20.0f)));
        }
        if (cfg.coachArrowCount >= 3 && cd.thirdUci.size() >= 4 && !cd.isTrapTest) {
            ImVec2 q = ImGui::GetCursorScreenPos();
            ui::drawText(dl, ui::fontText(), 15.0f, q, ui::kMuted, "Üçüncü seçenek");
            ui::drawMove(dl, 16.0f, ImVec2(q.x + px(110.0f), q.y), toCol32(rankBaseColor(2), 1.0f), cd.thirdUci);
            ImGui::Dummy(ImVec2(w, px(20.0f)));
        }
        if (!cd.hiddenBestUci.empty() && cd.hiddenBestUci != cd.recommendedUci) {
            if (coachRevealHidden_) {
                ImVec2 q = ImGui::GetCursorScreenPos();
                ui::drawText(dl, ui::fontText(), 15.0f, q, ui::kMuted, "Motorun hamlesi (mor ok)");
                ui::drawMove(dl, 16.0f, ImVec2(q.x + px(186.0f), q.y), toCol32(rankBaseColor(4), 1.0f), cd.hiddenBestUci);
                ImGui::Dummy(ImVec2(w, px(20.0f)));
            }
            if (ui::button(coachRevealHidden_ ? "Motorun hamlesini gizle" : cd.isTrapTest ? "Cevabı göster" : "Motorun hamlesini göster")) {
                coachRevealHidden_ = !coachRevealHidden_;
            }
        }
    }
    ui::endCard();

    if (compact_ && !coach && !uci.empty() && status.displayLines.size() > 1) {
        ui::gap(6.0f);
        drawMoveRows(cfg, status, pieceTextures);
    }
}

void HudRenderer::drawMoveRows(const OverlayConfig& cfg, const OverlayStatus& status, const std::array<void*, 12>& pieceTextures) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x;
    float h = px(36.0f);
    int count = std::min<int>(static_cast<int>(status.displayLines.size()), std::clamp(cfg.arrowCount, 1, 10));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    for (int i = 0; i < count; ++i) {
        const PvLine& line = status.displayLines[i];
        ImVec2 p = ImGui::GetCursorScreenPos();
        float cy = p.y + h * 0.5f;
        if (i) dl->AddLine(p, ImVec2(p.x + w, p.y), ui::col(ui::kLine));

        // Same colour as the arrow on the board
        ImU32 rc = toCol32(rankBaseColor(i), 1.0f);
        float r = px(10.0f);
        dl->AddCircleFilled(ImVec2(p.x + r + px(2.0f), cy), r, ui::col(rc));
        char n[8];
        std::snprintf(n, sizeof(n), "%d", i + 1);
        ImVec2 ns = ui::measure(ui::fontSemi(), 13.0f, n);
        ui::drawText(dl, ui::fontSemi(), 13.0f, ImVec2(p.x + r + px(2.0f) - ns.x * 0.5f, cy - ns.y * 0.5f), ui::kInk, n);

        int tex = pieceCharToTexIdx(pieceOnFrom(status, line.uciMove));
        if (tex >= 0) image(dl, pieceTextures[tex], ImVec2(p.x + px(36.0f), cy - px(14.0f)), px(28.0f), IM_COL32_WHITE);
        float ms = 17.0f;
        ui::drawMove(dl, ms, ImVec2(p.x + px(74.0f), cy - px(ms) * 0.5f), ui::kText, line.uciMove);

        std::string sc = formatScore(line, status.analysis.sideToMove);
        ImVec2 ss = ui::measure(ui::fontDisplay(), 16.0f, sc.c_str());
        ui::drawTextRight(dl, ui::fontDisplay(), 16.0f, ImVec2(p.x + w - px(2.0f), cy - ss.y * 0.5f), ui::kText, sc.c_str());
        if (!compact_) {
            float px0 = p.x + px(196.0f);
            ui::drawTextFit(dl, ui::fontText(), 14.0f, ImVec2(px0, cy - px(7.5f)), p.x + w - px(80.0f) - px0, ui::kMuted, line.pv);
        }
        ImGui::Dummy(ImVec2(w, h));
    }
    ImGui::PopStyleVar();
}

void HudRenderer::drawLivePage(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, const std::array<void*, 12>& pieceTextures) {
    drawLiveHero(cfg, status, actions, pieceTextures);

    if (!status.fenValid && !status.fenError.empty()) {
        ui::gap(10.0f);
        ui::note(ui::kBoxwood, status.fenError.c_str());
    } else if (!status.lastEventMsg.empty()) {
        ui::gap(10.0f);
        ui::hint(status.lastEventMsg.c_str());
    }

    if (!cfg.coachMode && !status.displayLines.empty() && status.analysis.fen == status.currentFen) {
        ui::gap(18.0f);
        ui::heading("Hamleler");
        drawMoveRows(cfg, status, pieceTextures);
    }

    if (status.liveGraded[0] + status.liveGraded[1] > 0) {
        ui::gap(18.0f);
        ui::heading("Bu maçın isabeti");
        const bool meWhite = cfg.myColor == 1 || (cfg.myColor != 2 && !cfg.flipped);
        for (int side = 0; side < 2; ++side) {
            const int c = (side == 0) == meWhite ? 1 : 0;
            char v[48] = "Henüz hamle yok";
            if (status.liveGraded[c] > 0) std::snprintf(v, sizeof(v), "%%%.0f, %d hamle", status.liveAccuracy[c], status.liveGraded[c]);
            ui::labelValue(side == 0 ? "Sen" : "Rakip", v);
        }
    }

    ui::gap(18.0f);
    ui::heading("Tahta");
    float w3 = share(3);
    if (ui::button("Tahtayı bul", ui::Btn::Primary, w3, "Enter")) {
        cfg.autoDetectBoard = true;
        cfg.autoFlip = true;
        actions.rescanBoard = true;
        actions.configChanged = true;
    }
    ImGui::SameLine();
    if (ui::button("Elle seç", ui::Btn::Normal, w3, "F3")) {
        cfg.autoFlip = true;
        cfg.selectingRegion = true;
    }
    ImGui::SameLine();
    if (ui::button("Yeniden hesapla", ui::Btn::Normal, w3, "")) actions.manualAnalyzeNow = true;

    if (ui::button(cfg.flipped ? "Altta siyah##flip" : "Altta beyaz##flip", ui::Btn::Normal, w3, "F6")) {
        cfg.flipped = !cfg.flipped;
        cfg.autoFlip = false;
        actions.configChanged = true;
    }
    ImGui::SetItemTooltip("Tahtanın yönünü çevir");
    ImGui::SameLine();
    if (ui::button(status.sideToMove == 'w' ? "Sıra beyazda##side" : "Sıra siyahta##side", ui::Btn::Normal, w3, "F5")) {
        actions.toggleSideToMove = true;
    }
    ImGui::SetItemTooltip("Sıra yanlış algılandıysa değiştir");
    ImGui::SameLine();
    if (ui::button(cfg.showArrows ? "Okları gizle##arrows" : "Okları göster##arrows", ui::Btn::Normal, w3, "F7")) {
        cfg.showArrows = !cfg.showArrows;
        actions.configChanged = true;
    }
    if (ui::button("Taşları öğret", ui::Btn::Normal, w3, "")) {
        cfg.autoFlip = true;
        actions.calibrateStartPos = true;
    }
    ImGui::SetItemTooltip("Maçın başlangıç dizilişi ekrandayken bas;\nprogram bu taş setini tanımayı öğrenir.");
    ImGui::SameLine();
    if (ui::button("Motoru yenile##live", ui::Btn::Normal, w3, "F8")) actions.restartEngine = true;
}

// ================================================================ Motor

void HudRenderer::drawEnginePage(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions) {
    bool changed = false;
    if (cfg.coachMode) {
        ui::note(ui::kBoxwood, "Koç açıkken hamleleri Koç sayfasındaki seviye belirler. Buradaki seviye ve ok sayısı koç kapanınca geçerli olur.");
        ui::gap(12.0f);
    }

    ui::beginCard("##elo");
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        char num[16];
        std::snprintf(num, sizeof(num), "%d", cfg.targetElo);
        ui::drawText(dl, ui::fontDisplay(), 58.0f, ImVec2(p.x, p.y - px(6.0f)), ui::kIvory, num);
        float nx = p.x + ui::measure(ui::fontDisplay(), 58.0f, num).x + px(16.0f);
        ui::drawText(dl, ui::fontSemi(), 17.0f, ImVec2(nx, p.y + px(10.0f)), ui::kText, eloTierLabel(cfg.targetElo));
        ui::drawText(dl, ui::fontText(), 14.5f, ImVec2(nx, p.y + px(33.0f)), ui::kMuted,
            cfg.targetElo >= 3000 ? "Her zaman en iyi hamleyi gösterir" : "Hamleler bu Elo'daki bir oyuncuya göre seçilir");
        ImGui::Dummy(ImVec2(w, px(64.0f)));
        changed |= eloSlider("##elo_sl", &cfg.targetElo, 0, 3000);
        changed |= eloSteppers(&cfg.targetElo, 0, 3000, true);
    }
    ui::endCard();

    ui::gap(20.0f);
    char cnt[40];
    std::snprintf(cnt, sizeof(cnt), "Tahtada %d ok", cfg.arrowCount);
    ui::heading(cnt);
    {
        // Pick the number of arrows on the arrows' own colours
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float gapX = px(8.0f);
        float cw = (ImGui::GetContentRegionAvail().x - gapX * 9.0f) / 10.0f;
        for (int i = 0; i < 10; ++i) {
            if (i) ImGui::SameLine(0.0f, gapX);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##ac", ImVec2(cw, px(44.0f))) && cfg.arrowCount != i + 1) {
                cfg.arrowCount = i + 1;
                changed = true;
            }
            bool hot = ImGui::IsItemHovered();
            ImGui::PopID();
            ImVec2 a = ImGui::GetItemRectMin();
            ImVec2 b = ImGui::GetItemRectMax();
            bool on = i < cfg.arrowCount;
            ImU32 rc = toCol32(rankBaseColor(i), 1.0f);
            dl->AddRectFilled(a, b, ui::col(on ? rc : hot ? ui::kControl : ui::kCard), px(8.0f));
            char n[8];
            std::snprintf(n, sizeof(n), "%d", i + 1);
            ImVec2 ns = ui::measure(ui::fontDisplay(), 18.0f, n);
            ui::drawText(dl, ui::fontDisplay(), 18.0f, ImVec2((a.x + b.x - ns.x) * 0.5f, (a.y + b.y - ns.y) * 0.5f), on ? ui::kInk : ui::kMuted, n);
        }
    }
    ui::hint("Her rengin sırası tahtadaki okla aynı: 1 en öncelikli hamle.");

    ui::gap(20.0f);
    ui::heading("Durum");
    char buf[64];
    ui::labelValue("Stockfish", !status.stockfishRunning ? "Çalışmıyor" : status.analysis.searching ? "Hesaplıyor" : "Hazır",
        status.stockfishRunning ? ui::kText : ui::kBad);
    std::snprintf(buf, sizeof(buf), "%d / %d", status.analysis.maxDepth, status.analysis.maxSelDepth);
    ui::labelValue("Derinlik", buf);
    std::snprintf(buf, sizeof(buf), "%.2f milyon konum/sn", status.analysis.nps / 1000000.0);
    ui::labelValue("Hız", buf);
    ui::gap(12.0f);
    if (ui::button("Motoru yenile##eng", ui::Btn::Normal, 0.0f, "F8")) actions.restartEngine = true;
    ImGui::SameLine();
    if (ui::button("Belleği temizle", ui::Btn::Quiet)) actions.clearHash = true;
    ImGui::SetItemTooltip("Motorun önceki pozisyonlardan hatırladıklarını siler");

    if (changed) {
        actions.applyEngineConfig = true;
        actions.configChanged = true;
    }
}

// ================================================================ Koç

void HudRenderer::drawCoachPage(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions) {
    if (!coachUserBufInit_) {
        coachUserBufInit_ = true;
        const std::string& initName = !cfg.coachUsername.empty() ? cfg.coachUsername : std::string(usernameBuf_);
        std::snprintf(coachUserBuf_, sizeof(coachUserBuf_), "%s", initName.c_str());
    }

    if (ui::toggleRow("coach_on", "Koç modu", "En güçlü hamle yerine senin seviyene uyan hamleyi önerir ve nedenini açıklar.", &cfg.coachMode)) {
        actions.applyEngineConfig = true;
        actions.configChanged = true;
    }
    if (ui::toggleRow("hint_ladder", "İpucu merdiveni", "Hamleyi gizler; F4 ile önce fikri, sonra taşı, en son hamleyi gösterir.", &cfg.hintLadder, "F4", false)) {
        actions.configChanged = true;
    }
    ui::gap(8.0f);

    float half = share(2);
    float cardH = 168.0f;
    char buf[64];
    ui::beginCard("##coach_elo", half, cardH);
    {
        std::snprintf(buf, sizeof(buf), "%d", cfg.coachTargetElo);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ui::drawText(dl, ui::fontSemi(), 16.0f, p, ui::kText, "Elo");
        ui::drawTextFit(dl, ui::fontText(), 14.5f, ImVec2(p.x, p.y + px(24.0f)), w - px(100.0f), ui::kMuted, eloTierLabel(cfg.coachTargetElo));
        ui::drawTextRight(dl, ui::fontDisplay(), 38.0f, ImVec2(p.x + w, p.y - px(3.0f)), ui::kIvory, buf);
        ImGui::Dummy(ImVec2(w, px(52.0f)));
        if (eloSlider("##coach_sl", &cfg.coachTargetElo, 300, 2600)) actions.configChanged = true;
        ui::gap(14.0f);
        if (eloSteppers(&cfg.coachTargetElo, 300, 2600, false)) actions.configChanged = true;
    }
    ui::endCard();
    ImGui::SameLine();
    ui::beginCard("##coach_acc", half, cardH);
    {
        float acc = static_cast<float>(cfg.coachPlayerAccuracy);
        std::snprintf(buf, sizeof(buf), "%%%.0f", acc);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ui::drawText(dl, ui::fontSemi(), 16.0f, p, ui::kText, "Doğruluk");
        ui::drawText(dl, ui::fontText(), 14.5f, ImVec2(p.x, p.y + px(24.0f)), ui::kMuted, "Hedeflenen isabet");
        ui::drawTextRight(dl, ui::fontDisplay(), 38.0f, ImVec2(p.x + w, p.y - px(3.0f)), ui::kIvory, buf);
        ImGui::Dummy(ImVec2(w, px(52.0f)));
        if (ui::slider("##acc_sl", &acc, 35.0f, 98.0f)) {
            cfg.coachPlayerAccuracy = std::round(acc);
            actions.configChanged = true;
        }
        ui::gap(14.0f);
        static const int kPresets[5] = {50, 65, 75, 85, 92};
        float pw = share(5);
        for (int i = 0; i < 5; ++i) {
            if (i) ImGui::SameLine();
            std::snprintf(buf, sizeof(buf), "%%%d##pre%d", kPresets[i], i);
            if (ui::button(buf, ui::Btn::Normal, pw)) {
                cfg.coachPlayerAccuracy = kPresets[i];
                actions.configChanged = true;
            }
        }
    }
    ui::endCard();

    ui::gap(14.0f);
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ui::drawText(ImGui::GetWindowDrawList(), ui::fontSemi(), 16.0f, ImVec2(p.x, p.y + px(8.0f)), ui::kText, "Öneri sayısı");
        static const char* const kArrows[3] = {"1 ok", "2 ok", "3 ok"};
        int idx = std::clamp(cfg.coachArrowCount, 1, 3) - 1;
        ImGui::SetCursorScreenPos(ImVec2(p.x + ImGui::GetContentRegionAvail().x - px(250.0f), p.y));
        if (ui::segmented("coach_arrows", kArrows, 3, &idx, 250.0f)) {
            cfg.coachArrowCount = idx + 1;
            actions.configChanged = true;
        }
    }
    ui::gap(8.0f);
    if (ui::toggleRow("coach_box", "Koç notunu tahtanın yanında göster", nullptr, &cfg.coachShowBoardBox)) actions.configChanged = true;
    if (ui::toggleRow("coach_trap", "Beni sına", "Arada bilerek zayıf bir hamle gösterir (sarı ok). Tuzağı oynamadan fark etmeye çalış.", &cfg.coachTrapTests, nullptr, false)) {
        actions.configChanged = true;
    }

    ui::gap(10.0f);
    ui::heading("Seviyemi Chess.com'dan ölç");
    ui::hint("Son maçlarını Stockfish ile inceler, Elo'nu ve doğruluğunu yukarıya yazar.");
    bool go = ui::input("##coach_user", "Chess.com kullanıcı adı", coachUserBuf_, sizeof(coachUserBuf_), 260.0f);
    ImGui::SameLine();
    go |= ui::button("Ölç", ui::Btn::Primary, 90.0f);
    if (go && coachUserBuf_[0]) {
        actions.coachCalibrateRequested = true;
        actions.coachCalibrateUsername = coachUserBuf_;
    }
    if (go) actions.suppressEnterHotkey = true;

    const auto& pa = status.playerAnalysis;
    if (pa.running) {
        float frac = pa.totalGames > 0 ? static_cast<float>(pa.currentGame) / pa.totalGames : 0.0f;
        ui::progress(frac, pa.statusMsg.c_str());
        if (ui::button("Durdur##coach", ui::Btn::Danger)) actions.cancelPlayerAnalysis = true;
    } else if (!pa.errorMsg.empty()) {
        ui::note(ui::kBad, pa.errorMsg.c_str());
    } else if (!cfg.coachUsername.empty()) {
        std::snprintf(buf, sizeof(buf), "Son ölçülen hesap: %.40s", cfg.coachUsername.c_str());
        ui::hint(buf);
    }
}

// ================================================================ Görünüm

void HudRenderer::drawViewPage(OverlayConfig& cfg, OverlayActions& actions) {
    if (ui::toggleRow("arrows", "Hamle okları", "Önerilen hamleleri tahtanın üzerine çizer.", &cfg.showArrows, "F7")) actions.configChanged = true;
    if (cfg.showArrows) {
        ui::gap(14.0f);
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%%%.0f", cfg.arrowOpacity * 100.0f);
        ui::labelValue("Okların belirginliği", buf);
        if (ui::slider("##opacity", &cfg.arrowOpacity, 0.25f, 1.0f)) actions.configChanged = true;
        ui::label(ui::fontText(), 15.0f, ui::kMuted, "Kimin sırasında gösterilsin");
        static const char* const kSides[4] = {"Benim", "Beyazın", "Siyahın", "İkisinin de"};
        if (ui::segmented("sides", kSides, 4, &cfg.myColor)) actions.configChanged = true;
        ui::gap(14.0f);
    }
    if (ui::toggleRow("eval", "Avantaj çubuğu", "Tahtanın solunda kimin önde olduğunu gösterir.", &cfg.showEvalBar)) actions.configChanged = true;
    if (ui::toggleRow("threat", "Rakibin tehdidi", "Görmezden gelirsen canını yakacak hamleyi ince kırmızı okla gösterir.", &cfg.showThreat)) actions.configChanged = true;
    if (ui::toggleRow("badge", "Hamle notu", "Oynanan son hamlenin iyi mi hata mı olduğunu karesinde gösterir.", &cfg.showMoveBadge)) actions.configChanged = true;
    if (ui::toggleRow("antiobs", "Ekran kaydında gizle",
            cfg.antiObs ? "OBS, Discord ve ekran görüntüleri menüyü ve okları göremez."
                        : "Şu anda OBS, Discord ve ekran görüntüleri menüyü ve okları görebilir.", &cfg.antiObs, "F11")) {
        actions.antiObsChanged = true;
        actions.configChanged = true;
    }
    if (ui::toggleRow("bounds", "Tahta köşelerini işaretle", "Programın hangi alanı tahta olarak gördüğünü belli eder.", &cfg.showBoardBounds)) actions.configChanged = true;
    if (ui::toggleRow("snap", "Elle seçimi karelere oturt", "F3 ile çizdiğin kutuyu en yakın tahta sınırına hizalar.", &cfg.snapManualSelection, nullptr, false)) actions.configChanged = true;
}

// ================================================================ Tarama

void HudRenderer::drawVisionPage(const OverlayConfig& cfg, const OverlayStatus& status, const std::array<void*, 12>& pieceTextures) {
    ui::hint("Programın ekranda gördüğü tahta. Gerçek tahtayla aynı değilse Oyun sayfasından taşları öğret.");
    ui::gap(12.0f);

    float board = px(416.0f);
    float sq = board / 8.0f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            int r = cfg.flipped ? 7 - sr : sr;
            int c = cfg.flipped ? 7 - sc : sc;
            bool light = (sr + sc) % 2 == 0;
            ImVec2 a(p.x + sc * sq, p.y + sr * sq);
            dl->AddRectFilled(a, ImVec2(a.x + sq, a.y + sq), ui::col(light ? IM_COL32(236, 236, 208, 255) : IM_COL32(115, 149, 82, 255)));
            ImU32 coord = light ? IM_COL32(94, 124, 64, 255) : IM_COL32(236, 236, 208, 255);
            char t[2] = {0, 0};
            if (sc == 0) {
                t[0] = static_cast<char>('8' - r);
                ui::drawText(dl, ui::fontSemi(), 11.0f, ImVec2(a.x + px(3.0f), a.y + px(1.0f)), coord, t);
            }
            if (sr == 7) {
                t[0] = static_cast<char>('a' + c);
                ui::drawText(dl, ui::fontSemi(), 11.0f, ImVec2(a.x + sq - px(9.0f), a.y + sq - px(15.0f)), coord, t);
            }
            char piece = status.detectedBoard[r][c];
            if (isPiece(piece)) drawPieceSprite(dl, a, sq, piece, pieceTextures);
        }
    }
    ImGui::InvisibleButton("##vision_board", ImVec2(board, board));
    if (ImGui::IsItemHovered()) {
        ImVec2 m = ImGui::GetIO().MousePos;
        int sc = std::clamp(static_cast<int>((m.x - p.x) / sq), 0, 7);
        int sr = std::clamp(static_cast<int>((m.y - p.y) / sq), 0, 7);
        int r = cfg.flipped ? 7 - sr : sr;
        int c = cfg.flipped ? 7 - sc : sc;
        char piece = status.detectedBoard[r][c];
        if (isPiece(piece)) ImGui::SetTooltip("%c%d: %s %s", 'a' + c, 8 - r, piece < 'a' ? "beyaz" : "siyah", turkishPieceName(piece));
        else ImGui::SetTooltip("%c%d: boş", 'a' + c, 8 - r);
    }

    ImGui::SameLine(0.0f, px(24.0f));
    ImGui::BeginGroup();
    ImGui::BeginChild("##vision_info", ImVec2(0.0f, board));
    char buf[64];
    ui::labelValue("Pozisyon", status.fenValid ? "Geçerli" : status.currentFen.empty() ? "Yok" : "Hatalı",
        status.fenValid ? ui::kGood : ui::kBoxwood);
    ui::labelValue("Sıra", status.sideToMove == 'w' ? "Beyazda" : "Siyahta");
    ui::labelValue("Taş tanıma", status.calibrated ? "Bu sete öğretildi" : status.pieceBankCount > 0 ? "Hazır setler" : "Şekle göre");
    std::snprintf(buf, sizeof(buf), "%d", status.pieceBankCount);
    ui::labelValue("Taş örneği", buf);
    if (status.boardRect.valid) {
        std::snprintf(buf, sizeof(buf), "%d, %d", status.boardRect.x, status.boardRect.y);
        ui::labelValue("Konum", buf);
        std::snprintf(buf, sizeof(buf), "%d piksel", status.boardRect.size);
        ui::labelValue("Boyut", buf);
    }
    std::snprintf(buf, sizeof(buf), "%.1f kare/sn", status.captureHz);
    ui::labelValue("Yakalama", buf);
    if (!status.currentFen.empty()) {
        ui::gap(18.0f);
        ui::heading("FEN");
        ui::hint(status.currentFen.c_str());
        if (ui::button("Kopyala##fen")) ImGui::SetClipboardText(status.currentFen.c_str());
    }
    if (!status.fenValid && !status.fenError.empty()) ui::note(ui::kBoxwood, status.fenError.c_str());
    ImGui::EndChild();
    ImGui::EndGroup();
}

// ================================================================ Profiller

void HudRenderer::drawProfilesPage(const OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions) {
    ui::hint("Ayarların kendiliğinden kaydedilir. Profil, farklı ayar takımları arasında geçiş yapmak içindir.");
    ui::gap(12.0f);
    bool save = ui::input("##profile_name", "Yeni profil adı", profileNameBuf_, sizeof(profileNameBuf_), 300.0f);
    if (ImGui::IsItemActive() || save) actions.suppressEnterHotkey = true;
    ImGui::SameLine();
    save |= ui::button("Bu ayarları kaydet", ui::Btn::Primary);
    if (save && profileNameBuf_[0]) {
        actions.saveProfileRequested = true;
        actions.saveProfileName = profileNameBuf_;
        profileNameBuf_[0] = '\0';
    }

    ui::gap(20.0f);
    ui::heading("Kayıtlı profiller");
    if (status.savedProfiles.empty()) {
        ui::hint("Henüz profil yok. Yukarıya bir ad yazıp kaydet.");
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (const auto& name : status.savedProfiles) {
        ImGui::PushID(name.c_str());
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        float h = px(52.0f);
        bool active = name == cfg.activeProfile;
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ui::col(ui::kCard), px(8.0f));
        ui::drawTextFit(dl, ui::fontSemi(), 16.0f, ImVec2(p.x + px(16.0f), p.y + px(active ? 7.0f : 15.0f)), w - px(320.0f), ui::kText, name);
        if (active) ui::drawText(dl, ui::fontText(), 13.5f, ImVec2(p.x + px(16.0f), p.y + px(28.0f)), ui::kGood, "Kullanılıyor");
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - px(8.0f + 80.0f + 6.0f + 126.0f + 6.0f + 64.0f), p.y + px(9.0f)));
        if (ui::button("Yükle", ui::Btn::Normal, 80.0f, nullptr, 34.0f)) {
            actions.loadProfileRequested = true;
            actions.loadProfileName = name;
        }
        ImGui::SameLine(0.0f, px(6.0f));
        if (ui::button("Üzerine kaydet", ui::Btn::Quiet, 126.0f, nullptr, 34.0f)) {
            actions.saveProfileRequested = true;
            actions.saveProfileName = name;
        }
        ImGui::SameLine(0.0f, px(6.0f));
        if (ui::button("Sil", ui::Btn::Danger, 64.0f, nullptr, 34.0f)) {
            actions.deleteProfileRequested = true;
            actions.deleteProfileName = name;
        }
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(w, h));
        ImGui::PopID();
    }
    ui::gap(20.0f);
    if (ui::button("Tüm ayarları varsayılana döndür", ui::Btn::Danger)) actions.resetDefaultConfig = true;
}

// ================================================================ Analiz

void HudRenderer::drawReviewPage(const OverlayStatus& status, OverlayActions& actions, float dt, const std::array<void*, 12>& pieceTextures) {
    const GameReviewResult& rev = status.gameReview;
    if (rev.totalPlies > 0 && rev.totalPlies != lastTotalPliesSeen_) {
        lastTotalPliesSeen_ = rev.totalPlies;
        selectedReviewPly_ = 0;
        lastSelectedPly_ = -2;
        autoPlayReview_ = false;
        activeClassFilter_ = -1;
    }

    static const char* const kModes[4] = {"Maç linki", "Son maçlar", "Bot maçı", "Oyuncu"};
    ui::segmented("review_mode", kModes, 4, &reviewSourceMode_);
    ui::gap(14.0f);
    float w = contentW();

    if (reviewSourceMode_ == 0) {
        bool go = ui::input("##url_in", "https://www.chess.com/game/live/...", urlBuf_, sizeof(urlBuf_), w - 118.0f);
        if (ImGui::IsItemActive() || go) actions.suppressEnterHotkey = true;
        ImGui::SameLine();
        go |= ui::button("Analiz et##url", ui::Btn::Primary, 110.0f);
        if (go) {
            actions.analyzeUrlRequested = true;
            actions.analyzeUrlInput = urlBuf_;
        }
        ui::hint("Bot maçlarının linki çalışmaz, onlar için Bot maçı sekmesini kullan.");
    } else if (reviewSourceMode_ == 1) {
        bool go = ui::input("##user_in", "Chess.com kullanıcı adı", usernameBuf_, sizeof(usernameBuf_), w - 158.0f);
        if (ImGui::IsItemActive() || go) actions.suppressEnterHotkey = true;
        ImGui::SameLine();
        go |= ui::button("Maçları getir", ui::Btn::Primary, 150.0f);
        if (go) {
            actions.fetchUserGamesRequested = true;
            actions.fetchUsernameInput = usernameBuf_;
        }
        if (status.fetchingGames) ui::hint("Maçlar getiriliyor");
        if (!status.fetchedGames.empty()) {
            ui::beginCard("##fetched", 0.0f, 172.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int i = 0; i < static_cast<int>(status.fetchedGames.size()); ++i) {
                const auto& g = status.fetchedGames[i];
                ImGui::PushID(3000 + i);
                if (ImGui::Selectable("##game", false, 0, ImVec2(0.0f, px(24.0f)))) {
                    actions.analyzePgnRequested = true;
                    actions.analyzePgnInput = g.pgn;
                }
                ImVec2 a = ImGui::GetItemRectMin();
                ImVec2 b = ImGui::GetItemRectMax();
                float y = (a.y + b.y) * 0.5f - px(8.0f);
                std::string names = g.white + " (" + g.whiteElo + ")  –  " + g.black + " (" + g.blackElo + ")";
                std::string right = g.result + "   " + g.date;
                float rw = ui::measure(ui::fontText(), 14.5f, right.c_str()).x;
                ui::drawTextFit(dl, ui::fontText(), 15.0f, ImVec2(a.x + px(8.0f), y), b.x - a.x - rw - px(32.0f), ui::kText, names);
                ui::drawTextRight(dl, ui::fontText(), 14.5f, ImVec2(b.x - px(8.0f), y), ui::kMuted, right.c_str());
                ImGui::PopID();
            }
            ui::endCard();
        }
    } else if (reviewSourceMode_ == 2) {
        float half = share(2);
        float h = 176.0f;
        ui::beginCard("##bot_live", half, h);
        ui::heading("Az önce oynadığın maç");
        char buf[96];
        std::snprintf(buf, sizeof(buf), "Oynadıkça kendiliğinden kaydedilir. Şu ana kadar %d hamle (iki taraf toplam).", status.liveRecordedPlies);
        ui::hint(buf);
        ImGui::SetCursorPosY(px(h - 14.0f - 36.0f));
        if (ui::button("Analiz et##live", ui::Btn::Primary)) actions.analyzeLiveBotGameRequested = true;
        ImGui::SameLine();
        if (ui::button("Kaydı sil", ui::Btn::Quiet)) actions.resetLiveBotGameRequested = true;
        ui::endCard();
        ImGui::SameLine();
        ui::beginCard("##bot_clip", half, h);
        ui::heading("Panodaki PGN");
        ui::hint("Chess.com'da maç bitince Paylaş'a bas, PGN'i kopyala, sonra buraya dön.");
        ImGui::SetCursorPosY(px(h - 14.0f - 36.0f));
        if (ui::button("Panodan analiz et", ui::Btn::Primary)) {
            const char* clip = ImGui::GetClipboardText();
            if (clip && clip[0] != '\0') {
                actions.analyzePgnRequested = true;
                actions.analyzePgnInput = clip;
            }
        }
        ui::endCard();
    } else {
        const PlayerAnalysisResult& pa = status.playerAnalysis;
        bool go = ui::input("##player_in", "Chess.com kullanıcı adı", usernameBuf_, sizeof(usernameBuf_), w - 158.0f);
        if (ImGui::IsItemActive() || go) actions.suppressEnterHotkey = true;
        ImGui::SameLine();
        go |= ui::button("Oyuncuyu incele", ui::Btn::Primary, 150.0f);
        if (go) {
            actions.analyzePlayerRequested = true;
            actions.analyzePlayerUsername = usernameBuf_;
            actions.analyzePlayerScopeGames = kScopeCounts[std::clamp(playerScopeIdx_, 0, 4)];
        }
        static const char* const kScopes[5] = {"Son 10 maç", "20 maç", "50 maç", "100 maç", "Tüm kariyer"};
        for (int i = 0; i < 5; ++i) {
            if (i) ImGui::SameLine(0.0f, px(6.0f));
            if (ui::smallButton(kScopes[i], playerScopeIdx_ == i)) playerScopeIdx_ = i;
        }
        if (!pa.errorMsg.empty()) {
            ui::note(ui::kBad, pa.errorMsg.c_str());
        } else if (pa.running) {
            float frac = 0.0f;
            if (pa.totalGames > 0) {
                float base = static_cast<float>(std::max(0, pa.currentGame - 1)) / pa.totalGames;
                float ply = pa.totalPlies > 0 ? (static_cast<float>(pa.currentPly) / pa.totalPlies) / pa.totalGames : 0.0f;
                frac = std::clamp(base + ply, 0.0f, 1.0f);
            }
            ui::gap(12.0f);
            ui::progress(frac, pa.statusMsg.c_str());
            if (ui::button("Durdur", ui::Btn::Danger)) actions.cancelPlayerAnalysis = true;
        }
        if (pa.complete) {
            ui::gap(14.0f);
            drawCareerResult(status, actions);
        }
        return;
    }

    if (!status.fetchError.empty()) ui::note(ui::kBad, status.fetchError.c_str());
    else if (!status.fetchStatus.empty()) ui::hint(status.fetchStatus.c_str());

    if (rev.running) {
        ui::gap(12.0f);
        float frac = rev.totalPlies > 0 ? static_cast<float>(rev.currentPly) / rev.totalPlies : 0.0f;
        ui::progress(frac, rev.statusMsg.c_str());
    } else if (rev.complete && !rev.moves.empty()) {
        ui::gap(16.0f);
        drawGameResult(rev, dt, pieceTextures);
    }
}

void HudRenderer::drawCareerResult(const OverlayStatus& status, OverlayActions& actions) {
    const PlayerAnalysisResult& pa = status.playerAnalysis;
    char buf[200];

    ui::beginCard("##player");
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        float av = px(72.0f);
        if (status.playerAvatarTex) {
            ImTextureID tid = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(status.playerAvatarTex));
            dl->AddImageRounded(ImTextureRef(tid), p, ImVec2(p.x + av, p.y + av), ImVec2(0, 0), ImVec2(1, 1), ui::col(IM_COL32_WHITE), px(8.0f));
        } else {
            dl->AddRectFilled(p, ImVec2(p.x + av, p.y + av), ui::col(ui::kControl), px(8.0f));
            char ch[2] = {pa.profile.username.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(pa.profile.username[0]))), 0};
            ImVec2 ts = ui::measure(ui::fontDisplay(), 34.0f, ch);
            ui::drawText(dl, ui::fontDisplay(), 34.0f, ImVec2(p.x + (av - ts.x) * 0.5f, p.y + (av - ts.y) * 0.5f), ui::kIvory, ch);
        }
        float x = p.x + av + px(16.0f);
        std::string name = (pa.profile.title.empty() ? "" : pa.profile.title + " ") + pa.profile.username;
        ui::drawTextFit(dl, ui::fontDisplay(), 22.0f, ImVec2(x, p.y - px(2.0f)), w * 0.45f, ui::kIvory, name);
        std::string meta;
        auto add = [&](const std::string& s) { if (!s.empty()) meta += (meta.empty() ? "" : ", ") + s; };
        if (pa.profile.displayName != pa.profile.username) add(pa.profile.displayName);
        add(pa.profile.countryCode);
        add(pa.profile.league);
        ui::drawTextFit(dl, ui::fontText(), 14.5f, ImVec2(x, p.y + px(27.0f)), w * 0.45f, ui::kMuted, meta);
        bool banned = pa.profile.status.find("fair_play") != std::string::npos;
        ui::drawTextFit(dl, ui::fontSemi(), 14.5f, ImVec2(x, p.y + px(50.0f)), w * 0.45f, banned ? ui::kBad : ui::kText,
            banned ? "Fair Play ihlalinden kapatılmış hesap" : pa.tierLabel);

        // Ratings, right aligned columns
        const struct { const char* n; int v; } r[3] = {{"Rapid", pa.profile.rapidRating}, {"Blitz", pa.profile.blitzRating}, {"Bullet", pa.profile.bulletRating}};
        for (int i = 0; i < 3; ++i) {
            float rx = p.x + w - (2 - i) * px(76.0f);
            std::snprintf(buf, sizeof(buf), "%d", r[i].v);
            ui::drawTextRight(dl, ui::fontDisplay(), 24.0f, ImVec2(rx, p.y + px(8.0f)), r[i].v ? ui::kText : ui::kMuted, r[i].v ? buf : "–");
            ui::drawTextRight(dl, ui::fontText(), 14.0f, ImVec2(rx, p.y + px(38.0f)), ui::kMuted, r[i].n);
        }
        ImGui::Dummy(ImVec2(w, av));
        std::snprintf(buf, sizeof(buf), "%d galibiyet, %d beraberlik, %d mağlubiyet. En iyi rapid %d, en iyi blitz %d, bulmaca zirvesi %d.",
            pa.profile.totalWins, pa.profile.totalDraws, pa.profile.totalLosses, pa.profile.rapidBest, pa.profile.blitzBest, pa.profile.puzzleHighest);
        ui::hint(buf);
    }
    ui::endCard();

    ui::gap(12.0f);
    float half = share(2);
    float h = 222.0f;
    ui::beginCard("##career_scope", half, h);
    {
        int total = pa.scopeWins + pa.scopeDraws + pa.scopeLosses;
        int pct = total > 0 ? static_cast<int>(std::lround(100.0 * pa.scopeWins / total)) : 0;
        ui::heading(pa.scopeLabel.c_str());
        std::snprintf(buf, sizeof(buf), "%dG %dB %dM", pa.scopeWins, pa.scopeDraws, pa.scopeLosses);
        ui::labelValue("Sonuçlar", buf);
        std::snprintf(buf, sizeof(buf), "%%%d", pct);
        ui::labelValue("Galibiyet", buf);
        std::snprintf(buf, sizeof(buf), "%d maç", pa.bestWinStreak);
        ui::labelValue("En uzun seri", buf);
        std::snprintf(buf, sizeof(buf), "%d / %d / %d", pa.rapidGames, pa.blitzGames, pa.bulletGames);
        ui::labelValue("Rapid / blitz / bullet", buf);
        std::snprintf(buf, sizeof(buf), "%.0f hamle", pa.avgMovesPerGame);
        ui::labelValue("Ortalama maç", buf);
    }
    ui::endCard();
    ImGui::SameLine();
    ui::beginCard("##career_engine", half, h);
    {
        std::snprintf(buf, sizeof(buf), "Motorla incelenen %d maç", pa.gamesAnalyzed);
        ui::heading(buf);
        std::snprintf(buf, sizeof(buf), "%%%.1f (beklenen %%%.1f)", pa.avgAccuracy, pa.expectedAccuracy);
        ui::labelValue("Doğruluk", buf);
        std::snprintf(buf, sizeof(buf), "%%%.1f – %%%.1f", pa.worstGameAccuracy, pa.bestGameAccuracy);
        ui::labelValue("En düşük – en yüksek", buf);
        std::snprintf(buf, sizeof(buf), "±%.1f", pa.accuracyStdDev);
        ui::labelValue("Maçtan maça sapma", buf);
        std::snprintf(buf, sizeof(buf), "%%%.1f", pa.top1MatchPct);
        ui::labelValue("Motorla aynı hamle", buf);
        std::snprintf(buf, sizeof(buf), "%%%.1f", pa.blunderRatePct);
        ui::labelValue("Hata oranı", buf);
        ui::labelValue("Oyun seviyesi", pa.effectiveTier.c_str());
    }
    ui::endCard();

    ui::gap(12.0f);
    ui::beginCard("##verdict");
    {
        ImU32 rc = pa.cheatRiskScore >= 75 ? ui::kBad : pa.cheatRiskScore >= 50 ? ui::kBoxwood : pa.cheatRiskScore >= 26 ? ui::kText : ui::kGood;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ui::drawText(dl, ui::fontText(), 14.5f, p, ui::kMuted, "Motor yardımı şüphesi");
        ui::drawTextFit(dl, ui::fontSemi(), 17.0f, ImVec2(p.x, p.y + px(20.0f)), w - px(90.0f), rc, pa.verdictTitle);
        std::snprintf(buf, sizeof(buf), "%%%d", pa.cheatRiskScore);
        ui::drawTextRight(dl, ui::fontDisplay(), 34.0f, ImVec2(p.x + w, p.y), rc, buf);
        float y = p.y + px(52.0f);
        dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + w, y + px(6.0f)), ui::col(ui::kFeltDeep), px(3.0f));
        dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + std::max(px(6.0f), w * pa.cheatRiskScore / 100.0f), y + px(6.0f)), ui::col(rc), px(3.0f));
        ImGui::Dummy(ImVec2(w, px(62.0f)));
        ui::note(ui::kText, pa.verdictDetail.c_str());
        for (const auto& f : pa.findings) ui::hint(("–  " + f).c_str());
        ui::hint("Bu bir istatistik tahminidir, Chess.com'un kararı değildir.");
    }
    ui::endCard();

    ui::gap(12.0f);
    ui::beginCard("##openings", half, 250.0f);
    ui::heading("En çok oynadığı açılışlar");
    if (pa.topOpenings.empty()) ui::hint("Açılış bilgisi bulunamadı.");
    for (const auto& op : pa.topOpenings) {
        int pct = op.games > 0 ? static_cast<int>(std::lround(100.0 * op.wins / op.games)) : 0;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ui::drawTextFit(dl, ui::fontText(), 15.0f, p, w, ui::kText, op.name);
        std::snprintf(buf, sizeof(buf), "%d maç, %%%d galibiyet", op.games, pct);
        ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(p.x, p.y + px(19.0f)), ui::kMuted, buf);
        ImGui::Dummy(ImVec2(w, px(38.0f)));
    }
    ui::endCard();
    ImGui::SameLine();
    ui::beginCard("##samples", half, 250.0f);
    ui::heading("İncelenen maçlar");
    for (int i = 0; i < static_cast<int>(pa.recentSamples.size()); ++i) {
        const auto& gs = pa.recentSamples[i];
        ImGui::PushID(5000 + i);
        if (ImGui::Selectable("##sample", false, 0, ImVec2(0.0f, px(26.0f)))) {
            reviewSourceMode_ = 1;
            actions.analyzePgnRequested = true;
            actions.analyzePgnInput = gs.pgn;
        }
        ImGui::SetItemTooltip("%s\nMotorla aynı hamle %%%d, hata %d\nTahtada açmak için tıkla", gs.opening.c_str(), gs.top1MatchPct, gs.blunders + gs.mistakes);
        ImVec2 a = ImGui::GetItemRectMin();
        ImVec2 b = ImGui::GetItemRectMax();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float y = (a.y + b.y) * 0.5f - px(8.0f);
        std::snprintf(buf, sizeof(buf), "%%%.0f", gs.accuracy);
        ui::drawText(dl, ui::fontDisplay(), 15.5f, ImVec2(a.x + px(4.0f), y), ui::kIvory, buf);
        float rw = ui::measure(ui::fontText(), 14.0f, gs.result.c_str()).x;
        ui::drawTextFit(dl, ui::fontText(), 15.0f, ImVec2(a.x + px(56.0f), y), b.x - a.x - px(72.0f) - rw, ui::kText, gs.opponent);
        ui::drawTextRight(dl, ui::fontText(), 14.0f, ImVec2(b.x - px(4.0f), y), ui::kMuted, gs.result.c_str());
        ImGui::PopID();
    }
    ui::endCard();
}

void HudRenderer::drawGameResult(const GameReviewResult& rev, float dt, const std::array<void*, 12>& pieceTextures) {
    const int nM = static_cast<int>(rev.moves.size());
    char buf[128];

    if (autoPlayReview_) {
        autoPlayTimer_ += dt;
        if (autoPlayTimer_ >= 0.85f) {
            autoPlayTimer_ = 0.0f;
            if (selectedReviewPly_ + 1 < nM) ++selectedReviewPly_;
            else autoPlayReview_ = false;
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float w = ImGui::GetContentRegionAvail().x;

    // Players and accuracy
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float cw = (w - px(12.0f)) * 0.5f;
        for (int s = 0; s < 2; ++s) {
            ImVec2 a(p.x + s * (cw + px(12.0f)), p.y);
            bool white = s == 0;
            dl->AddRectFilled(a, ImVec2(a.x + cw, a.y + px(64.0f)), ui::col(white ? ui::kIvory : ui::kFeltDeep), px(10.0f));
            ImU32 ink = white ? ui::kInk : ui::kText;
            ImU32 sub = white ? IM_COL32(84, 96, 86, 255) : ui::kMuted;
            std::snprintf(buf, sizeof(buf), "%%%.1f", white ? rev.whiteAccuracy : rev.blackAccuracy);
            float vw = ui::measure(ui::fontDisplay(), 28.0f, buf).x;
            ui::drawTextRight(dl, ui::fontDisplay(), 28.0f, ImVec2(a.x + cw - px(14.0f), a.y + px(15.0f)), ink, buf);
            ui::drawTextFit(dl, ui::fontSemi(), 16.0f, ImVec2(a.x + px(14.0f), a.y + px(10.0f)), cw - vw - px(40.0f), ink, white ? rev.white : rev.black);
            ui::drawText(dl, ui::fontText(), 14.0f, ImVec2(a.x + px(14.0f), a.y + px(33.0f)), sub, white ? rev.whiteElo.c_str() : rev.blackElo.c_str());
        }
        ImGui::Dummy(ImVec2(w, px(64.0f)));
    }

    // Move classes, three columns; click to jump between moves of that class
    ui::gap(12.0f);
    {
        static const MoveClass kOrder[9] = {
            MoveClass::Brilliant, MoveClass::Great, MoveClass::Best,
            MoveClass::Excellent, MoveClass::Good, MoveClass::Book,
            MoveClass::Inaccuracy, MoveClass::Mistake, MoveClass::Blunder};
        float gapX = px(6.0f);
        float cw = (w - gapX * 2.0f) / 3.0f;
        for (int k = 0; k < 9; ++k) {
            if (k % 3) ImGui::SameLine(0.0f, gapX);
            else if (k) ui::gap(4.0f);
            int idx = static_cast<int>(kOrder[k]);
            ClassVisual cv = classVisual(kOrder[k]);
            bool sel = activeClassFilter_ == idx;
            ImGui::PushID(1000 + k);
            bool click = ImGui::InvisibleButton("##cls", ImVec2(cw, px(30.0f)));
            bool hot = ImGui::IsItemHovered();
            ImGui::PopID();
            ImVec2 a = ImGui::GetItemRectMin();
            ImVec2 b = ImGui::GetItemRectMax();
            float cy = (a.y + b.y) * 0.5f;
            if (sel || hot) dl->AddRectFilled(a, b, ui::col(sel ? ui::kControl : ui::kCard), px(6.0f));
            drawClassBadge(dl, ImVec2(a.x + px(16.0f), cy), px(8.5f), kOrder[k]);
            ui::drawText(dl, ui::fontText(), 15.0f, ImVec2(a.x + px(34.0f), cy - px(8.0f)), ui::kText, cv.name);
            std::snprintf(buf, sizeof(buf), "%d – %d", rev.whiteCounts[idx], rev.blackCounts[idx]);
            ui::drawTextRight(dl, ui::fontDisplay(), 15.0f, ImVec2(b.x - px(10.0f), cy - px(7.5f)), ui::kMuted, buf);
            if (click) {
                activeClassFilter_ = sel ? -1 : idx;
                for (int m = 0; !sel && m < nM; ++m) {
                    if (rev.moves[m].classification == kOrder[k]) {
                        autoPlayReview_ = false;
                        selectedReviewPly_ = m;
                        break;
                    }
                }
            }
        }
    }

    if (activeClassFilter_ >= 0) {
        MoveClass fmc = static_cast<MoveClass>(activeClassFilter_);
        ui::gap(10.0f);
        float right = ImGui::GetCursorScreenPos().x + w;
        bool any = false;
        for (int m = 0; m < nM; ++m) {
            const auto& am = rev.moves[m];
            if (am.classification != fmc) continue;
            std::snprintf(buf, sizeof(buf), "%d%s %s##chip%d", am.ply.moveNumber, am.ply.isWhite ? "." : "...", am.ply.san.c_str(), m);
            float bw = ui::measure(ui::fontText(), 14.5f, buf).x + px(20.0f);
            if (any && ImGui::GetItemRectMax().x + px(6.0f) + bw < right) ImGui::SameLine(0.0f, px(6.0f));
            any = true;
            if (ui::smallButton(buf, selectedReviewPly_ == m)) {
                autoPlayReview_ = false;
                selectedReviewPly_ = m;
            }
        }
        if (!any) ui::hint("Bu maçta böyle bir hamle yok.");
    }

    // Board and move list
    ui::gap(16.0f);
    float board = px(352.0f);
    ImGui::BeginGroup();
    drawReviewBoard(rev, selectedReviewPly_, reviewFlipped_, board, dt, px(1.0f), pieceTextures);
    float strip = px(34.0f * 6.0f) + px(4.0f) * 5.0f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (board - strip) * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(4.0f), px(8.0f)));
    if (ui::iconButton("##first", ui::Icon::First, "Başa dön")) { autoPlayReview_ = false; selectedReviewPly_ = -1; }
    ImGui::SameLine();
    if (ui::iconButton("##prev", ui::Icon::Prev, "Önceki hamle")) { autoPlayReview_ = false; selectedReviewPly_ = std::max(-1, selectedReviewPly_ - 1); }
    ImGui::SameLine();
    if (ui::iconButton("##play", autoPlayReview_ ? ui::Icon::Pause : ui::Icon::Play, autoPlayReview_ ? "Durdur" : "Oynat")) {
        if (selectedReviewPly_ + 1 >= nM) selectedReviewPly_ = -1;
        autoPlayReview_ = !autoPlayReview_;
        autoPlayTimer_ = 0.0f;
    }
    ImGui::SameLine();
    if (ui::iconButton("##next", ui::Icon::Next, "Sonraki hamle")) { autoPlayReview_ = false; selectedReviewPly_ = std::min(nM - 1, selectedReviewPly_ + 1); }
    ImGui::SameLine();
    if (ui::iconButton("##last", ui::Icon::Last, "Sona git")) { autoPlayReview_ = false; selectedReviewPly_ = nM - 1; }
    ImGui::SameLine();
    if (ui::iconButton("##flip", ui::Icon::Flip, "Tahtayı çevir")) reviewFlipped_ = !reviewFlipped_;
    ImGui::PopStyleVar();
    ImGui::EndGroup();

    ImGui::SameLine(0.0f, px(16.0f));
    ImGui::BeginGroup();
    {
        float detailH = 84.0f;
        ui::beginCard("##detail", 0.0f, detailH);
        ImDrawList* cd = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float cw = ImGui::GetContentRegionAvail().x;
        if (selectedReviewPly_ >= 0 && selectedReviewPly_ < nM) {
            const auto& am = rev.moves[selectedReviewPly_];
            ClassVisual cv = classVisual(am.classification);
            drawClassBadge(cd, ImVec2(p.x + px(11.0f), p.y + px(13.0f)), px(11.0f), am.classification);
            ui::drawText(cd, ui::fontDisplay(), 21.0f, ImVec2(p.x + px(32.0f), p.y), ui::kIvory, am.ply.san.c_str());
            float sx = p.x + px(42.0f) + ui::measure(ui::fontDisplay(), 21.0f, am.ply.san.c_str()).x;
            ui::drawText(cd, ui::fontText(), 15.0f, ImVec2(sx, p.y + px(4.0f)), ui::kMuted, cv.name);
            std::string ev = am.ply.isCheckmate() ? "Mat" : formatWhiteCp(am.evalAfterCp, am.isMateAfter, am.mateAfter);
            ui::drawTextRight(cd, ui::fontDisplay(), 21.0f, ImVec2(p.x + cw, p.y), ui::kText, ev.c_str());
            if (!am.bestMoveUci.empty() && am.bestMoveUci != am.ply.uci) {
                ui::drawText(cd, ui::fontText(), 15.0f, ImVec2(p.x, p.y + px(34.0f)), ui::kMuted, "Daha iyisi");
                ui::drawMove(cd, 16.0f, ImVec2(p.x + px(78.0f), p.y + px(34.0f)), ui::kGood, am.bestMoveUci);
            } else {
                ui::drawText(cd, ui::fontText(), 15.0f, ImVec2(p.x, p.y + px(34.0f)), ui::kGood, "Motor da bunu oynardı");
            }
        } else {
            ui::drawText(cd, ui::fontDisplay(), 20.0f, p, ui::kIvory, "Başlangıç");
            ui::drawText(cd, ui::fontText(), 15.0f, ImVec2(p.x, p.y + px(32.0f)), ui::kMuted, ("Sonuç " + rev.result).c_str());
        }
        ui::endCard();

        ui::beginCard("##moves", 0.0f, (board + px(42.0f)) / px(1.0f) - detailH - 8.0f);
        ImDrawList* md = ImGui::GetWindowDrawList();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(4.0f), px(2.0f)));
        float numW = px(34.0f);
        float cellW = (ImGui::GetContentRegionAvail().x - numW - px(4.0f)) * 0.5f;
        float rowH = px(30.0f);
        float left = ImGui::GetCursorPosX();
        // Classic score sheet: move number, white, black
        for (int i = 0; i < nM; ++i) {
            const auto& am = rev.moves[i];
            bool startRow = am.ply.isWhite || i == 0;
            if (startRow) {
                ImVec2 p2 = ImGui::GetCursorScreenPos();
                std::snprintf(buf, sizeof(buf), "%d", am.ply.moveNumber);
                ui::drawText(md, ui::fontDisplay(), 14.0f, ImVec2(p2.x + px(2.0f), p2.y + px(8.0f)), ui::kMuted, buf);
            } else {
                ImGui::SameLine();
            }
            ImGui::SetCursorPosX(left + numW + (am.ply.isWhite ? 0.0f : cellW + px(4.0f)));
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##mv", ImVec2(cellW, rowH))) {
                autoPlayReview_ = false;
                selectedReviewPly_ = i;
            }
            bool hot = ImGui::IsItemHovered();
            ImGui::PopID();
            ImVec2 a = ImGui::GetItemRectMin();
            ImVec2 b = ImGui::GetItemRectMax();
            bool sel = i == selectedReviewPly_;
            if (sel && autoPlayReview_ && !ImGui::IsItemVisible()) ImGui::SetScrollHereY(0.5f);
            if (sel || hot) md->AddRectFilled(a, b, ui::col(sel ? ui::kIvory : ui::kControl), px(5.0f));
            ui::drawText(md, ui::fontText(), 15.5f, ImVec2(a.x + px(8.0f), a.y + px(6.5f)), sel ? ui::kInk : ui::kText, am.ply.san.c_str());
            drawClassBadge(md, ImVec2(b.x - px(14.0f), (a.y + b.y) * 0.5f), px(7.0f), am.classification);
        }
        ImGui::PopStyleVar();
        ui::endCard();
    }
    ImGui::EndGroup();

    // Win probability across the game
    ui::gap(16.0f);
    ui::heading("Maçın gidişatı");
    ImVec2 gp = ImGui::GetCursorScreenPos();
    float gh = px(64.0f);
    dl->AddRectFilled(gp, ImVec2(gp.x + w, gp.y + gh), ui::col(ui::kFeltDeep), px(8.0f));
    float step = w / static_cast<float>(nM);
    auto whiteShare = [&](int i) {
        return std::clamp(static_cast<float>(rev.moves[i].winPctAfter / 100.0), 0.0f, 1.0f);
    };
    for (int i = 0; i < nM; ++i) {
        float wf = whiteShare(i);
        dl->AddRectFilled(ImVec2(std::floor(gp.x + i * step), gp.y + gh * (1.0f - wf)), ImVec2(std::floor(gp.x + (i + 1) * step), gp.y + gh), ui::col(IM_COL32(226, 217, 194, 255)));
    }
    dl->AddLine(ImVec2(gp.x, gp.y + gh * 0.5f), ImVec2(gp.x + w, gp.y + gh * 0.5f), ui::col(IM_COL32(120, 130, 118, 130)));
    for (int i = 0; i < nM; ++i) {
        MoveClass mc = rev.moves[i].classification;
        if (mc != MoveClass::Blunder && mc != MoveClass::Mistake && mc != MoveClass::Brilliant) continue;
        float wf = std::clamp(whiteShare(i), 0.06f, 0.94f);
        dl->AddCircleFilled(ImVec2(gp.x + (i + 0.5f) * step, gp.y + gh * (1.0f - wf)), px(4.0f), ui::col(classVisual(mc).bgCol));
    }
    if (selectedReviewPly_ >= 0) {
        float cx = gp.x + (selectedReviewPly_ + 0.5f) * step;
        dl->AddLine(ImVec2(cx, gp.y), ImVec2(cx, gp.y + gh), ui::col(ui::kBoxwood), px(2.0f));
    }
    ImGui::InvisibleButton("##graph", ImVec2(w, gh));
    if (ImGui::IsItemActive()) {
        autoPlayReview_ = false;
        selectedReviewPly_ = std::clamp(static_cast<int>((ImGui::GetIO().MousePos.x - gp.x) / step), 0, nM - 1);
    }
}

void HudRenderer::drawReviewBoard(const GameReviewResult& review, int plyIndex, bool flipped, float boardPx, float dt, float dpiScale, const std::array<void*, 12>& pieceTextures) {
    if (plyIndex != lastSelectedPly_) {
        lastSelectedPly_ = plyIndex;
        moveSlideAnim_ = 0.0f;
        badgePopAnim_ = 0.0f;
    }
    moveSlideAnim_ = std::min(1.0f, moveSlideAnim_ + dt * 4.5f);
    if (moveSlideAnim_ >= 0.85f) {
        badgePopAnim_ = std::min(1.0f, badgePopAnim_ + dt * 5.5f);
    }

    float ease = 1.0f - std::pow(1.0f - moveSlideAnim_, 3.0f);

    char board[8][8]{};
    BoardState initBs;
    if (BoardState::fromFen(review.initialFen.empty() ? "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1" : review.initialFen, initBs)) {
        std::memcpy(board, initBs.board, sizeof(board));
    }

    const AnalyzedMove* curMove = nullptr;
    if (plyIndex >= 0 && plyIndex < static_cast<int>(review.moves.size())) {
        curMove = &review.moves[plyIndex];
        if (plyIndex > 0) {
            std::memcpy(board, review.moves[plyIndex - 1].ply.boardAfter, sizeof(board));
        }
    }

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float sq = boardPx / 8.0f;
    ImVec2 mouse = ImGui::GetIO().MousePos;
    const char* hoverText = nullptr;
    static char reviewHoverBuf[64];

    auto sqToScreen = [&](int r, int c) -> ImVec2 {
        int sr = flipped ? (7 - r) : r;
        int sc = flipped ? (7 - c) : c;
        return ImVec2(p0.x + sc * sq, p0.y + sr * sq);
    };

    const char (*displayBoard)[8] = (curMove && moveSlideAnim_ >= 1.0f) ? curMove->ply.boardAfter : board;

    // Draw squares & highlights
    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            int r = flipped ? (7 - sr) : sr;
            int c = flipped ? (7 - sc) : sc;
            bool light = ((sr + sc) % 2) == 0;
            ImU32 sqCol = light ? IM_COL32(236, 236, 208, 255) : IM_COL32(115, 149, 82, 255);

            if (curMove && ((r == curMove->ply.fromR && c == curMove->ply.fromC) ||
                            (r == curMove->ply.toR && c == curMove->ply.toC))) {
                sqCol = light ? IM_COL32(246, 246, 118, 255) : IM_COL32(186, 202, 68, 255);
            }

            ImVec2 a(p0.x + sc * sq, p0.y + sr * sq);
            ImVec2 b(a.x + sq, a.y + sq);
            dl->AddRectFilled(a, b, sqCol);

            if (mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
                char sqName[3] = {static_cast<char>('a' + c), static_cast<char>('8' - r), 0};
                char piece = displayBoard[r][c];
                if ((piece >= 'A' && piece <= 'Z') || (piece >= 'a' && piece <= 'z')) {
                    bool isW = (piece >= 'A' && piece <= 'Z');
                    std::snprintf(reviewHoverBuf, sizeof(reviewHoverBuf), "%s: %s %s", sqName, isW ? "Beyaz" : "Siyah", turkishPieceName(piece));
                } else {
                    std::snprintf(reviewHoverBuf, sizeof(reviewHoverBuf), "%s: Boş", sqName);
                }
                hoverText = reviewHoverBuf;
            }
        }
    }

    // Draw static pieces (during animation hide moved piece at origin/target so we draw it sliding)
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (curMove && moveSlideAnim_ < 1.0f && r == curMove->ply.fromR && c == curMove->ply.fromC) {
                continue;
            }
            char piece = displayBoard[r][c];
            if ((piece >= 'A' && piece <= 'Z') || (piece >= 'a' && piece <= 'z')) {
                drawPieceSprite(dl, sqToScreen(r, c), sq, piece, pieceTextures);
            }
        }
    }

    // Sliding piece during animation
    if (curMove && moveSlideAnim_ < 1.0f) {
        ImVec2 aFrom = sqToScreen(curMove->ply.fromR, curMove->ply.fromC);
        ImVec2 aTo = sqToScreen(curMove->ply.toR, curMove->ply.toC);
        ImVec2 curPos(aFrom.x + (aTo.x - aFrom.x) * ease, aFrom.y + (aTo.y - aFrom.y) * ease);
        drawPieceSprite(dl, curPos, sq, curMove->ply.movedPiece, pieceTextures);
    }

    // Best-move green arrow when player played inaccuracy/mistake/blunder
    if (curMove && moveSlideAnim_ >= 0.9f &&
        (curMove->classification == MoveClass::Inaccuracy ||
         curMove->classification == MoveClass::Mistake ||
         curMove->classification == MoveClass::Blunder)) {
        int bfr, bfc, btr, btc;
        if (curMove->bestMoveUci.size() >= 4 &&
            uciToBoardRC(curMove->bestMoveUci.substr(0, 2), bfr, bfc) &&
            uciToBoardRC(curMove->bestMoveUci.substr(2, 2), btr, btc)) {
            ImVec2 fPt = sqToScreen(bfr, bfc);
            ImVec2 tPt = sqToScreen(btr, btc);
            fPt.x += sq * 0.5f; fPt.y += sq * 0.5f;
            tPt.x += sq * 0.5f; tPt.y += sq * 0.5f;
            drawArrow(dl, fPt, tPt, IM_COL32(34, 211, 102, 220), sq * 0.14f, sq * 0.30f, 0, 0);
        }
    }

    // Popping classification badge on destination square
    if (curMove && badgePopAnim_ > 0.05f) {
        ImVec2 toTopLeft = sqToScreen(curMove->ply.toR, curMove->ply.toC);
        ImVec2 badgeCenter(toTopLeft.x + sq * 0.80f, toTopLeft.y + sq * 0.20f);
        float overshoot = (badgePopAnim_ < 0.7f)
            ? (badgePopAnim_ / 0.7f) * 1.18f
            : 1.18f - 0.18f * ((badgePopAnim_ - 0.7f) / 0.3f);
        float rad = sq * 0.23f * overshoot;
        drawClassBadge(dl, badgeCenter, rad, curMove->classification, pulseClock_, true);
    }

    dl->AddRect(p0, ImVec2(p0.x + boardPx, p0.y + boardPx), IM_COL32(255, 255, 255, 95), 2.0f);
    ImGui::Dummy(ImVec2(boardPx, boardPx));
    if (hoverText && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", hoverText);
    }
}

