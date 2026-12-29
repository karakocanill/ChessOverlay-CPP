#include "analysis/game_analyzer.h"
#include "analysis/mistake_reason.h"

#include "chess/board_state.h"
#include "engine/stockfish_uci.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>

namespace {

double cpToWhiteWinPct(int cp, bool isMate, int mateIn) {
    if (isMate) {
        return (mateIn > 0) ? 100.0 : 0.0;
    }
    return 50.0 + 50.0 * (2.0 / (1.0 + std::exp(-0.00368208 * static_cast<double>(cp))) - 1.0);
}

int pieceMaterialValue(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return 1;
        case 'N': return 3;
        case 'B': return 3;
        case 'R': return 5;
        case 'Q': return 9;
        default:  return 0;
    }
}

struct PosEval {
    int whiteCp = 0;
    bool isMate = false;
    int whiteMate = 0;
    int sideMateIn = 0;
    double whiteWinPct = 50.0;
    double secondBestWhiteWinPct = 50.0;
    bool hasSecond = false;
    std::string bestMoveUci;
    std::string bestPv;
};

PosEval evalPosition(StockfishUCI& sf, const std::string& fen, int moveTimeMs, const std::atomic<bool>& cancelFlag) {
    PosEval pe;
    sf.analyzeFen(fen, 16, moveTimeMs, false);

    auto start = std::chrono::steady_clock::now();
    while (!cancelFlag.load()) {
        auto res = sf.getResult();
        if (!res.searching && !res.bestMove.empty()) {
            break;
        }
        if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(moveTimeMs + 1500)) {
            sf.stop();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }

    auto res = sf.getResult();
    char stm = res.sideToMove;
    if (!res.lines.empty()) {
        const auto& l0 = res.lines[0];
        pe.bestMoveUci = l0.uciMove;
        pe.bestPv = !l0.pv.empty() ? l0.pv : l0.uciMove;
        pe.isMate = l0.isMate;
        pe.sideMateIn = l0.mateIn;
        pe.whiteMate = (stm == 'w') ? l0.mateIn : -l0.mateIn;
        pe.whiteCp = (stm == 'w') ? l0.scoreCp : -l0.scoreCp;
        pe.whiteWinPct = cpToWhiteWinPct(pe.whiteCp, pe.isMate, pe.whiteMate);

        if (res.lines.size() >= 2) {
            const auto& l1 = res.lines[1];
            int wMate2 = (stm == 'w') ? l1.mateIn : -l1.mateIn;
            int wCp2 = (stm == 'w') ? l1.scoreCp : -l1.scoreCp;
            pe.secondBestWhiteWinPct = cpToWhiteWinPct(wCp2, l1.isMate, wMate2);
            pe.hasSecond = true;
        }
    } else if (!res.bestMove.empty()) {
        pe.bestMoveUci = res.bestMove;
        // No legal move: mate or stalemate. Games recorded from the screen carry no '#' to tell us earlier.
        BoardState bs;
        if (res.bestMove == "(none)" && BoardState::fromFen(fen, bs)) {
            const bool white = bs.sideToMove == 'w';
            for (int r = 0; r < 8; ++r) {
                for (int c = 0; c < 8; ++c) {
                    if (bs.board[r][c] != (white ? 'K' : 'k') || !bs.isSquareAttacked(r, c, white ? 'b' : 'w')) continue;
                    pe.isMate = true;
                    pe.whiteMate = white ? -1 : 1;
                    pe.whiteWinPct = white ? 0.0 : 100.0;
                }
            }
        }
    }
    return pe;
}

// The engine has no move and no score for a mated position, so the result is filled in directly
PosEval matedPosition(bool whiteWon) {
    PosEval pe;
    pe.isMate = true;
    pe.whiteMate = whiteWon ? 1 : -1;
    pe.whiteWinPct = whiteWon ? 100.0 : 0.0;
    return pe;
}

} // namespace

GameAnalyzer::~GameAnalyzer() {
    cancel();
}

void GameAnalyzer::cancel() {
    cancelFlag_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
}

void GameAnalyzer::startAnalysis(const std::string& stockfishPath, const ParsedGame& game, int moveTimeMs) {
    cancel();
    cancelFlag_ = false;
    uint64_t jobId = ++jobCounter_;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        result_ = GameReviewResult{};
        result_.white = game.white;
        result_.black = game.black;
        result_.whiteElo = game.whiteElo;
        result_.blackElo = game.blackElo;
        result_.result = game.result;
        result_.date = game.date;
        result_.eco = game.eco;
        result_.initialFen = game.initialFen;
        result_.running = true;
        result_.complete = false;
        result_.currentPly = 0;
        result_.totalPlies = static_cast<int>(game.plies.size());
        result_.statusMsg = "Stockfish mac analizi baslatiliyor...";
    }

    worker_ = std::thread(&GameAnalyzer::workerFunc, this, stockfishPath, game, moveTimeMs, jobId);
}

GameReviewResult GameAnalyzer::getResult() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
}

