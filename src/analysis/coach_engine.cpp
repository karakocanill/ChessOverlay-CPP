#include "analysis/coach_engine.h"

#include "chess/board_state.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

int pieceValue(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return 1;
        case 'N': return 3;
        case 'B': return 3;
        case 'R': return 5;
        case 'Q': return 9;
        case 'K': return 100;
        default:  return 0;
    }
}

const char* pieceTurkish(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'K': return "Şah";
        case 'Q': return "Vezir";
        case 'R': return "Kale";
        case 'B': return "Fil";
        case 'N': return "At";
        case 'P': return "Piyon";
        default:  return "Taş";
    }
}

int evalCpFromSide(const PvLine& line) {
    if (line.isMate) {
        return (line.mateIn > 0) ? (10000 - line.mateIn * 10) : (-10000 - line.mateIn * 10);
    }
    return line.scoreCp;
}

double cpToWinPct(int cp) {
    return 50.0 + 50.0 * (2.0 / (1.0 + std::exp(-0.00368208 * static_cast<double>(cp))) - 1.0);
}

double moveAccuracyPct(int bestCp, int candCp) {
    double bestW = cpToWinPct(bestCp);
    double candW = cpToWinPct(candCp);
    double winDiff = std::max(0.0, bestW - candW);
    return std::clamp(103.1668 * std::exp(-0.04354 * winDiff) - 3.1669, 0.0, 100.0);
}

bool parseUciMove(const std::string& uci, int& fr, int& fc, int& tr, int& tc) {
    if (uci.size() < 4) return false;
    char f1 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[0])));
    char r1 = uci[1];
    char f2 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[2])));
    char r2 = uci[3];
    if (f1 < 'a' || f1 > 'h' || r1 < '1' || r1 > '8') return false;
    if (f2 < 'a' || f2 > 'h' || r2 < '1' || r2 > '8') return false;
    fc = f1 - 'a';
    fr = 7 - (r1 - '1');
    tc = f2 - 'a';
    tr = 7 - (r2 - '1');
    return true;
}

bool isMoveSacrificeOrSharp(const BoardState& bs, const PvLine& line) {
    int fr = 0, fc = 0, tr = 0, tc = 0;
    if (!parseUciMove(line.uciMove, fr, fc, tr, tc)) return false;

    char moved = bs.board[fr][fc];
    char cap = bs.board[tr][tc];
    int mVal = pieceValue(moved);
    int cVal = pieceValue(cap);
    if (mVal < 3) return false;

    BoardState after = bs;
    after.board[fr][fc] = '.';
    after.board[tr][tc] = moved;
    char enemy = (bs.sideToMove == 'w') ? 'b' : 'w';

    if (cVal < mVal && after.isSquareAttacked(tr, tc, enemy)) {
        return true;
    }
    return false;
}

std::string buildMoveReason(const BoardState& bs, const std::string& uci) {
    int fr = 0, fc = 0, tr = 0, tc = 0;
    if (!parseUciMove(uci, fr, fc, tr, tc)) return "konumunu geliştirir";

    char moved = bs.board[fr][fc];
    char up = static_cast<char>(std::toupper(static_cast<unsigned char>(moved)));
    char cap = bs.board[tr][tc];

    if (up == 'K' && std::abs(tc - fc) == 2) {
        return "şahı güvene alır (Rok)";
    }
    if (cap != '.') {
        return std::string("rakibin ") + pieceTurkish(cap) + " taşını alır";
    }
    if ((tr == 3 || tr == 4) && (tc == 3 || tc == 4)) {
        return "merkez kontrolünü güçlendirir";
    }
    if (up == 'N' || up == 'B') {
        return "taş gelişimini tamamlar";
    }
    if (up == 'R') {
        return "açık/yarı açık dikeyi kontrol eder";
    }
    return "dengeli ve sade oyun kurar";
}

uint32_t fnv1a(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

} // namespace

