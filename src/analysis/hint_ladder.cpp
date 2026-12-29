#include "analysis/hint_ladder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace {

bool isWhitePiece(char p) {
    return p >= 'A' && p <= 'Z';
}

bool isBlackPiece(char p) {
    return p >= 'a' && p <= 'z';
}

bool isPiece(char p) {
    return isWhitePiece(p) || isBlackPiece(p);
}

char pieceColor(char p) {
    if (isWhitePiece(p)) return 'w';
    if (isBlackPiece(p)) return 'b';
    return 0;
}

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

// 2nd-person singular possessive + accusative ("senin ...-nı/-ni"): atını, filini, kaleni, vezirini, piyonunu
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

bool parseUciMove(const std::string& uci, int& fr, int& fc, int& tr, int& tc) {
    if (uci.size() < 4) return false;
    const char f1 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[0])));
    const char r1 = uci[1];
    const char f2 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[2])));
    const char r2 = uci[3];
    if (f1 < 'a' || f1 > 'h' || r1 < '1' || r1 > '8') return false;
    if (f2 < 'a' || f2 > 'h' || r2 < '1' || r2 > '8') return false;
    fc = f1 - 'a';
    fr = '8' - r1;
    tc = f2 - 'a';
    tr = '8' - r2;
    return true;
}

BoardState simulateMove(const BoardState& bs, const std::string& uci, int fr, int fc, int tr, int tc) {
    BoardState after;
    if (bs.afterMove(uci, after)) {
        return after;
    }
    after = bs;
    const char moved = bs.board[fr][fc];
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(moved)));
    const bool white = isWhitePiece(moved);
    char placed = moved;

    if (up == 'K' && std::abs(tc - fc) == 2 && fr == tr) {
        const int rookFromC = (tc == 6) ? 7 : 0;
        const int rookToC = (tc == 6) ? 5 : 3;
        after.board[fr][rookToC] = after.board[fr][rookFromC];
        after.board[fr][rookFromC] = '.';
    } else if (up == 'P' && fc != tc && !isPiece(bs.board[tr][tc])) {
        // En passant capture
        after.board[fr][tc] = '.';
    } else if (up == 'P' && (tr == 0 || tr == 7)) {
        const char promo = (uci.size() >= 5) ? static_cast<char>(std::tolower(static_cast<unsigned char>(uci[4]))) : 'q';
        placed = white ? static_cast<char>(std::toupper(static_cast<unsigned char>(promo))) : promo;
    }

    after.board[fr][fc] = '.';
    after.board[tr][tc] = placed;
    after.sideToMove = white ? 'b' : 'w';
    return after;
}

// Value of the cheapest piece of `byColor` attacking (r, c), or 0 if not attacked.
int lowestAttackerValue(const BoardState& st, int r, int c, char byColor) {
    auto inBounds = [](int rr, int cc) { return rr >= 0 && rr < 8 && cc >= 0 && cc < 8; };

    // 1. Pawns (value 1)
    if (byColor == 'w') {
        if ((inBounds(r + 1, c - 1) && st.board[r + 1][c - 1] == 'P') ||
            (inBounds(r + 1, c + 1) && st.board[r + 1][c + 1] == 'P')) {
            return 1;
        }
    } else {
        if ((inBounds(r - 1, c - 1) && st.board[r - 1][c - 1] == 'p') ||
            (inBounds(r - 1, c + 1) && st.board[r - 1][c + 1] == 'p')) {
            return 1;
        }
    }

    // 2. Knights (value 3)
    static constexpr int kKnightD[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
    const char knight = (byColor == 'w') ? 'N' : 'n';
    for (const auto& d : kKnightD) {
        const int rr = r + d[0], cc = c + d[1];
        if (inBounds(rr, cc) && st.board[rr][cc] == knight) return 3;
    }

    // 3. Bishops (value 3)
    static constexpr int kDiag[4][2] = {{-1,-1},{-1,1},{1,-1},{1,1}};
    const char bishop = (byColor == 'w') ? 'B' : 'b';
    for (const auto& d : kDiag) {
        int rr = r + d[0], cc = c + d[1];
        while (inBounds(rr, cc)) {
            const char p = st.board[rr][cc];
            if (isPiece(p)) {
                if (p == bishop) return 3;
                break;
            }
            rr += d[0];
            cc += d[1];
        }
    }

    // 4. Rooks (value 5)
    static constexpr int kOrtho[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
    const char rook = (byColor == 'w') ? 'R' : 'r';
    for (const auto& d : kOrtho) {
        int rr = r + d[0], cc = c + d[1];
        while (inBounds(rr, cc)) {
            const char p = st.board[rr][cc];
            if (isPiece(p)) {
                if (p == rook) return 5;
                break;
            }
            rr += d[0];
            cc += d[1];
        }
    }

    // 5. Queens (value 9)
    const char queen = (byColor == 'w') ? 'Q' : 'q';
    for (const auto& d : kDiag) {
        int rr = r + d[0], cc = c + d[1];
        while (inBounds(rr, cc)) {
            const char p = st.board[rr][cc];
            if (isPiece(p)) {
                if (p == queen) return 9;
                break;
            }
            rr += d[0];
            cc += d[1];
        }
    }
    for (const auto& d : kOrtho) {
        int rr = r + d[0], cc = c + d[1];
        while (inBounds(rr, cc)) {
            const char p = st.board[rr][cc];
            if (isPiece(p)) {
                if (p == queen) return 9;
                break;
            }
            rr += d[0];
            cc += d[1];
        }
    }

    // 6. King (value 100)
    const char king = (byColor == 'w') ? 'K' : 'k';
    for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
            if (dr == 0 && dc == 0) continue;
            const int rr = r + dr, cc = c + dc;
            if (inBounds(rr, cc) && st.board[rr][cc] == king) return 100;
        }
    }

    return 0;
}

