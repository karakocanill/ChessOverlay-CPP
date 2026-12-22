#include "overlay/hud_renderer.h"

#include <windows.h>

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

bool uciToBoardRC(const std::string& sq, int& outR, int& outC) {
    if (sq.size() < 2) return false;
    char f = static_cast<char>(std::tolower(static_cast<unsigned char>(sq[0])));
    char r = sq[1];
    if (f < 'a' || f > 'h' || r < '1' || r > '8') return false;
    outC = f - 'a';
    outR = 7 - (r - '1');
    return true;
}

const char* turkishPieceName(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'K': return "Şah";
        case 'Q': return "Vezir";
        case 'R': return "Kale";
        case 'B': return "Fil";
        case 'N': return "At";
        case 'P': return "Piyon";
        default:  return "";
    }
}

const char* eloTierLabel(int elo) {
    if (elo >= 3000) return "Maksimum Stockfish 19";
    if (elo >= 2800) return "Süper GM";
    if (elo >= 2400) return "Büyükusta (IM/GM)";
    if (elo >= 2000) return "Usta Seviyesi (CM/FM)";
    if (elo >= 1600) return "Güçlü Kulüp";
    if (elo >= 1200) return "Kulüp Oyuncusu";
    if (elo >= 800)  return "Amatör";
    return "Başlangıç (Eğlence)";
}

ImVec2 squareCenter(const BoardRect& rect, int r, int c, bool flipped) {
    float sq = static_cast<float>(rect.size) / 8.0f;
    int sr = flipped ? (7 - r) : r;
    int sc = flipped ? (7 - c) : c;
    return ImVec2(
        rect.x + (sc + 0.5f) * sq,
        rect.y + (sr + 0.5f) * sq
    );
}

ImVec4 rankBaseColor(int idx) {
    static const ImVec4 palette[10] = {
        ImVec4(0.133f, 0.827f, 0.400f, 1.0f), // #1 Yeşil (En İyi)
        ImVec4(0.220f, 0.741f, 0.973f, 1.0f), // #2 Mavi
        ImVec4(0.976f, 0.550f, 0.120f, 1.0f), // #3 Turuncu
        ImVec4(0.957f, 0.365f, 0.651f, 1.0f), // #4 Pembe
        ImVec4(0.655f, 0.545f, 0.980f, 1.0f), // #5 Mor
        ImVec4(0.176f, 0.831f, 0.749f, 1.0f), // #6 Turkuaz
        ImVec4(0.506f, 0.549f, 0.973f, 1.0f), // #7 İndigo
        ImVec4(0.984f, 0.780f, 0.180f, 1.0f), // #8 Sarı
        ImVec4(0.639f, 0.902f, 0.208f, 1.0f), // #9 Açık Yeşil
        ImVec4(0.580f, 0.639f, 0.722f, 1.0f)  // #10 Gri-Mavi
    };
    return palette[std::clamp(idx, 0, 9)];
}

ImU32 toCol32(const ImVec4& c, float alphaScale) {
    int r = static_cast<int>(std::clamp(c.x, 0.0f, 1.0f) * 255.0f);
    int g = static_cast<int>(std::clamp(c.y, 0.0f, 1.0f) * 255.0f);
    int b = static_cast<int>(std::clamp(c.z, 0.0f, 1.0f) * 255.0f);
    int a = static_cast<int>(std::clamp(c.w * alphaScale, 0.0f, 1.0f) * 255.0f);
    return IM_COL32(r, g, b, a);
}

struct ClassVisual {
    const char* name;
    const char* shortCode;
    ImU32 bgCol;
    ImU32 fgCol;
};

ClassVisual classVisual(MoveClass mc) {
    switch (mc) {
        case MoveClass::Book:       return {"Kitap",     "B",  IM_COL32(168, 136, 101, 255), IM_COL32(255, 255, 255, 255)};
        case MoveClass::Brilliant:  return {"Muhteşem",  "!!", IM_COL32(27, 172, 202, 255),  IM_COL32(255, 255, 255, 255)};
        case MoveClass::Great:      return {"Harika",    "!",  IM_COL32(91, 139, 176, 255),  IM_COL32(255, 255, 255, 255)};
        case MoveClass::Best:       return {"En İyi",    "*",  IM_COL32(150, 188, 75, 255),  IM_COL32(255, 255, 255, 255)};
        case MoveClass::Excellent:  return {"Mükemmel",  "+",  IM_COL32(150, 188, 75, 235),  IM_COL32(255, 255, 255, 255)};
        case MoveClass::Good:       return {"İyi",       "v",  IM_COL32(149, 175, 118, 255), IM_COL32(255, 255, 255, 255)};
        case MoveClass::Inaccuracy: return {"Şüpheli",   "?!", IM_COL32(247, 198, 49, 255),  IM_COL32(24, 24, 28, 255)};
        case MoveClass::Mistake:    return {"Hata",      "?",  IM_COL32(230, 145, 44, 255),  IM_COL32(255, 255, 255, 255)};
        case MoveClass::Blunder:    return {"Büyük Hata","??", IM_COL32(202, 52, 49, 255),   IM_COL32(255, 255, 255, 255)};
    }
    return {"İyi", "v", IM_COL32(149, 175, 118, 255), IM_COL32(255, 255, 255, 255)};
}

// Draws an authentic Chess.com-style circular move classification badge using vector primitives
void drawClassBadge(ImDrawList* dl, ImVec2 center, float radius, MoveClass mc, float sparkleClock = 0.0f, bool withGlow = false) {
    ClassVisual cv = classVisual(mc);

    if (withGlow && (mc == MoveClass::Brilliant || mc == MoveClass::Best || mc == MoveClass::Great)) {
        float pulse = 0.5f + 0.5f * std::sin(sparkleClock * 6.0f);
        ImU32 glow = (mc == MoveClass::Brilliant)
            ? IM_COL32(34, 211, 238, static_cast<int>(70 + 85 * pulse))
            : IM_COL32(150, 210, 80, static_cast<int>(60 + 60 * pulse));
        dl->AddCircleFilled(center, radius * (1.35f + 0.20f * pulse), glow);

        if (mc == MoveClass::Brilliant) {
            for (int i = 0; i < 6; ++i) {
                float ang = sparkleClock * 1.8f + i * (6.28318f / 6.0f);
                float r1 = radius * 1.25f;
                float r2 = radius * (1.65f + 0.25f * pulse);
                dl->AddLine(
                    ImVec2(center.x + std::cos(ang) * r1, center.y + std::sin(ang) * r1),
                    ImVec2(center.x + std::cos(ang) * r2, center.y + std::sin(ang) * r2),
                    IM_COL32(125, 249, 255, 220),
                    1.6f
                );
            }
        }
    }

    dl->AddCircleFilled(center, radius + 1.2f, IM_COL32(12, 16, 24, 220));
    dl->AddCircleFilled(center, radius, cv.bgCol);

    if (mc == MoveClass::Best) {
        // Vector 5-point star
        ImVec2 pts[10];
        for (int i = 0; i < 10; ++i) {
            float r = (i % 2 == 0) ? (radius * 0.62f) : (radius * 0.27f);
            float a = -1.5708f + i * (3.14159f / 5.0f);
            pts[i] = ImVec2(center.x + std::cos(a) * r, center.y + std::sin(a) * r);
        }
        dl->AddConvexPolyFilled(pts, 10, cv.fgCol);
    } else if (mc == MoveClass::Good || mc == MoveClass::Excellent) {
        // Vector checkmark
        float s = radius * 0.48f;
        ImVec2 p1(center.x - s * 0.85f, center.y + s * 0.05f);
        ImVec2 p2(center.x - s * 0.20f, center.y + s * 0.68f);
        ImVec2 p3(center.x + s * 0.85f, center.y - s * 0.58f);
        dl->AddLine(p1, p2, cv.fgCol, std::max(1.8f, radius * 0.18f));
        dl->AddLine(p2, p3, cv.fgCol, std::max(1.8f, radius * 0.18f));
        if (mc == MoveClass::Excellent) {
            dl->AddCircleFilled(ImVec2(center.x + radius * 0.65f, center.y - radius * 0.65f), radius * 0.22f, IM_COL32(255, 255, 255, 240));
        }
    } else {
        float fontSize = radius * (std::strlen(cv.shortCode) > 1 ? 1.10f : 1.25f);
        ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fontSize, 200.0f, 0.0f, cv.shortCode);
        dl->AddText(ImGui::GetFont(), fontSize,
            ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.52f),
            cv.fgCol, cv.shortCode);
    }
}

void drawArrow(ImDrawList* dl, ImVec2 from, ImVec2 to, ImU32 color, float thickness, float headLen, char promoChar, int rankBadge) {
    ImVec2 delta(to.x - from.x, to.y - from.y);
    float len = std::sqrt(delta.x * delta.x + delta.y * delta.y);
    if (len < 4.0f) return;

    ImVec2 dir(delta.x / len, delta.y / len);
    ImVec2 perp(-dir.y, dir.x);

    float startPull = std::min(len * 0.12f, thickness * 0.6f);
    ImVec2 pStart(from.x + dir.x * startPull, from.y + dir.y * startPull);
    ImVec2 pTip(to.x - dir.x * 2.0f, to.y - dir.y * 2.0f);
    ImVec2 pShaftEnd(pTip.x - dir.x * headLen, pTip.y - dir.y * headLen);

    float halfW = thickness * 0.5f;
    float headHalfW = headLen * 0.62f;

    ImU32 outlineCol = IM_COL32(10, 14, 20, 210);

    ImVec2 s0(pStart.x + perp.x * (halfW + 1.5f), pStart.y + perp.y * (halfW + 1.5f));
    ImVec2 s1(pStart.x - perp.x * (halfW + 1.5f), pStart.y - perp.y * (halfW + 1.5f));
    ImVec2 s2(pShaftEnd.x - perp.x * (halfW + 1.5f), pShaftEnd.y - perp.y * (halfW + 1.5f));
    ImVec2 s3(pShaftEnd.x + perp.x * (halfW + 1.5f), pShaftEnd.y + perp.y * (halfW + 1.5f));
    dl->AddQuadFilled(s0, s1, s2, s3, outlineCol);

    ImVec2 h0(pShaftEnd.x + perp.x * (headHalfW + 1.8f), pShaftEnd.y + perp.y * (headHalfW + 1.8f));
    ImVec2 h1(pShaftEnd.x - perp.x * (headHalfW + 1.8f), pShaftEnd.y - perp.y * (headHalfW + 1.8f));
    ImVec2 hTip(pTip.x + dir.x * 1.5f, pTip.y + dir.y * 1.5f);
    dl->AddTriangleFilled(h0, h1, hTip, outlineCol);

    ImVec2 is0(pStart.x + perp.x * halfW, pStart.y + perp.y * halfW);
    ImVec2 is1(pStart.x - perp.x * halfW, pStart.y - perp.y * halfW);
    ImVec2 is2(pShaftEnd.x - perp.x * halfW, pShaftEnd.y - perp.y * halfW);
    ImVec2 is3(pShaftEnd.x + perp.x * halfW, pShaftEnd.y + perp.y * halfW);
    dl->AddQuadFilled(is0, is1, is2, is3, color);

    ImVec2 ih0(pShaftEnd.x + perp.x * headHalfW, pShaftEnd.y + perp.y * headHalfW);
    ImVec2 ih1(pShaftEnd.x - perp.x * headHalfW, pShaftEnd.y - perp.y * headHalfW);
    dl->AddTriangleFilled(ih0, ih1, pTip, color);

    if (rankBadge > 0) {
        char rbuf[8];
        std::snprintf(rbuf, sizeof(rbuf), "%d", rankBadge);
        ImVec2 mid(pStart.x + dir.x * (len * 0.25f), pStart.y + dir.y * (len * 0.25f));
        ImVec2 ts = ImGui::CalcTextSize(rbuf);
        dl->AddCircleFilled(mid, 10.0f, IM_COL32(12, 16, 24, 230));
        dl->AddCircle(mid, 10.0f, color, 16, 1.5f);
        dl->AddText(ImVec2(mid.x - ts.x * 0.5f, mid.y - ts.y * 0.5f), IM_COL32(255, 255, 255, 255), rbuf);
    }

    if (promoChar != 0) {
        char buf[2] = {static_cast<char>(std::toupper(static_cast<unsigned char>(promoChar))), 0};
        ImVec2 badgePos(pTip.x + 6.0f, pTip.y - 12.0f);
        dl->AddCircleFilled(ImVec2(badgePos.x + 5, badgePos.y + 7), 10.0f, IM_COL32(20, 20, 24, 235));
        dl->AddText(badgePos, IM_COL32(255, 255, 255, 255), buf);
    }
}

