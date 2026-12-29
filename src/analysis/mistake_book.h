#pragma once

#include "analysis/game_analyzer.h"
#include "chess/board_state.h"
#include "engine/stockfish_uci.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

struct MistakeLine {
    std::string uci;
    double loss = 0.0; // Win% loss against the best line (>= 0)
};

struct MistakeSample {
    std::string beforeFen;
    std::string playedUci;
    MoveClass cls = MoveClass::Mistake;
    double winLoss = 0.0;
    double bestWinPct = 50.0;
    bool bestIsMate = false;
    std::vector<MistakeLine> lines;
    std::string refutationPv;
    bool refutationMates = false;
    int refutationMateIn = 0;
};

struct MistakeRecord {
    std::string key;       // StockfishUCI::positionKey(beforeFen)
    std::string beforeFen;
    std::string playedUci;
    MoveClass cls = MoveClass::Mistake;
    double winLoss = 0.0;
    double bestWinPct = 50.0;
    bool bestIsMate = false;
    std::vector<MistakeLine> lines;
    std::string refutationPv;
    bool refutationMates = false;
    int refutationMateIn = 0;

    int seen = 1;
    int level = 0;         // 0..4 (4 = learned, not asked again)
    int64_t dueAt = 0;     // Unix timestamp (seconds)
    int64_t lastSeenAt = 0;
    uint64_t orderSeq = 0; // Tie-breaker and requeue ordering among due records

    bool hasReason() const { return !refutationPv.empty() || refutationMates; }
};

enum class TryVerdict {
    Illegal,
    Right,
    Wrong,
    Unknown
};

struct TryJudgment {
    TryVerdict verdict = TryVerdict::Illegal;
    bool isBest = false;
    double loss = 0.0;
    std::string afterFen;
};

struct PracticeEvalRequest {
    uint64_t id = 0;
    std::string fen;
};

struct PracticeEvalResult {
    uint64_t id = 0;
    bool ready = false;
    AnalysisResult analysis;
};

// Pure chess & judging helpers for mistake practice.
std::vector<std::pair<int, int>> legalTargetsFrom(const BoardState& st, int fr, int fc);
bool hasAnyLegalMove(const BoardState& st);
bool isCheckmatePosition(const BoardState& st);
bool isValidPracticeUci(const BoardState& st, const std::string& uci);

TryJudgment judgePracticeTry(const MistakeRecord& rec, const std::string& tryUci);
TryJudgment judgePracticeReply(const MistakeRecord& rec, const std::string& tryUci,
                               const AnalysisResult& replyAnalysis);

// Thread-safe persistent store of user mistakes for spaced-repetition practice.
class MistakeBook {
public:
    static constexpr size_t kMaxRecords = 200;
    static constexpr int kLearnedLevel = 4;
    static constexpr int64_t kSecondsPerDay = 86400;

    explicit MistakeBook(const std::string& path = "");

    bool readFailed() const;
    bool addMistake(const MistakeSample& sample, int64_t now);
    bool updateReason(const std::string& key, const std::string& playedUci,
                      const std::string& refutationPv, bool refutationMates, int refutationMateIn);
    bool recordSuccess(const std::string& key, int64_t now, bool usedHint);
    bool recordFailure(const std::string& key, int64_t now);
    bool remove(const std::string& key);

    int totalCount() const;
    int dueCount(int64_t now) const;
    int learnedCount() const;
    int64_t nextDueTime(int64_t now) const;

    bool pickDue(int64_t now, MistakeRecord& out, const std::string& excludeKey = "") const;
    bool pickExtraPractice(const std::string& excludeKey, MistakeRecord& out) const;
    std::vector<MistakeRecord> allRecords() const;

private:
    bool loadLocked();
    bool saveLocked() const;
    void evictIfNeededLocked();

    std::string path_;
    mutable std::mutex mutex_;
    std::vector<MistakeRecord> records_;
    uint64_t nextSeq_ = 1;
    bool readFailed_ = false;
};
