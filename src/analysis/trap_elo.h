#pragma once

#include "analysis/trap_book.h"

#include <string>
#include <vector>

// How well each opening trap suits a player of a given Chess.com rating.
// The numbers are a judgement of how often the opening comes up, how often it is fallen for and what is left
// when it is not. They are not measured from games.
namespace trap {

constexpr int kMinElo = 100;
constexpr int kMaxElo = 3000;

int eloFit(const Trap& t, int elo); // 0..100
std::vector<const Trap*> rankedTraps(char side, int elo); // Best first, all traps of the side
const char* eloVerdict(int fit); // "Tam bu elonun tuzağı" ... "Bu eloda işe yaramaz"
const char* eloReason(const Trap& t, int elo); // One sentence for this rating

constexpr int cleanAutoCount(int n) { return n >= kMinWheelSlices && n <= kMaxWheelSlices ? n : 0; }

// The wheel in use: the best `autoCount` traps for the rating, or the user's own list when autoCount is 0.
std::vector<const Trap*> activeWheel(const std::string& ids, int autoCount, int elo, char side);

} // namespace trap