std::string formatScore(const PvLine& line, char sideToMove) {
    char buf[32];
    if (line.isMate) {
        int whiteMate = (sideToMove == 'w') ? line.mateIn : -line.mateIn;
        std::snprintf(buf, sizeof(buf), "%sM%d", whiteMate >= 0 ? "+" : "-", std::abs(whiteMate));
    } else {
        int whiteCp = (sideToMove == 'w') ? line.scoreCp : -line.scoreCp;
        std::snprintf(buf, sizeof(buf), "%+.2f", whiteCp / 100.0);
    }
    return buf;
}

std::string formatWhiteCp(int cp, bool isMate, int mateIn) {
    char buf[24];
    if (isMate) {
        std::snprintf(buf, sizeof(buf), "%sM%d", mateIn >= 0 ? "+" : "-", std::abs(mateIn));
    } else {
        std::snprintf(buf, sizeof(buf), "%+.2f", cp / 100.0);
    }
    return buf;
}

void drawPiecePill(ImDrawList* dl, ImVec2 sqTopLeft, float sq, char piece) {
    bool isWhite = (piece >= 'A' && piece <= 'Z');
    ImU32 bg = isWhite ? IM_COL32(246, 248, 252, 245) : IM_COL32(20, 24, 34, 245);
    ImU32 border = isWhite ? IM_COL32(36, 40, 50, 220) : IM_COL32(210, 218, 230, 220);
    ImU32 fg = isWhite ? IM_COL32(14, 18, 26, 255) : IM_COL32(244, 247, 252, 255);

    ImVec2 pillA(sqTopLeft.x + 2.5f, sqTopLeft.y + sq * 0.22f);
    ImVec2 pillB(sqTopLeft.x + sq - 2.5f, sqTopLeft.y + sq - sq * 0.22f);
    dl->AddRectFilled(pillA, pillB, bg, 5.0f);
    dl->AddRect(pillA, pillB, border, 5.0f, 0, 1.2f);

    const char* name = turkishPieceName(piece);
    ImVec2 ts = ImGui::CalcTextSize(name);
    float maxW = (pillB.x - pillA.x) - 4.0f;
    if (ts.x <= maxW) {
        dl->AddText(ImVec2(sqTopLeft.x + (sq - ts.x) * 0.5f, sqTopLeft.y + (sq - ts.y) * 0.5f), fg, name);
    } else {
        float scale = maxW / ts.x;
        float fontSize = ImGui::GetFontSize() * scale;
        ImVec2 scaledTs(ts.x * scale, ts.y * scale);
        dl->AddText(ImGui::GetFont(), fontSize,
            ImVec2(sqTopLeft.x + (sq - scaledTs.x) * 0.5f, sqTopLeft.y + (sq - scaledTs.y) * 0.5f),
            fg, name);
    }
}

int pieceCharToTexIdx(char p) {
    switch (p) {
        case 'P': return 0;  case 'N': return 1;  case 'B': return 2;
        case 'R': return 3;  case 'Q': return 4;  case 'K': return 5;
        case 'p': return 6;  case 'n': return 7;  case 'b': return 8;
        case 'r': return 9;  case 'q': return 10; case 'k': return 11;
        default:  return -1;
    }
}

void drawPieceSprite(ImDrawList* dl, ImVec2 sqTopLeft, float sq, char piece, const std::array<void*, 12>& textures) {
    int idx = pieceCharToTexIdx(piece);
    if (idx >= 0 && textures[idx] != nullptr) {
        ImTextureID tid = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(textures[idx]));
        float pad = sq * 0.05f;
        dl->AddImage(ImTextureRef(tid),
            ImVec2(sqTopLeft.x + pad, sqTopLeft.y + pad),
            ImVec2(sqTopLeft.x + sq - pad, sqTopLeft.y + sq - pad));
    } else {
        drawPiecePill(dl, sqTopLeft, sq, piece);
    }
}

} // namespace

void HudRenderer::render(
    OverlayConfig& cfg,
    const OverlayStatus& status,
    OverlayActions& actions,
    InteractiveRect& outPanelRect,
    float dpiScale,
    ImFont* boldFont,
    const std::array<void*, 12>& pieceTextures
) {
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.1f);
    pulseClock_ += dt;

    if (status.currentFen != lastCoachFen_) {
        lastCoachFen_ = status.currentFen;
        coachRevealHidden_ = false;
    }

    drawBoardOverlay(cfg, status, dt, dpiScale);

    if (cfg.selectingRegion) {
        drawRegionSelector(cfg, actions, dpiScale);
    }

    float targetPanel = cfg.showPanel ? 1.0f : 0.0f;
    panelAnim_ += (targetPanel - panelAnim_) * std::min(1.0f, dt * 12.0f);
    if (panelAnim_ > 0.02f) {
        drawControlPanel(cfg, status, actions, outPanelRect, dt, dpiScale, boldFont, pieceTextures);
    } else {
        outPanelRect.active = false;
    }
}

