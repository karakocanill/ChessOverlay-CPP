#include "chess/board_state.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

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

std::string updateCastlingRights(std::string current, const char b[8][8]) {
    std::string res;
    if (current.find('K') != std::string::npos && b[7][4] == 'K' && b[7][7] == 'R') res += 'K';
    if (current.find('Q') != std::string::npos && b[7][4] == 'K' && b[7][0] == 'R') res += 'Q';
    if (current.find('k') != std::string::npos && b[0][4] == 'k' && b[0][7] == 'r') res += 'k';
    if (current.find('q') != std::string::npos && b[0][4] == 'k' && b[0][0] == 'r') res += 'q';
    return res.empty() ? "-" : res;
}

bool canMovePieceRC(const char b[8][8], int fr, int fc, int tr, int tc, char expectedSide) {
    if (fr < 0 || fr > 7 || fc < 0 || fc > 7 || tr < 0 || tr > 7 || tc < 0 || tc > 7) return false;
    if (fr == tr && fc == tc) return false;

    const char piece = b[fr][fc];
    if (!isPiece(piece)) return false;
    const char col = pieceColor(piece);
    if (expectedSide != 0 && col != expectedSide) return false;

    const char target = b[tr][tc];
    if (isPiece(target) && pieceColor(target) == col) return false;

    const bool white = (col == 'w');
    const int dr = tr - fr;
    const int dc = tc - fc;
    const int adr = std::abs(dr);
    const int adc = std::abs(dc);

    auto clearPath = [&]() {
        const int sr = (dr > 0) - (dr < 0);
        const int sc = (dc > 0) - (dc < 0);
        for (int r = fr + sr, c = fc + sc; r != tr || c != tc; r += sr, c += sc) {
            if (isPiece(b[r][c])) return false;
        }
        return true;
    };

    switch (std::tolower(static_cast<unsigned char>(piece))) {
        case 'n':
            return (adr == 1 && adc == 2) || (adr == 2 && adc == 1);
        case 'b':
            return adr == adc && adr > 0 && clearPath();
        case 'r':
            return (adr == 0) != (adc == 0) && clearPath();
        case 'q':
            return (adr == adc || adr == 0 || adc == 0) && (adr + adc > 0) && clearPath();
        case 'k': {
            if (adr <= 1 && adc <= 1 && adr + adc > 0) return true;
            const int home = white ? 7 : 0;
            if (fr == home && tr == home && fc == 4 && (tc == 6 || tc == 2)) {
                const int rookC = (tc == 6) ? 7 : 0;
                const char rook = white ? 'R' : 'r';
                if (b[home][rookC] != rook) return false;
                for (int c = std::min(4, rookC) + 1; c < std::max(4, rookC); ++c) {
                    if (isPiece(b[home][c])) return false;
                }
                return true;
            }
            return false;
        }
        case 'p': {
            const int dir = white ? -1 : 1;
            if (dc == 0) {
                if (isPiece(target)) return false;
                if (dr == dir) return true;
                return dr == 2 * dir && fr == (white ? 6 : 1) && !isPiece(b[fr + dir][fc]);
            }
            if (adc == 1 && dr == dir) {
                if (isPiece(target)) return true;
                const char enemyPawn = white ? 'p' : 'P';
                return fr == (white ? 3 : 4) && b[fr][tc] == enemyPawn;
            }
            return false;
        }
        default:
            return false;
    }
}

} // namespace

BoardState BoardState::startingPosition() {
    BoardState s;
    fromFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", s);
    return s;
}

bool BoardState::fromFen(const std::string& fen, BoardState& out) {
    std::istringstream iss(fen);
    std::string placement, stm, castling, ep;
    int hm = 0, fm = 1;
    if (!(iss >> placement)) return false;
    if (!(iss >> stm)) stm = "w";
    if (!(iss >> castling)) castling = "-";
    if (!(iss >> ep)) ep = "-";
    if (!(iss >> hm)) hm = 0;
    if (!(iss >> fm)) fm = 1;

    BoardState tmp;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            tmp.board[r][c] = '.';
        }
    }

    int r = 0, c = 0;
    for (char ch : placement) {
        if (ch == '/') {
            if (c != 8) return false;
            ++r;
            c = 0;
        } else if (ch >= '1' && ch <= '8') {
            c += (ch - '0');
            if (c > 8) return false;
        } else if (isPiece(ch)) {
            if (r >= 8 || c >= 8) return false;
            tmp.board[r][c++] = ch;
        } else {
            return false;
        }
    }
    if (r != 7 || c != 8) return false;

    tmp.sideToMove = (!stm.empty() && stm[0] == 'b') ? 'b' : 'w';
    tmp.castling = castling.empty() ? "-" : castling;
    tmp.epSquare = ep.empty() ? "-" : ep;
    tmp.halfmove = hm;
    tmp.fullmove = fm > 0 ? fm : 1;
    tmp.flipped = out.flipped;
    out = tmp;
    return true;
}

