#include "analysis/player_analyzer.h"

#include "chess/pgn_parser.h"
#include "engine/stockfish_uci.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <regex>
#include <unordered_map>

namespace {

std::string lowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

double cpToWhiteWinPct(int cp, bool isMate, int mateIn) {
    if (isMate) {
        return (mateIn > 0) ? 100.0 : 0.0;
    }
    return 50.0 + 50.0 * (2.0 / (1.0 + std::exp(-0.00368208 * static_cast<double>(cp))) - 1.0);
}

const char* eloTierDescription(int elo) {
    if (elo >= 2400) return "Üstat / GM Seviyesi (2400+)";
    if (elo >= 2000) return "Usta Adayı / CM-FM (2000-2399)";
    if (elo >= 1600) return "Güçlü Kulüp Oyuncusu (1600-1999)";
    if (elo >= 1200) return "Kulüp Oyuncusu (1200-1599)";
    if (elo >= 800)  return "Amatör (800-1199)";
    if (elo > 0)     return "Başlangıç (0-799)";
    return "Puanı Belirsiz";
}

const char* accuracyImpliedTier(double acc) {
    if (acc >= 89.0) return "Üstat / Motor Seviyesi (2400+)";
    if (acc >= 83.0) return "Usta Seviyesi (2000-2350)";
    if (acc >= 75.0) return "Güçlü Kulüp (1600-1950)";
    if (acc >= 66.0) return "Kulüp Seviyesi (1200-1550)";
    if (acc >= 56.0) return "Amatör (800-1150)";
    return "Başlangıç (<800)";
}

std::string makeScopeLabel(int scopeGames) {
    if (scopeGames <= 0) return "Tüm Kariyer";
    return "Son " + std::to_string(scopeGames) + " Maç";
}

// Extracts per-ply remaining clock seconds from Chess.com `{[%clk H:MM:SS.d]}` tags.
std::vector<double> parsePgnClocks(const std::string& pgn) {
    std::vector<double> clks;
    std::regex clkRe("\\[%clk\\s+(\\d+):(\\d+):(\\d+(?:\\.\\d+)?)\\]");
    for (std::sregex_iterator it(pgn.begin(), pgn.end(), clkRe), end; it != end; ++it) {
        double h = std::stod((*it)[1].str());
        double m = std::stod((*it)[2].str());
        double s = std::stod((*it)[3].str());
        clks.push_back(h * 3600.0 + m * 60.0 + s);
    }
    return clks;
}

struct FastPosEval {
    int whiteCp = 0;
    bool isMate = false;
    int whiteMate = 0;
    double whiteWinPct = 50.0;
    std::string bestMoveUci;
};

FastPosEval evalFast(StockfishUCI& sf, const std::string& fen, int depth, int moveTimeMs, const std::atomic<bool>& cancelFlag) {
    FastPosEval pe;
    sf.analyzeFen(fen, depth, moveTimeMs, false);

    auto start = std::chrono::steady_clock::now();
    while (!cancelFlag.load()) {
        auto res = sf.getResult();
        if (!res.searching && !res.bestMove.empty()) {
            break;
        }
        if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(moveTimeMs + 900)) {
            sf.stop();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }

    auto res = sf.getResult();
    char stm = res.sideToMove;
    if (!res.lines.empty()) {
        const auto& l0 = res.lines[0];
        pe.bestMoveUci = l0.uciMove;
        pe.isMate = l0.isMate;
        pe.whiteMate = (stm == 'w') ? l0.mateIn : -l0.mateIn;
        pe.whiteCp = (stm == 'w') ? l0.scoreCp : -l0.scoreCp;
        pe.whiteWinPct = cpToWhiteWinPct(pe.whiteCp, pe.isMate, pe.whiteMate);
    } else if (!res.bestMove.empty()) {
        pe.bestMoveUci = res.bestMove;
    }
    return pe;
}

// The engine has no move and no score for a mated position, so the result is filled in directly
FastPosEval matedPosition(bool whiteWon) {
    FastPosEval pe;
    pe.isMate = true;
    pe.whiteMate = whiteWon ? 1 : -1;
    pe.whiteWinPct = whiteWon ? 100.0 : 0.0;
    return pe;
}

} // namespace

PlayerAnalyzer::~PlayerAnalyzer() {
    cancel();
}