void HudRenderer::drawBoardOverlay(const OverlayConfig& cfg, const OverlayStatus& status, float dt, float dpiScale) {
    if (!status.boardLocked || !status.boardRect.valid || !status.boardVisible) return;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const BoardRect& r = status.boardRect;
    float sq = static_cast<float>(r.size) / 8.0f;
    float pulse = 0.5f + 0.5f * std::sin(pulseClock_ * 4.2f);

    if (cfg.showBoardBounds) {
        ImU32 bracketCol = status.calibrated
            ? IM_COL32(34, 211, 102, 200)
            : (cfg.autoDetectBoard ? IM_COL32(251, 191, 36, 200) : IM_COL32(56, 189, 248, 200));
        ImU32 glowCol = status.calibrated
            ? IM_COL32(34, 211, 102, 48)
            : IM_COL32(56, 189, 248, 48);
        float arm = std::max(16.0f * dpiScale, sq * 0.34f);
        float x0 = static_cast<float>(r.x);
        float y0 = static_cast<float>(r.y);
        float x1 = x0 + r.size;
        float y1 = y0 + r.size;
        float t = 2.8f * dpiScale;

        auto drawCorner = [&](ImVec2 c, ImVec2 dx, ImVec2 dy) {
            dl->AddLine(c, ImVec2(c.x + dx.x, c.y + dx.y), glowCol, t * 2.4f);
            dl->AddLine(c, ImVec2(c.x + dy.x, c.y + dy.y), glowCol, t * 2.4f);
            dl->AddLine(c, ImVec2(c.x + dx.x, c.y + dx.y), bracketCol, t);
            dl->AddLine(c, ImVec2(c.x + dy.x, c.y + dy.y), bracketCol, t);
        };
        drawCorner(ImVec2(x0, y0), ImVec2(arm, 0), ImVec2(0, arm));
        drawCorner(ImVec2(x1, y0), ImVec2(-arm, 0), ImVec2(0, arm));
        drawCorner(ImVec2(x0, y1), ImVec2(arm, 0), ImVec2(0, -arm));
        drawCorner(ImVec2(x1, y1), ImVec2(-arm, 0), ImVec2(0, -arm));
    }

    bool showForSide = true;
    if (cfg.myColor == 0) {
        char mySide = cfg.flipped ? 'b' : 'w';
        if (status.sideToMove != mySide) showForSide = false;
    } else if (cfg.myColor == 1 && status.sideToMove != 'w') {
        showForSide = false;
    } else if (cfg.myColor == 2 && status.sideToMove != 'b') {
        showForSide = false;
    }

    if (cfg.showEvalBar && !status.analysis.lines.empty() && status.analysis.fen == status.currentFen) {
        const PvLine& best = status.analysis.lines.front();
        double targetFrac = 0.5;
        if (best.isMate) {
            int wm = (status.analysis.sideToMove == 'w') ? best.mateIn : -best.mateIn;
            targetFrac = (wm > 0) ? 0.98 : 0.02;
        } else {
            int whiteCp = (status.analysis.sideToMove == 'w') ? best.scoreCp : -best.scoreCp;
            targetFrac = 0.5 + 0.5 * std::tanh(static_cast<double>(whiteCp) / 420.0);
            targetFrac = std::clamp(targetFrac, 0.04, 0.96);
        }

        displayedWhiteFrac_ += (static_cast<float>(targetFrac) - displayedWhiteFrac_) * std::min(1.0f, dt * 8.5f);

        float barW = 20.0f * dpiScale;
        float barX0 = std::max(6.0f, static_cast<float>(r.x) - barW - 8.0f * dpiScale);
        float barY0 = static_cast<float>(r.y);
        float barY1 = barY0 + r.size;

        dl->AddRectFilled(ImVec2(barX0 - 2, barY0 - 2), ImVec2(barX0 + barW + 2, barY1 + 2), IM_COL32(10, 14, 22, 235), 5.0f);
        dl->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX0 + barW, barY1), IM_COL32(34, 38, 48, 240), 4.0f);

        float whiteH = r.size * displayedWhiteFrac_;
        if (!cfg.flipped) {
            dl->AddRectFilled(ImVec2(barX0, barY1 - whiteH), ImVec2(barX0 + barW, barY1), IM_COL32(240, 243, 248, 245), 4.0f);
        } else {
            dl->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX0 + barW, barY0 + whiteH), IM_COL32(240, 243, 248, 245), 4.0f);
        }
        dl->AddRect(ImVec2(barX0, barY0), ImVec2(barX0 + barW, barY1), IM_COL32(255, 255, 255, 45), 4.0f);

        std::string evalStr = formatScore(best, status.analysis.sideToMove);
        ImVec2 txtSize = ImGui::CalcTextSize(evalStr.c_str());
        float labelY = (displayedWhiteFrac_ >= 0.5f) ? (barY1 - txtSize.y - 6.0f) : (barY0 + 6.0f);
        if (cfg.flipped) {
            labelY = (displayedWhiteFrac_ >= 0.5f) ? (barY0 + 6.0f) : (barY1 - txtSize.y - 6.0f);
        }
        dl->AddRectFilled(
            ImVec2(barX0 - 6, labelY - 3),
            ImVec2(barX0 + std::max(barW + 6, txtSize.x + 10), labelY + txtSize.y + 3),
            IM_COL32(12, 16, 24, 235),
            4.0f
        );
        dl->AddText(ImVec2(barX0 + 2, labelY), IM_COL32(242, 246, 252, 255), evalStr.c_str());
    }

    if (cfg.coachMode && cfg.showArrows && showForSide && status.coachDecision.active) {
        const CoachDecision& cd = status.coachDecision;
        auto drawCoachMove = [&](const std::string& uci, ImU32 arrowCol, ImU32 sqFill, ImU32 sqBorder, float thicknessScale, int badge) {
            if (uci.size() < 4) return;
            int fr, fc, tr, tc;
            if (!uciToBoardRC(uci.substr(0, 2), fr, fc)) return;
            if (!uciToBoardRC(uci.substr(2, 2), tr, tc)) return;

            auto drawSqHighlight = [&](int rr, int cc) {
                int sr = cfg.flipped ? (7 - rr) : rr;
                int sc = cfg.flipped ? (7 - cc) : cc;
                ImVec2 p0(r.x + sc * sq, r.y + sr * sq);
                ImVec2 p1(p0.x + sq, p0.y + sq);
                dl->AddRectFilled(p0, p1, sqFill);
                dl->AddRect(p0, p1, sqBorder, 2.0f, 0, 2.4f * dpiScale);
            };
            drawSqHighlight(fr, fc);
            drawSqHighlight(tr, tc);

            ImVec2 fromPt = squareCenter(r, fr, fc, cfg.flipped);
            ImVec2 toPt = squareCenter(r, tr, tc, cfg.flipped);
            char promo = (uci.size() >= 5) ? uci[4] : 0;
            float baseW = std::clamp(sq * 0.16f, 6.0f, 15.0f) * thicknessScale;
            float headLen = std::clamp(sq * 0.34f, 14.0f, 30.0f) * thicknessScale;
            drawArrow(dl, fromPt, toPt, arrowCol, baseW, headLen, promo, badge);
        };

        if (coachRevealHidden_ && !cd.hiddenBestUci.empty() && cd.hiddenBestUci != cd.recommendedUci) {
            drawCoachMove(cd.hiddenBestUci,
                toCol32(ImVec4(0.655f, 0.545f, 0.980f, 1.0f), cfg.arrowOpacity),
                IM_COL32(167, 139, 250, 38),
                IM_COL32(167, 139, 250, 190),
                0.85f, 0);
        }

        if (cfg.coachArrowCount >= 2 && !cd.secondUci.empty() && cd.secondUci != cd.recommendedUci && !cd.isTrapTest) {
            drawCoachMove(cd.secondUci,
                toCol32(rankBaseColor(1), cfg.arrowOpacity * 0.92f),
                IM_COL32(56, 189, 248, 30),
                IM_COL32(56, 189, 248, 175),
                0.84f, 2);
        }

        if (cd.isTrapTest && !coachRevealHidden_) {
            drawCoachMove(cd.recommendedUci,
                toCol32(ImVec4(0.984f, 0.749f, 0.141f, 1.0f), cfg.arrowOpacity),
                IM_COL32(251, 191, 36, 45),
                IM_COL32(251, 191, 36, 210),
                1.0f, 0);
        } else {
            drawCoachMove(cd.recommendedUci,
                toCol32(rankBaseColor(0), cfg.arrowOpacity),
                IM_COL32(34, 211, 102, 42),
                IM_COL32(34, 211, 102, static_cast<int>(140 + 95 * pulse)),
                1.0f, (cfg.coachArrowCount >= 2 && !cd.secondUci.empty()) ? 1 : 0);
        }

        if (cfg.coachShowBoardBox) {
            float boxW = std::clamp(static_cast<float>(r.size), 280.0f * dpiScale, 520.0f * dpiScale);
            float padX = 10.0f * dpiScale;
            float padY = 8.0f * dpiScale;
            char hdrBuf[120];
            std::snprintf(hdrBuf, sizeof(hdrBuf), "Legitimate (%d Elo • %%%.0f) • %s",
                cfg.coachTargetElo, cfg.coachPlayerAccuracy, cd.headline.c_str());

            float lineH = ImGui::GetTextLineHeight();
            ImVec2 noteSz = ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), boxW - padX * 2, boxW - padX * 2, cd.coachNote.c_str());
            float threatH = cd.threatWarning.empty() ? 0.0f : (lineH + 6.0f * dpiScale);
            float boxH = padY * 2 + lineH + 4.0f * dpiScale + noteSz.y + threatH;

            float dispH = ImGui::GetIO().DisplaySize.y;
            float bx = static_cast<float>(r.x);
            float by = (r.y + r.size + boxH + 10.0f < dispH) ? (r.y + r.size + 8.0f) : std::max(8.0f, static_cast<float>(r.y) - boxH - 8.0f);

            ImVec2 b0(bx, by);
            ImVec2 b1(bx + boxW, by + boxH);
            ImU32 borderCol = !cd.threatWarning.empty() ? IM_COL32(239, 68, 68, 220)
                            : cd.isTrapTest ? IM_COL32(251, 191, 36, 200)
                                            : IM_COL32(34, 211, 102, 180);
            dl->AddRectFilled(b0, b1, IM_COL32(12, 16, 24, 232), 8.0f);
            dl->AddRect(b0, b1, borderCol, 8.0f, 0, 1.8f);

            float curY = by + padY;
            ImU32 hdrCol = cd.isTrapTest ? IM_COL32(251, 191, 36, 255) : IM_COL32(56, 189, 248, 255);
            dl->AddText(ImVec2(bx + padX, curY), hdrCol, hdrBuf);
            curY += lineH + 4.0f * dpiScale;
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(bx + padX, curY), IM_COL32(236, 242, 248, 255),
                cd.coachNote.c_str(), nullptr, boxW - padX * 2);
            curY += noteSz.y + 4.0f * dpiScale;
            if (!cd.threatWarning.empty()) {
                dl->AddText(ImVec2(bx + padX, curY), IM_COL32(252, 105, 110, 255), cd.threatWarning.c_str());
            }
        }
    } else if (cfg.showArrows && showForSide && !status.analysis.lines.empty() &&
               status.analysis.fen == status.currentFen &&
               status.analysis.sideToMove == status.sideToMove &&
               (!status.analysis.searching || status.analysis.maxDepth >= 12)) {
        int maxAllowed = std::clamp(cfg.arrowCount, 1, 10);
        std::vector<const PvLine*> linesToDraw;
        linesToDraw.reserve(maxAllowed);
        for (const PvLine& line : status.analysis.lines) {
            if (static_cast<int>(linesToDraw.size()) >= maxAllowed) break;
            if (line.uciMove.size() < 4) continue;
            int fr = 0, fc = 0, tr = 0, tc = 0;
            if (!uciToBoardRC(line.uciMove.substr(0, 2), fr, fc)) continue;
            if (!uciToBoardRC(line.uciMove.substr(2, 2), tr, tc)) continue;
            if (status.fenValid) {
                char piece = status.detectedBoard[fr][fc];
                bool isWhitePiece = (piece >= 'A' && piece <= 'Z');
                bool isBlackPiece = (piece >= 'a' && piece <= 'z');
                if ((status.sideToMove == 'w' && !isWhitePiece) ||
                    (status.sideToMove == 'b' && !isBlackPiece)) {
                    continue;
                }
            }
            bool dup = false;
            for (const PvLine* existing : linesToDraw) {
                if (existing->uciMove == line.uciMove) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                linesToDraw.push_back(&line);
            }
        }

        int count = static_cast<int>(linesToDraw.size());
        bool showBadges = (count > 3);

        for (int i = count - 1; i >= 0; --i) {
            const PvLine& line = *linesToDraw[i];
            int fr = 0, fc = 0, tr = 0, tc = 0;
            uciToBoardRC(line.uciMove.substr(0, 2), fr, fc);
            uciToBoardRC(line.uciMove.substr(2, 2), tr, tc);

            if (i == 0) {
                int ringAlpha = static_cast<int>(130 + 95 * pulse);
                auto drawSqHighlight = [&](int rr, int cc, ImU32 fillCol, ImU32 borderCol) {
                    int sr = cfg.flipped ? (7 - rr) : rr;
                    int sc = cfg.flipped ? (7 - cc) : cc;
                    ImVec2 p0(r.x + sc * sq, r.y + sr * sq);
                    ImVec2 p1(p0.x + sq, p0.y + sq);
                    dl->AddRectFilled(p0, p1, fillCol);
                    dl->AddRect(p0, p1, borderCol, 2.0f, 0, 2.4f * dpiScale);
                };
                drawSqHighlight(fr, fc, IM_COL32(34, 211, 102, 34), IM_COL32(34, 211, 102, ringAlpha));
                drawSqHighlight(tr, tc, IM_COL32(34, 211, 102, 58), IM_COL32(34, 211, 102, std::min(255, ringAlpha + 35)));
            }

            ImVec2 fromPt = squareCenter(r, fr, fc, cfg.flipped);
            ImVec2 toPt = squareCenter(r, tr, tc, cfg.flipped);
            char promo = (line.uciMove.size() >= 5) ? line.uciMove[4] : 0;

            float rankScale = std::max(0.45f, 1.0f - i * 0.08f);
            float baseW = std::clamp(sq * 0.16f, 6.0f, 15.0f) * rankScale;
            float headLen = std::clamp(sq * 0.34f, 14.0f, 30.0f) * std::max(0.65f, rankScale);
            float alphaFactor = cfg.arrowOpacity * std::max(0.55f, 1.0f - i * 0.05f);
            ImU32 arrowCol = toCol32(rankBaseColor(i), alphaFactor);

            drawArrow(dl, fromPt, toPt, arrowCol, baseW, headLen, promo, showBadges ? (i + 1) : 0);
        }
    }
}

void HudRenderer::drawRegionSelector(OverlayConfig& cfg, OverlayActions& actions, float dpiScale) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImGuiIO& io = ImGui::GetIO();

    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(5, 8, 14, 90));

    const char* msg = "Sürükleyerek 8x8 satranç tahtasını seçin (Otomatik hizalama açık | İptal: ESC)";
    ImVec2 ts = ImGui::CalcTextSize(msg);
    ImVec2 bannerPos((io.DisplaySize.x - ts.x) * 0.5f, 40.0f * dpiScale);
    dl->AddRectFilled(
        ImVec2(bannerPos.x - 20, bannerPos.y - 12),
        ImVec2(bannerPos.x + ts.x + 20, bannerPos.y + ts.y + 12),
        IM_COL32(12, 16, 26, 242),
        10.0f
    );
    dl->AddRect(
        ImVec2(bannerPos.x - 20, bannerPos.y - 12),
        ImVec2(bannerPos.x + ts.x + 20, bannerPos.y + ts.y + 12),
        IM_COL32(56, 189, 248, 200),
        10.0f
    );
    dl->AddText(bannerPos, IM_COL32(240, 248, 255, 255), msg);

    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        dragging_ = false;
        cfg.selectingRegion = false;
        return;
    }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging_ = true;
        dragStartX_ = io.MousePos.x;
        dragStartY_ = io.MousePos.y;
        dragEndX_ = dragStartX_;
        dragEndY_ = dragStartY_;
    }

    if (dragging_) {
        dragEndX_ = io.MousePos.x;
        dragEndY_ = io.MousePos.y;

        float dx = dragEndX_ - dragStartX_;
        float dy = dragEndY_ - dragStartY_;
        float side = std::max(std::abs(dx), std::abs(dy));
        float x0 = (dx >= 0) ? dragStartX_ : (dragStartX_ - side);
        float y0 = (dy >= 0) ? dragStartY_ : (dragStartY_ - side);

        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + side, y0 + side), IM_COL32(56, 189, 248, 38));
        dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + side, y0 + side), IM_COL32(56, 189, 248, 245), 0.0f, 0, 2.5f * dpiScale);

        if (side >= 64.0f) {
            float sq = side / 8.0f;
            for (int k = 1; k <= 7; ++k) {
                dl->AddLine(ImVec2(x0 + k * sq, y0), ImVec2(x0 + k * sq, y0 + side), IM_COL32(255, 255, 255, 95), 1.0f);
                dl->AddLine(ImVec2(x0, y0 + k * sq), ImVec2(x0 + side, y0 + k * sq), IM_COL32(255, 255, 255, 95), 1.0f);
            }
        }

        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            dragging_ = false;
            cfg.selectingRegion = false;
            if (side >= 160.0f) {
                actions.manualRect.x = static_cast<int>(std::round(x0));
                actions.manualRect.y = static_cast<int>(std::round(y0));
                actions.manualRect.size = static_cast<int>(std::round(side));
                actions.manualRect.valid = true;
                actions.manualRectCommitted = true;
                cfg.autoDetectBoard = false;
                actions.configChanged = true;
            }
        }
    }
}

bool HudRenderer::animatedToggle(const char* strId, const char* label, bool* v, float dt, float dpiScale) {
    ImGui::PushID(strId);
    auto it = toggleAnims_.find(strId);
    if (it == toggleAnims_.end()) {
        it = toggleAnims_.emplace(strId, *v ? 1.0f : 0.0f).first;
    }
    float& t = it->second;
    float target = *v ? 1.0f : 0.0f;
    t += (target - t) * std::min(1.0f, dt * 14.0f);

    float h = 22.0f * dpiScale;
    float w = 42.0f * dpiScale;
    ImVec2 p = ImGui::GetCursorScreenPos();

    bool pressed = ImGui::InvisibleButton("##toggle", ImVec2(w, h));
    if (pressed) {
        *v = !(*v);
    }
    bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec4 offCol(0.18f, 0.22f, 0.30f, 1.0f);
    ImVec4 onCol(0.133f, 0.827f, 0.400f, 1.0f);
    ImVec4 bg(
        offCol.x + (onCol.x - offCol.x) * t,
        offCol.y + (onCol.y - offCol.y) * t,
        offCol.z + (onCol.z - offCol.z) * t,
        hovered ? 1.0f : 0.90f
    );
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::ColorConvertFloat4ToU32(bg), h * 0.5f);

    float radius = h * 0.38f;
    float cx = p.x + h * 0.5f + t * (w - h);
    float cy = p.y + h * 0.5f;
    dl->AddCircleFilled(ImVec2(cx, cy), radius, IM_COL32(248, 250, 252, 255));

    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::PopID();
    return pressed;
}