void GameAnalyzer::workerFunc(std::string stockfishPath, ParsedGame game, int moveTimeMs, uint64_t jobId) {
    StockfishUCI sf;
    if (!sf.start(stockfishPath)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.statusMsg = "Analiz motoru baslatilamadi!";
        }
        return;
    }

    int hw = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    int threads = std::clamp(hw / 2, 2, 8);
    sf.configure(threads, 256, false, 3000, 20, 2, 10);

    const int nPlies = static_cast<int>(game.plies.size());
    std::vector<PosEval> evals;
    evals.reserve(nPlies + 1);

    evals.push_back(evalPosition(sf, game.initialFen, moveTimeMs, cancelFlag_));

    for (int i = 0; i < nPlies && !cancelFlag_.load(); ++i) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            result_.currentPly = i + 1;
            result_.statusMsg = "Analiz ediliyor: " + std::to_string(i + 1) + " / " + std::to_string(nPlies);
        }
        const PlyRecord& ply = game.plies[i];
        evals.push_back(ply.isCheckmate() ? matedPosition(ply.isWhite)
                                          : evalPosition(sf, ply.afterFen, moveTimeMs, cancelFlag_));
    }

    sf.shutdown();

    if (cancelFlag_.load() || static_cast<int>(evals.size()) < nPlies + 1) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.statusMsg = "Analiz iptal edildi.";
        }
        return;
    }

    double wAccSum = 0.0, bAccSum = 0.0;
    int wMoves = 0, bMoves = 0;

    std::vector<AnalyzedMove> analyzed;
    analyzed.reserve(nPlies);
    int wCounts[9]{};
    int bCounts[9]{};

    for (int i = 0; i < nPlies; ++i) {
        const PlyRecord& ply = game.plies[i];
        const PosEval& before = evals[i];
        const PosEval& after = evals[i + 1];

        double pWinBefore = ply.isWhite ? before.whiteWinPct : (100.0 - before.whiteWinPct);
        double pWinAfter  = ply.isWhite ? after.whiteWinPct  : (100.0 - after.whiteWinPct);
        double winDiff = std::max(0.0, pWinBefore - pWinAfter);
        double acc = std::clamp(103.1668 * std::exp(-0.04354 * winDiff) - 3.1669, 0.0, 100.0);

        double gapToSecond = 0.0;
        if (before.hasSecond) {
            double pWinSecond = ply.isWhite ? before.secondBestWhiteWinPct : (100.0 - before.secondBestWhiteWinPct);
            gapToSecond = std::max(0.0, pWinBefore - pWinSecond);
        }

        // Sacrifice / hanging piece check for Brilliant (!!)
        bool isSacrifice = false;
        int movedVal = pieceMaterialValue(ply.movedPiece);
        int capVal = pieceMaterialValue(ply.capturedPiece);
        if (movedVal >= 3 && capVal < movedVal) {
            BoardState afterBs;
            if (BoardState::fromFen(ply.afterFen, afterBs)) {
                char enemy = ply.isWhite ? 'b' : 'w';
                if (afterBs.isSquareAttacked(ply.toR, ply.toC, enemy)) {
                    isSacrifice = true;
                }
            }
        }

        MoveClass cls = MoveClass::Good;
        if (ply.isCheckmate()) {
            cls = MoveClass::Best;
        } else if (i < 6 && winDiff <= 2.0) {
            cls = MoveClass::Book;
        } else if (isSacrifice && winDiff <= 2.2 && pWinAfter >= 42.0 &&
                   (ply.uci == before.bestMoveUci || gapToSecond >= 6.0 || i >= 6)) {
            cls = MoveClass::Brilliant;
        } else if (winDiff <= 1.5 && gapToSecond >= 10.0 && pWinAfter >= 35.0) {
            cls = MoveClass::Great;
        } else if (ply.uci == before.bestMoveUci || winDiff <= 0.6) {
            cls = MoveClass::Best;
        } else if (winDiff <= 2.5) {
            cls = MoveClass::Excellent;
        } else if (winDiff <= 5.0) {
            cls = MoveClass::Good;
        } else if (winDiff <= 10.0) {
            cls = MoveClass::Inaccuracy;
        } else if (winDiff <= 20.0) {
            cls = MoveClass::Mistake;
        } else {
            cls = MoveClass::Blunder;
        }

        if (ply.isWhite) {
            wAccSum += acc;
            ++wMoves;
            ++wCounts[static_cast<int>(cls)];
        } else {
            bAccSum += acc;
            ++bMoves;
            ++bCounts[static_cast<int>(cls)];
        }

        AnalyzedMove am;
        am.ply = ply;
        am.evalBeforeCp = before.whiteCp;
        am.evalAfterCp = after.whiteCp;
        am.isMateBefore = before.isMate;
        am.mateBefore = before.whiteMate;
        am.isMateAfter = after.isMate;
        am.mateAfter = after.whiteMate;
        am.bestMoveUci = before.bestMoveUci;
        am.winPctBefore = before.whiteWinPct;
        am.winPctAfter = after.whiteWinPct;
        am.accuracy = acc;
        am.classification = cls;
        if ((cls == MoveClass::Mistake || cls == MoveClass::Blunder) &&
            (!after.bestPv.empty() || (after.isMate && after.sideMateIn > 0))) {
            BoardState beforeBs;
            if (BoardState::fromFen(ply.beforeFen, beforeBs)) {
                const bool refMates = after.isMate && after.sideMateIn > 0;
                const bool missedMate = before.isMate && (ply.isWhite ? before.whiteMate > 0 : before.whiteMate < 0);
                const MistakeReason mr = explainMistake(
                    beforeBs, ply.uci, before.bestMoveUci,
                    after.bestPv, refMates, after.sideMateIn, missedMate
                );
                if (mr.kind != MistakeReasonKind::None && !mr.text.empty()) {
                    am.mistakeReason = mr.text;
                }
            }
        }
        analyzed.push_back(std::move(am));
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (jobCounter_.load() == jobId) {
        result_.moves = std::move(analyzed);
        result_.whiteAccuracy = (wMoves > 0) ? (wAccSum / wMoves) : 0.0;
        result_.blackAccuracy = (bMoves > 0) ? (bAccSum / bMoves) : 0.0;
        for (int k = 0; k < 9; ++k) {
            result_.whiteCounts[k] = wCounts[k];
            result_.blackCounts[k] = bCounts[k];
        }
        result_.running = false;
        result_.complete = true;
        result_.statusMsg = "Analiz tamamlandi!";
    }
}