CoachDecision CoachEngine::evaluate(
    const std::string& fen,
    const AnalysisResult& analysis,
    int targetElo,
    double playerAccuracyPct,
    bool enableTrapTests
) {
    CoachDecision out;
    if (fen.empty() || analysis.lines.empty()) {
        return out;
    }

    BoardState bs;
    if (!BoardState::fromFen(fen, bs)) {
        return out;
    }

    out.active = true;
    const char us = bs.sideToMove;
    const char enemy = (us == 'w') ? 'b' : 'w';

    // 1. Detect Check & Hanging / Threatened Pieces
    bool inCheck = false;
    int bestThreatVal = 0;
    int thrR = -1, thrC = -1;
    char thrPiece = '.';
    bool thrUndefended = false;

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            char p = bs.board[r][c];
            if (p == '.') continue;
            bool isW = (p >= 'A' && p <= 'Z');
            if ((us == 'w') != isW) continue;

            char up = static_cast<char>(std::toupper(static_cast<unsigned char>(p)));
            if (up == 'K') {
                if (bs.isSquareAttacked(r, c, enemy)) {
                    inCheck = true;
                }
                continue;
            }
            int v = pieceValue(p);
            if (v >= 3 && bs.isSquareAttacked(r, c, enemy)) {
                bool defended = bs.isSquareAttacked(r, c, us);
                if (!defended) {
                    int score = v * 10 + 5;
                    if (score > bestThreatVal) {
                        bestThreatVal = score;
                        thrR = r; thrC = c; thrPiece = p;
                        thrUndefended = true;
                    }
                } else if (up == 'Q') {
                    int score = v * 10;
                    if (score > bestThreatVal) {
                        bestThreatVal = score;
                        thrR = r; thrC = c; thrPiece = p;
                        thrUndefended = false;
                    }
                }
            }
        }
    }

    if (inCheck) {
        out.threatWarning = "ŞAH TEHDİDİ: Önce şahını kurtarmalısın!";
    } else if (thrR >= 0) {
        char sqName[3] = {static_cast<char>('a' + thrC), static_cast<char>('8' - thrR), 0};
        if (thrUndefended) {
            out.threatWarning = std::string("TEHDİT: ") + sqName + " karesindeki " + pieceTurkish(thrPiece) + " boşta (korumasız)!";
        } else {
            out.threatWarning = std::string("DİKKAT: ") + sqName + " karesindeki Vezir tehdit altında!";
        }
    }

    // 2. Compute Exact Elo & Accuracy Band Envelope
    const PvLine& l0 = analysis.lines[0];
    int bestCp = evalCpFromSide(l0);
    out.bestScoreCp = bestCp;
    out.recommendedUci = l0.uciMove;
    out.recommendedScoreCp = bestCp;

    int clampedElo = std::clamp(targetElo, 300, 2600);
    double targetAcc = std::clamp(playerAccuracyPct, 35.0, 98.0);
    double bandMinAcc = std::max(32.0, targetAcc - 16.0);
    double bandMaxAcc = (targetAcc >= 88.0) ? 100.0 : std::min(99.5, targetAcc + 12.0);
    out.targetBandMinAcc = static_cast<int>(std::lround(bandMinAcc));
    out.targetBandMaxAcc = static_cast<int>(std::lround(bandMaxAcc));

    int maxCpLoss = static_cast<int>(std::lround(std::clamp(140.0 - (clampedElo - 300) * 0.055, 15.0, 140.0)));

    struct CandInfo {
        int idx = 0;
        int cp = 0;
        int cpLoss = 0;
        double acc = 100.0;
        bool sharp = false;
        bool inStrictBand = false;
        double distFromTarget = 0.0;
    };

    std::vector<CandInfo> cands;
    cands.reserve(analysis.lines.size());
    for (size_t i = 0; i < analysis.lines.size(); ++i) {
        const PvLine& ln = analysis.lines[i];
        if (ln.uciMove.size() < 4) continue;
        if (ln.isMate && ln.mateIn < 0 && i > 0) continue; // Never suggest getting mated unless forced

        CandInfo ci;
        ci.idx = static_cast<int>(i);
        ci.cp = evalCpFromSide(ln);
        ci.cpLoss = std::max(0, bestCp - ci.cp);
        ci.acc = moveAccuracyPct(bestCp, ci.cp);
        ci.sharp = isMoveSacrificeOrSharp(bs, ln) || (ln.isMate && ln.mateIn >= 3);
        bool sharpAllowed = (clampedElo >= 1800 && targetAcc >= 84.0);
        bool aboveBand = (clampedElo < 2200 && ci.acc > bandMaxAcc);
        bool belowBand = (ci.acc < bandMinAcc);
        ci.inStrictBand = !belowBand && !aboveBand && (!ci.sharp || sharpAllowed);
        ci.distFromTarget = std::abs(ci.acc - targetAcc) + (ci.sharp && !sharpAllowed ? 35.0 : 0.0);
        cands.push_back(ci);
    }

    bool bestIsSharp = !cands.empty() && cands[0].sharp;

    // 3. Pick Best & Second Move Strictly Calibrated to Player's Elo & Accuracy Band
    int chosenIdx = 0;
    std::vector<CandInfo> ranked = cands;
    std::sort(ranked.begin(), ranked.end(), [&](const CandInfo& a, const CandInfo& b) {
        if (a.inStrictBand != b.inStrictBand) return a.inStrictBand > b.inStrictBand;
        bool aSafe = (a.cpLoss <= maxCpLoss * 1.4 && a.acc >= bandMinAcc);
        bool bSafe = (b.cpLoss <= maxCpLoss * 1.4 && b.acc >= bandMinAcc);
        if (aSafe != bSafe) return aSafe > bSafe;
        return a.distFromTarget < b.distFromTarget;
    });

    if (!ranked.empty()) {
        chosenIdx = ranked[0].idx;
    }

    // Check if we withheld a sharp #1 move
    if (bestIsSharp && chosenIdx != 0) {
        const PvLine& chosen = analysis.lines[chosenIdx];
        out.recommendedUci = chosen.uciMove;
        out.recommendedScoreCp = evalCpFromSide(chosen);
        out.hiddenBestUci = l0.uciMove;
        out.hasHiddenSharpMove = true;
        out.headline = "Seviyene Uygun Sade Hamle";
        out.coachNote = "Burada çok keskin/fedalı bir motor fikri var ama " + std::to_string(clampedElo) +
                        " Elo (%" + std::to_string(static_cast<int>(std::lround(targetAcc))) +
                        " doğruluk) seviyesi için bu hamle daha dengeli (" + buildMoveReason(bs, chosen.uciMove) + ").";
    } else if (enableTrapTests && !inCheck && !l0.isMate && bestCp < 350 && analysis.lines.size() >= 3) {
        uint32_t h = fnv1a(bs.piecePlacement() + " " + us) % 100u;
        int trapPct = std::clamp(static_cast<int>(std::lround(32.0 - playerAccuracyPct * 0.18)), 10, 25);
        int trapIdx = -1;
        if (static_cast<int>(h) < trapPct) {
            for (const auto& ci : cands) {
                if (ci.idx == 0) continue;
                if (ci.cpLoss >= 55 && ci.cpLoss <= 155 && ci.cp > -320 && ci.acc >= bandMinAcc) {
                    trapIdx = ci.idx;
                    break;
                }
            }
        }
        if (trapIdx > 0) {
            const PvLine& trapLine = analysis.lines[trapIdx];
            out.recommendedUci = trapLine.uciMove;
            out.recommendedScoreCp = evalCpFromSide(trapLine);
            out.hiddenBestUci = l0.uciMove;
            out.isTrapTest = true;
            out.headline = "Koç Testi: Bu Hamle Güvenli mi?";
            out.coachNote = "Dikkat! Seni denemek için sinsi bir tuzak hamle gösterdim. Oynamadan önce daha güçlü hamleyi kontrol et!";
        } else {
            const PvLine& chosen = analysis.lines[chosenIdx];
            out.recommendedUci = chosen.uciMove;
            out.recommendedScoreCp = evalCpFromSide(chosen);
            if (chosenIdx != 0) {
                out.hiddenBestUci = l0.uciMove;
                out.headline = "Legitimate Seviye Hamlesi";
                out.coachNote = std::to_string(clampedElo) + " Elo ve %" +
                                std::to_string(static_cast<int>(std::lround(targetAcc))) +
                                " doğruluk bandına uygun doğal hamle: " + buildMoveReason(bs, chosen.uciMove) + ".";
            } else {
                out.headline = (l0.isMate && l0.mateIn > 0) ? "Kazandıran Mat Fırsatı!" : "Koç Önerisi";
                out.coachNote = "Bu hamle " + buildMoveReason(bs, chosen.uciMove) + ".";
            }
        }
    } else {
        const PvLine& chosen = analysis.lines[chosenIdx];
        out.recommendedUci = chosen.uciMove;
        out.recommendedScoreCp = evalCpFromSide(chosen);
        if (chosenIdx != 0) {
            out.hiddenBestUci = l0.uciMove;
            out.headline = "Legitimate Seviye Hamlesi";
            out.coachNote = std::to_string(clampedElo) + " Elo ve %" +
                            std::to_string(static_cast<int>(std::lround(targetAcc))) +
                            " doğruluk bandına uygun hamle: " + buildMoveReason(bs, chosen.uciMove) + ".";
        } else {
            out.headline = (l0.isMate && l0.mateIn > 0) ? "Kazandıran Mat Fırsatı!" : "Koç Önerisi";
            out.coachNote = "Bu hamle " + buildMoveReason(bs, chosen.uciMove) + ".";
        }
    }

    // 4. Populate up to 2 further recommendations inside the safe envelope
    for (const auto& ci : ranked) {
        if (analysis.lines[ci.idx].uciMove == out.recommendedUci) continue;
        if (ci.cpLoss <= maxCpLoss * 1.6 && ci.acc >= bandMinAcc) {
            if (out.secondUci.empty()) {
                out.secondUci = analysis.lines[ci.idx].uciMove;
            } else {
                out.thirdUci = analysis.lines[ci.idx].uciMove;
                break;
            }
        }
    }

    return out;
}
