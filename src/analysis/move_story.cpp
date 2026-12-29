#include "analysis/move_story.h"

#include <cctype>
#include <cstdlib>

namespace {

char up(char p) { return static_cast<char>(std::toupper(static_cast<unsigned char>(p))); }
bool isPiece(char p) { return std::isalpha(static_cast<unsigned char>(p)) != 0; }
char colorOf(char p) { return !isPiece(p) ? 0 : (p >= 'A' && p <= 'Z') ? 'w' : 'b'; }
char other(char c) { return c == 'w' ? 'b' : 'w'; }

int value(char p) {
    switch (up(p)) {
        case 'P': return 1;
        case 'N': case 'B': return 3;
        case 'R': return 5;
        case 'Q': return 9;
        case 'K': return 100;
        default:  return 0;
    }
}

struct Words {
    const char* nom;     // piyon
    const char* acc;     // piyonu
    const char* yours;   // piyonunu   (oynarsın)
    const char* his;     // piyonunu   (oynar)
    const char* withYours; // piyonunla
    const char* withHis;   // piyonuyla
};

const Words& words(char p) {
    static const Words kPawn{"piyon", "piyonu", "piyonunu", "piyonunu", "Piyonunla", "piyonuyla"};
    static const Words kKnight{"at", "atı", "atını", "atını", "Atınla", "atıyla"};
    static const Words kBishop{"fil", "fili", "filini", "filini", "Filinle", "filiyle"};
    static const Words kRook{"kale", "kaleyi", "kaleni", "kalesini", "Kalenle", "kalesiyle"};
    static const Words kQueen{"vezir", "veziri", "vezirini", "vezirini", "Vezirinle", "veziriyle"};
    static const Words kKing{"şah", "şahı", "şahını", "şahını", "Şahınla", "şahıyla"};
    switch (up(p)) {
        case 'N': return kKnight;
        case 'B': return kBishop;
        case 'R': return kRook;
        case 'Q': return kQueen;
        case 'K': return kKing;
        default:  return kPawn;
    }
}

std::string capital(const std::string& s) {
    if (s.rfind("ş", 0) == 0) return "Ş" + s.substr(2);
    std::string out = s;
    if (!out.empty()) out[0] = up(out[0]);
    return out;
}

std::string squareName(int r, int c) {
    return std::string(1, static_cast<char>('a' + c)) + static_cast<char>('8' - r);
}
// f7'ye, f7'de (suffix follows the spoken number)
std::string toSquare(int r, int c) {
    static const char* const kTo[8] = {"'e", "'ye", "'e", "'e", "'e", "'ya", "'ye", "'e"};
    return squareName(r, c) + kTo[7 - r];
}
std::string onSquare(int r, int c) {
    static const char* const kOn[8] = {"'de", "'de", "'te", "'te", "'te", "'da", "'de", "'de"};
    return squareName(r, c) + kOn[7 - r];
}

bool findKing(const BoardState& st, char color, int& r, int& c) {
    for (r = 0; r < 8; ++r)
        for (c = 0; c < 8; ++c)
            if (st.board[r][c] == (color == 'w' ? 'K' : 'k')) return true;
    return false;
}

bool inCheck(const BoardState& st, char color) {
    int r = 0, c = 0;
    return findKing(st, color, r, c) && st.isSquareAttacked(r, c, other(color));
}

// Calls visit(uci, after) for every legal move of the side to move until it returns true.
template <typename Fn>
bool anyMove(const BoardState& st, Fn visit) {
    for (int fr = 0; fr < 8; ++fr) {
        for (int fc = 0; fc < 8; ++fc) {
            if (colorOf(st.board[fr][fc]) != st.sideToMove) continue;
            for (int tr = 0; tr < 8; ++tr) {
                for (int tc = 0; tc < 8; ++tc) {
                    if (colorOf(st.board[tr][tc]) == st.sideToMove) continue;
                    std::string uci = squareName(fr, fc) + squareName(tr, tc);
                    if (up(st.board[fr][fc]) == 'P' && (tr == 0 || tr == 7)) uci += 'q';
                    BoardState next;
                    if (st.afterMove(uci, next) && visit(uci, next)) return true;
                }
            }
        }
    }
    return false;
}

bool isMate(const BoardState& st) {
    return inCheck(st, st.sideToMove) && !anyMove(st, [](const std::string&, const BoardState&) { return true; });
}

// Where `side` would give mate if it could move again at once; empty when nowhere.
std::string mateThreat(const BoardState& after, char side) {
    BoardState again = after;
    again.sideToMove = side;
    again.epSquare = "-";
    std::string where;
    anyMove(again, [&](const std::string& uci, const BoardState& next) {
        if (!isMate(next)) return false;
        where = uci.substr(2, 2);
        return true;
    });
    return where;
}

struct Step {
    BoardState before, after;
    int fr = 0, fc = 0, tr = 0, tc = 0;
    char piece = '.', captured = '.';
};

int material(const BoardState& st, char side) {
    int sum = 0;
    for (const auto& row : st.board)
        for (char p : row)
            if (isPiece(p) && up(p) != 'K') sum += colorOf(p) == side ? value(p) : -value(p);
    return sum;
}

std::string joinTargets(const std::vector<std::string>& t) {
    std::string out;
    for (size_t i = 0; i < t.size(); ++i) out += (i == 0 ? "" : i + 1 == t.size() ? " ve " : ", ") + t[i];
    return out;
}

} // namespace

