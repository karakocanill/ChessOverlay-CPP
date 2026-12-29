#include "analysis/mistake_book.h"
#include "analysis/live_review.h"
#include "analysis/mistake_reason.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace fs = std::filesystem;

namespace {

constexpr const char* kFileHeaderV1 = "MISTAKE_BOOK_V1";
constexpr const char* kFileHeaderV2 = "MISTAKE_BOOK_V2";
constexpr double kAcceptableWinLoss = 5.0;
constexpr int kIntervalDays[4] = {1, 3, 7, 21};

std::string normalizeUci(const std::string& uci) {
    std::string out = uci;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool isWhitePiece(char p) { return p >= 'A' && p <= 'Z'; }
bool isBlackPiece(char p) { return p >= 'a' && p <= 'z'; }
bool isPiece(char p) { return isWhitePiece(p) || isBlackPiece(p); }

char pieceColor(char p) {
    if (isWhitePiece(p)) return 'w';
    if (isBlackPiece(p)) return 'b';
    return 0;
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

bool parseStrictInt(const std::string& s, int& out, int lo, int hi) {
    if (s.empty() || std::isspace(static_cast<unsigned char>(s.front()))) return false;
    try {
        size_t pos = 0;
        long long v = std::stoll(s, &pos, 10);
        if (pos != s.size() || v < lo || v > hi) return false;
        out = static_cast<int>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool parseStrictInt64(const std::string& s, int64_t& out, int64_t lo, int64_t hi) {
    if (s.empty() || std::isspace(static_cast<unsigned char>(s.front()))) return false;
    try {
        size_t pos = 0;
        long long v = std::stoll(s, &pos, 10);
        if (pos != s.size() || v < lo || v > hi) return false;
        out = static_cast<int64_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool parseStrictUint64(const std::string& s, uint64_t& out, uint64_t lo, uint64_t hi) {
    if (s.empty() || s.front() == '-' || std::isspace(static_cast<unsigned char>(s.front()))) return false;
    try {
        size_t pos = 0;
        unsigned long long v = std::stoull(s, &pos, 10);
        if (pos != s.size() || v < lo || v > hi) return false;
        out = static_cast<uint64_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool parseStrictDouble(const std::string& s, double& out, double lo, double hi) {
    if (s.empty() || std::isspace(static_cast<unsigned char>(s.front()))) return false;
    std::istringstream iss(s);
    iss.imbue(std::locale::classic());
    double v = 0.0;
    char extra = 0;
    if (!(iss >> v) || (iss >> extra)) return false;
    if (!std::isfinite(v) || v < lo || v > hi) return false;
    out = v;
    return true;
}

std::vector<std::string> splitBy(const std::string& s, char delim) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(delim, start);
        if (pos == std::string::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

bool validateAndBuildLines(
    const BoardState& beforeState,
    const std::vector<MistakeLine>& rawLines,
    std::vector<MistakeLine>& outLines
) {
    outLines.clear();
    BoardState tmp;
    for (const auto& l : rawLines) {
        const std::string u = normalizeUci(l.uci);
        if (!std::isfinite(l.loss) || l.loss < 0.0 || l.loss > 100.0) continue;
        if (!isValidPracticeUci(beforeState, u)) continue;
        if (!beforeState.afterMove(u, tmp)) continue;
        bool dup = false;
        for (const auto& e : outLines) {
            if (e.uci == u) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            outLines.push_back({u, l.loss});
        }
    }
    return !outLines.empty();
}

bool sanitizeFenForLine(const std::string& fen) {
    if (fen.empty()) return false;
    for (char c : fen) {
        if (c == '\t' || c == '\r' || c == '\n') return false;
    }
    return true;
}

void writeRecordLine(std::ostream& out, const MistakeRecord& rec) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(2);
    oss << rec.beforeFen << '\t'
        << rec.playedUci << '\t'
        << static_cast<int>(rec.cls) << '\t'
        << rec.winLoss << '\t'
        << rec.bestWinPct << '\t'
        << (rec.bestIsMate ? 1 : 0) << '\t'
        << rec.seen << '\t'
        << rec.level << '\t'
        << rec.dueAt << '\t'
        << rec.lastSeenAt << '\t'
        << rec.orderSeq << '\t';
    for (size_t i = 0; i < rec.lines.size(); ++i) {
        if (i > 0) oss << ',';
        oss << rec.lines[i].uci << ':' << rec.lines[i].loss;
    }
    oss << '\t' << rec.refutationPv
        << '\t' << (rec.refutationMates ? 1 : 0)
        << '\t' << rec.refutationMateIn;
    out << oss.str();
}

bool parseRecordLine(const std::string& line, MistakeRecord& out) {
    const auto cols = splitBy(line, '\t');
    if (cols.size() != 12 && cols.size() != 15) return false;

    const std::string& fen = cols[0];
    if (!sanitizeFenForLine(fen)) return false;

    BoardState bs;
    if (!BoardState::fromFen(fen, bs) || !bs.validateForStockfish().valid) return false;

    const std::string playedUci = normalizeUci(cols[1]);
    BoardState afterPlayed;
    if (!isValidPracticeUci(bs, playedUci) || !bs.afterMove(playedUci, afterPlayed)) return false;

    int clsInt = 0;
    if (!parseStrictInt(cols[2], clsInt, static_cast<int>(MoveClass::Mistake), static_cast<int>(MoveClass::Blunder))) {
        return false;
    }

    double winLoss = 0.0;
    double bestWinPct = 0.0;
    if (!parseStrictDouble(cols[3], winLoss, 0.0, 100.0)) return false;
    if (!parseStrictDouble(cols[4], bestWinPct, 0.0, 100.0)) return false;

    int bestIsMateInt = 0;
    int seen = 0;
    int level = 0;
    int64_t dueAt = 0;
    int64_t lastSeenAt = 0;
    uint64_t orderSeq = 0;
    if (!parseStrictInt(cols[5], bestIsMateInt, 0, 1)) return false;
    if (!parseStrictInt(cols[6], seen, 1, 1000000)) return false;
    if (!parseStrictInt(cols[7], level, 0, MistakeBook::kLearnedLevel)) return false;
    if (!parseStrictInt64(cols[8], dueAt, 0, std::numeric_limits<int64_t>::max())) return false;
    if (!parseStrictInt64(cols[9], lastSeenAt, 0, std::numeric_limits<int64_t>::max())) return false;
    if (!parseStrictUint64(cols[10], orderSeq, 1, std::numeric_limits<uint64_t>::max() - 1)) return false;

    std::vector<MistakeLine> rawLines;
    if (!cols[11].empty()) {
        for (const auto& token : splitBy(cols[11], ',')) {
            const size_t colon = token.find(':');
            if (colon == std::string::npos) continue;
            const std::string u = token.substr(0, colon);
            double l = 0.0;
            if (!parseStrictDouble(token.substr(colon + 1), l, 0.0, 100.0)) continue;
            rawLines.push_back({u, l});
        }
    }

    std::vector<MistakeLine> validLines;
    if (!validateAndBuildLines(bs, rawLines, validLines)) return false;

    std::string refPv;
    bool refMates = false;
    int refMateIn = 0;
    if (cols.size() == 15) {
        for (char c : cols[12]) {
            if (c == '\t' || c == '\r' || c == '\n') return false;
        }
        int refMatesInt = 0;
        if (!parseStrictInt(cols[13], refMatesInt, 0, 1)) return false;
        if (!parseStrictInt(cols[14], refMateIn, 0, 1000)) return false;
        refPv = sanitizeRefutationPv(afterPlayed, cols[12], 6);
        refMates = (refMatesInt != 0 && refMateIn > 0);
        if (!refMates) refMateIn = 0;
    }

    out = MistakeRecord{};
    out.key = StockfishUCI::positionKey(fen);
    out.beforeFen = fen;
    out.playedUci = playedUci;
    out.cls = static_cast<MoveClass>(clsInt);
    out.winLoss = winLoss;
    out.bestWinPct = bestWinPct;
    out.bestIsMate = (bestIsMateInt != 0);
    out.lines = std::move(validLines);
    out.refutationPv = std::move(refPv);
    out.refutationMates = refMates;
    out.refutationMateIn = refMateIn;
    out.seen = seen;
    out.level = level;
    out.dueAt = dueAt;
    out.lastSeenAt = lastSeenAt;
    out.orderSeq = orderSeq;
    return true;
}

bool dueBefore(const MistakeRecord& a, const MistakeRecord& b) {
    if (a.dueAt != b.dueAt) return a.dueAt < b.dueAt;
    return a.orderSeq < b.orderSeq;
}

} // namespace

bool isValidPracticeUci(const BoardState& st, const std::string& uci) {
    if (uci.size() != 4 && uci.size() != 5) return false;
    const char f1 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[0])));
    const char r1 = uci[1];
    const char f2 = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[2])));
    const char r2 = uci[3];
    if (f1 < 'a' || f1 > 'h' || r1 < '1' || r1 > '8') return false;
    if (f2 < 'a' || f2 > 'h' || r2 < '1' || r2 > '8') return false;

    const int fc = f1 - 'a';
    const int fr = '8' - r1;
    const int tr = '8' - r2;
    const char moved = st.board[fr][fc];
    const bool isPawn = (moved == 'P' || moved == 'p');
    const bool isPromo = isPawn && (tr == 0 || tr == 7);

    if (uci.size() == 5) {
        const char promo = static_cast<char>(std::tolower(static_cast<unsigned char>(uci[4])));
        if (!isPromo) return false;
        if (promo != 'q' && promo != 'r' && promo != 'b' && promo != 'n') return false;
    }
    return true;
}

std::vector<std::pair<int, int>> legalTargetsFrom(const BoardState& st, int fr, int fc) {
    std::vector<std::pair<int, int>> out;
    if (fr < 0 || fr > 7 || fc < 0 || fc > 7) return out;
    const char p = st.board[fr][fc];
    if (!isPiece(p) || pieceColor(p) != st.sideToMove) return out;

    const bool white = (st.sideToMove == 'w');
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(p)));
    const bool kingInCheck = (up == 'K') && isInCheck(st, st.sideToMove);
    const char opp = white ? 'b' : 'w';

