#include "analysis/mistake_reason.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <utility>

namespace {

bool isWhitePiece(char p) { return p >= 'A' && p <= 'Z'; }
bool isBlackPiece(char p) { return p >= 'a' && p <= 'z'; }
bool isPiece(char p) { return isWhitePiece(p) || isBlackPiece(p); }

char pieceColor(char p) {
    if (isWhitePiece(p)) return 'w';
    if (isBlackPiece(p)) return 'b';
    return 0;
}

bool isKing(char p) { return p == 'K' || p == 'k'; }

int materialValue(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return 1;
        case 'N': return 3;
        case 'B': return 3;
        case 'R': return 5;
        case 'Q': return 9;
        default:  return 0;
    }
}

int dangerValue(char p) {
    if (isKing(p)) return 100;
    return materialValue(p);
}

std::string normalizeUci(const std::string& uci) {
    std::string out = uci;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool parseUci(const std::string& uci, int& fr, int& fc, int& tr, int& tc) {
    if (uci.size() != 4 && uci.size() != 5) return false;
    const char f1 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[0])));
    const char r1 = uci[1];
    const char f2 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[2])));
    const char r2 = uci[3];
    if (f1 < 'a' || f1 > 'h' || r1 < '1' || r1 > '8') return false;
    if (f2 < 'a' || f2 > 'h' || r2 < '1' || r2 > '8') return false;
    if (uci.size() == 5) {
        const char promo = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[4])));
        if (promo != 'q' && promo != 'r' && promo != 'b' && promo != 'n') return false;
    }
    fc = f1 - 'a';
    fr = '8' - r1;
    tc = f2 - 'a';
    tr = '8' - r2;
    return true;
}

// 2nd-person singular possessive nominative ("senin ..."): piyonun, atın, filin, kalen, vezirin, şahın
std::string pieceNom2sg(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return "piyonun";
        case 'N': return "atın";
        case 'B': return "filin";
        case 'R': return "kalen";
        case 'Q': return "vezirin";
        case 'K': return "şahın";
        default:  return "taşın";
    }
}

// 2nd-person singular possessive + accusative ("senin ...-nı/-ni"): piyonunu, atını, filini, kaleni, vezirini, şahını
std::string pieceAcc2sg(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return "piyonunu";
        case 'N': return "atını";
        case 'B': return "filini";
        case 'R': return "kaleni";
        case 'Q': return "vezirini";
        case 'K': return "şahını";
        default:  return "taşını";
    }
}

// 3rd-person singular possessive + accusative ("rakibin ...-sını/-sini"): piyonunu, atını, filini, kalesini, vezirini
std::string pieceAcc3sg(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return "piyonunu";
        case 'N': return "atını";
        case 'B': return "filini";
        case 'R': return "kalesini";
        case 'Q': return "vezirini";
        case 'K': return "şahını";
        default:  return "taşını";
    }
}

std::string pieceNomLower(char p) {
    switch (static_cast<char>(std::toupper(static_cast<unsigned char>(p)))) {
        case 'P': return "piyon";
        case 'N': return "at";
        case 'B': return "fil";
        case 'R': return "kale";
        case 'Q': return "vezir";
        case 'K': return "şah";
        default:  return "taş";
    }
}

int materialBalance(const BoardState& st, char side) {
    int bal = 0;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const char p = st.board[r][c];
            if (!isPiece(p)) continue;
            const int v = materialValue(p);
            if (pieceColor(p) == side) bal += v;
            else bal -= v;
        }
    }
    return bal;
}

bool isInCheck(const BoardState& st, char color) {
    const char king = (color == 'w') ? 'K' : 'k';
    const char opp = (color == 'w') ? 'b' : 'w';
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (st.board[r][c] == king) {
                return st.isSquareAttacked(r, c, opp);
            }
        }
    }
    return false;
}

