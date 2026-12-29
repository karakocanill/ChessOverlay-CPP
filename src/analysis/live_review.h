#pragma once

#include "analysis/game_analyzer.h"
#include "analysis/mistake_book.h"
#include "analysis/mistake_reason.h"
#include "engine/stockfish_uci.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct MoveVerdict {
    bool valid = false;
    std::string afterFen; // Position the badge belongs to
    int toR = 0, toC = 0;
    MoveClass cls = MoveClass::Best;
};

struct LiveMistakeNotice {
    bool valid = false;
    std::string afterFen;         // Position immediately after the user's Mistake/Blunder
    std::string oppReplyAfterFen; // Position after the opponent's answer to it, if played
    char userSide = 0;            // 'w' or 'b'
    MoveClass cls = MoveClass::Mistake;
    MistakeReason reason;
    uint64_t id = 0;              // Monotonic ID so UI tracks the 12 s timer per mistake
};

struct MistakeReasonUpdate {
    std::string key;              // StockfishUCI::positionKey(beforeFen)
    std::string playedUci;
    std::string refutationPv;
    bool refutationMates = false;
    int refutationMateIn = 0;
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
    // Positions that still have to be searched before waiting moves or pending mistake reasons finish.
    std::vector<std::string> missing(const Lookup& lookup) const;
    // Hands over collected user mistakes since the last call.
    std::vector<MistakeSample> takeMistakes();
    // Hands over late refutation updates for mistakes that were stored before afterFen was analyzed.
    std::vector<MistakeReasonUpdate> takeReasonUpdates();

    const MoveVerdict& last() const { return last_; }
    const LiveMistakeNotice& lastMistake() const { return lastMistake_; }
    int gradedMoves(bool white) const { return count_[white]; }
    double accuracy(bool white) const { return count_[white] ? sum_[white] / count_[white] : 0.0; }

    static double winPct(const PvLine& line); // 0..100 for the side to move
    static MoveClass classify(double winLoss, bool wasBest);

private:
    struct PendingReason {
        std::string key;
        std::string beforeFen;
        std::string afterFen;
        std::string oppReplyAfterFen;
        std::string playedUci;
        std::string bestUci;
        bool bestIsMate = false;
        char userSide = 0;
        MoveClass cls = MoveClass::Mistake;
        uint64_t mistakeId = 0;
        int polls = 0;
        std::chrono::steady_clock::time_point createdAt;
    };

    std::vector<PlyRecord> waiting_;
    std::vector<MistakeSample> mistakes_;
    std::vector<PendingReason> pendingReasons_;
    std::vector<MistakeReasonUpdate> reasonUpdates_;
    MoveVerdict last_;
    LiveMistakeNotice lastMistake_;
    uint64_t nextMistakeId_ = 1;
    uint64_t activeMistakeId_ = 0;
    std::string lastOppFromKey_;
    std::string lastOppAfterFen_;
    double sum_[2]{};
    int count_[2]{};
};