    auto trySquare = [&](int tr, int tc) {
        if (tr < 0 || tr > 7 || tc < 0 || tc > 7) return;
        // Castling out of check or through check is illegal.
        if (up == 'K' && fr == tr && std::abs(tc - fc) == 2) {
            if (kingInCheck) return;
            const int midC = (fc + tc) / 2;
            if (st.isSquareAttacked(fr, midC, opp)) return;
        }
        std::string uci = {
            static_cast<char>('a' + fc), static_cast<char>('8' - fr),
            static_cast<char>('a' + tc), static_cast<char>('8' - tr)
        };
        if (up == 'P' && (tr == 0 || tr == 7)) {
            uci += 'q';
        }
        BoardState tmp;
        if (st.afterMove(uci, tmp)) {
            out.push_back({tr, tc});
        }
    };

    if (up == 'P') {
        const int dir = white ? -1 : 1;
        trySquare(fr + dir, fc);
        trySquare(fr + 2 * dir, fc);
        trySquare(fr + dir, fc - 1);
        trySquare(fr + dir, fc + 1);
    } else if (up == 'N') {
        static constexpr int kD[8][2] = {{-2,-1},{-2,1},{-1,-2},{-1,2},{1,-2},{1,2},{2,-1},{2,1}};
        for (const auto& d : kD) trySquare(fr + d[0], fc + d[1]);
    } else if (up == 'K') {
        for (int dr = -1; dr <= 1; ++dr) {
            for (int dc = -1; dc <= 1; ++dc) {
                if (dr == 0 && dc == 0) continue;
                trySquare(fr + dr, fc + dc);
            }
        }
        trySquare(fr, 6);
        trySquare(fr, 2);
    } else {
        auto traceRays = [&](const int dirs[][2], int count) {
            for (int i = 0; i < count; ++i) {
                int r = fr + dirs[i][0];
                int c = fc + dirs[i][1];
                while (r >= 0 && r < 8 && c >= 0 && c < 8) {
                    const char occ = st.board[r][c];
                    if (isPiece(occ)) {
                        if (pieceColor(occ) != st.sideToMove) trySquare(r, c);
                        break;
                    }
                    trySquare(r, c);
                    r += dirs[i][0];
                    c += dirs[i][1];
                }
            }
        };
        static constexpr int kDiag[4][2] = {{-1,-1},{-1,1},{1,-1},{1,1}};
        static constexpr int kOrtho[4][2] = {{-1,0},{1,0},{0,-1},{0,1}};
        if (up == 'B' || up == 'Q') traceRays(kDiag, 4);
        if (up == 'R' || up == 'Q') traceRays(kOrtho, 4);
    }

