#include "chess/pgn_parser.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

namespace {

struct LegalMove {
    int fromR = 0, fromC = 0;
    int toR = 0, toC = 0;
    char movedPiece = '.';
    char capturedPiece = '.';
    char promoPiece = 0; // uppercase Q/R/B/N if promotion
    bool isCastleKing = false;
    bool isCastleQueen = false;
    bool isEnPassant = false;
    std::string uci;
};

bool inBounds(int r, int c) {
    return r >= 0 && r < 8 && c >= 0 && c < 8;
}

char colorOf(char p) {
    if (p >= 'A' && p <= 'Z') return 'w';
    if (p >= 'a' && p <= 'z') return 'b';
    return 0;
}

std::string sqStr(int r, int c) {
    std::string s;
    s += static_cast<char>('a' + c);
    s += static_cast<char>('8' - r);
    return s;
}

BoardState applyMove(const BoardState& st, const LegalMove& m) {
    BoardState next = st;
    char p = st.board[m.fromR][m.fromC];
    bool isW = (st.sideToMove == 'w');

    next.board[m.fromR][m.fromC] = '.';
    if (m.isEnPassant) {
        next.board[m.fromR][m.toC] = '.';
    }
    if (m.promoPiece != 0) {
        next.board[m.toR][m.toC] = isW ? m.promoPiece : static_cast<char>(std::tolower(static_cast<unsigned char>(m.promoPiece)));
    } else {
        next.board[m.toR][m.toC] = p;
    }

    if (m.isCastleKing) {
        int rr = isW ? 7 : 0;
        next.board[rr][7] = '.';
        next.board[rr][5] = isW ? 'R' : 'r';
    } else if (m.isCastleQueen) {
        int rr = isW ? 7 : 0;
        next.board[rr][0] = '.';
        next.board[rr][3] = isW ? 'R' : 'r';
    }

    // Update castling rights
    std::string newCast;
    for (char cr : st.castling) {
        if (cr == '-') continue;
        if (cr == 'K' && next.board[7][4] == 'K' && next.board[7][7] == 'R') newCast += 'K';
        if (cr == 'Q' && next.board[7][4] == 'K' && next.board[7][0] == 'R') newCast += 'Q';
        if (cr == 'k' && next.board[0][4] == 'k' && next.board[0][7] == 'r') newCast += 'k';
        if (cr == 'q' && next.board[0][4] == 'k' && next.board[0][0] == 'r') newCast += 'q';
    }
    next.castling = newCast.empty() ? "-" : newCast;

    // En passant
    if (std::tolower(static_cast<unsigned char>(p)) == 'p' && std::abs(m.toR - m.fromR) == 2) {
        next.epSquare = sqStr((m.fromR + m.toR) / 2, m.fromC);
    } else {
        next.epSquare = "-";
    }

    bool pawnOrCap = (std::tolower(static_cast<unsigned char>(p)) == 'p') || (m.capturedPiece != '.');
    next.halfmove = pawnOrCap ? 0 : (st.halfmove + 1);
    next.fullmove = isW ? st.fullmove : (st.fullmove + 1);
    next.sideToMove = isW ? 'b' : 'w';
    return next;
}

bool isKingSafeAfter(const BoardState& st, const LegalMove& m) {
    BoardState after = applyMove(st, m);
    char myKing = (st.sideToMove == 'w') ? 'K' : 'k';
    char enemy = (st.sideToMove == 'w') ? 'b' : 'w';
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (after.board[r][c] == myKing) {
                return !after.isSquareAttacked(r, c, enemy);
            }
        }
    }
    return false;
}