std::string BoardState::piecePlacement() const {
    std::string out;
    for (int r = 0; r < 8; ++r) {
        int empty = 0;
        for (int c = 0; c < 8; ++c) {
            char p = board[r][c];
            if (!isPiece(p)) {
                ++empty;
            } else {
                if (empty > 0) {
                    out += static_cast<char>('0' + empty);
                    empty = 0;
                }
                out += p;
            }
        }
        if (empty > 0) {
            out += static_cast<char>('0' + empty);
        }
        if (r < 7) out += '/';
    }
    return out;
}

std::string BoardState::toFen() const {
    std::ostringstream oss;
    oss << piecePlacement() << ' ' << sideToMove << ' ' << castling << ' ' << epSquare
        << ' ' << halfmove << ' ' << fullmove;
    return oss.str();
}

bool BoardState::samePieces(const char other[8][8]) const {
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (board[r][c] != other[r][c]) return false;
        }
    }
    return true;
}

bool BoardState::isStartingBoard(const char b[8][8]) {
    static const char* rows[8] = {
        "rnbqkbnr",
        "pppppppp",
        "........",
        "........",
        "........",
        "........",
        "PPPPPPPP",
        "RNBQKBNR"
    };
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (b[r][c] != rows[r][c]) return false;
        }
    }
    return true;
}

std::string BoardState::inferCastlingFromHomeSquares(const char b[8][8]) {
    std::string res;
    if (b[7][4] == 'K' && b[7][7] == 'R') res += 'K';
    if (b[7][4] == 'K' && b[7][0] == 'R') res += 'Q';
    if (b[0][4] == 'k' && b[0][7] == 'r') res += 'k';
    if (b[0][4] == 'k' && b[0][0] == 'r') res += 'q';
    return res.empty() ? "-" : res;
}

bool BoardState::isSquareAttacked(int r, int c, char byColor) const {
    auto inBounds = [](int rr, int cc) { return rr >= 0 && rr < 8 && cc >= 0 && cc < 8; };

    // Pawn attacks
    if (byColor == 'w') {
        if (inBounds(r + 1, c - 1) && board[r + 1][c - 1] == 'P') return true;
        if (inBounds(r + 1, c + 1) && board[r + 1][c + 1] == 'P') return true;
    } else {
        if (inBounds(r - 1, c - 1) && board[r - 1][c - 1] == 'p') return true;
        if (inBounds(r - 1, c + 1) && board[r - 1][c + 1] == 'p') return true;
    }

    // Knight attacks
    static constexpr int kKnightD[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
    char knight = (byColor == 'w') ? 'N' : 'n';
    for (auto& d : kKnightD) {
        int rr = r + d[0], cc = c + d[1];
        if (inBounds(rr, cc) && board[rr][cc] == knight) return true;
    }

    // King attacks
    char king = (byColor == 'w') ? 'K' : 'k';
    for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
            if (dr == 0 && dc == 0) continue;
            int rr = r + dr, cc = c + dc;
            if (inBounds(rr, cc) && board[rr][cc] == king) return true;
        }
    }

    // Orthogonal (Rook/Queen)
    char rook = (byColor == 'w') ? 'R' : 'r';
    char queen = (byColor == 'w') ? 'Q' : 'q';
    static constexpr int kOrtho[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
    for (auto& d : kOrtho) {
        int rr = r + d[0], cc = c + d[1];
        while (inBounds(rr, cc)) {
            char p = board[rr][cc];
            if (isPiece(p)) {
                if (p == rook || p == queen) return true;
                break;
            }
            rr += d[0];
            cc += d[1];
        }
    }

    // Diagonal (Bishop/Queen)
    char bishop = (byColor == 'w') ? 'B' : 'b';
    static constexpr int kDiag[4][2] = {{-1,-1},{-1,1},{1,-1},{1,1}};
    for (auto& d : kDiag) {
        int rr = r + d[0], cc = c + d[1];
        while (inBounds(rr, cc)) {
            char p = board[rr][cc];
            if (isPiece(p)) {
                if (p == bishop || p == queen) return true;
                break;
            }
            rr += d[0];
            cc += d[1];
        }
    }

    return false;
}