    return out;
}

bool hasAnyLegalMove(const BoardState& st) {
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const char p = st.board[r][c];
            if (!isPiece(p) || pieceColor(p) != st.sideToMove) continue;
            if (!legalTargetsFrom(st, r, c).empty()) return true;
        }
    }
    return false;
}

bool isCheckmatePosition(const BoardState& st) {
    return isInCheck(st, st.sideToMove) && !hasAnyLegalMove(st);
}

TryJudgment judgePracticeTry(const MistakeRecord& rec, const std::string& tryUci) {
    TryJudgment out;
    BoardState bs;
    if (!BoardState::fromFen(rec.beforeFen, bs)) return out;

    std::string uci = normalizeUci(tryUci);
    if (!isValidPracticeUci(bs, uci)) return out;

    // Normalize 4-char pawn promotion to 'q' to match UCI convention.
    if (uci.size() == 4) {
        const int fc = uci[0] - 'a';
        const int fr = '8' - uci[1];
        const int tr = '8' - uci[3];
        const char moved = bs.board[fr][fc];
        if ((moved == 'P' || moved == 'p') && (tr == 0 || tr == 7)) {
            uci += 'q';
        }
    }

    BoardState after;
    if (!bs.afterMove(uci, after)) {
        return out; // Illegal
    }
    out.afterFen = after.toFen();

    // Checkmating the opponent is always right.
    if (!hasAnyLegalMove(after)) {
        if (isInCheck(after, after.sideToMove)) {
            out.verdict = TryVerdict::Right;
            out.isBest = true;
            out.loss = 0.0;
            return out;
        }
        // Stalemate: drawn position (50% win probability for both sides).
        const double loss = std::max(0.0, rec.bestWinPct - 50.0);
        out.loss = loss;
        out.verdict = (loss <= kAcceptableWinLoss) ? TryVerdict::Right : TryVerdict::Wrong;
        out.isBest = (!rec.lines.empty() && rec.lines.front().uci == uci);
        return out;
    }

    // Stored lines lookup
    double worstStoredLoss = 0.0;
    for (size_t i = 0; i < rec.lines.size(); ++i) {
        const auto& ln = rec.lines[i];
        worstStoredLoss = std::max(worstStoredLoss, ln.loss);
        if (ln.uci == uci) {
            out.loss = ln.loss;
            out.isBest = (i == 0);
            out.verdict = (ln.loss <= kAcceptableWinLoss) ? TryVerdict::Right : TryVerdict::Wrong;
            return out;
        }
    }

    // Not among stored lines
    if (!rec.lines.empty() && worstStoredLoss > kAcceptableWinLoss) {
        out.loss = worstStoredLoss;
        out.verdict = TryVerdict::Wrong;
        return out;
    }

    out.verdict = TryVerdict::Unknown;
    return out;
}

