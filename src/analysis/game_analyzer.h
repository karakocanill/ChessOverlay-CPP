#pragma once

#include "chess/pgn_parser.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class MoveClass {
    Book = 0,
    Brilliant = 1,   // !!
    Great = 2,       // !
    Best = 3,        // ★
    Excellent = 4,   // ✓+
    Good = 5,        // ✓
    Inaccuracy = 6,  // ?!
    Mistake = 7,     // ?
    Blunder = 8      // ??
};

struct AnalyzedMove {
    PlyRecord ply;
    int evalBeforeCp = 0;    // White perspective
    int evalAfterCp = 0;     // White perspective
    bool isMateBefore = false;
    int mateBefore = 0;      // White perspective
    bool isMateAfter = false;
    int mateAfter = 0;       // White perspective
    std::string bestMoveUci;
    double winPctBefore = 50.0; // White perspective
    double winPctAfter = 50.0;  // White perspective
    double accuracy = 100.0;
    MoveClass classification = MoveClass::Best;
    std::string mistakeReason;  // Short Turkish explanation for Mistake/Blunder
};

struct GameReviewResult {
    std::string white;
    std::string black;
    std::string whiteElo;
    std::string blackElo;
    std::string result;
    std::string date;
    std::string eco;
    std::string initialFen;

    double whiteAccuracy = 0.0;
    double blackAccuracy = 0.0;
    int whiteCounts[9]{};
    int blackCounts[9]{};

    std::vector<AnalyzedMove> moves;

    bool running = false;
    bool complete = false;
    int currentPly = 0;
    int totalPlies = 0;
    std::string statusMsg;
};

class GameAnalyzer {
public:
    GameAnalyzer() = default;
    ~GameAnalyzer();

    GameAnalyzer(const GameAnalyzer&) = delete;
    GameAnalyzer& operator=(const GameAnalyzer&) = delete;

    void startAnalysis(const std::string& stockfishPath, const ParsedGame& game, int moveTimeMs = 85);
    void cancel();

    GameReviewResult getResult() const;

private:
    void workerFunc(std::string stockfishPath, ParsedGame game, int moveTimeMs, uint64_t jobId);

    mutable std::mutex mutex_;
    GameReviewResult result_;
    std::thread worker_;
    std::atomic<bool> cancelFlag_{false};
    std::atomic<uint64_t> jobCounter_{0};
};