std::vector<LegalMove> generateLegalMoves(const BoardState& st) {
    std::vector<LegalMove> moves;
    moves.reserve(64);

    char us = st.sideToMove;
    char them = (us == 'w') ? 'b' : 'w';

    auto addIfLegal = [&](LegalMove m) {
        m.uci = sqStr(m.fromR, m.fromC) + sqStr(m.toR, m.toC);
        if (m.promoPiece != 0) {
            m.uci += static_cast<char>(std::tolower(static_cast<unsigned char>(m.promoPiece)));
        }
        if (isKingSafeAfter(st, m)) {
            moves.push_back(std::move(m));
        }
    };

    int epR = -1, epC = -1;
    if (st.epSquare.size() == 2 && st.epSquare[0] >= 'a' && st.epSquare[0] <= 'h' &&
        st.epSquare[1] >= '1' && st.epSquare[1] <= '8') {
        epC = st.epSquare[0] - 'a';
        epR = 7 - (st.epSquare[1] - '1');
    }

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            char p = st.board[r][c];
            if (colorOf(p) != us) continue;
            char typ = static_cast<char>(std::toupper(static_cast<unsigned char>(p)));

            if (typ == 'P') {
                int dir = (us == 'w') ? -1 : 1;
                int startR = (us == 'w') ? 6 : 1;
                int promoR = (us == 'w') ? 0 : 7;

                // Forward 1
                int nr = r + dir;
                if (inBounds(nr, c) && st.board[nr][c] == '.') {
                    if (nr == promoR) {
                        for (char pr : {'Q', 'R', 'B', 'N'}) {
                            LegalMove m{r, c, nr, c, p, '.', pr, false, false, false, ""};
                            addIfLegal(m);
                        }
                    } else {
                        addIfLegal({r, c, nr, c, p, '.', 0, false, false, false, ""});
                        // Forward 2
                        int nr2 = r + 2 * dir;
                        if (r == startR && inBounds(nr2, c) && st.board[nr2][c] == '.') {
                            addIfLegal({r, c, nr2, c, p, '.', 0, false, false, false, ""});
                        }
                    }
                }
                // Captures + En Passant
                for (int dc : {-1, 1}) {
                    int nc = c + dc;
                    if (!inBounds(nr, nc)) continue;
                    char target = st.board[nr][nc];
                    if (colorOf(target) == them) {
                        if (nr == promoR) {
                            for (char pr : {'Q', 'R', 'B', 'N'}) {
                                addIfLegal({r, c, nr, nc, p, target, pr, false, false, false, ""});
                            }
                        } else {
                            addIfLegal({r, c, nr, nc, p, target, 0, false, false, false, ""});
                        }
                    } else if (nr == epR && nc == epC) {
                        char capP = st.board[r][nc];
                        if (colorOf(capP) == them && std::tolower(static_cast<unsigned char>(capP)) == 'p') {
                            addIfLegal({r, c, nr, nc, p, capP, 0, false, false, true, ""});
                        }
                    }
                }
            } else if (typ == 'N') {
                static constexpr int kN[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
                for (auto& d : kN) {
                    int nr = r + d[0], nc = c + d[1];
                    if (!inBounds(nr, nc)) continue;
                    if (colorOf(st.board[nr][nc]) == us) continue;
                    addIfLegal({r, c, nr, nc, p, st.board[nr][nc], 0, false, false, false, ""});
                }
            } else if (typ == 'B' || typ == 'R' || typ == 'Q') {
                static constexpr int kDirs[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{-1,1},{1,-1},{1,1}};
                int startD = (typ == 'B') ? 4 : 0;
                int endD = (typ == 'R') ? 4 : 8;
                for (int di = startD; di < endD; ++di) {
                    int nr = r + kDirs[di][0], nc = c + kDirs[di][1];
                    while (inBounds(nr, nc)) {
                        char target = st.board[nr][nc];
                        if (colorOf(target) == us) break;
                        addIfLegal({r, c, nr, nc, p, target, 0, false, false, false, ""});
                        if (target != '.') break;
                        nr += kDirs[di][0];
                        nc += kDirs[di][1];
                    }
                }
            } else if (typ == 'K') {
                for (int dr = -1; dr <= 1; ++dr) {
                    for (int dc = -1; dc <= 1; ++dc) {
                        if (dr == 0 && dc == 0) continue;
                        int nr = r + dr, nc = c + dc;
                        if (!inBounds(nr, nc)) continue;
                        if (colorOf(st.board[nr][nc]) == us) continue;
                        addIfLegal({r, c, nr, nc, p, st.board[nr][nc], 0, false, false, false, ""});
                    }
                }
                // Castling
                int homeR = (us == 'w') ? 7 : 0;
                if (r == homeR && c == 4 && !st.isSquareAttacked(homeR, 4, them)) {
                    char ksRight = (us == 'w') ? 'K' : 'k';
                    char qsRight = (us == 'w') ? 'Q' : 'q';
                    char myRook = (us == 'w') ? 'R' : 'r';
                    if (st.castling.find(ksRight) != std::string::npos &&
                        st.board[homeR][7] == myRook &&
                        st.board[homeR][5] == '.' && st.board[homeR][6] == '.' &&
                        !st.isSquareAttacked(homeR, 5, them) &&
                        !st.isSquareAttacked(homeR, 6, them)) {
                        addIfLegal({homeR, 4, homeR, 6, p, '.', 0, true, false, false, ""});
                    }
                    if (st.castling.find(qsRight) != std::string::npos &&
                        st.board[homeR][0] == myRook &&
                        st.board[homeR][1] == '.' && st.board[homeR][2] == '.' && st.board[homeR][3] == '.' &&
                        !st.isSquareAttacked(homeR, 3, them) &&
                        !st.isSquareAttacked(homeR, 2, them)) {
                        addIfLegal({homeR, 4, homeR, 2, p, '.', 0, false, true, false, ""});
                    }
                }
            }
        }
    }

    return moves;
}