bool isPieceHanging(const BoardState& st, int r, int c, char owner) {
    const char p = st.board[r][c];
    if (pieceColor(p) != owner) return false;
    const int val = pieceValue(p);
    if (val < 3 || val >= 100) return false;
    const char opp = (owner == 'w') ? 'b' : 'w';
    const int att = lowestAttackerValue(st, r, c, opp);
    if (att == 0) return false;
    if (att < val) return true;
    return !st.isSquareAttacked(r, c, owner);
}

bool isEndgame(const BoardState& bs) {
    int wMat = 0, bMat = 0;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const char p = bs.board[r][c];
            if (!isPiece(p)) continue;
            const int v = pieceValue(p);
            if (v >= 3 && v < 100) {
                if (isWhitePiece(p)) wMat += v;
                else bMat += v;
            }
        }
    }
    return wMat <= 10 && bMat <= 10;
}

} // namespace

std::string hintIdea(const BoardState& bs, const std::string& uci, bool mate) {
    // 1. Mate available
    if (mate) {
        return "Burada mat var, şaha giden yolu ara.";
    }

    int fr = 0, fc = 0, tr = 0, tc = 0;
    if (!parseUciMove(uci, fr, fc, tr, tc)) {
        return "Konumunu sessizce güçlendiren bir hamle ara.";
    }

    const char moved = bs.board[fr][fc];
    if (!isPiece(moved)) {
        return "Konumunu sessizce güçlendiren bir hamle ara.";
    }

    const char movedUp = static_cast<char>(std::toupper(static_cast<unsigned char>(moved)));
    const char us = pieceColor(moved);
    const char enemy = (us == 'w') ? 'b' : 'w';

    // 2. Castling
    if (movedUp == 'K' && std::abs(tc - fc) == 2 && fr == tr) {
        return "Rok yaparak şahını güvene alabilirsin.";
    }

    // 3. Promotion
    if (movedUp == 'P' && (tr == 0 || tr == 7)) {
        return "Piyonunu terfi ettirebilirsin.";
    }

    const BoardState after = simulateMove(bs, uci, fr, fc, tr, tc);

    // 4. Own piece hanging and this move saves it
    char savedPiece = 0;
    int savedVal = 0;
    bool savedUndefended = false;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (!isPieceHanging(bs, r, c, us)) continue;
            bool saved = false;
            if (r == fr && c == fc) {
                saved = !isPieceHanging(after, tr, tc, us);
            } else {
                saved = (after.board[r][c] == bs.board[r][c]) &&
                        !isPieceHanging(after, r, c, us) &&
                        !isPieceHanging(after, tr, tc, us);
            }
            if (saved) {
                const int val = pieceValue(bs.board[r][c]);
                if (val > savedVal) {
                    savedVal = val;
                    savedPiece = bs.board[r][c];
                    savedUndefended = !bs.isSquareAttacked(r, c, us);
                }
            }
        }
    }
    // When the saving move also wins a piece, the capture is the clearer thing to look for
    const int takenVal = pieceColor(bs.board[tr][tc]) == enemy ? pieceValue(bs.board[tr][tc]) : 0;
    if (savedPiece != 0 && takenVal < 3) {
        return std::string(savedUndefended ? "Boştaki " : "Tehdit altındaki ") +
               pieceAcc2sg(savedPiece) + " kurtarabilirsin.";
    }

    // Detect capture (normal or en passant)
    char cap = bs.board[tr][tc];
    int capR = tr;
    int capC = tc;
    if (!isPiece(cap) && movedUp == 'P' && fc != tc) {
        cap = bs.board[fr][tc];
        capR = fr;
        capC = tc;
    }
    const bool isCapture = isPiece(cap) && pieceColor(cap) == enemy;

    // 5. Capture of a hanging piece
    if (isCapture && !bs.isSquareAttacked(capR, capC, enemy) && !after.isSquareAttacked(tr, tc, enemy)) {
        return "Rakibin boştaki " + pieceAcc3sg(cap) + " alabilirsin.";
    }

    // 6. Other capture
    if (isCapture) {
        return "Rakibin " + pieceAcc3sg(cap) + " almayı düşünebilirsin.";
    }

    // 7. Gives check
    const char enemyKing = (enemy == 'w') ? 'K' : 'k';
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (after.board[r][c] == enemyKing) {
                if (after.isSquareAttacked(r, c, us)) {
                    return "Şah çekerek baskı kurabilirsin.";
                }
                break;
            }
        }
    }

    // 8. Development of a knight/bishop from its home square
    const int homeRank = (us == 'w') ? 7 : 0;
    if (movedUp == 'N' && fr == homeRank && (fc == 1 || fc == 6)) {
        return "Atını oyuna çıkarabilirsin.";
    }
    if (movedUp == 'B' && fr == homeRank && (fc == 2 || fc == 5)) {
        return "Filini oyuna çıkarabilirsin.";
    }

    // 9. Attacks an enemy piece that was not in danger before
    char target = 0;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (isPieceHanging(after, r, c, enemy) && !isPieceHanging(bs, r, c, enemy) &&
                pieceValue(after.board[r][c]) > pieceValue(target)) {
                target = after.board[r][c];
            }
        }
    }
    if (target != 0) {
        return "Rakibin " + pieceAcc3sg(target) + " tehdit edebilirsin.";
    }

    // 10. Rook move
    if (movedUp == 'R') {
        if (tc != fc) {
            bool anyPawn = false;
            bool ourPawn = false;
            const char myPawn = (us == 'w') ? 'P' : 'p';
            for (int r = 0; r < 8; ++r) {
                const char p = after.board[r][tc];
                if (p == 'P' || p == 'p') {
                    anyPawn = true;
                    if (p == myPawn) ourPawn = true;
                }
            }
            if (!anyPawn) return "Kaleni açık dikeye getirebilirsin.";
            if (!ourPawn) return "Kaleni yarı açık dikeye getirebilirsin.";
        }
        return "Kaleni daha etkin bir kareye alabilirsin.";
    }

    // 11. Pawn move in the centre
    if (movedUp == 'P' && (tc == 3 || tc == 4) && tr >= 2 && tr <= 5) {
        return "Merkezde piyon sürüp alan kazanabilirsin.";
    }

    // 12. King move in the endgame
    if (movedUp == 'K' && isEndgame(bs)) {
        return "Oyun sonunda şahını aktif kullanabilirsin.";
    }

    // 13. Fallback
    return "Konumunu sessizce güçlendiren bir hamle ara.";
}

