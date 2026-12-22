#include "engine/stockfish_uci.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <sstream>

struct StockfishUCI::Impl {
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    HANDLE processHandle = nullptr;
    HANDLE threadHandle = nullptr;
};

StockfishUCI::~StockfishUCI() {
    shutdown();
}

bool StockfishUCI::start(const std::string& exePath) {
    std::lock_guard<std::mutex> cmdLock(cmdMutex_);
    exePath_ = exePath;
    return startLocked(exePath);
}

bool StockfishUCI::startLocked(const std::string& exePath) {
    shutdownLocked();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = nullptr;

    HANDLE stdinRead = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    HANDLE stdoutWrite = nullptr;

    if (!CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0)) {
        return false;
    }
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);

    if (!CreatePipe(&stdinRead, &stdinWrite, &sa, 0)) {
        CloseHandle(stdoutRead);
        CloseHandle(stdoutWrite);
        return false;
    }
    SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(STARTUPINFOA);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = stdinRead;
    si.hStdOutput = stdoutWrite;
    si.hStdError = stdoutWrite;

    PROCESS_INFORMATION pi{};
    std::string cmdLine = "\"" + exePath + "\"";

    BOOL ok = CreateProcessA(
        nullptr,
        cmdLine.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi
    );

    CloseHandle(stdinRead);
    CloseHandle(stdoutWrite);

    if (!ok) {
        CloseHandle(stdinWrite);
        CloseHandle(stdoutRead);
        return false;
    }

    impl_ = new Impl();
    impl_->stdinWrite = stdinWrite;
    impl_->stdoutRead = stdoutRead;
    impl_->processHandle = pi.hProcess;
    impl_->threadHandle = pi.hThread;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        uciOk_ = false;
        readyOk_ = false;
        pendingClear_ = false;
        current_ = AnalysisResult{};
    }

    stopRequested_ = false;
    running_ = true;
    readerThread_ = std::thread(&StockfishUCI::readerLoop, this);

    sendCommand("uci");
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!cv_.wait_for(lock, std::chrono::milliseconds(5000), [this] { return uciOk_ || !running_; })) {
            lock.unlock();
            shutdownLocked();
            return false;
        }
        if (!uciOk_) {
            lock.unlock();
            shutdownLocked();
            return false;
        }
    }

    setOption("UCI_ShowWDL", "true");
    return waitReady(5000);
}

void StockfishUCI::shutdown() {
    std::lock_guard<std::mutex> cmdLock(cmdMutex_);
    shutdownLocked();
}

void StockfishUCI::shutdownLocked() {
    if (running_) {
        stopRequested_ = true;
        sendCommand("stop");
        sendCommand("quit");
    }

    if (impl_) {
        if (impl_->processHandle) {
            WaitForSingleObject(impl_->processHandle, 1000);
        }
        if (impl_->stdinWrite) {
            CloseHandle(impl_->stdinWrite);
            impl_->stdinWrite = nullptr;
        }
        if (impl_->stdoutRead) {
            CloseHandle(impl_->stdoutRead);
            impl_->stdoutRead = nullptr;
        }
        if (impl_->processHandle) {
            TerminateProcess(impl_->processHandle, 0);
            CloseHandle(impl_->processHandle);
            impl_->processHandle = nullptr;
        }
        if (impl_->threadHandle) {
            CloseHandle(impl_->threadHandle);
            impl_->threadHandle = nullptr;
        }
    }

    running_ = false;
    cv_.notify_all();
    if (readerThread_.joinable()) {
        readerThread_.join();
    }

    delete impl_;
    impl_ = nullptr;
}

bool StockfishUCI::isRunning() const {
    return running_.load();
}

bool StockfishUCI::ensureRunningLocked() {
    if (running_.load() && impl_ && impl_->processHandle) {
        if (WaitForSingleObject(impl_->processHandle, 0) == WAIT_TIMEOUT) {
            return true;
        }
    }
    if (exePath_.empty()) return false;
    if (!startLocked(exePath_)) {
        return false;
    }
    if (savedCfg_.valid) {
        applyConfigLocked(savedCfg_);
    }
    return running_.load();
}