bool matchSanMove(const std::vector<LegalMove>& legalMoves, const std::string& rawSan, LegalMove& outMove) {
    std::string s = rawSan;
    while (!s.empty() && (s.back() == '+' || s.back() == '#' || s.back() == '!' || s.back() == '?')) {
        s.pop_back();
    }
    if (s.empty()) return false;

    if (s == "O-O" || s == "0-0") {
        for (const auto& m : legalMoves) {
            if (m.isCastleKing) { outMove = m; return true; }
        }
        return false;
    }
    if (s == "O-O-O" || s == "0-0-0") {
        for (const auto& m : legalMoves) {
            if (m.isCastleQueen) { outMove = m; return true; }
        }
        return false;
    }

    // Promotion suffix (=Q or trailing Q/R/B/N)
    char promo = 0;
    size_t eqPos = s.find('=');
    if (eqPos != std::string::npos && eqPos + 1 < s.size()) {
        promo = static_cast<char>(std::toupper(static_cast<unsigned char>(s[eqPos + 1])));
        s = s.substr(0, eqPos);
    } else if (s.size() >= 3) {
        char last = static_cast<char>(std::toupper(static_cast<unsigned char>(s.back())));
        if (last == 'Q' || last == 'R' || last == 'B' || last == 'N') {
            if (s[s.size() - 2] >= '1' && s[s.size() - 2] <= '8') {
                promo = last;
                s.pop_back();
            }
        }
    }

    if (s.size() < 2) return false;

    char pieceType = 'P';
    size_t idx = 0;
    if (s[0] == 'K' || s[0] == 'Q' || s[0] == 'R' || s[0] == 'B' || s[0] == 'N') {
        pieceType = s[0];
        idx = 1;
    }

    // Strip 'x' capture markers from remaining substring
    std::string body;
    for (size_t i = idx; i < s.size(); ++i) {
        if (s[i] != 'x') body += s[i];
    }
    if (body.size() < 2) return false;

    char destFile = body[body.size() - 2];
    char destRank = body[body.size() - 1];
    if (destFile < 'a' || destFile > 'h' || destRank < '1' || destRank > '8') return false;
    int toC = destFile - 'a';
    int toR = 7 - (destRank - '1');

    int disFile = -1;
    int disRank = -1;
    for (size_t i = 0; i + 2 < body.size(); ++i) {
        char ch = body[i];
        if (ch >= 'a' && ch <= 'h') disFile = ch - 'a';
        else if (ch >= '1' && ch <= '8') disRank = 7 - (ch - '1');
    }

    for (const auto& m : legalMoves) {
        char mt = static_cast<char>(std::toupper(static_cast<unsigned char>(m.movedPiece)));
        if (mt != pieceType) continue;
        if (m.toR != toR || m.toC != toC) continue;
        if (m.promoPiece != promo) continue;
        if (disFile >= 0 && m.fromC != disFile) continue;
        if (disRank >= 0 && m.fromR != disRank) continue;
        outMove = m;
        return true;
    }

    return false;
}

