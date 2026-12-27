#include "overlay/hud_shared.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace hud {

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
void drawClassBadge(ImDrawList* dl, ImVec2 center, float radius, MoveClass mc, float sparkleClock, bool withGlow) {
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

} // namespace hud