void StockfishUCI::sendCommand(const std::string& cmd) {
    if (!impl_ || !impl_->stdinWrite) return;
    std::string line = cmd + "\n";
    DWORD written = 0;
    WriteFile(impl_->stdinWrite, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

bool StockfishUCI::waitReady(int timeoutMs) {
    if (!running_) return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        readyOk_ = false;
    }
    sendCommand("isready");
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return readyOk_ || !running_; }) && readyOk_;
}

void StockfishUCI::setOption(const std::string& name, const std::string& value) {
    if (value.empty()) {
        sendCommand("setoption name " + name);
    } else {
        sendCommand("setoption name " + name + " value " + value);
    }
}

bool StockfishUCI::sendStopAndSync() {
    if (!running_) return false;
    sendCommand("stop");
    return waitReady(500);
}

void StockfishUCI::applyConfigLocked(const EngineConfig& cfg) {
    sendStopAndSync();
    setOption("Threads", std::to_string(cfg.threads));
    setOption("Hash", std::to_string(cfg.hashMB));
    setOption("MultiPV", std::to_string(cfg.multiPV));
    setOption("Move Overhead", std::to_string(cfg.moveOverheadMs));
    setOption("UCI_ShowWDL", "true");
    if (cfg.limitStrength) {
        setOption("UCI_LimitStrength", "true");
        setOption("UCI_Elo", std::to_string(cfg.elo));
    } else {
        setOption("UCI_LimitStrength", "false");
        setOption("Skill Level", std::to_string(cfg.skillLevel));
    }
    waitReady(3000);
}

void StockfishUCI::configure(int threads, int hashMB, bool limitStrength, int elo, int skillLevel, int multiPV, int moveOverheadMs) {
    std::lock_guard<std::mutex> cmdLock(cmdMutex_);
    savedCfg_.valid = true;
    savedCfg_.threads = std::clamp(threads, 1, 64);
    savedCfg_.hashMB = std::clamp(hashMB, 16, 8192);
    savedCfg_.limitStrength = limitStrength;
    savedCfg_.elo = std::clamp(elo, 1320, 3190);
    savedCfg_.skillLevel = std::clamp(skillLevel, 0, 20);
    savedCfg_.multiPV = std::clamp(multiPV, 1, 10);
    savedCfg_.moveOverheadMs = std::clamp(moveOverheadMs, 0, 5000);

    if (!ensureRunningLocked()) return;
    applyConfigLocked(savedCfg_);
}

void StockfishUCI::configureByElo(int elo, int multiPV) {
    elo = std::clamp(elo, 0, 3000);
    int hwThreads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    int optThreads = std::clamp(hwThreads - 4, 4, 16);
    if (hwThreads <= 4) optThreads = hwThreads;

    bool limitStrength = false;
    int uciElo = 2200;
    int skill = 20;

    if (elo >= 3000) {
        limitStrength = false;
        skill = 20;
    } else if (elo >= 1350) {
        limitStrength = true;
        uciElo = elo;
        skill = 20;
    } else {
        limitStrength = false;
        skill = std::clamp(elo / 220, 0, 5);
    }

    configure(optThreads, 1024, limitStrength, uciElo, skill, multiPV, 10);
}

int StockfishUCI::recommendedDepthForElo(int elo) {
    if (elo < 600) return 5;
    if (elo < 1000) return 8;
    if (elo < 1350) return 11;
    return 18;
}

int StockfishUCI::recommendedMoveTimeMs(int elo, int arrowCount) {
    if (elo < 1350) return 0; // Use shallow depth target for weak Elo
    return (arrowCount <= 4) ? 450 : 650;
}

void StockfishUCI::clearHash() {
    std::lock_guard<std::mutex> cmdLock(cmdMutex_);
    if (!ensureRunningLocked()) return;
    sendStopAndSync();
    setOption("Clear Hash", "");
    waitReady(3000);
}

