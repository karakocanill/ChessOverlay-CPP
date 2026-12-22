#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct PvLine {
    int rank = 1;           // MultiPV 1..10
    std::string uciMove;    // e.g. "e2e4" or "e7e8q"
    int scoreCp = 0;        // Centipawns from side-to-move's perspective
    bool isMate = false;
    int mateIn = 0;         // Moves to mate (positive = side to move mates, negative = gets mated)
    int depth = 0;
    int selDepth = 0;
    uint64_t nps = 0;
    uint64_t nodes = 0;
    int hashFull = 0;       // 0..1000 permille
    bool hasWdl = false;
    int wdlWin = 0;         // 0..1000 permille (side to move)
    int wdlDraw = 0;
    int wdlLoss = 0;
    std::string pv;         // Full principal variation moves
};

struct AnalysisResult {
    std::string fen;
    char sideToMove = 'w';
    int maxDepth = 0;
    int maxSelDepth = 0;
    uint64_t nps = 0;
    uint64_t nodes = 0;
    int hashFull = 0;
    bool searching = false;
    std::string bestMove;
    std::vector<PvLine> lines;
};

class StockfishUCI {
public:
    StockfishUCI() = default;
    ~StockfishUCI();

    StockfishUCI(const StockfishUCI&) = delete;
    StockfishUCI& operator=(const StockfishUCI&) = delete;

    bool start(const std::string& exePath);
    void shutdown();
    bool isRunning() const;

    bool waitReady(int timeoutMs = 5000);
    void setOption(const std::string& name, const std::string& value);
    void configure(int threads, int hashMB, bool limitStrength, int elo, int skillLevel, int multiPV, int moveOverheadMs = 10);
    void configureByElo(int elo, int multiPV);
    static int recommendedDepthForElo(int elo);
    static int recommendedMoveTimeMs(int elo, int arrowCount);
    void clearHash();

    void analyzeFen(const std::string& fen, int depth, int moveTimeMs = 0, bool infinite = false);
    void stop();

    AnalysisResult getResult() const;

private:
    struct EngineConfig {
        bool valid = false;
        int threads = 8;
        int hashMB = 512;
        bool limitStrength = false;
        int elo = 2200;
        int skillLevel = 20;
        int multiPV = 3;
        int moveOverheadMs = 10;
    };

    bool startLocked(const std::string& exePath);
    void shutdownLocked();
    bool ensureRunningLocked();
    void applyConfigLocked(const EngineConfig& cfg);
    void sendCommand(const std::string& cmd);
    bool sendStopAndSync();
    void readerLoop();
    void parseLine(const std::string& line);

    struct Impl;
    Impl* impl_ = nullptr;

    std::string exePath_;
    EngineConfig savedCfg_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::thread readerThread_;

    mutable std::mutex cmdMutex_; // Always acquired before mutex_
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool uciOk_ = false;
    bool readyOk_ = false;
    bool pendingClear_ = false;
    int stagedDepth_ = 0;
    std::vector<PvLine> stagedLines_;
    AnalysisResult current_;
    uint64_t searchGen_ = 0;
};