bool hasAnyLegalMove(const BoardState& st) {
    const bool white = (st.sideToMove == 'w');
    BoardState tmp;
    auto trySq = [&](int fr, int fc, int tr, int tc, bool isPawn) {
        if (tr < 0 || tr > 7 || tc < 0 || tc > 7) return false;
        std::string uci = {
            static_cast<char>('a' + fc), static_cast<char>('8' - fr),
            static_cast<char>('a' + tc), static_cast<char>('8' - tr)
        };
        if (isPawn && (tr == 0 || tr == 7)) uci += 'q';
        return st.afterMove(uci, tmp);
    };

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const char p = st.board[r][c];
            if (!isPiece(p) || pieceColor(p) != st.sideToMove) continue;
            const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(p)));
            if (up == 'P') {
                const int dir = white ? -1 : 1;
                if (trySq(r, c, r + dir, c, true) ||
                    trySq(r, c, r + 2 * dir, c, true) ||
                    trySq(r, c, r + dir, c - 1, true) ||
                    trySq(r, c, r + dir, c + 1, true)) {
                    return true;
                }
            } else if (up == 'N') {
                static constexpr int kD[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
                for (const auto& d : kD) {
                    if (trySq(r, c, r + d[0], c + d[1], false)) return true;
                }
            } else if (up == 'K') {
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        if (dr == 0 && dc == 0) continue;
                        if (trySq(r, c, r + dr, c + dc, false)) return true;
                    }
                }
            } else {
                static constexpr int kDiag[4][2] = {{-1,-1},{-1,1},{1,-1},{1,1}};
                static constexpr int kOrtho[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
                auto checkRays = [&](const int dirs[][2], int cnt) {
                    for (int i = 0; i < cnt; ++i) {
                        int rr = r + dirs[i][0];
                        int cc = c + dirs[i][1];
                        while (rr >= 0 && rr < 8 && cc >= 0 && cc < 8) {
                            const char occ = st.board[rr][cc];
                            if (isPiece(occ)) {
                                if (pieceColor(occ) != st.sideToMove && trySq(r, c, rr, cc, false)) return true;
                                break;
                            }
                            if (trySq(r, c, rr, cc, false)) return true;
                            rr += dirs[i][0];
                            cc += dirs[i][1];
                        }
                    }
                    return false;
                };
                if ((up == 'B' || up == 'Q') && checkRays(kDiag, 4)) return true;
                if ((up == 'R' || up == 'Q') && checkRays(kOrtho, 4)) return true;
            }
        }
    }
    return false;
}

bool isCheckmate(const BoardState& st) {
    return isInCheck(st, st.sideToMove) && !hasAnyLegalMove(st);
}

bool clearRay(const BoardState& st, int fr, int fc, int tr, int tc) {
    const int dr = (tr > fr) - (tr < fr);
    const int dc = (tc > fc) - (tc < fc);
    int r = fr + dr;
    int c = fc + dc;
    while (r != tr || c != tc) {
        if (isPiece(st.board[r][c])) return false;
        r += dr;
        c += dc;
    }
    return true;
}

bool pieceAttacksSquare(const BoardState& st, int fr, int fc, int tr, int tc) {
    if (fr < 0 || fr > 7 || fc < 0 || fc > 7 || tr < 0 || tr > 7 || tc < 0 || tc > 7) return false;
    if (fr == tr && fc == tc) return false;
    const char p = st.board[fr][fc];
    if (!isPiece(p)) return false;

    const bool white = isWhitePiece(p);
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(p)));
    const int dr = tr - fr;
    const int dc = tc - fc;
    const int adr = std::abs(dr);
    const int adc = std::abs(dc);

    switch (up) {
        case 'P': return dr == (white ? -1 : 1) && adc == 1;
        case 'N': return (adr == 1 && adc == 2) || (adr == 2 && adc == 1);
        case 'K': return adr <= 1 && adc <= 1;
        case 'B': return adr == adc && clearRay(st, fr, fc, tr, tc);
        case 'R': return (adr == 0 || adc == 0) && clearRay(st, fr, fc, tr, tc);
        case 'Q': return (adr == adc || adr == 0 || adc == 0) && clearRay(st, fr, fc, tr, tc);
        default:  return false;
    }
}

bool detectCapture(const BoardState& st, const std::string& uci, char& outCaptured, int& outCapR, int& outCapC) {
    outCaptured = '.';
    outCapR = -1;
    outCapC = -1;
    int fr = 0, fc = 0, tr = 0, tc = 0;
    if (!parseUci(uci, fr, fc, tr, tc)) return false;
    const char moved = st.board[fr][fc];
    const char moverCol = pieceColor(moved);
    if (!isPiece(moved)) return false;

    const char target = st.board[tr][tc];
    if (isPiece(target) && pieceColor(target) != moverCol) {
        outCaptured = target;
        outCapR = tr;
        outCapC = tc;
        return true;
    }
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(moved)));
    if (up == 'P' && fc != tc && !isPiece(target)) {
        const char epPawn = st.board[fr][tc];
        if (isPiece(epPawn) && pieceColor(epPawn) != moverCol) {
            outCaptured = epPawn;
            outCapR = fr;
            outCapC = tc;
            return true;
        }
    }
    return false;
}