HintFilterOutput applyHintLadder(const HintFilterInput& in, bool enabled, int stage) {
    HintFilterOutput out{in.analysis, in.coachDecision, in.displayLines, HintView{}};
    if (!enabled) {
        return out;
    }

    const int clampedStage = std::clamp(stage, 0, 3);
    out.hint.enabled = true;
    out.hint.stage = clampedStage;

    std::string bestUci;
    bool mate = false;
    if (in.coachMode) {
        if (in.coachDecision.active && in.coachDecision.recommendedUci.size() >= 4) {
            bestUci = in.coachDecision.recommendedUci;
            for (const auto& ln : in.analysis.lines) {
                if (ln.uciMove == bestUci) {
                    mate = ln.isMate && ln.mateIn > 0;
                    break;
                }
            }
        }
    } else {
        if (!in.displayLines.empty() && in.displayLines.front().uciMove.size() >= 4 &&
            (in.analysis.fen.empty() || in.analysis.fen == in.currentFen)) {
            bestUci = in.displayLines.front().uciMove;
            mate = in.displayLines.front().isMate && in.displayLines.front().mateIn > 0;
        }
    }

    BoardState bs;
    const bool ready = !bestUci.empty() && !in.currentFen.empty() && BoardState::fromFen(in.currentFen, bs);
    out.hint.ready = ready;

    if (ready && clampedStage >= 1) {
        out.hint.idea = hintIdea(bs, bestUci, mate);
    }
    if (ready && clampedStage >= 2) {
        out.hint.fromSquare = bestUci.substr(0, 2);
    }

    if (clampedStage < 3) {
        out.displayLines.clear();

        out.coachDecision.active = false;
        out.coachDecision.recommendedUci.clear();
        out.coachDecision.secondUci.clear();
        out.coachDecision.thirdUci.clear();
        out.coachDecision.hiddenBestUci.clear();
        out.coachDecision.hasHiddenSharpMove = false;
        out.coachDecision.isTrapTest = false;
        out.coachDecision.headline.clear();
        out.coachDecision.coachNote.clear();

        out.analysis.bestMove.clear();
        for (auto& ln : out.analysis.lines) {
            ln.uciMove.clear();
            ln.pv.clear();
        }
    }

    return out;
}

void HintLadderState::sync(bool enabled, const std::string& fen) {
    const std::string key = fen.empty() ? std::string() : StockfishUCI::positionKey(fen);
    if ((enabled && !enabled_) || !enabled) {
        stage_ = 0;
    }
    // An empty key only means that the board could not be read for a moment; the revealed step must survive that
    if (!key.empty() && key != posKey_) {
        posKey_ = key;
        stage_ = 0;
    }
    enabled_ = enabled;
}

bool HintLadderState::advance(bool ready) {
    if (!enabled_ || !ready || stage_ >= 3) {
        return false;
    }
    ++stage_;
    return true;
}