void PlayerAnalyzer::cancel() {
    cancelFlag_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
}

void PlayerAnalyzer::startAnalysis(const std::string& stockfishPath, const std::string& username, int scopeGames) {
    cancel();
    cancelFlag_ = false;
    uint64_t jobId = ++jobCounter_;
    int cleanScope = (scopeGames <= 0) ? 0 : std::clamp(scopeGames, 1, 500);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        result_ = PlayerAnalysisResult{};
        result_.scopeLabel = makeScopeLabel(cleanScope);
        result_.running = true;
        result_.complete = false;
        result_.statusMsg = username + " profili Chess.com'dan cekiliyor...";
    }

    worker_ = std::thread(&PlayerAnalyzer::workerFunc, this, stockfishPath, username, cleanScope, jobId);
}

PlayerAnalysisResult PlayerAnalyzer::getResult() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
}

void PlayerAnalyzer::workerFunc(std::string stockfishPath, std::string username, int scopeGames, uint64_t jobId) {
    ChessComPlayerProfile profile;
    std::string err;
    if (!ChessComFetcher::fetchPlayerProfile(username, profile, err)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.errorMsg = "Profil alinamadi: " + err;
        }
        return;
    }

    if (cancelFlag_.load()) return;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.profile = profile;
            if (!profile.avatarBytes.empty()) {
                result_.avatarRevision = jobId;
            }
            result_.statusMsg = makeScopeLabel(scopeGames) + " indiriliyor...";
        }
    }

    std::vector<RemoteGameSummary> games;
    if (!ChessComFetcher::fetchRecentGames(profile.username, games, err, scopeGames) || games.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.errorMsg = "Mac gecmisi alinamadi: " + err;
        }
        return;
    }

    if (cancelFlag_.load()) return;

    const std::string targetLower = lowerStr(profile.username);

    // 1. Aggregate full-scope career records, time controls, streaks & top openings across ALL fetched games
    std::unordered_map<std::string, OpeningStat> openingMap;
    int sWins = 0, sDraws = 0, sLosses = 0;
    int rapidCnt = 0, blitzCnt = 0, bulletCnt = 0;

    for (const auto& g : games) {
        std::string opKey = g.openingName.empty() ? "Standart Acilis" : g.openingName;
        bool isWhite = (lowerStr(g.white) == targetLower);
        int outcome = 0;
        if (g.result == "1-0") outcome = isWhite ? 1 : -1;
        else if (g.result == "0-1") outcome = isWhite ? -1 : 1;

        if (outcome > 0) ++sWins;
        else if (outcome < 0) ++sLosses;
        else ++sDraws;

        if (g.timeClass == "rapid") ++rapidCnt;
        else if (g.timeClass == "blitz") ++blitzCnt;
        else if (g.timeClass == "bullet") ++bulletCnt;

        auto& st = openingMap[opKey];
        st.name = opKey;
        if (st.eco.empty()) st.eco = g.eco;
        ++st.games;
        if (outcome > 0) ++st.wins;
        else if (outcome < 0) ++st.losses;
        else ++st.draws;
    }

    // Chronological best win streak (games are newest-first, iterate backwards)
    int bestStreak = 0, curStreak = 0;
    for (auto it = games.rbegin(); it != games.rend(); ++it) {
        bool isWhite = (lowerStr(it->white) == targetLower);
        int outcome = 0;
        if (it->result == "1-0") outcome = isWhite ? 1 : -1;
        else if (it->result == "0-1") outcome = isWhite ? -1 : 1;
        if (outcome > 0) {
            ++curStreak;
            bestStreak = std::max(bestStreak, curStreak);
        } else {
            curStreak = 0;
        }
    }

    std::vector<OpeningStat> sortedOpenings;
    sortedOpenings.reserve(openingMap.size());
    for (auto& kv : openingMap) {
        sortedOpenings.push_back(kv.second);
    }
    std::sort(sortedOpenings.begin(), sortedOpenings.end(), [](const OpeningStat& a, const OpeningStat& b) {
        if (a.games != b.games) return a.games > b.games;
        return a.wins > b.wins;
    });
    if (sortedOpenings.size() > 8) sortedOpenings.resize(8);

    // 2. Parse playable standard games (>= 12 plies)
    struct ParsedCandidate {
        RemoteGameSummary summary;
        ParsedGame parsed;
        bool playerIsWhite = true;
    };
    std::vector<ParsedCandidate> allCandidates;
    allCandidates.reserve(games.size());
    for (const auto& g : games) {
        ParsedGame pg;
        std::string perr;
        if (!PgnParser::parse(g.pgn, pg, perr)) continue;
        if (pg.plies.size() < 12) continue;
        ParsedCandidate cand;
        cand.summary = g;
        cand.parsed = std::move(pg);
        cand.playerIsWhite = (lowerStr(cand.parsed.white) == targetLower);
        allCandidates.push_back(std::move(cand));
    }

    if (allCandidates.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.errorMsg = "Yeterli uzunlukta standart satranc maci bulunamadi (en az 6 hamle).";
        }
        return;
    }

    // Choose adaptive Stockfish speed & sample budget based on scope
    int sfDepth = 11;
    int sfMoveTime = 24;
    size_t maxSfGames = 10;
    if (scopeGames == 0) {
        sfDepth = 8;
        sfMoveTime = 10;
        maxSfGames = 55;
    } else if (scopeGames >= 100) {
        sfDepth = 8;
        sfMoveTime = 11;
        maxSfGames = 50;
    } else if (scopeGames >= 50) {
        sfDepth = 9;
        sfMoveTime = 14;
        maxSfGames = 35;
    } else if (scopeGames >= 20) {
        sfDepth = 10;
        sfMoveTime = 18;
        maxSfGames = 20;
    }

    // Select games evenly spaced across the full selected scope when allCandidates.size() > maxSfGames
    std::vector<ParsedCandidate> selected;
    if (allCandidates.size() <= maxSfGames) {
        selected = std::move(allCandidates);
    } else {
        selected.reserve(maxSfGames);
        for (size_t i = 0; i < maxSfGames; ++i) {
            size_t idx = (i * (allCandidates.size() - 1)) / std::max<size_t>(1, maxSfGames - 1);
            selected.push_back(std::move(allCandidates[idx]));
        }
    }

    // Determine primary Elo rating
    int primaryElo = std::max({profile.rapidRating, profile.blitzRating, profile.bulletRating, profile.dailyRating});
    if (primaryElo <= 0) {
        const auto& c0 = selected.front();
        try {
            primaryElo = std::stoi(c0.playerIsWhite ? c0.parsed.whiteElo : c0.parsed.blackElo);
        } catch (...) {}
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.totalRecentGames = static_cast<int>(games.size());
            result_.totalGames = static_cast<int>(selected.size());
            result_.playerElo = primaryElo;
            result_.tierLabel = eloTierDescription(primaryElo);
            result_.scopeWins = sWins;
            result_.scopeDraws = sDraws;
            result_.scopeLosses = sLosses;
            result_.bestWinStreak = bestStreak;
            result_.rapidGames = rapidCnt;
            result_.blitzGames = blitzCnt;
            result_.bulletGames = bulletCnt;
            result_.topOpenings = sortedOpenings;
            result_.statusMsg = "Stockfish " + std::to_string(selected.size()) + " maci taramaya basliyor...";
        }
    }

    StockfishUCI sf;
    if (!sf.start(stockfishPath)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.errorMsg = "Stockfish baslatilamadi!";
        }
        return;
    }
    int hw = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    int threads = std::clamp(hw / 2, 2, 10);
    sf.configure(threads, 256, false, 3000, 20, 1, 10);

    std::vector<GameAccSample> samples;
    std::vector<double> gameAccuracies;
    std::vector<double> thinkTimes;
    int totalPlayerNonBookMoves = 0;
    int totalTop1Matches = 0;
    int totalBlundersOrMistakes = 0;
    int totalMovesAcrossGames = 0;
    int suspiciousHighGames = 0;

    for (size_t gi = 0; gi < selected.size() && !cancelFlag_.load(); ++gi) {
        const auto& cand = selected[gi];
        const auto& pg = cand.parsed;
        const int nPlies = static_cast<int>(pg.plies.size());

        std::vector<FastPosEval> evals;
        evals.reserve(nPlies + 1);
        evals.push_back(evalFast(sf, pg.initialFen, sfDepth, sfMoveTime, cancelFlag_));

        for (int pi = 0; pi < nPlies && !cancelFlag_.load(); ++pi) {
            if ((pi % 3) == 0 || pi + 1 == nPlies) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (jobCounter_.load() == jobId) {
                    result_.currentGame = static_cast<int>(gi + 1);
                    result_.currentPly = pi + 1;
                    result_.totalPlies = nPlies;
                    char msgBuf[144];
                    std::snprintf(msgBuf, sizeof(msgBuf), "Mac %d/%d inceleniyor (%d/%d hamle)...",
                        static_cast<int>(gi + 1), static_cast<int>(selected.size()), pi + 1, nPlies);
                    result_.statusMsg = msgBuf;
                }
            }
            const PlyRecord& ply = pg.plies[pi];
            evals.push_back(ply.isCheckmate() ? matedPosition(ply.isWhite)
                                              : evalFast(sf, ply.afterFen, sfDepth, sfMoveTime, cancelFlag_));
        }

        if (cancelFlag_.load() || static_cast<int>(evals.size()) < nPlies + 1) break;

        double accSum = 0.0;
        int playerMoves = 0;
        int gameNonBook = 0;
        int gameTop1 = 0;
        int gameBlunders = 0;
        int gameMistakes = 0;

        for (int pi = 0; pi < nPlies; ++pi) {
            const PlyRecord& ply = pg.plies[pi];
            if (ply.isWhite != cand.playerIsWhite) continue;

            const FastPosEval& before = evals[pi];
            const FastPosEval& after = evals[pi + 1];
            double pWinBefore = ply.isWhite ? before.whiteWinPct : (100.0 - before.whiteWinPct);
            double pWinAfter  = ply.isWhite ? after.whiteWinPct  : (100.0 - after.whiteWinPct);
            double winDiff = std::max(0.0, pWinBefore - pWinAfter);
            double acc = std::clamp(103.1668 * std::exp(-0.04354 * winDiff) - 3.1669, 0.0, 100.0);

            accSum += acc;
            ++playerMoves;

            if (pi >= 8) {
                ++gameNonBook;
                if (ply.uci == before.bestMoveUci || winDiff <= 0.35) {
                    ++gameTop1;
                }
                if (winDiff > 20.0) ++gameBlunders;
                else if (winDiff > 10.0) ++gameMistakes;
            }
        }

        double gAcc = (playerMoves > 0) ? (accSum / playerMoves) : 0.0;
        double officialAcc = cand.playerIsWhite ? cand.summary.cachedWhiteAcc : cand.summary.cachedBlackAcc;
        if (officialAcc >= 0.0 && officialAcc <= 100.0) {
            gAcc = 0.5 * gAcc + 0.5 * officialAcc;
        }
        gameAccuracies.push_back(gAcc);
        if (primaryElo < 1800 && gAcc >= 90.0 && playerMoves >= 18) {
            ++suspiciousHighGames;
        }

        totalPlayerNonBookMoves += gameNonBook;
        totalTop1Matches += gameTop1;
        totalBlundersOrMistakes += (gameBlunders + gameMistakes);
        totalMovesAcrossGames += playerMoves;

        if (cand.summary.timeClass != "bullet") {
            auto clks = parsePgnClocks(cand.summary.pgn);
            if (static_cast<int>(clks.size()) >= nPlies) {
                for (int pi = 8; pi < nPlies; ++pi) {
                    if (pg.plies[pi].isWhite != cand.playerIsWhite) continue;
                    if (pi >= 2) {
                        double spent = clks[pi - 2] - clks[pi];
                        if (spent > 0.1 && spent < 180.0) {
                            thinkTimes.push_back(spent);
                        }
                    }
                }
            }
        }

        GameAccSample sample;
        sample.opponent = cand.playerIsWhite ? pg.black : pg.white;
        sample.color = cand.playerIsWhite ? "Beyaz" : "Siyah";
        if (pg.result == "1-0") sample.result = cand.playerIsWhite ? "Kazandı" : "Kaybetti";
        else if (pg.result == "0-1") sample.result = cand.playerIsWhite ? "Kaybetti" : "Kazandı";
        else sample.result = "Berabere";
        sample.timeClass = cand.summary.timeClass.empty() ? "chess" : cand.summary.timeClass;
        sample.opening = cand.summary.openingName;
        sample.accuracy = gAcc;
        sample.top1MatchPct = (gameNonBook > 0) ? static_cast<int>(std::lround(100.0 * gameTop1 / gameNonBook)) : 0;
        sample.blunders = gameBlunders;
        sample.mistakes = gameMistakes;
        sample.moveCount = playerMoves;
        sample.pgn = cand.summary.pgn;
        samples.push_back(std::move(sample));
    }

    sf.shutdown();

    if (cancelFlag_.load() || gameAccuracies.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (jobCounter_.load() == jobId) {
            result_.running = false;
            result_.statusMsg = cancelFlag_.load() ? "Analiz durduruldu." : "Analiz tamamlanamadi.";
        }
        return;
    }

    double avgAcc = 0.0;
    double bestG = 0.0;
    double worstG = 100.0;
    for (double a : gameAccuracies) {
        avgAcc += a;
        bestG = std::max(bestG, a);
        worstG = std::min(worstG, a);
    }
    avgAcc /= gameAccuracies.size();

    double varAcc = 0.0;
    for (double a : gameAccuracies) varAcc += (a - avgAcc) * (a - avgAcc);
    double stdAcc = std::sqrt(varAcc / gameAccuracies.size());

    double top1Pct = (totalPlayerNonBookMoves > 0) ? (100.0 * totalTop1Matches / totalPlayerNonBookMoves) : 0.0;
    double blunderPct = (totalPlayerNonBookMoves > 0) ? (100.0 * totalBlundersOrMistakes / totalPlayerNonBookMoves) : 0.0;
    double avgMoves = static_cast<double>(totalMovesAcrossGames) / gameAccuracies.size();

    int effElo = (primaryElo > 0) ? primaryElo : 1000;
    double expectedAcc = std::clamp(40.0 + (effElo / 2400.0) * 47.0, 40.0, 91.0);
    double accGap = avgAcc - expectedAcc;

    double clockCov = -1.0;
    if (thinkTimes.size() >= 24) {
        double meanT = 0.0;
        for (double t : thinkTimes) meanT += t;
        meanT /= thinkTimes.size();
        double varT = 0.0;
        for (double t : thinkTimes) varT += (t - meanT) * (t - meanT);
        if (meanT > 0.2) {
            clockCov = std::sqrt(varT / thinkTimes.size()) / meanT;
        }
    }

    int risk = 0;
    std::vector<std::string> findings;
    char fbuf[192];

    if (profile.status.find("fair_play") != std::string::npos) {
        risk = 100;
        findings.push_back("RESMİ UYARI: Bu hesap Chess.com tarafından Fair Play (hile) ihlali nedeniyle kapatılmış!");
    } else {
        if (accGap >= 24.0) {
            risk += 48;
            std::snprintf(fbuf, sizeof(fbuf), "Puanına göre beklenen doğruluk ~%%%.1f iken seçilen dönem ortalaması %%%.1f (+%%%.1f fark - çok anormal).", expectedAcc, avgAcc, accGap);
            findings.push_back(fbuf);
        } else if (accGap >= 16.0) {
            risk += 32;
            std::snprintf(fbuf, sizeof(fbuf), "Elo seviyesinin (+%%%.1f) oldukça üzerinde bir doğrulukla (%%%.1f) oynuyor.", accGap, avgAcc);
            findings.push_back(fbuf);
        } else if (accGap >= 9.0) {
            risk += 14;
            std::snprintf(fbuf, sizeof(fbuf), "Elo beklentisinin biraz üzerinde performans (%%%.1f vs beklenen %%%.1f).", avgAcc, expectedAcc);
            findings.push_back(fbuf);
        } else {
            std::snprintf(fbuf, sizeof(fbuf), "Ortalama doğruluk (%%%.1f), %d Elo seviyesi beklentisiyle (%%%.1f) uyumlu.", avgAcc, effElo, expectedAcc);
            findings.push_back(fbuf);
        }

        if (top1Pct >= 68.0) {
            risk += 36;
            std::snprintf(fbuf, sizeof(fbuf), "Hamlelerin %%%.1f'i Stockfish #1 en iyi hamleyle birebir eşleşiyor (yüksek motor işareti).", top1Pct);
            findings.push_back(fbuf);
        } else if (top1Pct >= 58.0 && effElo < 2000) {
            risk += 22;
            std::snprintf(fbuf, sizeof(fbuf), "Motor #1 birebir eşleşme oranı (%%%.1f) bu puan grubu için dikkat çekici düzeyde yüksek.", top1Pct);
            findings.push_back(fbuf);
        } else if (top1Pct >= 48.0 && effElo < 1300) {
            risk += 12;
            std::snprintf(fbuf, sizeof(fbuf), "Alt puan seviyesine göre motor #1 eşleşmesi biraz yüksek (%%%.1f).", top1Pct);
            findings.push_back(fbuf);
        } else {
            std::snprintf(fbuf, sizeof(fbuf), "Stockfish #1 eşleşme oranı %%%.1f ile doğal insan dağılımında.", top1Pct);
            findings.push_back(fbuf);
        }

        if (effElo < 1600 && blunderPct < 2.2) {
            risk += 14;
            std::snprintf(fbuf, sizeof(fbuf), "Açılış sonrası hata/büyük hata oranı çok düşük (%%%.1f).", blunderPct);
            findings.push_back(fbuf);
        } else if (effElo < 2000 && blunderPct < 1.0) {
            risk += 14;
            std::snprintf(fbuf, sizeof(fbuf), "Geniş maç örneğinde neredeyse hiç taktik hata yapmamış (%%%.1f).", blunderPct);
            findings.push_back(fbuf);
        } else {
            std::snprintf(fbuf, sizeof(fbuf), "Oyun içi hata oranı %%%.1f — normal insansı hata sıklığı görülüyor.", blunderPct);
            findings.push_back(fbuf);
        }

        if (suspiciousHighGames >= 2) {
            risk += 14;
            std::snprintf(fbuf, sizeof(fbuf), "İncelenen %d maçın %d tanesinde %%%.0f+ üstü kusursuza yakın oyun var.",
                static_cast<int>(gameAccuracies.size()), suspiciousHighGames, 90.0);
            findings.push_back(fbuf);
        }

        if (clockCov >= 0.0 && clockCov < 0.34 && avgAcc >= 78.0) {
            risk += 12;
            findings.push_back("Hamle süreleri robotik derecede tekdüze (karmaşık ve basit hamlelerde benzer süre).");
        }

        risk = std::clamp(risk, 0, 99);
        if (samples.size() < 3) {
            risk = std::min(risk, 75);
            findings.push_back("Not: Analiz edilen maç sayısı az olduğu için sonuç ön izleme niteliğindedir.");
        }
    }

    std::string vTitle, vDetail;
    if (risk >= 75) {
        vTitle = "Çok Yüksek Motor Yardımı / Hile Şüphesi";
        vDetail = "İstatistiksel veriler puanının çok üzerinde motor benzeri doğruluk ve düşük hata oranı gösteriyor.";
    } else if (risk >= 50) {
        vTitle = "Şüpheli — Yüksek Yardım Olasılığı";
        vDetail = "Bazı maçlarda dış yardım veya ikinci hesap (smurf) belirtileri var; kritik anlar incelenmeli.";
    } else if (risk >= 26) {
        vTitle = "Düşük Şüphe / Formda Oyuncu";
        vDetail = "Ara sıra çok iyi maçlar çıkarsa da genel hata dağılımı ve stil doğal görünüyor.";
    } else {
        vTitle = "Temiz / Doğal İnsansı Oyun";
        vDetail = "Doğruluk oranı, hata sayısı ve hamle çeşitliliği kendi Elo seviyesiyle tamamen tutarlı.";
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (jobCounter_.load() == jobId) {
        result_.gamesAnalyzed = static_cast<int>(samples.size());
        result_.bestGameAccuracy = bestG;
        result_.worstGameAccuracy = worstG;
        result_.avgMovesPerGame = avgMoves;
        result_.avgAccuracy = avgAcc;
        result_.expectedAccuracy = expectedAcc;
        result_.top1MatchPct = top1Pct;
        result_.blunderRatePct = blunderPct;
        result_.accuracyStdDev = stdAcc;
        result_.clockUniformity = clockCov;
        result_.effectiveTier = accuracyImpliedTier(avgAcc);
        result_.cheatRiskScore = risk;
        result_.verdictTitle = vTitle;
        result_.verdictDetail = vDetail;
        result_.findings = std::move(findings);
        result_.recentSamples = std::move(samples);
        result_.running = false;
        result_.complete = true;
        result_.statusMsg = "Kariyer analizi tamamlandi!";
    }
}