int promotionGain(const BoardState& before, const BoardState& after, const std::string& uci) {
    int fr = 0, fc = 0, tr = 0, tc = 0;
    if (!parseUci(uci, fr, fc, tr, tc)) return 0;
    const char movedBefore = before.board[fr][fc];
    const char placedAfter = after.board[tr][tc];
    const char upBefore = static_cast<char>(std::toupper(static_cast<unsigned char>(movedBefore)));
    const char upAfter = static_cast<char>(std::toupper(static_cast<unsigned char>(placedAfter)));
    if (upBefore == 'P' && upAfter != 'P') {
        return std::max(0, materialValue(placedAfter) - 1);
    }
    return 0;
}

std::string formatReplyMove(const BoardState& afterPlayed, const std::string& replyUci) {
    int fr = 0, fc = 0, tr = 0, tc = 0;
    if (!parseUci(replyUci, fr, fc, tr, tc)) return replyUci;
    const char moved = afterPlayed.board[fr][fc];
    if (isKing(moved) && std::abs(tc - fc) == 2 && fr == tr) {
        return (tc == 6) ? "kısa rok" : "uzun rok";
    }
    std::string out = replyUci.substr(0, 2) + "-" + replyUci.substr(2, 2);
    if (replyUci.size() == 5) {
        out += " (" + pieceNomLower(replyUci[4]) + ")";
    }
    return out;
}

struct ForkTarget {
    int r = 0;
    int c = 0;
    char piece = '.';
};

struct ForkAnalysis {
    bool isFork = false;
    char fallenPiece = '.';
    char otherPiece = '.';
};

struct PlyInfo {
    std::string uci;
    int fr = 0, fc = 0, tr = 0, tc = 0;
    bool isCapture = false;
    char capturedPiece = '.';
    int capR = -1, capC = -1;
    int promoGain = 0;
    bool givesCheck = false;
};

ForkAnalysis analyzeFork(
    const std::vector<BoardState>& states,
    const std::vector<PlyInfo>& plies,
    int quietIdx,
    int netLoss,
    char userSide
) {
    ForkAnalysis out;
    if (quietIdx < 2 || netLoss <= 0 || plies.empty() || states.size() <= static_cast<size_t>(quietIdx)) {
        return out;
    }

    const BoardState& s1 = states[1];
    const int forkerR = plies[0].tr;
    const int forkerC = plies[0].tc;
    const char forker = s1.board[forkerR][forkerC];
    if (!isPiece(forker)) return out;
    const int forkerVal = materialValue(forker);

    std::vector<ForkTarget> targets;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const char p = s1.board[r][c];
            if (!isPiece(p) || pieceColor(p) != userSide) continue;
            if (!pieceAttacksSquare(s1, forkerR, forkerC, r, c)) continue;

            const bool king = isKing(p);
            const int pVal = materialValue(p);
            if (!king) {
                if (pVal < 3) continue;
                const bool undefended = !s1.isSquareAttacked(r, c, userSide);
                const bool lesserAttacker = (forkerVal > 0 && forkerVal < pVal);
                if (!undefended && !lesserAttacker) continue;
            }
            targets.push_back({r, c, p});
        }
    }

    if (targets.size() < 2) return out;

    // Confirm that one of the forked non-king pieces actually falls in plies[2..quietIdx-1].
    char fallen = '.';
    int fallenIdx = -1;
    for (int i = 2; i < quietIdx; i += 2) {
        if (!plies[i].isCapture) continue;
        for (size_t t = 0; t < targets.size(); ++t) {
            if (isKing(targets[t].piece)) continue;
            if (plies[i].capR == targets[t].r && plies[i].capC == targets[t].c) {
                if (materialValue(targets[t].piece) > materialValue(fallen)) {
                    fallen = targets[t].piece;
                    fallenIdx = static_cast<int>(t);
                }
            }
        }
    }
    if (fallenIdx < 0) return out;

    // Pick the highest-value other forked target for the description (King takes precedence).
    char other = '.';
    int otherVal = -1;
    for (size_t t = 0; t < targets.size(); ++t) {
        if (static_cast<int>(t) == fallenIdx) continue;
        const int v = dangerValue(targets[t].piece);
        if (v > otherVal) {
            otherVal = v;
            other = targets[t].piece;
        }
    }
    if (!isPiece(other)) return out;

    out.isFork = true;
    out.fallenPiece = fallen;
    out.otherPiece = other;
    return out;
}

} // namespace