void HudRenderer::drawMiniBoard(const OverlayStatus& status, bool flipped, float boardPx) {
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float sq = boardPx / 8.0f;
    ImVec2 mouse = ImGui::GetIO().MousePos;
    const char* hoverText = nullptr;
    static char hoverBuf[64];

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            int r = flipped ? (7 - sr) : sr;
            int c = flipped ? (7 - sc) : sc;
            bool light = ((sr + sc) % 2) == 0;
            ImU32 sqCol = light ? IM_COL32(215, 212, 194, 255) : IM_COL32(106, 134, 88, 255);

            ImVec2 a(p0.x + sc * sq, p0.y + sr * sq);
            ImVec2 b(a.x + sq, a.y + sq);
            dl->AddRectFilled(a, b, sqCol);

            char piece = status.detectedBoard[r][c];
            bool validPiece = (piece >= 'A' && piece <= 'Z') || (piece >= 'a' && piece <= 'z');

            if (mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y) {
                char sqName[3] = {static_cast<char>('a' + c), static_cast<char>('8' - r), 0};
                if (validPiece) {
                    bool isW = (piece >= 'A' && piece <= 'Z');
                    std::snprintf(hoverBuf, sizeof(hoverBuf), "%s: %s %s", sqName, isW ? "Beyaz" : "Siyah", turkishPieceName(piece));
                } else {
                    std::snprintf(hoverBuf, sizeof(hoverBuf), "%s: Boş", sqName);
                }
                hoverText = hoverBuf;
            }

            if (validPiece) {
                drawPiecePill(dl, a, sq, piece);
            }
        }
    }
    dl->AddRect(p0, ImVec2(p0.x + boardPx, p0.y + boardPx), IM_COL32(255, 255, 255, 90), 2.0f);
    ImGui::Dummy(ImVec2(boardPx, boardPx));
    if (hoverText && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", hoverText);
    }
}

