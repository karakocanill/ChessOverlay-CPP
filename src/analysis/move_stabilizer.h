#pragma once

#include "analysis/coach_engine.h"
#include "engine/stockfish_uci.h"

#include <cstdint>
#include <string>
#include <vector>

// Turns the raw, constantly re-ranked engine output into calm on-screen suggestions.
// - Full strength: a move only overtakes the one shown above it when it is clearly better.
// - Below 3000 Elo: one level-appropriate move is picked per position by a fixed rule and kept.
// - Coach mode: the decision is made once the search has finished, then kept for that position.
// Not thread-safe: owned by the UI thread.
class MoveStabilizer {
public:
    std::vector<PvLine> update(const std::string& fen, const AnalysisResult& raw, int targetElo, int arrowCount);
    CoachDecision updateCoach(const std::string& fen, const AnalysisResult& raw,
                              int targetElo, double playerAccuracyPct, bool enableTrapTests);

    static int maxCpLossForElo(int elo);

private:
    std::string key_;
    std::vector<PvLine> order_;   // Every known line, in stabilized order
    std::string eloPick_;
    uint64_t pickSearchId_ = 0;

    std::string coachKey_;
    uint64_t coachSearchId_ = 0;
    CoachDecision coach_;
};
