#pragma once

#include "chess/board_state.h"

#include <string>
#include <vector>

enum class MistakeReasonKind {
    None = 0,
    OpponentMate,
    MissedMate,
    MovedPieceLost,
    OtherPieceLost,
    BadTrade,
    Fork,
    MissedCapture,
    Fallback
};

struct MistakeReason {
    MistakeReasonKind kind = MistakeReasonKind::None;
    std::string text;
    std::string replyUci;
    std::vector<std::string> line; // At most the first 4 legal plies of refutationPv
};

// Replays up to `maxPlies` space-separated UCI moves from `afterPlayed`, stopping at the first illegal one,
// and returns the legal prefix joined by single spaces.
std::string sanitizeRefutationPv(const BoardState& afterPlayed, const std::string& pv, int maxPlies = 6);

// Explains why `playedUci` from `before` was a mistake using the engine's refutation line after `playedUci`.
// Produces a short Turkish sentence ("sen" form) without revealing `bestUci` or engine jargon.
MistakeReason explainMistake(
    const BoardState& before,
    const std::string& playedUci,
    const std::string& bestUci,
    const std::string& refutationPv,
    bool refutationMates,
    int mateIn,
    bool missedMate
);
