#pragma once

#include "imgui.h"

#include <string>

// Visual language of the F9 menu: tournament baize, ivory pieces, boxwood accents.
// Every size passed to these helpers is in unscaled pixels; the kit applies the DPI scale.
namespace ui {

// Palette
constexpr ImU32 kFelt        = IM_COL32(19, 38, 31, 255);    // panel
constexpr ImU32 kFeltDeep    = IM_COL32(12, 25, 20, 255);    // rail dark square, wells
constexpr ImU32 kFeltSquare  = IM_COL32(26, 49, 40, 255);    // rail light square
constexpr ImU32 kCard        = IM_COL32(27, 52, 43, 255);
constexpr ImU32 kControl     = IM_COL32(40, 71, 59, 255);
constexpr ImU32 kControlHot  = IM_COL32(53, 90, 75, 255);
constexpr ImU32 kLine        = IM_COL32(239, 230, 207, 28);
constexpr ImU32 kIvory       = IM_COL32(239, 230, 207, 255); // selection, primary action
constexpr ImU32 kIvoryHot    = IM_COL32(252, 246, 230, 255);
constexpr ImU32 kInk         = IM_COL32(20, 31, 26, 255);    // text on ivory
constexpr ImU32 kText        = IM_COL32(238, 234, 222, 255);
constexpr ImU32 kMuted       = IM_COL32(171, 193, 181, 255);
constexpr ImU32 kBoxwood     = IM_COL32(222, 172, 95, 255);  // warnings, waiting
constexpr ImU32 kGood        = IM_COL32(86, 205, 137, 255);
constexpr ImU32 kBad         = IM_COL32(244, 125, 110, 255);

enum class Btn { Primary, Normal, Quiet, Danger };
enum class Icon { Close, Compact, Expand, First, Prev, Play, Pause, Next, Last, Flip };

void loadTheme(float dpiScale); // fonts + ImGui style; call once after CreateContext()

float px(float v);              // unscaled -> screen pixels
ImFont* fontText();
ImFont* fontSemi();
ImFont* fontDisplay();          // numerals, squares, page titles

ImU32 col(ImU32 c, float alpha = 1.0f); // applies the current style alpha
float anim(const char* key, float target, float speed = 16.0f);

// Draw-list text
ImVec2 measure(ImFont* f, float size, const char* s);
void drawText(ImDrawList* dl, ImFont* f, float size, ImVec2 pos, ImU32 c, const char* s);
void drawTextRight(ImDrawList* dl, ImFont* f, float size, ImVec2 topRight, ImU32 c, const char* s);
// Clips to maxW with a trailing ellipsis
void drawTextFit(ImDrawList* dl, ImFont* f, float size, ImVec2 pos, float maxW, ImU32 c, const std::string& s);
// "g1 -> f3" with a drawn arrow; returns the width used
float drawMove(ImDrawList* dl, float size, ImVec2 pos, ImU32 c, const std::string& uci);

// Flow text
void label(ImFont* f, float size, ImU32 c, const char* fmt, ...) IM_FMTARGS(4);
void heading(const char* s);
void hint(const char* s);       // muted, wrapped
void note(ImU32 c, const char* s); // coloured, wrapped
void gap(float h);              // total distance to the previous item; follow with an item
void labelValue(const char* name, const char* value, ImU32 valueCol = kText);

// Containers
bool beginCard(const char* id, float w = 0.0f, float h = 0.0f);
void endCard();

// Controls
bool button(const char* label, Btn kind = Btn::Normal, float w = 0.0f, const char* key = nullptr, float h = 36.0f); // key "" = left-aligned like its neighbours
bool smallButton(const char* label, bool selected = false);
void alignSmall();              // vertically centres the next text on a row of small buttons
bool iconButton(const char* id, Icon icon, const char* tip, float size = 34.0f);
bool segmented(const char* id, const char* const* items, int count, int* index, float w = 0.0f);
bool toggleRow(const char* id, const char* title, const char* desc, bool* v, const char* key = nullptr, bool divider = true);
bool slider(const char* id, float* v, float lo, float hi, float w = 0.0f);
bool input(const char* id, const char* hintText, char* buf, size_t len, float w); // true on Enter
void progress(float frac, const char* text, float w = 0.0f);
void keycap(ImDrawList* dl, ImVec2 rightCenter, const char* key, ImU32 ink);

} // namespace ui