void HudRenderer::drawConfigTab(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, float dpiScale) {
    ImGui::BeginChild("##cfg_info", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    {
        ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "Aktif Profil: %s", cfg.activeProfile.c_str());
        ImGui::TextDisabled("Tüm değişiklikler otomatik olarak 'last_config.ini' dosyasına kaydedilir\nve program her açıldığında son ayarlarınla başlar.");
    }
    ImGui::EndChild();

    ImGui::Spacing();

    ImGui::SetNextItemWidth(220.0f * dpiScale);
    ImGui::InputText("Profil Adı", profileNameBuf_, sizeof(profileNameBuf_));
    ImGui::SameLine();
    if (ImGui::Button("Profili Kaydet")) {
        actions.saveProfileRequested = true;
        actions.saveProfileName = profileNameBuf_;
    }
    ImGui::SameLine();
    if (ImGui::Button("Varsayılana Sıfırla")) {
        actions.resetDefaultConfig = true;
    }

    ImGui::Separator();
    ImGui::Text("Kayıtlı Profiller (%d):", static_cast<int>(status.savedProfiles.size()));

    ImGui::BeginChild("##profiles_list", ImVec2(0.0f, 180.0f * dpiScale), ImGuiChildFlags_Borders);
    if (status.savedProfiles.empty()) {
        ImGui::TextDisabled("Henüz özel profil kaydedilmedi. Yukarıdan isim girip kaydedebilirsiniz.");
    } else {
        for (const auto& name : status.savedProfiles) {
            ImGui::PushID(name.c_str());
            bool isActive = (name == cfg.activeProfile);
            if (isActive) {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "● %s", name.c_str());
            } else {
                ImGui::Text("  %s", name.c_str());
            }
            ImGui::SameLine(230.0f * dpiScale);
            if (ImGui::Button("Yükle")) {
                actions.loadProfileRequested = true;
                actions.loadProfileName = name;
            }
            ImGui::SameLine();
            if (ImGui::Button("Güncelle")) {
                actions.saveProfileRequested = true;
                actions.saveProfileName = name;
            }
            ImGui::SameLine();
            if (ImGui::Button("Sil")) {
                actions.deleteProfileRequested = true;
                actions.deleteProfileName = name;
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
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

void HudRenderer::drawGameReviewTab(const OverlayStatus& status, OverlayActions& actions, float dt, float dpiScale, float panelW, const std::array<void*, 12>& pieceTextures) {
    const GameReviewResult& rev = status.gameReview;

    if (rev.totalPlies > 0 && rev.totalPlies != lastTotalPliesSeen_) {
        lastTotalPliesSeen_ = rev.totalPlies;
        selectedReviewPly_ = 0;
        lastSelectedPly_ = -2;
        autoPlayReview_ = false;
        activeClassFilter_ = -1;
    }

    // Source selector (unique ## IDs prevent Dear ImGui conflicting ID errors!)
    struct ModeBtn { const char* lbl; const char* id; };
    const ModeBtn srcModes[4] = {
        {"Chess.com Linki", "##mode_url"},
        {"Son Maçlarım", "##mode_recent"},
        {"Bot Maçı", "##mode_bot"},
        {"Kariyer & Hile Analizi", "##mode_career"}
    };
    for (int mi = 0; mi < 4; ++mi) {
        if (mi > 0) ImGui::SameLine();
        bool active = (reviewSourceMode_ == mi);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.133f, 0.560f, 0.360f, 0.96f));
        }
        char fullLbl[64];
        std::snprintf(fullLbl, sizeof(fullLbl), "%s%s", srcModes[mi].lbl, srcModes[mi].id);
        if (ImGui::Button(fullLbl)) {
            reviewSourceMode_ = mi;
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    }
    ImGui::Spacing();

    if (reviewSourceMode_ == 0) {
        ImGui::SetNextItemWidth(panelW - 180.0f * dpiScale);
        ImGui::InputTextWithHint("##url_in", "https://www.chess.com/game/live/...", urlBuf_, sizeof(urlBuf_));
        ImGui::SameLine();
        if (ImGui::Button("Linkten Analiz Et##btn_url_go")) {
            actions.analyzeUrlRequested = true;
            actions.analyzeUrlInput = urlBuf_;
        }
        ImGui::TextDisabled("Not: Bot maçları (/game/computer/) için yukarıdaki 'Bot Maçı' butonunu kullan.");
    } else if (reviewSourceMode_ == 1) {
        ImGui::SetNextItemWidth(210.0f * dpiScale);
        ImGui::InputTextWithHint("##user_in", "Chess.com kullanıcı adı...", usernameBuf_, sizeof(usernameBuf_));
        ImGui::SameLine();
        if (ImGui::Button("Son Maçları Getir##btn_fetch_games")) {
            actions.fetchUserGamesRequested = true;
            actions.fetchUsernameInput = usernameBuf_;
        }
        ImGui::SameLine();
        if (ImGui::Button("Kariyer Analizi##btn_jump_career")) {
            static const int kScopes[5] = {10, 20, 50, 100, 0};
            reviewSourceMode_ = 3;
            actions.analyzePlayerRequested = true;
            actions.analyzePlayerUsername = usernameBuf_;
            actions.analyzePlayerScopeGames = kScopes[std::clamp(playerScopeIdx_, 0, 4)];
        }
        if (status.fetchingGames) {
            ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "Maçlar getiriliyor...");
        }
        if (!status.fetchedGames.empty()) {
            ImGui::BeginChild("##fetched_games", ImVec2(0.0f, 110.0f * dpiScale), ImGuiChildFlags_Borders);
            for (int i = 0; i < static_cast<int>(status.fetchedGames.size()); ++i) {
                const auto& g = status.fetchedGames[i];
                ImGui::PushID(3000 + i);
                char label[256];
                std::snprintf(label, sizeof(label), "%s (%s) vs %s (%s)  [%s]  %s",
                    g.white.c_str(), g.whiteElo.c_str(), g.black.c_str(), g.blackElo.c_str(),
                    g.result.c_str(), g.date.c_str());
                if (ImGui::Selectable(label, false)) {
                    actions.analyzePgnRequested = true;
                    actions.analyzePgnInput = g.pgn;
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
    } else if (reviewSourceMode_ == 2) {
        ImGui::BeginChild("##bot_rec_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
        {
            ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "1) Canlı Oynanan Bot Maçı Kaydı (Otomatik)");
            ImGui::Text("Kaydedilen Hamle: %d yarım-hamle", status.liveRecordedPlies);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.110f, 0.560f, 0.340f, 0.96f));
            if (ImGui::Button("Canlı Bot Maçını Analiz Et##btn_live_bot")) {
                actions.analyzeLiveBotGameRequested = true;
            }
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (ImGui::Button("Kaydı Sıfırla##btn_reset_bot")) {
                actions.resetLiveBotGameRequested = true;
            }
            ImGui::TextDisabled("Tahtada oynadığın her hamle otomatik kaydedilir; maç bitince tek tıkla doğruluk oranını ölç.");
        }
        ImGui::EndChild();

        ImGui::Spacing();

        ImGui::BeginChild("##bot_clip_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
        {
            ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "2) Chess.com Bot Maçı (1 Tık Panodan İçe Aktar)");
            ImGui::TextWrapped("Chess.com'da bot maçı bitince sağ alttaki Paylaş simgesine basıp 'PGN Kopyala' de, sonra aşağıdaki butona tıkla:");
            if (ImGui::Button("Panodaki Bot Maçını Analiz Et##btn_clip_bot")) {
                const char* clip = ImGui::GetClipboardText();
                if (clip && clip[0] != '\0') {
                    actions.analyzePgnRequested = true;
                    actions.analyzePgnInput = clip;
                }
            }
        }
        ImGui::EndChild();
    } else {
        const PlayerAnalysisResult& pa = status.playerAnalysis;
        static const char* kScopeNames[5] = {"10 Maç", "20 Maç", "50 Maç", "100 Maç", "Tüm Kariyer"};
        static const int kScopeCounts[5] = {10, 20, 50, 100, 0};

        ImGui::SetNextItemWidth(260.0f * dpiScale);
        ImGui::InputTextWithHint("##player_in", "Chess.com kullanıcı adı...", usernameBuf_, sizeof(usernameBuf_));
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.110f, 0.560f, 0.340f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.150f, 0.700f, 0.420f, 1.0f));
        if (ImGui::Button("Kariyer & Hile Analiz Et")) {
            actions.analyzePlayerRequested = true;
            actions.analyzePlayerUsername = usernameBuf_;
            actions.analyzePlayerScopeGames = kScopeCounts[std::clamp(playerScopeIdx_, 0, 4)];
        }
        ImGui::PopStyleColor(2);

        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Kapsam:");
        for (int si = 0; si < 5; ++si) {
            ImGui::SameLine();
            bool sel = (playerScopeIdx_ == si);
            if (sel) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.133f, 0.560f, 0.360f, 0.98f));
            }
            if (ImGui::SmallButton(kScopeNames[si])) {
                playerScopeIdx_ = si;
            }
            if (sel) {
                ImGui::PopStyleColor();
            }
        }

        if (!pa.errorMsg.empty()) {
            ImGui::TextColored(ImVec4(0.984f, 0.443f, 0.522f, 1.0f), "Hata: %s", pa.errorMsg.c_str());
        } else if (pa.running) {
            float frac = 0.0f;
            if (pa.totalGames > 0) {
                float gameBase = static_cast<float>(std::max(0, pa.currentGame - 1)) / pa.totalGames;
                float plyFrac = (pa.totalPlies > 0) ? (static_cast<float>(pa.currentPly) / pa.totalPlies) / pa.totalGames : 0.0f;
                frac = std::clamp(gameBase + plyFrac, 0.0f, 1.0f);
            }
            ImGui::ProgressBar(frac, ImVec2(panelW - 118.0f * dpiScale, 20.0f * dpiScale), pa.statusMsg.c_str());
            ImGui::SameLine();
            if (ImGui::Button("Durdur")) {
                actions.cancelPlayerAnalysis = true;
            }
        }

        if (pa.complete) {
            ImGui::Separator();

            // 1. Profile Header Card with Chess.com Avatar
            ImGui::BeginChild("##player_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
            {
                float avSz = 78.0f * dpiScale;
                ImVec2 avPos = ImGui::GetCursorScreenPos();
                ImDrawList* dl = ImGui::GetWindowDrawList();
                if (status.playerAvatarTex != nullptr) {
                    ImTextureID tid = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(status.playerAvatarTex));
                    dl->AddImageRounded(ImTextureRef(tid), avPos, ImVec2(avPos.x + avSz, avPos.y + avSz),
                        ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 255), 10.0f * dpiScale);
                    dl->AddRect(avPos, ImVec2(avPos.x + avSz, avPos.y + avSz), IM_COL32(56, 189, 248, 180), 10.0f * dpiScale, 0, 1.8f);
                } else {
                    dl->AddRectFilled(avPos, ImVec2(avPos.x + avSz, avPos.y + avSz), IM_COL32(28, 38, 56, 255), 10.0f * dpiScale);
                    dl->AddRect(avPos, ImVec2(avPos.x + avSz, avPos.y + avSz), IM_COL32(90, 120, 160, 160), 10.0f * dpiScale, 0, 1.5f);
                    char initCh[2] = {pa.profile.username.empty() ? '?' : static_cast<char>(std::toupper(static_cast<unsigned char>(pa.profile.username[0]))), 0};
                    float fs = avSz * 0.45f;
                    ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, 100.0f, 0.0f, initCh);
                    dl->AddText(ImGui::GetFont(), fs,
                        ImVec2(avPos.x + (avSz - ts.x) * 0.5f, avPos.y + (avSz - ts.y) * 0.5f),
                        IM_COL32(220, 232, 248, 255), initCh);
                }
                ImGui::Dummy(ImVec2(avSz, avSz));
                ImGui::SameLine();

                ImGui::BeginGroup();
                {
                    if (!pa.profile.title.empty()) {
                        ImGui::TextColored(ImVec4(0.976f, 0.550f, 0.120f, 1.0f), "[%s]", pa.profile.title.c_str());
                        ImGui::SameLine();
                    }
                    ImGui::TextColored(ImVec4(0.95f, 0.97f, 1.0f, 1.0f), "%s", pa.profile.username.c_str());
                    if (!pa.profile.displayName.empty() && pa.profile.displayName != pa.profile.username) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(%s)", pa.profile.displayName.c_str());
                    }
                    if (!pa.profile.countryCode.empty()) {
                        ImGui::SameLine();
                        ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), " • Ülke: %s", pa.profile.countryCode.c_str());
                    }
                    if (!pa.profile.league.empty()) {
                        ImGui::SameLine();
                        ImGui::TextDisabled(" • Lig: %s", pa.profile.league.c_str());
                    }

                    if (pa.profile.status.find("fair_play") != std::string::npos) {
                        ImGui::TextColored(ImVec4(0.984f, 0.300f, 0.350f, 1.0f), "DURUM: CHESS.COM FAIR PLAY BANLI HESAP!");
                    } else {
                        ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "Klasman: %s", pa.tierLabel.c_str());
                    }

                    ImGui::Text("Rapid: %d (En İyi %d)  |  Blitz: %d (En İyi %d)  |  Bullet: %d",
                        pa.profile.rapidRating, pa.profile.rapidBest,
                        pa.profile.blitzRating, pa.profile.blitzBest,
                        pa.profile.bulletRating);
                    ImGui::TextDisabled("Toplam: %d Galibiyet  •  %d Mağlubiyet  •  %d Berabere  •  Bulmaca Zirve: %d",
                        pa.profile.totalWins, pa.profile.totalLosses, pa.profile.totalDraws, pa.profile.puzzleHighest);
                }
                ImGui::EndGroup();
            }
            ImGui::EndChild();

            // 2. Career Summary & Anti-Cheat Verdict Card
            ImGui::BeginChild("##cheat_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
            {
                int scTotal = pa.scopeWins + pa.scopeDraws + pa.scopeLosses;
                int scWinPct = (scTotal > 0) ? static_cast<int>(std::lround(100.0 * pa.scopeWins / scTotal)) : 0;
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "[%s]", pa.scopeLabel.c_str());
                ImGui::SameLine();
                ImGui::Text("Toplam %d Maç (%dG-%dB-%dM | %%%d Galibiyet)  •  En Uzun Seri: %d",
                    pa.totalRecentGames, pa.scopeWins, pa.scopeDraws, pa.scopeLosses, scWinPct, pa.bestWinStreak);
                ImGui::TextDisabled("Mod Dağılımı: Rapid %d  •  Blitz %d  •  Bullet %d  •  Ortalama Hamle: %.0f",
                    pa.rapidGames, pa.blitzGames, pa.bulletGames, pa.avgMovesPerGame);

                ImGui::Separator();
                ImGui::Text("Motorla İncelenen %d Maç  •  Ortalama Doğruluk: ", pa.gamesAnalyzed);
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "%%%.1f", pa.avgAccuracy);
                ImGui::SameLine();
                ImGui::TextDisabled("(Beklenen: %%%.1f | En İyi: %%%.1f | En Düşük: %%%.1f)",
                    pa.expectedAccuracy, pa.bestGameAccuracy, pa.worstGameAccuracy);

                ImGui::Text("Oyun İçi Seviye Karşılığı: %s", pa.effectiveTier.c_str());
                ImGui::TextDisabled("Motor #1 Birebir Eşleşme: %%%.1f  •  Hata Oranı: %%%.1f  •  Maç Sapması: ±%.1f",
                    pa.top1MatchPct, pa.blunderRatePct, pa.accuracyStdDev);

                ImVec4 riskCol = (pa.cheatRiskScore >= 75) ? ImVec4(0.95f, 0.25f, 0.28f, 1.0f)
                               : (pa.cheatRiskScore >= 50) ? ImVec4(0.98f, 0.56f, 0.14f, 1.0f)
                               : (pa.cheatRiskScore >= 26) ? ImVec4(0.22f, 0.74f, 0.97f, 1.0f)
                                                           : ImVec4(0.13f, 0.83f, 0.40f, 1.0f);

                ImGui::Spacing();
                ImGui::TextColored(riskCol, "Hile / Yardım Değerlendirmesi: %s  (Risk: %%%d)",
                    pa.verdictTitle.c_str(), pa.cheatRiskScore);

                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, riskCol);
                char riskBarTxt[48];
                std::snprintf(riskBarTxt, sizeof(riskBarTxt), "Yardım / Motor Şüphesi: %%%d", pa.cheatRiskScore);
                ImGui::ProgressBar(pa.cheatRiskScore / 100.0f, ImVec2(panelW - 52.0f * dpiScale, 18.0f * dpiScale), riskBarTxt);
                ImGui::PopStyleColor();

                ImGui::TextWrapped("%s", pa.verdictDetail.c_str());
                for (const auto& f : pa.findings) {
                    ImGui::Bullet();
                    ImGui::TextWrapped("%s", f.c_str());
                }
                ImGui::TextDisabled("* Stockfish 19 istatistiksel tahminidir; resmi Chess.com kararı değildir.");
            }
            ImGui::EndChild();

            // 3. Top Openings & Clickable Analyzed Recent Games
            float halfW = (panelW - 46.0f * dpiScale) * 0.48f;
            float rightGamesW = (panelW - 46.0f * dpiScale) - halfW - 8.0f * dpiScale;
            float listH = 148.0f * dpiScale;

            ImGui::BeginChild("##top_openings", ImVec2(halfW, listH), ImGuiChildFlags_Borders);
            {
                ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "En Çok Oynadığı Açılışlar (Son %d Maç)", pa.totalRecentGames);
                ImGui::Separator();
                if (pa.topOpenings.empty()) {
                    ImGui::TextDisabled("Açılış verisi bulunamadı.");
                } else {
                    for (size_t oi = 0; oi < pa.topOpenings.size(); ++oi) {
                        const auto& op = pa.topOpenings[oi];
                        int winPct = (op.games > 0) ? static_cast<int>(std::lround(100.0 * op.wins / op.games)) : 0;
                        ImGui::Text("%d. %s", static_cast<int>(oi + 1), op.name.c_str());
                        ImGui::TextDisabled("   %d maç (%dG-%dB-%dM | %%%d galibiyet)",
                            op.games, op.wins, op.draws, op.losses, winPct);
                    }
                }
            }
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("##player_games", ImVec2(rightGamesW, listH), ImGuiChildFlags_Borders);
            {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "Analiz Edilen Maçlar (Tıkla & İncele)");
                ImGui::Separator();
                for (int si = 0; si < static_cast<int>(pa.recentSamples.size()); ++si) {
                    const auto& gs = pa.recentSamples[si];
                    ImGui::PushID(5000 + si);
                    char row[220];
                    std::snprintf(row, sizeof(row), "%%%0.1f | %s vs %s (%s) [%s]",
                        gs.accuracy, gs.color.c_str(), gs.opponent.c_str(), gs.result.c_str(), gs.timeClass.c_str());
                    if (ImGui::Selectable(row, false)) {
                        reviewSourceMode_ = 1;
                        actions.analyzePgnRequested = true;
                        actions.analyzePgnInput = gs.pgn;
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s\nMotor #1 Eşleşme: %%%d | Hata+Büyük Hata: %d\nDetaylı tahtada açmak için tıkla",
                            gs.opening.c_str(), gs.top1MatchPct, gs.blunders + gs.mistakes);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
        }
        return;
    }

    if (!status.fetchError.empty()) {
        ImGui::TextColored(ImVec4(0.984f, 0.443f, 0.522f, 1.0f), "Hata: %s", status.fetchError.c_str());
    } else if (!status.fetchStatus.empty()) {
        ImGui::TextColored(ImVec4(0.58f, 0.78f, 0.96f, 1.0f), "%s", status.fetchStatus.c_str());
    }

    if (rev.running) {
        float frac = (rev.totalPlies > 0) ? (static_cast<float>(rev.currentPly) / rev.totalPlies) : 0.0f;
        ImGui::ProgressBar(frac, ImVec2(panelW - 36.0f * dpiScale, 20.0f * dpiScale), rev.statusMsg.c_str());
        return;
    }

    if (!rev.complete || rev.moves.empty()) {
        return;
    }

    // Auto-play advance
    if (autoPlayReview_) {
        autoPlayTimer_ += dt;
        if (autoPlayTimer_ >= 0.85f) {
            autoPlayTimer_ = 0.0f;
            if (selectedReviewPly_ + 1 < static_cast<int>(rev.moves.size())) {
                ++selectedReviewPly_;
            } else {
                autoPlayReview_ = false;
            }
        }
    }

    ImGui::Separator();

    // Accuracy & Player Header + Clickable Category Badges
    ImGui::BeginChild("##review_header", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    {
        ImGui::Text("Beyaz: %s (%s)  |  Doğruluk: %%%.1f", rev.white.c_str(), rev.whiteElo.c_str(), rev.whiteAccuracy);
        ImGui::SameLine(panelW * 0.50f);
        ImGui::Text("Siyah: %s (%s)  |  Doğruluk: %%%.1f", rev.black.c_str(), rev.blackElo.c_str(), rev.blackAccuracy);

        const MoveClass order[9] = {
            MoveClass::Brilliant, MoveClass::Great, MoveClass::Best,
            MoveClass::Excellent, MoveClass::Good, MoveClass::Book,
            MoveClass::Inaccuracy, MoveClass::Mistake, MoveClass::Blunder
        };
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float rDot = 7.0f * dpiScale;
        float colWidth = (panelW - 44.0f * dpiScale) / 3.0f;

        for (int k = 0; k < 9; ++k) {
            MoveClass mc = order[k];
            int idx = static_cast<int>(mc);
            ClassVisual cv = classVisual(mc);
            bool selectedFilter = (activeClassFilter_ == idx);
            int totalMatches = rev.whiteCounts[idx] + rev.blackCounts[idx];

            ImGui::PushID(1000 + k);
            ImVec2 cp = ImGui::GetCursorScreenPos();
            if (selectedFilter) {
                dl->AddRectFilled(
                    ImVec2(cp.x - 4, cp.y - 2),
                    ImVec2(cp.x + colWidth - 6, cp.y + ImGui::GetTextLineHeight() + 4),
                    IM_COL32(34, 211, 102, 42), 5.0f);
                dl->AddRect(
                    ImVec2(cp.x - 4, cp.y - 2),
                    ImVec2(cp.x + colWidth - 6, cp.y + ImGui::GetTextLineHeight() + 4),
                    IM_COL32(34, 211, 102, 180), 5.0f);
            }

            drawClassBadge(dl, ImVec2(cp.x + rDot + 2, cp.y + ImGui::GetTextLineHeight() * 0.5f), rDot, mc);
            ImGui::SetCursorScreenPos(ImVec2(cp.x + rDot * 2.5f, cp.y));

            char itemTxt[64];
            std::snprintf(itemTxt, sizeof(itemTxt), "%s: %d / %d", cv.name, rev.whiteCounts[idx], rev.blackCounts[idx]);
            if (ImGui::Selectable(itemTxt, selectedFilter, 0, ImVec2(colWidth - rDot * 2.5f - 8.0f, 0.0f))) {
                if (activeClassFilter_ == idx) {
                    activeClassFilter_ = -1;
                } else {
                    activeClassFilter_ = idx;
                    for (int mi = 0; mi < static_cast<int>(rev.moves.size()); ++mi) {
                        if (rev.moves[mi].classification == mc) {
                            autoPlayReview_ = false;
                            selectedReviewPly_ = mi;
                            break;
                        }
                    }
                }
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s (Beyaz: %d | Siyah: %d)%s",
                    cv.name, rev.whiteCounts[idx], rev.blackCounts[idx],
                    totalMatches > 0 ? " - Tıkla ve hamleleri aç!" : "");
            }
            ImGui::PopID();

            if ((k % 3) != 2) {
                ImGui::SameLine(12.0f * dpiScale + ((k % 3) + 1) * colWidth);
            }
        }
    }
    ImGui::EndChild();

    // Expandable Numbered Chip Bar when a move category is clicked (e.g. Muhteşem 1, 2, 3...)
    if (activeClassFilter_ >= 0) {
        MoveClass fmc = static_cast<MoveClass>(activeClassFilter_);
        ClassVisual fcv = classVisual(fmc);
        std::vector<int> matchPlies;
        for (int mi = 0; mi < static_cast<int>(rev.moves.size()); ++mi) {
            if (rev.moves[mi].classification == fmc) {
                matchPlies.push_back(mi);
            }
        }

        ImGui::BeginChild("##filter_chips", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
        {
            ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "%s Hamleleri (%d):",
                fcv.name, static_cast<int>(matchPlies.size()));
            ImGui::SameLine();
            if (ImGui::SmallButton("Kapat")) {
                activeClassFilter_ = -1;
            }

            if (matchPlies.empty()) {
                ImGui::TextDisabled("Bu maçta %s hamle yok.", fcv.name);
            } else {
                float curX = 0.0f;
                float maxRowW = panelW - 50.0f * dpiScale;
                for (size_t ci = 0; ci < matchPlies.size(); ++ci) {
                    int mIdx = matchPlies[ci];
                    const auto& am = rev.moves[mIdx];
                    bool isCur = (selectedReviewPly_ == mIdx);
                    char chipBuf[64];
                    std::snprintf(chipBuf, sizeof(chipBuf), "%d: %d%s%s (%s)",
                        static_cast<int>(ci + 1),
                        am.ply.moveNumber,
                        am.ply.isWhite ? "." : "...",
                        am.ply.san.c_str(),
                        turkishPieceName(am.ply.movedPiece));

                    float btnW = ImGui::CalcTextSize(chipBuf).x + 22.0f * dpiScale;
                    if (ci > 0 && curX + btnW < maxRowW) {
                        ImGui::SameLine();
                    } else if (ci > 0) {
                        curX = 0.0f;
                    }
                    curX += btnW + 8.0f * dpiScale;

                    if (isCur) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.133f, 0.720f, 0.420f, 0.95f));
                    }
                    ImGui::PushID(2000 + static_cast<int>(ci));
                    if (ImGui::Button(chipBuf)) {
                        autoPlayReview_ = false;
                        selectedReviewPly_ = mIdx;
                    }
                    ImGui::PopID();
                    if (isCur) {
                        ImGui::PopStyleColor();
                    }
                }
            }
        }
        ImGui::EndChild();
    }

    // Left: Animated Review Board (320px) | Right: Move List
    float boardPx = 320.0f * dpiScale;
    ImGui::BeginGroup();
    {
        drawReviewBoard(rev, selectedReviewPly_, reviewFlipped_, boardPx, dt, dpiScale, pieceTextures);

        // Playback controls
        if (ImGui::Button("|<")) { autoPlayReview_ = false; selectedReviewPly_ = -1; }
        ImGui::SameLine();
        if (ImGui::Button("<")) { autoPlayReview_ = false; selectedReviewPly_ = std::max(-1, selectedReviewPly_ - 1); }
        ImGui::SameLine();
        if (ImGui::Button(autoPlayReview_ ? "Durdur" : "Oynat")) {
            if (selectedReviewPly_ + 1 >= static_cast<int>(rev.moves.size())) selectedReviewPly_ = -1;
            autoPlayReview_ = !autoPlayReview_;
            autoPlayTimer_ = 0.0f;
        }
        ImGui::SameLine();
        if (ImGui::Button(">")) { autoPlayReview_ = false; selectedReviewPly_ = std::min(static_cast<int>(rev.moves.size()) - 1, selectedReviewPly_ + 1); }
        ImGui::SameLine();
        if (ImGui::Button(">|")) { autoPlayReview_ = false; selectedReviewPly_ = static_cast<int>(rev.moves.size()) - 1; }
        ImGui::SameLine();
        if (ImGui::Button("Çevir")) { reviewFlipped_ = !reviewFlipped_; }
    }
    ImGui::EndGroup();

    ImGui::SameLine();

    // Right column: Move list + selected move evaluation note
    float rightW = std::max(210.0f * dpiScale, panelW - boardPx - 48.0f * dpiScale);
    ImGui::BeginGroup();
    {
        ImGui::BeginChild("##review_moves", ImVec2(rightW, boardPx - 58.0f * dpiScale), ImGuiChildFlags_Borders);
        ImDrawList* mDl = ImGui::GetWindowDrawList();
        for (int i = 0; i < static_cast<int>(rev.moves.size()); ++i) {
            const auto& am = rev.moves[i];
            bool sel = (i == selectedReviewPly_);

            ImGui::PushID(i);
            char rowLabel[64];
            std::snprintf(rowLabel, sizeof(rowLabel), "%d%s %s (%s)",
                am.ply.moveNumber, am.ply.isWhite ? "." : "...",
                am.ply.san.c_str(), turkishPieceName(am.ply.movedPiece));

            if (ImGui::Selectable(rowLabel, sel, 0, ImVec2(rightW - 44.0f * dpiScale, 0.0f))) {
                autoPlayReview_ = false;
                selectedReviewPly_ = i;
            }
            ImGui::SameLine();
            ImVec2 bp = ImGui::GetCursorScreenPos();
            float rB = 7.5f * dpiScale;
            drawClassBadge(mDl, ImVec2(bp.x + rB, bp.y + ImGui::GetTextLineHeight() * 0.5f), rB, am.classification);
            ImGui::Dummy(ImVec2(rB * 2.2f, ImGui::GetTextLineHeight()));
            ImGui::PopID();
        }
        ImGui::EndChild();

        // Selected move info card
        ImGui::BeginChild("##move_detail", ImVec2(rightW, 54.0f * dpiScale), ImGuiChildFlags_Borders);
        if (selectedReviewPly_ >= 0 && selectedReviewPly_ < static_cast<int>(rev.moves.size())) {
            const auto& am = rev.moves[selectedReviewPly_];
            ClassVisual cv = classVisual(am.classification);
            std::string evStr = formatWhiteCp(am.evalAfterCp, am.isMateAfter, am.mateAfter);
            ImGui::Text("%s (%s)  |  Skor: %s", am.ply.san.c_str(), cv.name, evStr.c_str());
            if (!am.bestMoveUci.empty() && am.bestMoveUci != am.ply.uci) {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "En iyi: %s  (Doğruluk %%%.0f)",
                    am.bestMoveUci.c_str(), am.accuracy);
            } else {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "Motorla birebir! (Doğruluk %%%.0f)", am.accuracy);
            }
        } else {
            ImGui::TextDisabled("Başlangıç pozisyonu (%s)", rev.result.c_str());
        }
        ImGui::EndChild();
    }
    ImGui::EndGroup();

    // Mini clickable Eval Graph across the full game
    ImGui::TextDisabled("Maç Değerlendirme Grafiği (Hamleye atlamak için tıkla):");
    ImVec2 gp = ImGui::GetCursorScreenPos();
    float gw = panelW - 36.0f * dpiScale;
    float gh = 42.0f * dpiScale;
    ImDrawList* gDl = ImGui::GetWindowDrawList();
    gDl->AddRectFilled(gp, ImVec2(gp.x + gw, gp.y + gh), IM_COL32(22, 26, 36, 240), 4.0f);
    float midY = gp.y + gh * 0.5f;
    gDl->AddLine(ImVec2(gp.x, midY), ImVec2(gp.x + gw, midY), IM_COL32(120, 130, 150, 120), 1.0f);

    int nM = static_cast<int>(rev.moves.size());
    if (nM > 0) {
        float stepW = gw / static_cast<float>(nM);
        for (int i = 0; i < nM; ++i) {
            float wf = static_cast<float>(rev.moves[i].winPctAfter / 100.0);
            float barY = gp.y + gh * (1.0f - wf);
            ImU32 col = (wf >= 0.5f) ? IM_COL32(236, 240, 248, 220) : IM_COL32(55, 62, 78, 220);
            if (wf >= 0.5f) {
                gDl->AddRectFilled(ImVec2(gp.x + i * stepW, barY), ImVec2(gp.x + (i + 1) * stepW, midY), col);
            } else {
                gDl->AddRectFilled(ImVec2(gp.x + i * stepW, midY), ImVec2(gp.x + (i + 1) * stepW, barY), col);
            }
        }
        if (selectedReviewPly_ >= 0) {
            float cx = gp.x + (selectedReviewPly_ + 0.5f) * stepW;
            gDl->AddLine(ImVec2(cx, gp.y), ImVec2(cx, gp.y + gh), IM_COL32(34, 211, 102, 255), 2.0f);
        }
    }
    gDl->AddRect(gp, ImVec2(gp.x + gw, gp.y + gh), IM_COL32(255, 255, 255, 55), 4.0f);
    ImGui::InvisibleButton("##eval_graph_btn", ImVec2(gw, gh));
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && nM > 0) {
        float relX = (ImGui::GetIO().MousePos.x - gp.x) / gw;
        int idx = std::clamp(static_cast<int>(relX * nM), 0, nM - 1);
        autoPlayReview_ = false;
        selectedReviewPly_ = idx;
    }
}

