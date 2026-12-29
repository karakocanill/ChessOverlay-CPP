#pragma once

#include "chess/board_state.h"

#include <string>
#include <vector>

// Plain Turkish sentences for each move of a line: what is played and what it does (capture, check, fork,
// threat, mate threat, sacrifice). `userSide` is addressed as "sen", the other side as "rakip".
// Every claim is computed from the position, nothing is stored per trap.
std::vector<std::string> tellLine(const BoardState& start, const std::vector<std::string>& moves, char userSide);