TryJudgment judgePracticeReply(const MistakeRecord& rec, const std::string& tryUci,
                               const AnalysisResult& replyAnalysis) {
    TryJudgment out;
    BoardState bs;
    if (!BoardState::fromFen(rec.beforeFen, bs)) return out;

    std::string uci = normalizeUci(tryUci);
    if (!isValidPracticeUci(bs, uci)) return out;
    if (uci.size() == 4) {
        const int fc = uci[0] - 'a';
        const int fr = '8' - uci[1];
        const int tr = '8' - uci[3];
        const char moved = bs.board[fr][fc];
        if ((moved == 'P' || moved == 'p') && (tr == 0 || tr == 7)) {
            uci += 'q';
        }
    }

    BoardState after;
    if (!bs.afterMove(uci, after)) return out;
    out.afterFen = after.toFen();

    if (!hasAnyLegalMove(after)) {
        if (isInCheck(after, after.sideToMove)) {
            out.verdict = TryVerdict::Right;
            out.isBest = true;
            out.loss = 0.0;
            return out;
        }
        const double loss = std::max(0.0, rec.bestWinPct - 50.0);
        out.loss = loss;
        out.verdict = (loss <= kAcceptableWinLoss) ? TryVerdict::Right : TryVerdict::Wrong;
        out.isBest = (!rec.lines.empty() && rec.lines.front().uci == uci);
        return out;
    }

    if (replyAnalysis.lines.empty()) {
        out.verdict = TryVerdict::Unknown;
        return out;
    }

    const double replyWinPct = LiveReview::winPct(replyAnalysis.lines.front());
    const double playedWinPct = 100.0 - replyWinPct;
    const double loss = std::max(0.0, rec.bestWinPct - playedWinPct);
    out.loss = loss;
    out.isBest = (!rec.lines.empty() && rec.lines.front().uci == uci);
    out.verdict = (loss <= kAcceptableWinLoss) ? TryVerdict::Right : TryVerdict::Wrong;
    return out;
}