BoardState::ValidationResult BoardState::validateForStockfish() const {
    int wk = 0, bk = 0;
    int wkR = -1, wkC = -1, bkR = -1, bkC = -1;
    int wCount = 0, bCount = 0;
    int wPawns = 0, bPawns = 0;
    int wQ = 0, wR = 0, wB = 0, wN = 0;
    int bQ = 0, bR = 0, bB = 0, bN = 0;

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            char p = board[r][c];
            if (!isPiece(p)) continue;
            if (isWhitePiece(p)) {
                ++wCount;
                if (p == 'K') { ++wk; wkR = r; wkC = c; }
                else if (p == 'Q') ++wQ;
                else if (p == 'R') ++wR;
                else if (p == 'B') ++wB;
                else if (p == 'N') ++wN;
                else if (p == 'P') {
                    ++wPawns;
                    if (r == 0 || r == 7) return {false, "Beyaz piyon 1. veya 8. yatayda"};
                }
            } else {
                ++bCount;
                if (p == 'k') { ++bk; bkR = r; bkC = c; }
                else if (p == 'q') ++bQ;
                else if (p == 'r') ++bR;
                else if (p == 'b') ++bB;
                else if (p == 'n') ++bN;
                else if (p == 'p') {
                    ++bPawns;
                    if (r == 0 || r == 7) return {false, "Siyah piyon 1. veya 8. yatayda"};
                }
            }
        }
    }

    if (wk != 1 || bk != 1) {
        return {false, "Eksik veya fazla sah tespit edildi"};
    }
    if (wCount > 16 || bCount > 16 || wPawns > 8 || bPawns > 8) {
        return {false, "Tas sayisi siniri asildi"};
    }
    int wExtra = std::max(0, wQ - 1) + std::max(0, wR - 2) + std::max(0, wB - 2) + std::max(0, wN - 2);
    int bExtra = std::max(0, bQ - 1) + std::max(0, bR - 2) + std::max(0, bB - 2) + std::max(0, bN - 2);
    if (wPawns + wExtra > 8 || bPawns + bExtra > 8) {
        return {false, "Gecersiz terfi / fazla tas tespit edildi"};
    }
    if (std::max(std::abs(wkR - bkR), std::abs(wkC - bkC)) <= 1) {
        return {false, "Sahlar bitisik olamaz"};
    }

    // Non-moving side's king cannot be left in check
    if (sideToMove == 'w' && isSquareAttacked(bkR, bkC, 'w')) {
        return {false, "Sira beyazdayken siyah sah tehdit altinda"};
    }
    if (sideToMove == 'b' && isSquareAttacked(wkR, wkC, 'b')) {
        return {false, "Sira siyahtayken beyaz sah tehdit altinda"};
    }

    return {true, "Gecerli"};
}

bool BoardState::canMovePiece(const char b[8][8], const std::string& uci, char expectedSide) {
    if (uci.size() < 4) return false;
    const char f1 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[0])));
    const char r1 = uci[1];
    const char f2 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[2])));
    const char r2 = uci[3];
    if (f1 < 'a' || f1 > 'h' || r1 < '1' || r1 > '8') return false;
    if (f2 < 'a' || f2 > 'h' || r2 < '1' || r2 > '8') return false;
    const int fc = f1 - 'a';
    const int fr = '8' - r1;
    const int tc = f2 - 'a';
    const int tr = '8' - r2;
    return canMovePieceRC(b, fr, fc, tr, tc, expectedSide);
}