void StockfishUCI::analyzeFen(const std::string& fen, int depth, int moveTimeMs, bool infinite) {
    std::lock_guard<std::mutex> cmdLock(cmdMutex_);
    if (fen.empty() || !ensureRunningLocked()) return;

    char side = 'w';
    {
        std::istringstream iss(fen);
        std::string placement, stm;
        if (iss >> placement >> stm && !stm.empty()) {
            side = (stm[0] == 'b') ? 'b' : 'w';
        }
    }

    sendStopAndSync();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++searchGen_;
        bool sameFen = (current_.fen == fen);
        current_.fen = fen;
        current_.sideToMove = side;
        current_.maxDepth = 0;
        current_.maxSelDepth = 0;
        current_.nps = 0;
        current_.nodes = 0;
        current_.hashFull = 0;
        current_.searching = true;
        current_.bestMove.clear();
        if (!sameFen) {
            current_.lines.clear();
        }
        pendingClear_ = true;
        stagedDepth_ = 0;
        stagedLines_.clear();
    }

    sendCommand("position fen " + fen);
    if (infinite) {
        sendCommand("go infinite");
    } else if (moveTimeMs > 0) {
        sendCommand("go movetime " + std::to_string(moveTimeMs));
    } else {
        depth = std::clamp(depth, 1, 40);
        sendCommand("go depth " + std::to_string(depth));
    }
}

void StockfishUCI::stop() {
    std::lock_guard<std::mutex> cmdLock(cmdMutex_);
    if (!running_) return;
    sendCommand("stop");
    std::lock_guard<std::mutex> lock(mutex_);
    current_.searching = false;
}

AnalysisResult StockfishUCI::getResult() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_;
}

void StockfishUCI::readerLoop() {
    std::string buffer;
    char chunk[4096];

    while (!stopRequested_ && impl_ && impl_->stdoutRead) {
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(impl_->stdoutRead, chunk, sizeof(chunk), &bytesRead, nullptr);
        if (!ok || bytesRead == 0) {
            break;
        }
        buffer.append(chunk, bytesRead);

        size_t pos = 0;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (!line.empty()) {
                parseLine(line);
            }
        }
    }

    running_ = false;
    cv_.notify_all();
}