// ================================================================ MistakeBook

MistakeBook::MistakeBook(const std::string& path) : path_(path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!path_.empty()) {
        loadLocked();
    }
}

bool MistakeBook::readFailed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return readFailed_;
}

bool MistakeBook::loadLocked() {
    records_.clear();
    nextSeq_ = 1;
    readFailed_ = false;
    if (path_.empty()) return true;

    std::error_code ec;
    const fs::path p(path_);
    const bool exists = fs::exists(p, ec);
    if (ec) {
        readFailed_ = true;
        return false;
    }
    if (!exists) {
        return true;
    }
    if (fs::is_directory(p, ec) || ec) {
        readFailed_ = true;
        return false;
    }

    std::ifstream in(p, std::ios::binary);
    if (!in.is_open()) {
        readFailed_ = true;
        return false;
    }

    std::string line;
    bool firstNonEmpty = true;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (firstNonEmpty && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        if (line.empty()) continue;

        if (firstNonEmpty) {
            firstNonEmpty = false;
            if (line == kFileHeaderV1 || line == kFileHeaderV2) continue;
            if (line.rfind("MISTAKE_BOOK_V", 0) == 0) {
                // Unknown file version: never overwrite it.
                readFailed_ = true;
                records_.clear();
                return false;
            }
        }

        MistakeRecord rec;
        if (!parseRecordLine(line, rec)) continue;

        nextSeq_ = std::max(nextSeq_, rec.orderSeq + 1);
        auto it = std::find_if(records_.begin(), records_.end(),
                               [&](const MistakeRecord& r) { return r.key == rec.key; });
        if (it != records_.end()) {
            *it = std::move(rec);
        } else {
            records_.push_back(std::move(rec));
        }
    }

    if (in.bad()) {
        readFailed_ = true;
        records_.clear();
        return false;
    }

    evictIfNeededLocked();
    return true;
}

bool MistakeBook::saveLocked() const {
    if (path_.empty() || readFailed_) return false;

    const fs::path p(path_);
    std::error_code ec;
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }

    fs::path tmp = p;
    tmp += ".tmp";

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out << kFileHeaderV2 << '\n';
        for (const auto& rec : records_) {
            writeRecordLine(out, rec);
            out << '\n';
        }
        out.flush();
        if (!out.good()) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }

#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        fs::remove(tmp, ec);
        return false;
    }
#else
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
#endif
    return true;
}

void MistakeBook::evictIfNeededLocked() {
    while (records_.size() > kMaxRecords) {
        // Drop solved-most (highest level) first, then oldest (smallest lastSeenAt, then smallest orderSeq).
        auto victim = std::min_element(records_.begin(), records_.end(),
            [](const MistakeRecord& a, const MistakeRecord& b) {
                if (a.level != b.level) return a.level > b.level;
                if (a.lastSeenAt != b.lastSeenAt) return a.lastSeenAt < b.lastSeenAt;
                return a.orderSeq < b.orderSeq;
            });
        if (victim == records_.end()) break;
        records_.erase(victim);
    }
}