bool BoardState::inferMoveFromChangedSquares(
    const BoardState& prev,
    const std::vector<std::pair<int, int>>& changedSquares,
    const bool occupied[8][8],
    const char recognized[8][8],
    BoardState& out
) {
    if (changedSquares.size() < 2 || changedSquares.size() > 4) {
        return false;
    }

    out = prev;

    if (changedSquares.size() == 2) {
        auto sqA = changedSquares[0];
        auto sqB = changedSquares[1];

        int fromR = -1, fromC = -1, toR = -1, toC = -1;
        if (isPiece(prev.board[sqA.first][sqA.second]) && !occupied[sqA.first][sqA.second] &&
            occupied[sqB.first][sqB.second]) {
            fromR = sqA.first; fromC = sqA.second;
            toR = sqB.first; toC = sqB.second;
        } else if (isPiece(prev.board[sqB.first][sqB.second]) && !occupied[sqB.first][sqB.second] &&
                   occupied[sqA.first][sqA.second]) {
            fromR = sqB.first; fromC = sqB.second;
            toR = sqA.first; toC = sqA.second;
        } else {
            return false;
        }

        char moving = prev.board[fromR][fromC];
        char target = prev.board[toR][toC];
        char mCol = pieceColor(moving);
        if (isPiece(target) && pieceColor(target) == mCol) {
            return false;
        }
        if (!canMovePieceRC(prev.board, fromR, fromC, toR, toC, mCol)) {
            return false;
        }

        char placed = moving;
        bool isPawn = (std::tolower(static_cast<unsigned char>(moving)) == 'p');
        if (isPawn && (toR == 0 || toR == 7)) {
            char rec = recognized[toR][toC];
            char recUp = static_cast<char>(std::toupper(static_cast<unsigned char>(rec)));
            if (isPiece(rec) && pieceColor(rec) == mCol &&
                (recUp == 'Q' || recUp == 'R' || recUp == 'B' || recUp == 'N')) {
                placed = rec;
            } else {
                placed = (mCol == 'w') ? 'Q' : 'q';
            }
        }

        out.board[fromR][fromC] = '.';
        out.board[toR][toC] = placed;
        out.sideToMove = (mCol == 'w') ? 'b' : 'w';
        out.castling = updateCastlingRights(prev.castling, out.board);
        out.epSquare = "-";
        if (isPawn && std::abs(toR - fromR) == 2 && toC == fromC) {
            int midR = (fromR + toR) / 2;
            out.epSquare.clear();
            out.epSquare += static_cast<char>('a' + toC);
            out.epSquare += static_cast<char>('8' - midR);
        }
        bool pawnOrCap = isPawn || isPiece(target);
        out.halfmove = pawnOrCap ? 0 : (prev.halfmove + 1);
        out.fullmove = (mCol == 'b') ? (prev.fullmove + 1) : prev.fullmove;
        return out.validateForStockfish().valid;
    }

    if (changedSquares.size() == 3) {
        // En passant: two squares became empty (one pawn of moving color, one adjacent enemy pawn),
        // one empty square became occupied diagonally ahead.
        std::vector<std::pair<int, int>> emptied, filled;
        for (const auto& sq : changedSquares) {
            if (isPiece(prev.board[sq.first][sq.second]) && !occupied[sq.first][sq.second]) {
                emptied.push_back(sq);
            } else if (!isPiece(prev.board[sq.first][sq.second]) && occupied[sq.first][sq.second]) {
                filled.push_back(sq);
            }
        }
        if (emptied.size() != 2 || filled.size() != 1) return false;
        auto to = filled[0];

        for (int i = 0; i < 2; ++i) {
            auto from = emptied[i];
            auto cap = emptied[1 - i];
            char mp = prev.board[from.first][from.second];
            char cp = prev.board[cap.first][cap.second];
            if (std::tolower(static_cast<unsigned char>(mp)) != 'p') continue;
            if (std::tolower(static_cast<unsigned char>(cp)) != 'p') continue;
            if (pieceColor(mp) == pieceColor(cp)) continue;
            int dir = (mp == 'P') ? -1 : 1;
            if (to.first == from.first + dir && std::abs(to.second - from.second) == 1 &&
                cap.first == from.first && cap.second == to.second) {
                out.board[from.first][from.second] = '.';
                out.board[cap.first][cap.second] = '.';
                out.board[to.first][to.second] = mp;
                char mCol = pieceColor(mp);
                out.sideToMove = (mCol == 'w') ? 'b' : 'w';
                out.castling = updateCastlingRights(prev.castling, out.board);
                out.epSquare = "-";
                out.halfmove = 0;
                out.fullmove = (mCol == 'b') ? (prev.fullmove + 1) : prev.fullmove;
                return out.validateForStockfish().valid;
            }
        }
        return false;
    }

    if (changedSquares.size() == 4) {
        // Castling
        struct CastleOpt {
            int rank, kFromC, rFromC, kToC, rToC;
            char king, rook, mCol;
        };
        static constexpr CastleOpt kOpts[4] = {
            {7, 4, 7, 6, 5, 'K', 'R', 'w'},
            {7, 4, 0, 2, 3, 'K', 'R', 'w'},
            {0, 4, 7, 6, 5, 'k', 'r', 'b'},
            {0, 4, 0, 2, 3, 'k', 'r', 'b'}
        };
        for (const auto& o : kOpts) {
            if (prev.board[o.rank][o.kFromC] == o.king &&
                prev.board[o.rank][o.rFromC] == o.rook &&
                !occupied[o.rank][o.kFromC] &&
                !occupied[o.rank][o.rFromC] &&
                occupied[o.rank][o.kToC] &&
                occupied[o.rank][o.rToC]) {
                // Verify all 4 changed squares belong to this castling
                bool allMatch = true;
                for (const auto& sq : changedSquares) {
                    if (sq.first != o.rank ||
                        (sq.second != o.kFromC && sq.second != o.rFromC &&
                         sq.second != o.kToC && sq.second != o.rToC)) {
                        allMatch = false;
                        break;
                    }
                }
                if (allMatch) {
                    out.board[o.rank][o.kFromC] = '.';
                    out.board[o.rank][o.rFromC] = '.';
                    out.board[o.rank][o.kToC] = o.king;
                    out.board[o.rank][o.rToC] = o.rook;
                    out.sideToMove = (o.mCol == 'w') ? 'b' : 'w';
                    out.castling = updateCastlingRights(prev.castling, out.board);
                    out.epSquare = "-";
                    out.halfmove = prev.halfmove + 1;
                    out.fullmove = (o.mCol == 'b') ? (prev.fullmove + 1) : prev.fullmove;
                    return out.validateForStockfish().valid;
                }
            }
        }
    }

    return false;
}

