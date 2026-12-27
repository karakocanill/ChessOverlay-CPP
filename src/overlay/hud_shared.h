#pragma once

#include "analysis/game_analyzer.h"
#include "engine/stockfish_uci.h"
#include "vision/board_detector.h"

#include "imgui.h"

#include <array>
#include <string>

// Chess drawing and formatting helpers shared by the board overlay and the menu panel
namespace hud {

struct ClassVisual {
    const char* name;
    const char* shortCode;
    ImU32 bgCol;
    ImU32 fgCol;
};

bool uciToBoardRC(const std::string& sq, int& outR, int& outC);
const char* turkishPieceName(char p);
const char* eloTierLabel(int elo);
ImVec2 squareCenter(const BoardRect& rect, int r, int c, bool flipped);
ImVec4 rankBaseColor(int idx);
ImU32 toCol32(const ImVec4& c, float alphaScale);
ClassVisual classVisual(MoveClass mc);
void drawClassBadge(ImDrawList* dl, ImVec2 center, float radius, MoveClass mc, float sparkleClock = 0.0f, bool withGlow = false);
void drawArrow(ImDrawList* dl, ImVec2 from, ImVec2 to, ImU32 color, float thickness, float headLen, char promoChar, int rankBadge);
std::string formatScore(const PvLine& line, char sideToMove);
std::string formatWhiteCp(int cp, bool isMate, int mateIn);
void drawPiecePill(ImDrawList* dl, ImVec2 sqTopLeft, float sq, char piece);
int pieceCharToTexIdx(char p);
void drawPieceSprite(ImDrawList* dl, ImVec2 sqTopLeft, float sq, char piece, const std::array<void*, 12>& textures);

} // namespace hud