bool MistakeBook::addMistake(const MistakeSample& sample, int64_t now) {
    if (sample.cls != MoveClass::Mistake && sample.cls != MoveClass::Blunder) return false;
    if (!sanitizeFenForLine(sample.beforeFen)) return false;
    if (!std::isfinite(sample.winLoss) || !std::isfinite(sample.bestWinPct)) return false;

    BoardState bs;
    BoardState tmp;
    if (!BoardState::fromFen(sample.beforeFen, bs) || !bs.validateForStockfish().valid) return false;

    const std::string playedUci = normalizeUci(sample.playedUci);
    if (!isValidPracticeUci(bs, playedUci) || !bs.afterMove(playedUci, tmp)) return false;

    std::vector<MistakeLine> validLines;
    if (!validateAndBuildLines(bs, sample.lines, validLines)) return false;

    const std::string key = StockfishUCI::positionKey(sample.beforeFen);
    const int64_t safeNow = std::max<int64_t>(0, now);
    const std::string cleanPv = sanitizeRefutationPv(tmp, sample.refutationPv, 6);
    const bool cleanMates = sample.refutationMates && sample.refutationMateIn > 0;
    const int cleanMateIn = cleanMates ? std::clamp(sample.refutationMateIn, 1, 1000) : 0;

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(records_.begin(), records_.end(),
                           [&](const MistakeRecord& r) { return r.key == key; });
    if (it != records_.end()) {
        const bool samePlayed = (it->playedUci == playedUci);
        it->beforeFen = sample.beforeFen;
        it->playedUci = playedUci;
        it->cls = sample.cls;
        it->winLoss = std::clamp(sample.winLoss, 0.0, 100.0);
        it->bestWinPct = std::clamp(sample.bestWinPct, 0.0, 100.0);
        it->bestIsMate = sample.bestIsMate;
        it->lines = std::move(validLines);
        if (!cleanPv.empty() || cleanMates || !samePlayed) {
            it->refutationPv = cleanPv;
            it->refutationMates = cleanMates;
            it->refutationMateIn = cleanMateIn;
        }
        it->seen = std::min(1000000, it->seen + 1);
        it->level = 0;
        it->dueAt = safeNow;
        it->lastSeenAt = safeNow;
        it->orderSeq = nextSeq_++;
    } else {
        MistakeRecord rec;
        rec.key = key;
        rec.beforeFen = sample.beforeFen;
        rec.playedUci = playedUci;
        rec.cls = sample.cls;
        rec.winLoss = std::clamp(sample.winLoss, 0.0, 100.0);
        rec.bestWinPct = std::clamp(sample.bestWinPct, 0.0, 100.0);
        rec.bestIsMate = sample.bestIsMate;
        rec.lines = std::move(validLines);
        rec.refutationPv = cleanPv;
        rec.refutationMates = cleanMates;
        rec.refutationMateIn = cleanMateIn;
        rec.seen = 1;
        rec.level = 0;
        rec.dueAt = safeNow;
        rec.lastSeenAt = safeNow;
        rec.orderSeq = nextSeq_++;
        records_.push_back(std::move(rec));
        evictIfNeededLocked();
    }

    if (!path_.empty()) {
        return saveLocked();
    }
    return true;
}

bool MistakeBook::updateReason(const std::string& key, const std::string& playedUci,
                               const std::string& refutationPv, bool refutationMates, int refutationMateIn) {
    const std::string normPlayed = normalizeUci(playedUci);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(records_.begin(), records_.end(),
                           [&](const MistakeRecord& r) { return r.key == key; });
    if (it == records_.end() || it->playedUci != normPlayed) return false;

    BoardState bs;
    BoardState afterPlayed;
    if (!BoardState::fromFen(it->beforeFen, bs) || !bs.afterMove(it->playedUci, afterPlayed)) {
        return false;
    }

    const std::string cleanPv = sanitizeRefutationPv(afterPlayed, refutationPv, 6);
    const bool cleanMates = refutationMates && refutationMateIn > 0;
    const int cleanMateIn = cleanMates ? std::clamp(refutationMateIn, 1, 1000) : 0;
    if (cleanPv.empty() && !cleanMates) return false;

    it->refutationPv = cleanPv;
    it->refutationMates = cleanMates;
    it->refutationMateIn = cleanMateIn;

    if (!path_.empty()) {
        return saveLocked();
    }
    return true;
}