bool BoardState::inferTransition(const BoardState& prev, const char newBoard[8][8], BoardState& out) {
    if (prev.samePieces(newBoard)) {
        return false;
    }

    struct Diff {
        int r, c;
        char before, after;
    };
    std::vector<Diff> diffs;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (prev.board[r][c] != newBoard[r][c]) {
                diffs.push_back({r, c, prev.board[r][c], newBoard[r][c]});
            }
        }
    }

    out = prev;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            out.board[r][c] = newBoard[r][c];
        }
    }

    if (isStartingBoard(newBoard)) {
        out.sideToMove = 'w';
        out.castling = "KQkq";
        out.epSquare = "-";
        out.halfmove = 0;
        out.fullmove = 1;
        return true;
    }

    char movedColor = 0;
    bool pawnMoveOrCapture = false;
    std::string nextEp = "-";

    if (diffs.size() == 2) {
        const Diff* fromSq = nullptr;
        const Diff* toSq = nullptr;
        if (!isPiece(diffs[0].after) && isPiece(diffs[0].before) && isPiece(diffs[1].after)) {
            fromSq = &diffs[0];
            toSq = &diffs[1];
        } else if (!isPiece(diffs[1].after) && isPiece(diffs[1].before) && isPiece(diffs[0].after)) {
            fromSq = &diffs[1];
            toSq = &diffs[0];
        }

        if (fromSq && toSq) {
            movedColor = isWhitePiece(toSq->after) ? 'w' : 'b';
            bool wasCapture = isPiece(toSq->before);
            bool isPawn = (std::tolower(static_cast<unsigned char>(fromSq->before)) == 'p');
            pawnMoveOrCapture = wasCapture || isPawn;

            if (isPawn && std::abs(toSq->r - fromSq->r) == 2 && toSq->c == fromSq->c) {
                int midR = (fromSq->r + toSq->r) / 2;
                nextEp.clear();
                nextEp += static_cast<char>('a' + toSq->c);
                nextEp += static_cast<char>('8' - midR);
            }
        }
    } else if (diffs.size() == 3) {
        // Check genuine en passant (2 emptied squares on adjacent files, 1 filled pawn square diagonally ahead)
        int emptiedCount = 0, filledCount = 0;
        for (const auto& d : diffs) {
            if (isPiece(d.before) && !isPiece(d.after)) ++emptiedCount;
            else if (!isPiece(d.before) && isPiece(d.after)) ++filledCount;
        }
        if (emptiedCount == 2 && filledCount == 1) {
            for (const auto& d : diffs) {
                if (!isPiece(d.before) && isPiece(d.after) && std::tolower(static_cast<unsigned char>(d.after)) == 'p') {
                    movedColor = isWhitePiece(d.after) ? 'w' : 'b';
                    pawnMoveOrCapture = true;
                }
            }
        }
    } else if (diffs.size() == 4) {
        // Only treat as castling if a king moved 2 files on its home rank (0 or 7)
        int kFromR = -1, kFromC = -1, kToR = -1, kToC = -1;
        char kChar = 0;
        for (const auto& d : diffs) {
            if (std::tolower(static_cast<unsigned char>(d.before)) == 'k' && !isPiece(d.after)) {
                kFromR = d.r; kFromC = d.c; kChar = d.before;
            }
            if (std::tolower(static_cast<unsigned char>(d.after)) == 'k' && !isPiece(d.before)) {
                kToR = d.r; kToC = d.c;
            }
        }
        if (kFromR >= 0 && kFromR == kToR && (kFromR == 0 || kFromR == 7) && std::abs(kToC - kFromC) == 2) {
            movedColor = isWhitePiece(kChar) ? 'w' : 'b';
        }
    }

    if (movedColor == 'w' || movedColor == 'b') {
        out.sideToMove = (movedColor == 'w') ? 'b' : 'w';
        out.castling = updateCastlingRights(prev.castling, newBoard);
        out.epSquare = nextEp;
        out.halfmove = pawnMoveOrCapture ? 0 : (prev.halfmove + 1);
        out.fullmove = (movedColor == 'b') ? (prev.fullmove + 1) : prev.fullmove;
        return true;
    }

    if (diffs.size() >= 2 && diffs.size() <= 6) {
        bool whiteMoved = false;
        bool blackMoved = false;
        for (const auto& d : diffs) {
            if (!isPiece(d.after) && isWhitePiece(d.before)) whiteMoved = true;
            if (!isPiece(d.before) && isWhitePiece(d.after)) whiteMoved = true;
            if (!isPiece(d.after) && isBlackPiece(d.before)) blackMoved = true;
            if (!isPiece(d.before) && isBlackPiece(d.after)) blackMoved = true;
        }
        if (whiteMoved && !blackMoved) {
            out.sideToMove = 'b';
            out.castling = updateCastlingRights(prev.castling, newBoard);
            out.epSquare = "-";
            out.halfmove = prev.halfmove + 1;
            out.fullmove = prev.fullmove;
            return true;
        }
        if (blackMoved && !whiteMoved) {
            out.sideToMove = 'w';
            out.castling = updateCastlingRights(prev.castling, newBoard);
            out.epSquare = "-";
            out.halfmove = prev.halfmove + 1;
            out.fullmove = prev.fullmove + 1;
            return true;
        }
        if (whiteMoved && blackMoved) {
            // 2-ply instant bot reply within the same settle window -> same player's turn again!
            out.sideToMove = prev.sideToMove;
            out.castling = updateCastlingRights(prev.castling, newBoard);
            out.epSquare = "-";
            out.halfmove = prev.halfmove + 2;
            out.fullmove = prev.fullmove + 1;
            return true;
        }
    }

    if (diffs.size() > 4) {
        out.sideToMove = 'w';
        out.castling = inferCastlingFromHomeSquares(newBoard);
        out.epSquare = "-";
        out.halfmove = 0;
        out.fullmove = 1;
        return true;
    }

    out.castling = updateCastlingRights(prev.castling, newBoard);
    out.epSquare = "-";
    return true;
}