void HudRenderer::drawCoachTab(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, float dt, float dpiScale, float panelW) {
    if (!coachUserBufInit_) {
        coachUserBufInit_ = true;
        const std::string& initName = !cfg.coachUsername.empty() ? cfg.coachUsername : std::string(usernameBuf_);
        std::snprintf(coachUserBuf_, sizeof(coachUserBuf_), "%s", initName.c_str());
    }

    if (animatedToggle("tgl_coach_on", "Legitimate Koç Modu Aktif", &cfg.coachMode, dt, dpiScale)) {
        actions.applyEngineConfig = true;
        actions.configChanged = true;
    }
    ImGui::TextDisabled("%s", "   Motor önerilerini seçtiğin Elo + Doğruluk % bandına kilitler; üstü/altı motor hamlelerini eler.");

    if (animatedToggle("tgl_coach_box", "Tahta Köşesinde Koç Kutusu Göster", &cfg.coachShowBoardBox, dt, dpiScale)) {
        actions.configChanged = true;
    }
    if (animatedToggle("tgl_coach_trap", "Tuzak / Test Hamlesi (Doğruluğuna Göre Sına)", &cfg.coachTrapTests, dt, dpiScale)) {
        actions.configChanged = true;
    }

    ImGui::Separator();

    // 1. Chess.com Profile Calibration Card
    ImGui::BeginChild("##coach_cal", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    {
        ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "Chess.com Profilinden Otomatik Seviye Ölçümü (Opsiyonel)");
        ImGui::SetNextItemWidth(220.0f * dpiScale);
        ImGui::InputTextWithHint("##coach_user", "Chess.com kullanıcı adı...", coachUserBuf_, sizeof(coachUserBuf_));
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.110f, 0.560f, 0.340f, 0.96f));
        if (ImGui::Button("Seviyemi & Doğruluğumu Ölç##btn_coach_cal")) {
            actions.coachCalibrateRequested = true;
            actions.coachCalibrateUsername = coachUserBuf_;
        }
        ImGui::PopStyleColor();

        const auto& pa = status.playerAnalysis;
        if (pa.running) {
            float frac = (pa.totalGames > 0) ? (static_cast<float>(pa.currentGame) / pa.totalGames) : 0.0f;
            ImGui::ProgressBar(frac, ImVec2(panelW - 140.0f * dpiScale, 18.0f * dpiScale), pa.statusMsg.c_str());
            ImGui::SameLine();
            if (ImGui::Button("Durdur##coach_stop")) {
                actions.cancelPlayerAnalysis = true;
            }
        } else if (!pa.errorMsg.empty()) {
            ImGui::TextColored(ImVec4(0.984f, 0.443f, 0.522f, 1.0f), "Hata: %s", pa.errorMsg.c_str());
        }

        if (!cfg.coachUsername.empty()) {
            ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f),
                "Kayıtlı Profil: %s  •  Ölçülen Doğruluk: %%%.1f",
                cfg.coachUsername.c_str(), cfg.coachPlayerAccuracy);
        } else {
            ImGui::TextDisabled("Aşağıdan kendi Elo'nu, doğruluk oranını ve öneri sayısını (1 veya 2) doğrudan seçebilirsin.");
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // 2. Exact Elo, Accuracy Band & Max-2 Arrow Settings
    ImGui::BeginChild("##coach_elo", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    {
        ImGui::Text("Seçili Elo: %d (%s)", cfg.coachTargetElo, eloTierLabel(cfg.coachTargetElo));
        int sl = cfg.coachTargetElo;
        if (ImGui::SliderInt("##coach_elo_sl", &sl, 300, 2600, "%d Elo")) {
            cfg.coachTargetElo = std::clamp(((sl + 25) / 50) * 50, 300, 2600);
            actions.configChanged = true;
        }
        if (ImGui::Button("-100##ce_m100")) { cfg.coachTargetElo = std::max(300, cfg.coachTargetElo - 100); actions.configChanged = true; }
        ImGui::SameLine();
        if (ImGui::Button("-50##ce_m50")) { cfg.coachTargetElo = std::max(300, cfg.coachTargetElo - 50); actions.configChanged = true; }
        ImGui::SameLine();
        if (ImGui::Button("+50##ce_p50")) { cfg.coachTargetElo = std::min(2600, cfg.coachTargetElo + 50); actions.configChanged = true; }
        ImGui::SameLine();
        if (ImGui::Button("+100##ce_p100")) { cfg.coachTargetElo = std::min(2600, cfg.coachTargetElo + 100); actions.configChanged = true; }

        ImGui::Separator();

        float accF = static_cast<float>(cfg.coachPlayerAccuracy);
        ImGui::Text("Hedef Doğruluk Oranı: %%%.0f  (Öneriler sadece bu band içinde kalır)", accF);
        if (ImGui::SliderFloat("##coach_acc_sl", &accF, 35.0f, 98.0f, "%%%.0f Doğruluk")) {
            cfg.coachPlayerAccuracy = std::round(accF);
            actions.configChanged = true;
        }
        const int presets[5] = {50, 65, 75, 85, 92};
        for (int pi = 0; pi < 5; ++pi) {
            if (pi > 0) ImGui::SameLine();
            char pLbl[24];
            std::snprintf(pLbl, sizeof(pLbl), "%%%d##acc_pre_%d", presets[pi], pi);
            if (ImGui::SmallButton(pLbl)) {
                cfg.coachPlayerAccuracy = static_cast<double>(presets[pi]);
                actions.configChanged = true;
            }
        }

        ImGui::SameLine(panelW * 0.52f);
        ImGui::Text("Öneri Ok Sayısı:");
        for (int ac = 1; ac <= 2; ++ac) {
            ImGui::SameLine();
            bool selAc = (cfg.coachArrowCount == ac);
            if (selAc) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.133f, 0.560f, 0.360f, 0.96f));
            char acLbl[24];
            std::snprintf(acLbl, sizeof(acLbl), "%d Ok##coach_ac_%d", ac, ac);
            if (ImGui::SmallButton(acLbl)) {
                cfg.coachArrowCount = ac;
                actions.configChanged = true;
            }
            if (selAc) ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // 3. Live Coach Feedback & Threat Card
    ImGui::BeginChild("##coach_live", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
    {
        const CoachDecision& cd = status.coachDecision;
        if (!cfg.coachMode) {
            ImGui::TextDisabled("Canlı koçluk yorumları için yukarıdan 'Koç / Eğitim Modu Aktif' anahtarını aç.");
        } else if (!cd.active) {
            ImGui::TextDisabled("Tahta algılandığında canlı tehdit ve koçluk yorumu burada görünecek...");
        } else {
            if (!cd.threatWarning.empty()) {
                ImGui::TextColored(ImVec4(0.984f, 0.320f, 0.360f, 1.0f), "⚠ %s", cd.threatWarning.c_str());
                ImGui::Separator();
            }

            ImVec4 hCol = cd.isTrapTest ? ImVec4(0.984f, 0.749f, 0.141f, 1.0f) : ImVec4(0.133f, 0.827f, 0.400f, 1.0f);
            ImGui::TextColored(hCol, "%s", cd.headline.c_str());
            if (cd.recommendedUci.size() >= 4) {
                int fr = 0, fc = 0;
                const char* pn = uciToBoardRC(cd.recommendedUci.substr(0, 2), fr, fc)
                    ? turkishPieceName(status.detectedBoard[fr][fc]) : "";
                ImGui::SameLine();
                ImGui::Text(" [%s %s→%s]", pn, cd.recommendedUci.substr(0, 2).c_str(), cd.recommendedUci.substr(2).c_str());
            }
            ImGui::TextDisabled("Aktif Doğruluk Bandı: %%%d – %%%d  •  Ok Adedi: %d",
                cd.targetBandMinAcc, cd.targetBandMaxAcc, cfg.coachArrowCount);
            if (cfg.coachArrowCount >= 2 && cd.secondUci.size() >= 4) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "  |  #2 Alternatif: %s→%s",
                    cd.secondUci.substr(0, 2).c_str(), cd.secondUci.substr(2).c_str());
            }
            ImGui::TextWrapped("%s", cd.coachNote.c_str());

            if (!cd.hiddenBestUci.empty() && cd.hiddenBestUci != cd.recommendedUci) {
                ImGui::Spacing();
                const char* btnLabel = coachRevealHidden_
                    ? "Gizli Motor Hamlesini Gizle"
                    : (cd.isTrapTest ? "Test Cevabını Göster (Doğru Hamle)" : "Gizli Motor Fikrini Göster");
                if (ImGui::Button(btnLabel)) {
                    coachRevealHidden_ = !coachRevealHidden_;
                }
                if (coachRevealHidden_) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.655f, 0.545f, 0.980f, 1.0f), "Mor Ok (#1 Motor): %s", cd.hiddenBestUci.c_str());
                }
            }
        }
    }
    ImGui::EndChild();
}