std::vector<std::string> tellLine(const BoardState& start, const std::vector<std::string>& moves, char userSide) {
    std::vector<Step> steps;
    BoardState pos = start;
    for (const std::string& uci : moves) {
        Step s;
        if (uci.size() < 4 || !pos.afterMove(uci, s.after)) break;
        s.before = pos;
        s.fc = uci[0] - 'a'; s.fr = '8' - uci[1];
        s.tc = uci[2] - 'a'; s.tr = '8' - uci[3];
        s.piece = pos.board[s.fr][s.fc];
        s.captured = pos.board[s.tr][s.tc];
        if (up(s.piece) == 'P' && s.fc != s.tc && !isPiece(s.captured)) s.captured = colorOf(s.piece) == 'w' ? 'p' : 'P';
        pos = s.after;
        steps.push_back(s);
    }

    std::vector<std::string> out;
    for (size_t i = 0; i < steps.size(); ++i) {
        const Step& s = steps[i];
        const char side = colorOf(s.piece);
        const bool you = side == userSide;
        const Words& w = words(s.piece);
        const std::string who = you ? "" : "Rakip ";

        // What is played
        std::string text;
        const bool castle = up(s.piece) == 'K' && std::abs(s.fc - s.tc) == 2;
        const bool passant = isPiece(s.captured) && !isPiece(s.before.board[s.tr][s.tc]);
        if (castle) {
            text = who + (s.tc > s.fc ? (you ? "Kısa rok" : "kısa rok") : (you ? "Uzun rok" : "uzun rok")) + (you ? " yaparsın." : " yapar.");
        } else if (isPiece(s.captured)) {
            text = who + (you ? w.withYours : w.withHis) + " " +
                   (passant ? std::string("geçerken ") + words(s.captured).acc
                            : onSquare(s.tr, s.tc) + "ki " + words(s.captured).acc) + (you ? " alırsın." : " alır.");
        } else {
            text = who + (you ? capital(w.yours) : std::string(w.his)) + " " + toSquare(s.tr, s.tc) + (you ? " oynarsın." : " oynar.");
        }
        const char now = s.after.board[s.tr][s.tc];
        if (up(now) != up(s.piece)) text += std::string(" Piyon ") + words(now).nom + " olur.";

        // What it does
        if (isMate(s.after)) {
            text += " Şah mat!";
            out.push_back(text);
            continue;
        }
        const bool check = inCheck(s.after, other(side));
        std::vector<std::string> targets;
        int kr = 0, kc = 0;
        findKing(s.after, other(side), kr, kc);
        const std::string from = squareName(s.tr, s.tc);
        const bool direct = check && BoardState::canMovePiece(s.after.board, from + squareName(kr, kc), side);
        // A piece that is lost for less at once threatens nothing, only its check still counts.
        const bool taken = i + 1 < steps.size() && steps[i + 1].tr == s.tr && steps[i + 1].tc == s.tc;
        if (!castle && up(s.piece) != 'K') {
            for (int r = 0; r < 8; ++r) {
                for (int c = 0; c < 8; ++c) {
                    const char t = s.after.board[r][c];
                    if (colorOf(t) != other(side) || up(t) == 'K') continue;
                    if (!BoardState::canMovePiece(s.after.board, from + squareName(r, c), side)) continue;
                    const bool guarded = s.after.isSquareAttacked(r, c, other(side));
                    if (value(t) > value(now) || (!guarded && value(t) >= 1)) targets.push_back(onSquare(r, c) + "ki " + words(t).acc);
                }
            }
        }
        const std::string mate = check ? std::string() : mateThreat(s.after, side);
        if (check) {
            text += direct ? " Şah!" : " Arkadaki taşın yolu açılır: şah!";
            if (!targets.empty() && !taken) text += " Aynı anda " + joinTargets(targets) + (you ? " vurursun." : " vurur.");
        } else if (!mate.empty()) {
            text += " " + onSquare('8' - mate[1], mate[0] - 'a') + (you ? " mat tehdidin var." : " mat tehdidi var.");
        } else if (!targets.empty() && !taken) {
            text += targets.size() > 1 ? " Çatal: " + joinTargets(targets) : " " + targets.front();
            text += you ? " tehdit edersin." : " tehdit eder.";
        }

        // A piece given away on purpose: it is taken next and not won back at once on the same square
        if (you && taken) {
            const bool wonBack = i + 2 < steps.size() && steps[i + 2].tr == s.tr && steps[i + 2].tc == s.tc;
            const int given = value(now) - (isPiece(s.captured) ? value(s.captured) : 0) - (wonBack ? value(steps[i + 1].piece) : 0);
            if (given > 0) text += std::string(" Bu ") + words(now).acc + " bilerek verirsin.";
        }
        // Another piece left hanging as bait (the queen in Légal's mate)
        if (you && !taken && i + 1 < steps.size() && value(steps[i + 1].captured) >= 3) {
            const bool wonBack = i + 2 < steps.size() && steps[i + 2].tr == steps[i + 1].tr && steps[i + 2].tc == steps[i + 1].tc;
            if (!wonBack) {
                const std::string bait = words(steps[i + 1].captured).acc;
                text += " " + capital(bait) + " yem bırakırsın.";
            }
        }
        if (i + 1 == steps.size()) {
            const int diff = material(s.after, userSide) - material(start, userSide);
            text += diff > 0 ? " Tuzak tamam: " + std::to_string(diff) + " puanlık taş öndesin." : " Tuzak tamam: üstünlük sende.";
        }
        out.push_back(text);
    }
    return out;
}
