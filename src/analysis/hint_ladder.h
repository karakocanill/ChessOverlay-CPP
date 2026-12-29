#pragma once

#include "analysis/coach_engine.h"
#include "chess/board_state.h"
#include "engine/stockfish_uci.h"

#include <string>
#include <vector>

struct HintView {
    bool enabled = false;
    int stage = 0;
    bool ready = false;
    std::string idea;
    std::string fromSquare;
};

struct HintFilterInput {
    std::string currentFen;
    bool coachMode = false;
    AnalysisResult analysis;
    CoachDecision coachDecision;
    std::vector<PvLine> displayLines;
};

struct HintFilterOutput {
    AnalysisResult analysis;
    CoachDecision coachDecision;
    std::vector<PvLine> displayLines;
    HintView hint;
};

// Short friendly Turkish hint ("sen" form) for `uci` without naming start, destination, or captured squares.
std::string hintIdea(const BoardState& bs, const std::string& uci, bool mate);

// Pure function that filters the UI thread's per-frame snapshot according to the hint ladder stage.
// Below stage 3 no uci move, pv, headline, coach note or hidden best move remains in displayLines,
// coachDecision or analysis.lines, while scores, WDL and threatWarning are preserved.
HintFilterOutput applyHintLadder(const HintFilterInput& in, bool enabled, int stage);

// Tracks the hint ladder stage (0..3) and resets to 0 when the position changes or the ladder is turned on.
class HintLadderState {
public:
    void sync(bool enabled, const std::string& fen);
    bool advance(bool ready);
    int stage() const { return stage_; }
    bool enabled() const { return enabled_; }

private:
    bool enabled_ = false;
    int stage_ = 0;
    std::string posKey_;
};
