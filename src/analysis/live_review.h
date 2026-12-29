#pragma once

#include "analysis/game_analyzer.h"
#include "analysis/mistake_book.h"
#include "engine/stockfish_uci.h"

#include <functional>
#include <string>
#include <vector>

struct MoveVerdict {
    bool valid = false;
    std::string afterFen; // Position the badge belongs to
    int toR = 0, toC = 0;
    MoveClass cls = MoveClass::Best;
};

// Grades each move of the running game as soon as the engine knows both sides of it.
// Not thread-safe: owned by the vision thread.
class LiveReview {
public:
    using Lookup = std::function<bool(const std::string& fen, AnalysisResult& out)>;

    void reset();
    void addMove(const PlyRecord& ply);
    // Grades what it can. When userSide is 'w' or 'b', mistakes/blunders by that side are collected.
    // Returns true when something changed.
    bool update(const Lookup& lookup, char userSide = 0);
    // Positions that still have to be searched before the waiting moves can be graded.
    std::vector<std::string> missing(const Lookup& lookup) const;
    // Hands over collected user mistakes since the last call.
    std::vector<MistakeSample> takeMistakes();

    const MoveVerdict& last() const { return last_; }
    int gradedMoves(bool white) const { return count_[white]; }
    double accuracy(bool white) const { return count_[white] ? sum_[white] / count_[white] : 0.0; }

    static double winPct(const PvLine& line); // 0..100 for the side to move
    static MoveClass classify(double winLoss, bool wasBest);

private:
    std::vector<PlyRecord> waiting_;
    std::vector<MistakeSample> mistakes_;
    MoveVerdict last_;
    double sum_[2]{};
    int count_[2]{};
};
