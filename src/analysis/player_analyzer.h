#pragma once

#include "analysis/chesscom_fetcher.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct OpeningStat {
    std::string name;
    std::string eco;
    int games = 0;
    int wins = 0;
    int draws = 0;
    int losses = 0;
};

struct GameAccSample {
    std::string opponent;
    std::string color;
    std::string result;
    std::string timeClass;
    std::string opening;
    double accuracy = 0.0;
    int top1MatchPct = 0;
    int blunders = 0;
    int mistakes = 0;
    int moveCount = 0;
    std::string pgn;
};

struct PlayerAnalysisResult {
    ChessComPlayerProfile profile;
    uint64_t avatarRevision = 0;

    std::string scopeLabel = "Son 20 Maç";
    int gamesAnalyzed = 0;
    int totalRecentGames = 0;
    int playerElo = 0;
    std::string tierLabel;
    std::string effectiveTier;

    // Full-scope career stats
    int scopeWins = 0;
    int scopeDraws = 0;
    int scopeLosses = 0;
    int bestWinStreak = 0;
    int rapidGames = 0;
    int blitzGames = 0;
    int bulletGames = 0;
    double bestGameAccuracy = 0.0;
    double worstGameAccuracy = 0.0;
    double avgMovesPerGame = 0.0;

    double avgAccuracy = 0.0;
    double expectedAccuracy = 0.0;
    double top1MatchPct = 0.0;
    double blunderRatePct = 0.0;
    double accuracyStdDev = 0.0;
    double clockUniformity = -1.0;

    int cheatRiskScore = 0; // 0..100
    std::string verdictTitle;
    std::string verdictDetail;
    std::vector<std::string> findings;

    std::vector<OpeningStat> topOpenings;
    std::vector<GameAccSample> recentSamples;

    bool running = false;
    bool complete = false;
    int currentGame = 0;
    int totalGames = 0;
    int currentPly = 0;
    int totalPlies = 0;
    std::string statusMsg;
    std::string errorMsg;
};

class PlayerAnalyzer {
public:
    PlayerAnalyzer() = default;
    ~PlayerAnalyzer();

    PlayerAnalyzer(const PlayerAnalyzer&) = delete;
    PlayerAnalyzer& operator=(const PlayerAnalyzer&) = delete;

    // scopeGames == 0 -> Tüm Kariyer (up to 500 recent games), else 10, 20, 50, 100
    void startAnalysis(const std::string& stockfishPath, const std::string& username, int scopeGames = 20);
    void cancel();

    PlayerAnalysisResult getResult() const;

private:
    void workerFunc(std::string stockfishPath, std::string username, int scopeGames, uint64_t jobId);

    mutable std::mutex mutex_;
    PlayerAnalysisResult result_;
    std::thread worker_;
    std::atomic<bool> cancelFlag_{false};
    std::atomic<uint64_t> jobCounter_{0};
};
