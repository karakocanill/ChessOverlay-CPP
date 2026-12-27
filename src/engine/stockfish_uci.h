#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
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
    bool complete = false;  // Search ran to its natural end (not interrupted)
    uint64_t searchId = 0;  // Changes with every analyzeFen() call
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
    static int recommendedThreads();
    // FEN without move counters, so the same position always maps to the same key.
    static std::string positionKey(const std::string& fen);
    void clearHash();

    void analyzeFen(const std::string& fen, int depth, int moveTimeMs = 0, bool infinite = false, bool useCache = false);
    void stop();

    AnalysisResult getResult() const;
    // Changes whenever getResult() would return something new, so callers can skip the copy.
    uint64_t revision() const { return revision_.load(); }
    // True while this position is being searched or its finished result is the current one.
    bool covers(const std::string& fen) const;

    // Searches a position nobody asked for yet, so its result is already in the cache when it is needed.
    // Never touches getResult(). Returns false while the engine is busy; try again later.
    bool analyzeBackground(const std::string& fen, int moveTimeMs);
    bool cachedResult(const std::string& fen, AnalysisResult& out) const;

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
        bool operator==(const EngineConfig&) const = default;
    };

    bool startLocked(const std::string& exePath);
    void shutdownLocked();
    bool ensureRunningLocked();
    void applyConfigLocked(const EngineConfig& cfg);
    void sendCommand(const std::string& cmd);
    bool sendStopAndSync();
    void readerLoop();
    void parseLine(const std::string& line);
    AnalysisResult* liveTargetLocked(); // Result that the engine's current output belongs to; null if abandoned
    void beginSearchLocked(AnalysisResult& target, const std::string& fen);
    void sendGo(const std::string& fen, int depth, int moveTimeMs, bool infinite);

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
    int stagedDepth_ = 0;
    // searchId of every "go" whose bestmove has not arrived, oldest first. The engine answers "isready"
    // before a stopped search prints its bestmove, so output may still belong to an older search.
    std::deque<uint64_t> openSearches_;
    std::vector<PvLine> stagedLines_;
    AnalysisResult current_;
    AnalysisResult background_;
    std::atomic<uint64_t> revision_{0};
    EngineConfig appliedCfg_; // What the running process was last told
    uint64_t searchGen_ = 0;
    bool cacheCurrent_ = false;
    std::unordered_map<std::string, AnalysisResult> cache_; // Finished searches for the active config
};