void HudRenderer::drawControlPanel(
    OverlayConfig& cfg,
    const OverlayStatus& status,
    OverlayActions& actions,
    InteractiveRect& outPanelRect,
    float dt,
    float dpiScale,
    ImFont* boldFont,
    const std::array<void*, 12>& pieceTextures
) {
    float panelW = 700.0f * dpiScale;
    ImGui::SetNextWindowPos(ImVec2(24.0f * dpiScale, 24.0f * dpiScale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(panelW, 0.0f), ImGuiCond_FirstUseEver);
    float maxWinH = std::max(420.0f, ImGui::GetIO().DisplaySize.y - 40.0f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(660.0f * dpiScale, 0.0f), ImVec2(920.0f * dpiScale, maxWinH));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(panelAnim_, 0.05f, 1.0f));

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("ChessOverlay C++  |  Stockfish 19", nullptr, flags)) {
        ImVec2 pos = ImGui::GetWindowPos();
        ImVec2 sz = ImGui::GetWindowSize();
        outPanelRect = {pos.x, pos.y, sz.x, sz.y, cfg.showPanel};

        if (boldFont) ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "Canlı Satranç Analiz Asistanı");
        if (boldFont) ImGui::PopFont();

        ImGui::SameLine();
        if (cfg.antiObs) {
            ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "   [Anti-OBS: AÇIK]");
        } else {
            ImGui::TextColored(ImVec4(0.984f, 0.443f, 0.522f, 1.0f), "   [Anti-OBS: KAPALI]");
        }

        // Status card
        ImGui::BeginChild("##status_card", ImVec2(panelW - 28.0f * dpiScale, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
        {
            if (status.boardLocked && status.boardVisible) {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "● Tahta Kilitli (%dx%d)", status.boardRect.size, status.boardRect.size);
            } else if (status.boardLocked) {
                ImGui::TextColored(ImVec4(0.984f, 0.749f, 0.141f, 1.0f), "○ Tahta Geçici Gizli (Bekleniyor)");
            } else {
                ImGui::TextColored(ImVec4(0.984f, 0.749f, 0.141f, 1.0f), "○ Tahta Aranıyor...");
            }
            ImGui::SameLine();
            if (status.calibrated) {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), " | Kalibre");
            } else if (status.pieceBankCount > 0) {
                ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), " | %d PNG Seti", status.pieceBankCount);
            } else {
                ImGui::TextColored(ImVec4(0.65f, 0.70f, 0.78f, 1.0f), " | Şekil Modu");
            }
            ImGui::SameLine();
            if (status.fenValid) {
                ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), " | FEN Geçerli");
            } else if (!status.currentFen.empty()) {
                ImGui::TextColored(ImVec4(0.984f, 0.443f, 0.522f, 1.0f), " | FEN Hatalı");
            }

            ImGui::TextDisabled("Motor: %s (%d Elo)  •  Profil: %s  •  Yakalama: %.1f Hz",
                status.stockfishRunning ? "Aktif" : "HATA",
                cfg.targetElo,
                cfg.activeProfile.c_str(),
                status.captureHz);
        }
        ImGui::EndChild();

        if (ImGui::BeginTabBar("##main_tabs")) {
            // TAB 1: GENEL
            if (ImGui::BeginTabItem(" Genel ")) {
                if (ImGui::Button("Otomatik Bul (Enter)")) {
                    cfg.autoDetectBoard = true;
                    cfg.autoFlip = true;
                    actions.rescanBoard = true;
                    actions.configChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Tahtayı Seç (F3)")) {
                    cfg.autoFlip = true;
                    cfg.selectingRegion = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Yön Çevir (F6)")) {
                    cfg.flipped = !cfg.flipped;
                    cfg.autoFlip = false;
                    actions.configChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Sıra Değiş (F5)")) {
                    actions.toggleSideToMove = true;
                }

                if (ImGui::Button("Başlangıç Kalibre")) {
                    cfg.autoFlip = true;
                    actions.calibrateStartPos = true;
                }
                ImGui::SameLine();
                if (ImGui::Button(cfg.showArrows ? "Okları Kapat (F7)" : "Okları Aç (F7)")) {
                    cfg.showArrows = !cfg.showArrows;
                    actions.configChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Motoru Yenile (F8)")) {
                    actions.restartEngine = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Şimdi Analiz Et")) {
                    actions.manualAnalyzeNow = true;
                }

                ImGui::Text("Yön: %s   |   Sıra: %s",
                    cfg.flipped ? "Siyah Altta" : "Beyaz Altta",
                    status.sideToMove == 'w' ? "Beyazda" : "Siyahta");

                if (!status.lastEventMsg.empty()) {
                    ImGui::TextColored(ImVec4(0.58f, 0.78f, 0.96f, 1.0f), "Bilgi: %s", status.lastEventMsg.c_str());
                }
                if (!status.fenValid && !status.fenError.empty()) {
                    ImGui::TextColored(ImVec4(0.984f, 0.443f, 0.522f, 1.0f), "Uyarı: %s", status.fenError.c_str());
                }

                if (!status.analysis.lines.empty() && status.analysis.lines.front().hasWdl) {
                    const auto& l0 = status.analysis.lines.front();
                    int w = l0.wdlWin, d = l0.wdlDraw, l = l0.wdlLoss;
                    if (status.analysis.sideToMove == 'b') std::swap(w, l);
                    float wf = w / 1000.0f, df = d / 1000.0f;
                    ImVec2 wp = ImGui::GetCursorScreenPos();
                    float bw = panelW - 36.0f * dpiScale;
                    float bh = 18.0f * dpiScale;
                    ImDrawList* wdlDl = ImGui::GetWindowDrawList();
                    wdlDl->AddRectFilled(wp, ImVec2(wp.x + bw * wf, wp.y + bh), IM_COL32(236, 240, 248, 235), 4.0f);
                    wdlDl->AddRectFilled(ImVec2(wp.x + bw * wf, wp.y), ImVec2(wp.x + bw * (wf + df), wp.y + bh), IM_COL32(115, 128, 148, 235));
                    wdlDl->AddRectFilled(ImVec2(wp.x + bw * (wf + df), wp.y), ImVec2(wp.x + bw, wp.y + bh), IM_COL32(30, 34, 44, 240), 4.0f);
                    wdlDl->AddRect(wp, ImVec2(wp.x + bw, wp.y + bh), IM_COL32(255, 255, 255, 60), 4.0f);
                    ImGui::Dummy(ImVec2(bw, bh));
                    ImGui::TextDisabled("Kazanma Olasılığı (WDL):  Beyaz %%%.1f  |  Berabere %%%.1f  |  Siyah %%%.1f",
                        w / 10.0f, d / 10.0f, l / 10.0f);
                }

                ImGui::Separator();

                ImGui::Text("Derinlik: %d/%d  •  Hız: %.2f MN/s  •  %s",
                    status.analysis.maxDepth,
                    status.analysis.maxSelDepth,
                    status.analysis.nps / 1000000.0,
                    status.analysis.searching ? "Hesaplanıyor..." : "Tamamlandı");

                float listHeight = std::min(270.0f, std::max(120.0f, cfg.arrowCount * 28.0f)) * dpiScale;
                ImGui::BeginChild("##moves_list", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders);
                if (status.analysis.lines.empty()) {
                    ImGui::TextDisabled("Tahta algılandığında hamle önerileri burada görünecek...");
                } else {
                    for (int i = 0; i < static_cast<int>(status.analysis.lines.size()); ++i) {
                        const auto& line = status.analysis.lines[i];
                        ImVec4 col = rankBaseColor(i);
                        std::string sc = formatScore(line, status.analysis.sideToMove);

                        int fr = 0, fc = 0;
                        const char* pieceLabel = "";
                        if (line.uciMove.size() >= 4 && uciToBoardRC(line.uciMove.substr(0, 2), fr, fc)) {
                            pieceLabel = turkishPieceName(status.detectedBoard[fr][fc]);
                        }

                        ImGui::TextColored(col, "#%-2d", line.rank);
                        ImGui::SameLine();
                        if (pieceLabel[0] != '\0' && line.uciMove.size() >= 4) {
                            ImGui::Text("%-5s %s→%s", pieceLabel, line.uciMove.substr(0, 2).c_str(), line.uciMove.substr(2).c_str());
                        } else {
                            ImGui::Text("%-8s", line.uciMove.c_str());
                        }
                        ImGui::SameLine();
                        ImGui::TextColored(col, "[%s]", sc.c_str());
                        ImGui::SameLine();
                        ImGui::TextDisabled("d%d  %s", line.depth, line.pv.c_str());
                    }
                }
                ImGui::EndChild();

                ImGui::EndTabItem();
            }

            // TAB 2: MOTOR
            if (ImGui::BeginTabItem(" Motor ")) {
                bool engineChanged = false;

                ImGui::BeginChild("##elo_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
                {
                    if (boldFont) ImGui::PushFont(boldFont);
                    ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "Hedef Elo: %d  (%s)", cfg.targetElo, eloTierLabel(cfg.targetElo));
                    if (boldFont) ImGui::PopFont();

                    int sliderElo = cfg.targetElo;
                    if (ImGui::SliderInt("##elo_slider", &sliderElo, 0, 3000, "%d Elo")) {
                        cfg.targetElo = std::clamp(((sliderElo + 25) / 50) * 50, 0, 3000);
                        engineChanged = true;
                    }

                    ImGui::SetNextItemWidth(160.0f * dpiScale);
                    if (ImGui::InputInt("Elo Yaz (0-3000)", &cfg.targetElo, 50, 100)) {
                        cfg.targetElo = std::clamp(cfg.targetElo, 0, 3000);
                        engineChanged = true;
                    }

                    if (ImGui::Button("-100")) { cfg.targetElo = std::max(0, cfg.targetElo - 100); engineChanged = true; }
                    ImGui::SameLine();
                    if (ImGui::Button("-50")) { cfg.targetElo = std::max(0, cfg.targetElo - 50); engineChanged = true; }
                    ImGui::SameLine();
                    if (ImGui::Button("+50")) { cfg.targetElo = std::min(3000, cfg.targetElo + 50); engineChanged = true; }
                    ImGui::SameLine();
                    if (ImGui::Button("+100")) { cfg.targetElo = std::min(3000, cfg.targetElo + 100); engineChanged = true; }
                    ImGui::SameLine();
                    if (ImGui::Button("Maks 3000")) { cfg.targetElo = 3000; engineChanged = true; }
                }
                ImGui::EndChild();

                ImGui::Spacing();

                if (ImGui::SliderInt("Hamle Oku Sayısı (1-10)", &cfg.arrowCount, 1, 10)) {
                    engineChanged = true;
                }

                ImGui::BeginChild("##legend_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
                {
                    ImGui::TextColored(ImVec4(0.220f, 0.741f, 0.973f, 1.0f), "Ok Renk Dereceleri");
                    const char* rankLabels[6] = {
                        "#1 Yeşil (En İyi)",
                        "#2 Mavi (2. Hamle)",
                        "#3 Turuncu (3. Hamle)",
                        "#4 Pembe (4. Hamle)",
                        "#5 Mor (5. Hamle)",
                        "#6-10 Diğer Alternatifler"
                    };
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    float rDot = 6.0f * dpiScale;
                    for (int k = 0; k < 6; ++k) {
                        ImVec2 p = ImGui::GetCursorScreenPos();
                        dl->AddCircleFilled(ImVec2(p.x + rDot + 2.0f, p.y + ImGui::GetTextLineHeight() * 0.5f), rDot, toCol32(rankBaseColor(k), 1.0f));
                        ImGui::Dummy(ImVec2(rDot * 2.5f, ImGui::GetTextLineHeight()));
                        ImGui::SameLine();
                        ImGui::TextUnformatted(rankLabels[k]);
                        if (k == 0 || k == 2 || k == 4) {
                            ImGui::SameLine(panelW * 0.50f);
                        }
                    }
                }
                ImGui::EndChild();

                ImGui::Spacing();
                ImGui::TextDisabled("Otomatik CPU Optimizasyonu Aktif  •  Derinlik: %d/%d  •  Hız: %.2f MN/s",
                    status.analysis.maxDepth, status.analysis.maxSelDepth, status.analysis.nps / 1000000.0);

                if (engineChanged) {
                    actions.applyEngineConfig = true;
                    actions.configChanged = true;
                }
                if (ImGui::Button("Hash Temizle")) {
                    actions.clearHash = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Motoru Yenile (F8)")) {
                    actions.restartEngine = true;
                }

                ImGui::EndTabItem();
            }

            // TAB 3: KOÇ MODU
            if (ImGui::BeginTabItem(" Koç Modu ")) {
                drawCoachTab(cfg, status, actions, dt, dpiScale, panelW);
                ImGui::EndTabItem();
            }

            // TAB 4: GÖRÜNÜM
            if (ImGui::BeginTabItem(" Görünüm ")) {
                if (animatedToggle("tgl_antiobs", "Anti-OBS / Ekran Kayıt Gizleme (F11)", &cfg.antiObs, dt, dpiScale)) {
                    actions.antiObsChanged = true;
                    actions.configChanged = true;
                }
                if (cfg.antiObs) {
                    ImGui::TextColored(ImVec4(0.133f, 0.827f, 0.400f, 1.0f), "   Aktif: OBS, Discord ve ekran kaydı bu pencereyi ve okları GÖREMEZ.");
                } else {
                    ImGui::TextColored(ImVec4(0.984f, 0.749f, 0.141f, 1.0f), "   Kapalı: OBS/Discord görebilir (Vision yine kendi oklarını görmez!).");
                }

                ImGui::Separator();
                if (animatedToggle("tgl_arrows", "Hamle Okları (F7)", &cfg.showArrows, dt, dpiScale)) {
                    actions.configChanged = true;
                }
                ImGui::TextDisabled("   Tahta üzerinde en iyi hamleleri renkli oklarla gösterir.");
                if (cfg.showArrows) {
                    if (ImGui::SliderFloat("Ok Şeffaflığı", &cfg.arrowOpacity, 0.25f, 1.0f, "%.2f")) {
                        actions.configChanged = true;
                    }
                    const char* colorItems[] = {"Otomatik", "Sadece Beyaz", "Sadece Siyah", "İkisi de"};
                    if (ImGui::Combo("Ok Gösterim Tarafı", &cfg.myColor, colorItems, 4)) {
                        actions.configChanged = true;
                    }
                }

                ImGui::Separator();
                if (animatedToggle("tgl_eval", "Eval Bar (Avantaj Çubuğu)", &cfg.showEvalBar, dt, dpiScale)) {
                    actions.configChanged = true;
                }
                ImGui::TextDisabled("   Tahtanın solunda kimin önde olduğunu gösteren canlı çubuk.");

                ImGui::Separator();
                if (animatedToggle("tgl_bounds", "Tahta Köşe Çerçevesi (Kilit İzi)", &cfg.showBoardBounds, dt, dpiScale)) {
                    actions.configChanged = true;
                }
                ImGui::TextDisabled("   Varsayılan kapalıdır; açılırsa tahtanın köşelerinde kilit işareti gösterir.");

                ImGui::Separator();
                if (animatedToggle("tgl_snap", "Manuel Seçimde Otomatik Hizala (Grid Snap)", &cfg.snapManualSelection, dt, dpiScale)) {
                    actions.configChanged = true;
                }
                ImGui::TextDisabled("   F3 ile sürüklenen kutuyu otomatik 8x8 kare sınırlarına oturtur.");

                ImGui::EndTabItem();
            }

            // TAB 4: GÖRÜNTÜ
            if (ImGui::BeginTabItem(" Görüntü ")) {
                ImGui::Text("Canlı 8x8 Algılama Önizlemesi (Üzerine gelerek detay gör):");
                float miniPx = 320.0f * dpiScale;
                drawMiniBoard(status, cfg.flipped, miniPx);

                ImGui::Text("Tahta Konumu: x=%d, y=%d, boyut=%dx%d | PNG Bankası: %d şablon",
                    status.boardRect.x, status.boardRect.y, status.boardRect.size, status.boardRect.size,
                    status.pieceBankCount);

                if (!status.currentFen.empty()) {
                    ImGui::TextWrapped("FEN: %s", status.currentFen.c_str());
                    if (ImGui::Button("FEN Kopyala")) {
                        ImGui::SetClipboardText(status.currentFen.c_str());
                    }
                }
                ImGui::EndTabItem();
            }

            // TAB 5: CONFIG
            if (ImGui::BeginTabItem(" Config ")) {
                drawConfigTab(cfg, status, actions, dpiScale);
                ImGui::EndTabItem();
            }

            // TAB 6: MAÇ ANALİZİ
            if (ImGui::BeginTabItem(" Maç Analizi ")) {
                drawGameReviewTab(status, actions, dt, dpiScale, panelW, pieceTextures);
                ImGui::EndTabItem();
            }

            // TAB 7: EĞLENCE
            if (ImGui::BeginTabItem(" Eğlence ")) {
                actions.suppressEnterHotkey = true;
                funGames_.render(dt, dpiScale, panelW);
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        ImGui::Separator();
        if (ImGui::Button("Paneli Gizle (Insert / F9)")) {
            cfg.showPanel = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Çıkış (F10)")) {
            actions.exitRequested = true;
        }
    } else {
        outPanelRect.active = false;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}