std::string sanitizeRefutationPv(const BoardState& afterPlayed, const std::string& pv, int maxPlies) {
    if (pv.empty() || maxPlies <= 0) return {};
    std::istringstream iss(pv);
    std::string tok;
    BoardState cur = afterPlayed;
    std::string out;
    int count = 0;
    while (count < maxPlies && (iss >> tok)) {
        const std::string u = normalizeUci(tok);
        int fr = 0, fc = 0, tr = 0, tc = 0;
        if (!parseUci(u, fr, fc, tr, tc)) break;
        BoardState next;
        if (!cur.afterMove(u, next)) break;
        if (!out.empty()) out += ' ';
        out += u;
        cur = next;
        ++count;
    }
    return out;
}

MistakeReason explainMistake(
    const BoardState& before,
    const std::string& playedUci,
    const std::string& bestUci,
    const std::string& refutationPv,
    bool refutationMates,
    int mateIn,
    bool missedMate
) {
    MistakeReason res;

    const std::string playedNorm = normalizeUci(playedUci);
    int playFr = 0, playFc = 0, playTr = 0, playTc = 0;
    if (!parseUci(playedNorm, playFr, playFc, playTr, playTc)) {
        return res;
    }

    BoardState afterPlayed;
    if (!before.afterMove(playedNorm, afterPlayed)) {
        return res;
    }

    const char userSide = before.sideToMove;
    const char oppSide = (userSide == 'w') ? 'b' : 'w';
    const char movedPieceAfter = afterPlayed.board[playTr][playTc];

    // Replay the legal prefix of refutationPv (store up to 4 plies in res.line; analyze up to 8 plies).
    constexpr int kMaxAnalyzePlies = 8;
    std::vector<BoardState> states;
    std::vector<PlyInfo> plies;
    states.reserve(kMaxAnalyzePlies + 1);
    plies.reserve(kMaxAnalyzePlies);
    states.push_back(afterPlayed);

    {
        std::istringstream iss(refutationPv);
        std::string tok;
        while (static_cast<int>(plies.size()) < kMaxAnalyzePlies && (iss >> tok)) {
            const std::string u = normalizeUci(tok);
            int fr = 0, fc = 0, tr = 0, tc = 0;
            if (!parseUci(u, fr, fc, tr, tc)) break;
            BoardState next;
            if (!states.back().afterMove(u, next)) break;

            PlyInfo pi;
            pi.uci = u;
            pi.fr = fr;
            pi.fc = fc;
            pi.tr = tr;
            pi.tc = tc;
            pi.isCapture = detectCapture(states.back(), u, pi.capturedPiece, pi.capR, pi.capC);
            pi.promoGain = promotionGain(states.back(), next, u);
            pi.givesCheck = isInCheck(next, next.sideToMove);

            plies.push_back(std::move(pi));
            states.push_back(std::move(next));
        }
    }

    const int k = static_cast<int>(plies.size());
    if (k > 0) {
        res.replyUci = plies[0].uci;
        const int lineLen = std::min(k, 4);
        res.line.reserve(static_cast<size_t>(lineLen));
        for (int i = 0; i < lineLen; ++i) {
            res.line.push_back(plies[i].uci);
        }
    }

    // 1. Opponent mates (say in how many moves)
    int mateMoves = 0;
    if (refutationMates && mateIn > 0) {
        mateMoves = mateIn;
    } else {
        for (int t = 1; t <= k; t += 2) {
            if (isCheckmate(states[t])) {
                mateMoves = (t + 1) / 2;
                break;
            }
        }
    }
    if (mateMoves > 0) {
        res.kind = MistakeReasonKind::OpponentMate;
        res.text = "Rakip " + std::to_string(mateMoves) + " hamlede seni mat ediyor.";
        return res;
    }

    // 2. A mate for the user was missed
    const std::string bestNorm = normalizeUci(bestUci);
    BoardState afterBest;
    bool bestLegal = false;
    int bestFr = 0, bestFc = 0, bestTr = 0, bestTc = 0;
    if (!bestNorm.empty() && parseUci(bestNorm, bestFr, bestFc, bestTr, bestTc) &&
        before.afterMove(bestNorm, afterBest)) {
        bestLegal = true;
    }
    const bool bestIsMateIn1 = bestLegal && isCheckmate(afterBest);
    if (missedMate || bestIsMateIn1) {
        res.kind = MistakeReasonKind::MissedMate;
        res.text = "Burada mat fırsatını kaçırdın.";
        return res;
    }

    // Find a quiet evaluation point at an even ply (after user's reply), so captures that are
    // recaptured are not miscounted as losses, and 1-ply lines are treated as too short.
    int quietIdx = -1;
    const int maxEven = (k / 2) * 2;
    if (maxEven >= 2) {
        quietIdx = maxEven;
        for (int t = 2; t < maxEven; t += 2) {
            // plies[t + 1] is the user's: a check in between can delay taking the piece back by one move.
            const bool forcingNext = plies[t].isCapture || plies[t].promoGain > 0 || plies[t].givesCheck ||
                                     plies[t + 1].isCapture || plies[t + 1].promoGain > 0;
            if (!forcingNext) {
                quietIdx = t;
                break;
            }
        }
    }

    if (quietIdx >= 2) {
        const int balBefore = materialBalance(before, userSide);
        const int balQuiet = materialBalance(states[quietIdx], userSide);
        const int netLoss = balBefore - balQuiet;

        if (netLoss > 0) {
            // Track captures and promotions from `before` through `states[quietIdx]`.
            char playedCap = '.';
            int playedCapR = -1, playedCapC = -1;
            const bool playedWasCapture = detectCapture(before, playedNorm, playedCap, playedCapR, playedCapC);
            const int playedPromoGain = promotionGain(before, afterPlayed, playedNorm);

            std::vector<char> userGainedPieces;
            std::vector<char> oppGainedPieces;
            int userTotalGained = playedPromoGain;
            int oppTotalGained = 0;
            if (playedWasCapture) {
                userGainedPieces.push_back(playedCap);
                userTotalGained += materialValue(playedCap);
            }

            // Track the moved piece's square through the line.
            int movedR = playTr;
            int movedC = playTc;
            bool movedAlive = true;
            bool movedCaptured = false;
            int movedCapturedPly = -1;

            struct CapturedOwn {
                char piece = '.';
                int ply = -1;
            };
            std::vector<CapturedOwn> otherCaptured;

            for (int i = 0; i < quietIdx; ++i) {
                const PlyInfo& pi = plies[i];
                const bool oppMove = (i % 2 == 0);
                if (oppMove) {
                    oppTotalGained += pi.promoGain;
                    if (pi.isCapture) {
                        oppGainedPieces.push_back(pi.capturedPiece);
                        oppTotalGained += materialValue(pi.capturedPiece);
                        if (movedAlive && pi.capR == movedR && pi.capC == movedC) {
                            movedAlive = false;
                            movedCaptured = true;
                            movedCapturedPly = i;
                        } else {
                            otherCaptured.push_back({pi.capturedPiece, i});
                        }
                    }
                } else {
                    userTotalGained += pi.promoGain;
                    if (pi.isCapture) {
                        userGainedPieces.push_back(pi.capturedPiece);
                        userTotalGained += materialValue(pi.capturedPiece);
                    }
                    if (movedAlive && pi.fr == movedR && pi.fc == movedC) {
                        movedR = pi.tr;
                        movedC = pi.tc;
                    }
                }
            }

            const ForkAnalysis fork = analyzeFork(states, plies, quietIdx, netLoss, userSide);
            const bool m0IsCapture = plies[0].isCapture;
            const int m0CapVal = m0IsCapture ? materialValue(plies[0].capturedPiece) : 0;

            // 3. The moved piece itself is taken for good
            if (userTotalGained == 0 && movedCaptured && !(fork.isFork && movedCapturedPly >= 2)) {
                res.kind = MistakeReasonKind::MovedPieceLost;
                res.text = "Oynadığın " + pieceAcc2sg(movedPieceAfter) + " kaybediyorsun.";
                return res;
            }

            // 4. Another piece of the user is taken for good (which piece)
            const bool forkBeatsM0 = fork.isFork && (!m0IsCapture || materialValue(fork.fallenPiece) > m0CapVal);
            if (userTotalGained == 0 && !otherCaptured.empty() && !forkBeatsM0) {
                char lostPiece = otherCaptured.front().piece;
                for (const auto& c : otherCaptured) {
                    if (materialValue(c.piece) > materialValue(lostPiece)) {
                        lostPiece = c.piece;
                    }
                }
                const bool sameTypeAsMoved =
                    std::toupper(static_cast<unsigned char>(lostPiece)) ==
                    std::toupper(static_cast<unsigned char>(movedPieceAfter));
                res.kind = MistakeReasonKind::OtherPieceLost;
                if (sameTypeAsMoved) {
                    res.text = "Bu hamleyle diğer " + pieceAcc2sg(lostPiece) + " kaybediyorsun.";
                } else {
                    res.text = "Bu hamleyle " + pieceAcc2sg(lostPiece) + " kaybediyorsun.";
                }
                return res;
            }

            // 5. Bad trade (gives more than it gets)
            const bool skipBadTradeForFork = fork.isFork && !playedWasCapture && !m0IsCapture;
            if (userTotalGained > 0 && oppTotalGained > userTotalGained && !skipBadTradeForFork) {
                res.kind = MistakeReasonKind::BadTrade;
                if (oppGainedPieces.size() == 1 && userGainedPieces.size() == 1 &&
                    materialValue(oppGainedPieces[0]) > materialValue(userGainedPieces[0])) {
                    res.text = "Kötü takas: " + pieceAcc2sg(oppGainedPieces[0]) +
                               " verip " + pieceNomLower(userGainedPieces[0]) + " alıyorsun.";
                } else {
                    res.text = "Kötü takas: aldığından daha değerli taş veriyorsun.";
                }
                return res;
            }

            // 6. Fork: the reply attacks two or more pieces of the user that are really in danger and one falls
            if (fork.isFork) {
                res.kind = MistakeReasonKind::Fork;
                const bool sameType =
                    std::toupper(static_cast<unsigned char>(fork.otherPiece)) ==
                    std::toupper(static_cast<unsigned char>(fork.fallenPiece));
                if (sameType) {
                    res.text = "Rakip iki " + pieceAcc2sg(fork.fallenPiece) + " birden çatallıyor, biri düşüyor.";
                } else {
                    res.text = "Rakip " + pieceAcc2sg(fork.otherPiece) + " ve " + pieceAcc2sg(fork.fallenPiece) +
                               " çatallıyor, " + pieceNom2sg(fork.fallenPiece) + " düşüyor.";
                }
                return res;
            }
        }
    }

    // 7. A winning capture was available and missed (best move takes a piece and wins material)
    if (bestLegal && bestNorm != playedNorm) {
        char bestCap = '.';
        int bestCapR = -1, bestCapC = -1;
        if (detectCapture(before, bestNorm, bestCap, bestCapR, bestCapC)) {
            const int capVal = materialValue(bestCap);
            const int moverVal = materialValue(before.board[bestFr][bestFc]);
            const bool recapturable = afterBest.isSquareAttacked(bestTr, bestTc, oppSide);
            if (!recapturable) {
                res.kind = MistakeReasonKind::MissedCapture;
                res.text = "Rakibin boştaki " + pieceAcc3sg(bestCap) + " almayı kaçırdın.";
                return res;
            }
            if (capVal > moverVal) {
                res.kind = MistakeReasonKind::MissedCapture;
                res.text = "Rakibin " + pieceAcc3sg(bestCap) + " alma fırsatını kaçırdın.";
                return res;
            }
        }
    }

    // 8. Fallback: "Rakibin en iyi cevabı ..." style sentence without an invented reason
    res.kind = MistakeReasonKind::Fallback;
    if (!res.replyUci.empty()) {
        res.text = "Rakibin en iyi cevabı " + formatReplyMove(afterPlayed, res.replyUci) + ".";
    } else {
        res.text = "Bu hamle konumunu zayıflatıyor.";
    }
    return res;
}