std::vector<std::string> tokenizeMovetext(const std::string& movetext) {
    std::vector<std::string> tokens;
    std::string cur;
    int parenDepth = 0;
    bool inBrace = false;
    bool inLineComment = false;

    auto flush = [&]() {
        if (!cur.empty()) {
            tokens.push_back(cur);
            cur.clear();
        }
    };

    for (size_t i = 0; i < movetext.size(); ++i) {
        char ch = movetext[i];
        if (inLineComment) {
            if (ch == '\n') inLineComment = false;
            continue;
        }
        if (inBrace) {
            if (ch == '}') inBrace = false;
            continue;
        }
        if (ch == ';') {
            flush();
            inLineComment = true;
            continue;
        }
        if (ch == '{') {
            flush();
            inBrace = true;
            continue;
        }
        if (ch == '(') {
            flush();
            ++parenDepth;
            continue;
        }
        if (ch == ')') {
            flush();
            if (parenDepth > 0) --parenDepth;
            continue;
        }
        if (parenDepth > 0) continue;

        if (std::isspace(static_cast<unsigned char>(ch))) {
            flush();
        } else if (ch == '.') {
            // Move number separator (e.g. "1." or "12...") -> discard number prefix
            cur.clear();
        } else {
            cur += ch;
        }
    }
    flush();

    // Filter out pure move numbers, NAGs ($1), and result tokens
    std::vector<std::string> clean;
    for (const auto& t : tokens) {
        if (t.empty()) continue;
        if (t[0] == '$') continue;
        if (t == "1-0" || t == "0-1" || t == "1/2-1/2" || t == "*") continue;
        bool allDigits = std::all_of(t.begin(), t.end(), [](unsigned char c) { return std::isdigit(c); });
        if (allDigits) continue;
        clean.push_back(t);
    }
    return clean;
}

} // namespace

bool PgnParser::parse(const std::string& pgnText, ParsedGame& outGame, std::string& outError) {
    outGame = ParsedGame{};
    outError.clear();

    std::istringstream iss(pgnText);
    std::string line;
    std::string movetext;
    bool readingHeaders = true;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) {
            if (!outGame.headers.empty()) readingHeaders = false;
            continue;
        }
        if (readingHeaders && line[first] == '[') {
            size_t space = line.find(' ', first + 1);
            size_t q1 = line.find('"', first + 1);
            size_t q2 = line.rfind('"');
            if (space != std::string::npos && q1 != std::string::npos && q2 != std::string::npos && q2 > q1) {
                std::string key = line.substr(first + 1, space - (first + 1));
                std::string val = line.substr(q1 + 1, q2 - (q1 + 1));
                outGame.headers[key] = val;
                if (key == "White") outGame.white = val;
                else if (key == "Black") outGame.black = val;
                else if (key == "WhiteElo") outGame.whiteElo = val;
                else if (key == "BlackElo") outGame.blackElo = val;
                else if (key == "Result") outGame.result = val;
                else if (key == "Date") outGame.date = val;
                else if (key == "ECO") outGame.eco = val;
                else if (key == "FEN") outGame.initialFen = val;
            }
        } else {
            readingHeaders = false;
            movetext += line;
            movetext += '\n';
        }
    }

    BoardState state;
    if (!BoardState::fromFen(outGame.initialFen, state)) {
        outError = "Baslangic FEN gecersiz";
        return false;
    }

    std::vector<std::string> sans = tokenizeMovetext(movetext);
    if (sans.empty()) {
        outError = "PGN icinde hamle bulunamadi";
        return false;
    }

    outGame.plies.reserve(sans.size());
    for (size_t i = 0; i < sans.size(); ++i) {
        std::vector<LegalMove> legal = generateLegalMoves(state);
        LegalMove chosen;
        if (!matchSanMove(legal, sans[i], chosen)) {
            outError = "Hamle cozulemedi (" + sans[i] + " @ ply " + std::to_string(i + 1) + ")";
            return false;
        }

        BoardState next = applyMove(state, chosen);

        PlyRecord rec;
        rec.plyIndex = static_cast<int>(i);
        rec.moveNumber = state.fullmove;
        rec.isWhite = (state.sideToMove == 'w');
        rec.san = sans[i];
        rec.uci = chosen.uci;
        rec.fromR = chosen.fromR;
        rec.fromC = chosen.fromC;
        rec.toR = chosen.toR;
        rec.toC = chosen.toC;
        rec.movedPiece = chosen.movedPiece;
        rec.capturedPiece = chosen.capturedPiece;
        rec.promoPiece = chosen.promoPiece;
        rec.beforeFen = state.toFen();
        rec.afterFen = next.toFen();
        std::memcpy(rec.boardAfter, next.board, sizeof(rec.boardAfter));
        outGame.plies.push_back(std::move(rec));

        state = next;
    }

    return true;
}