void StockfishUCI::parseLine(const std::string& line) {
    if (line == "uciok") {
        std::lock_guard<std::mutex> lock(mutex_);
        uciOk_ = true;
        cv_.notify_all();
        return;
    }
    if (line == "readyok") {
        std::lock_guard<std::mutex> lock(mutex_);
        readyOk_ = true;
        cv_.notify_all();
        return;
    }

    std::istringstream iss(line);
    std::string token;
    iss >> token;

    auto commitStagedLocked = [&]() {
        if (stagedLines_.empty()) return;
        std::sort(stagedLines_.begin(), stagedLines_.end(),
            [](const PvLine& a, const PvLine& b) { return a.rank < b.rank; });
        std::vector<PvLine> dedup;
        dedup.reserve(stagedLines_.size());
        for (const auto& l : stagedLines_) {
            bool dup = false;
            for (const auto& existing : dedup) {
                if (existing.uciMove == l.uciMove) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                dedup.push_back(l);
            }
        }
        for (size_t i = 0; i < dedup.size(); ++i) {
            dedup[i].rank = static_cast<int>(i + 1);
        }
        current_.lines = std::move(dedup);
        pendingClear_ = false;
    };

    if (token == "bestmove") {
        std::string bm;
        iss >> bm;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!stagedLines_.empty() && (stagedDepth_ >= current_.maxDepth || current_.lines.empty())) {
            commitStagedLocked();
        }
        if ((savedCfg_.limitStrength || savedCfg_.skillLevel < 20) &&
            !bm.empty() && bm != "(none)" && !current_.lines.empty()) {
            auto it = std::find_if(current_.lines.begin(), current_.lines.end(),
                [&](const PvLine& l) { return l.uciMove == bm; });
            if (it != current_.lines.end() && it != current_.lines.begin()) {
                PvLine chosen = *it;
                current_.lines.erase(it);
                current_.lines.insert(current_.lines.begin(), std::move(chosen));
                for (size_t i = 0; i < current_.lines.size(); ++i) {
                    current_.lines[i].rank = static_cast<int>(i + 1);
                }
            }
        }
        stagedLines_.clear();
        stagedDepth_ = 0;
        pendingClear_ = false;
        current_.bestMove = bm;
        current_.searching = false;
        return;
    }

    if (token != "info") {
        return;
    }

    PvLine pvLine;
    bool hasDepth = false;
    bool hasScore = false;
    bool hasPv = false;
    bool isBound = false;

    while (iss >> token) {
        if (token == "depth") {
            if (iss >> pvLine.depth) hasDepth = true;
        } else if (token == "seldepth") {
            iss >> pvLine.selDepth;
        } else if (token == "multipv") {
            iss >> pvLine.rank;
        } else if (token == "nps") {
            iss >> pvLine.nps;
        } else if (token == "nodes") {
            iss >> pvLine.nodes;
        } else if (token == "hashfull") {
            iss >> pvLine.hashFull;
        } else if (token == "upperbound" || token == "lowerbound") {
            isBound = true;
        } else if (token == "wdl") {
            int w = 0, d = 0, l = 0;
            if (iss >> w >> d >> l) {
                pvLine.hasWdl = true;
                pvLine.wdlWin = w;
                pvLine.wdlDraw = d;
                pvLine.wdlLoss = l;
            }
        } else if (token == "score") {
            std::string type;
            int val = 0;
            if (iss >> type >> val) {
                hasScore = true;
                if (type == "cp") {
                    pvLine.isMate = false;
                    pvLine.scoreCp = val;
                } else if (type == "mate") {
                    pvLine.isMate = true;
                    pvLine.mateIn = val;
                    pvLine.scoreCp = (val > 0) ? (30000 - val * 100) : (-30000 - val * 100);
                }
            }
        } else if (token == "pv") {
            std::string move;
            std::string fullPv;
            while (iss >> move) {
                if (pvLine.uciMove.empty()) {
                    pvLine.uciMove = move;
                }
                if (!fullPv.empty()) fullPv += ' ';
                fullPv += move;
            }
            pvLine.pv = fullPv;
            hasPv = !pvLine.uciMove.empty();
            break;
        } else if (token == "currmove" || token == "string") {
            break;
        }
    }

    if (isBound || !hasDepth || !hasScore || !hasPv) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!current_.searching) {
        return;
    }
    if (pvLine.depth > current_.maxDepth) {
        current_.maxDepth = pvLine.depth;
    }
    if (pvLine.selDepth > current_.maxSelDepth) {
        current_.maxSelDepth = pvLine.selDepth;
    }
    if (pvLine.nps > 0) {
        current_.nps = pvLine.nps;
    }
    if (pvLine.nodes > current_.nodes) {
        current_.nodes = pvLine.nodes;
    }
    if (pvLine.hashFull > 0) {
        current_.hashFull = pvLine.hashFull;
    }

    auto upsertLine = [](std::vector<PvLine>& vec, const PvLine& line) {
        auto it = std::find_if(vec.begin(), vec.end(),
            [&](const PvLine& existing) { return existing.rank == line.rank; });
        if (it != vec.end()) {
            *it = line;
        } else {
            vec.push_back(line);
            std::sort(vec.begin(), vec.end(),
                [](const PvLine& a, const PvLine& b) { return a.rank < b.rank; });
        }
    };

    // Atomic depth-snapshot commits: ignore stale depths and avoid mid-depth rank swapping.
    if (pvLine.depth < stagedDepth_) {
        return;
    }
    if (pvLine.depth > stagedDepth_) {
        if (!stagedLines_.empty() && (stagedDepth_ >= 5 || stagedLines_.front().isMate)) {
            commitStagedLocked();
        }
        stagedDepth_ = pvLine.depth;
        stagedLines_.clear();
    }

    upsertLine(stagedLines_, pvLine);

    if (static_cast<int>(stagedLines_.size()) >= savedCfg_.multiPV &&
        (stagedDepth_ >= 5 || stagedLines_.front().isMate)) {
        commitStagedLocked();
    }
}