bool BoardState::afterMove(const std::string& uci, BoardState& out) const {
    if (uci.size() < 4) return false;
    const int fc = uci[0] - 'a', fr = '8' - uci[1], tc = uci[2] - 'a', tr = '8' - uci[3];
    for (int v : {fc, fr, tc, tr}) {
        if (v < 0 || v > 7) return false;
    }
    const char piece = board[fr][fc];
    const char target = board[tr][tc];
    if (!isPiece(piece) || pieceColor(piece) != sideToMove) return false;
    if (isPiece(target) && pieceColor(target) == sideToMove) return false;

    const bool white = sideToMove == 'w';
    const int dr = tr - fr, dc = tc - fc, adr = std::abs(dr), adc = std::abs(dc);
    auto clearPath = [&]() {
        const int sr = (dr > 0) - (dr < 0), sc = (dc > 0) - (dc < 0);
        for (int r = fr + sr, c = fc + sc; r != tr || c != tc; r += sr, c += sc) {
            if (isPiece(board[r][c])) return false;
        }
        return true;
    };

    char next[8][8];
    std::copy(&board[0][0], &board[0][0] + 64, &next[0][0]);
    char placed = piece;
    bool ok = false;
    switch (std::tolower(static_cast<unsigned char>(piece))) {
        case 'n': ok = (adr == 1 && adc == 2) || (adr == 2 && adc == 1); break;
        case 'b': ok = adr == adc && adr > 0 && clearPath(); break;
        case 'r': ok = (adr == 0) != (adc == 0) && clearPath(); break;
        case 'q': ok = (adr == adc || adr == 0 || adc == 0) && adr + adc > 0 && clearPath(); break;
        case 'k': {
            ok = adr <= 1 && adc <= 1 && adr + adc > 0;
            const int home = white ? 7 : 0;
            const bool kingSide = tc == 6;
            const char right = kingSide ? (white ? 'K' : 'k') : (white ? 'Q' : 'q');
            if (!ok && fr == home && tr == home && fc == 4 && (tc == 6 || tc == 2) && castling.find(right) != std::string::npos) {
                const int rookC = kingSide ? 7 : 0;
                ok = true;
                for (int c = std::min(4, rookC) + 1; c < std::max(4, rookC); ++c) ok = ok && !isPiece(board[home][c]);
                next[home][kingSide ? 5 : 3] = next[home][rookC];
                next[home][rookC] = '.';
            }
            break;
        }
        case 'p': {
            const int dir = white ? -1 : 1;
            if (dc == 0) {
                ok = !isPiece(target) && (dr == dir || (dr == 2 * dir && fr == (white ? 6 : 1) && !isPiece(board[fr + dir][fc])));
            } else if (adc == 1 && dr == dir) {
                ok = isPiece(target);
                if (!ok && epSquare == uci.substr(2, 2)) {
                    ok = true;
                    next[fr][tc] = '.';
                }
            }
            if (tr == 0 || tr == 7) {
                const char promo = uci.size() >= 5 ? uci[4] : 'q';
                placed = static_cast<char>(white ? std::toupper(static_cast<unsigned char>(promo)) : promo);
            }
            break;
        }
        default: break;
    }
    if (!ok) return false;
    next[fr][fc] = '.';
    next[tr][tc] = placed;
    BoardState result; // out may be *this
    if (!inferTransition(*this, next, result) || result.sideToMove == sideToMove) return false;
    if (!result.validateForStockfish().valid) return false;
    out = result;
    return true;
}