bool MistakeBook::recordSuccess(const std::string& key, int64_t now, bool usedHint) {
    const int64_t safeNow = std::max<int64_t>(0, now);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(records_.begin(), records_.end(),
                           [&](const MistakeRecord& r) { return r.key == key; });
    if (it == records_.end()) return false;

    if (usedHint) {
        // Solving with a hint counts as right, but level does not go up.
        it->dueAt = safeNow + kSecondsPerDay;
    } else if (it->level < kLearnedLevel) {
        const int idx = std::clamp(it->level, 0, 3);
        it->level = std::min(kLearnedLevel, it->level + 1);
        it->dueAt = safeNow + static_cast<int64_t>(kIntervalDays[idx]) * kSecondsPerDay;
    }
    it->orderSeq = nextSeq_++;

    if (!path_.empty()) {
        return saveLocked();
    }
    return true;
}

bool MistakeBook::recordFailure(const std::string& key, int64_t now) {
    const int64_t safeNow = std::max<int64_t>(0, now);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(records_.begin(), records_.end(),
                           [&](const MistakeRecord& r) { return r.key == key; });
    if (it == records_.end()) return false;

    it->level = 0;
    it->dueAt = safeNow;
    // Strictly larger orderSeq + dueAt == now puts this record behind every other currently due record.
    it->orderSeq = nextSeq_++;

    if (!path_.empty()) {
        return saveLocked();
    }
    return true;
}

bool MistakeBook::remove(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(records_.begin(), records_.end(),
                           [&](const MistakeRecord& r) { return r.key == key; });
    if (it == records_.end()) return false;
    records_.erase(it);
    if (!path_.empty()) {
        return saveLocked();
    }
    return true;
}

int MistakeBook::totalCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<int>(records_.size());
}

int MistakeBook::dueCount(int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    int cnt = 0;
    for (const auto& r : records_) {
        if (r.level < kLearnedLevel && r.dueAt <= now) ++cnt;
    }
    return cnt;
}

int MistakeBook::learnedCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    int cnt = 0;
    for (const auto& r : records_) {
        if (r.level >= kLearnedLevel) ++cnt;
    }
    return cnt;
}

int64_t MistakeBook::nextDueTime(int64_t now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    int64_t best = 0;
    for (const auto& r : records_) {
        if (r.level >= kLearnedLevel) continue;
        if (r.dueAt <= now) return r.dueAt;
        if (best == 0 || r.dueAt < best) best = r.dueAt;
    }
    return best;
}

bool MistakeBook::pickDue(int64_t now, MistakeRecord& out, const std::string& excludeKey) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const MistakeRecord* best = nullptr;
    const MistakeRecord* fallback = nullptr;
    for (const auto& r : records_) {
        if (r.level >= kLearnedLevel || r.dueAt > now) continue;
        if (!excludeKey.empty() && r.key == excludeKey) {
            fallback = &r;
            continue;
        }
        if (!best || dueBefore(r, *best)) {
            best = &r;
        }
    }
    if (!best) best = fallback;
    if (!best) return false;
    out = *best;
    return true;
}

bool MistakeBook::pickExtraPractice(const std::string& excludeKey, MistakeRecord& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (records_.empty()) return false;

    // Prefer unlearned records ordered by (dueAt, orderSeq), cycling past excludeKey.
    std::vector<const MistakeRecord*> pool;
    pool.reserve(records_.size());
    for (const auto& r : records_) {
        if (r.level < kLearnedLevel) pool.push_back(&r);
    }
    if (pool.empty()) {
        for (const auto& r : records_) pool.push_back(&r);
    }
    std::sort(pool.begin(), pool.end(), [](const MistakeRecord* a, const MistakeRecord* b) {
        return dueBefore(*a, *b);
    });

    if (!excludeKey.empty() && pool.size() > 1) {
        for (size_t i = 0; i < pool.size(); ++i) {
            if (pool[i]->key == excludeKey) {
                out = *pool[(i + 1) % pool.size()];
                return true;
            }
        }
    }

    out = *pool.front();
    return true;
}

std::vector<MistakeRecord> MistakeBook::allRecords() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return records_;
}