bool BoardState::explain(const BoardState& prev, const char newBoard[8][8], BoardState& next,
                         bool& hasMiddle, BoardState& middle) {
    hasMiddle = false;
    std::vector<std::string> changed;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (prev.board[r][c] != newBoard[r][c]) {
                changed.push_back({static_cast<char>('a' + c), static_cast<char>('8' - r)});
            }
        }
    }
    if (changed.size() < 2 || changed.size() > 8) return false; // Both sides castling changes 8

    auto arrives = [&](const BoardState& from, const std::string& a, const std::string& b) {
        if (a == b) return false;
        const bool lastRank = b[1] == '8' || b[1] == '1';
        for (const char* promo : {"", "n", "r", "b"}) {
            if (from.afterMove(a + b + promo, next) && next.samePieces(newBoard)) return true;
            if (!lastRank) break;
        }
        return false;
    };
    for (const auto& f : changed) {
        for (const auto& t : changed) {
            if (arrives(prev, f, t)) return true;
        }
    }
    for (const auto& f1 : changed) {
        for (const auto& t1 : changed) {
            if (f1 == t1 || !prev.afterMove(f1 + t1, middle)) continue;
            for (const auto& f2 : changed) {
                for (const auto& t2 : changed) {
                    if (arrives(middle, f2, t2)) {
                        hasMiddle = true;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}
