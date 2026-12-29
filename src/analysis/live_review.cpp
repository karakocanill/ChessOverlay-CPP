#include "analysis/live_review.h"
#include "chess/board_state.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace {

std::string normalizeUci(const std::string& uci) {
    std::string out = uci;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

const PvLine* playedLine(const AnalysisResult& before, const std::string& uci) {
    for (const auto& l : before.lines) {
        if (l.uciMove == uci) return &l;
    }
    return nullptr;
}

} // namespace

double LiveReview::winPct(const PvLine& line) {
    if (line.isMate) return line.mateIn > 0 ? 100.0 : 0.0;
    return 100.0 / (1.0 + std::exp(-0.00368208 * line.scoreCp));
}

MoveClass LiveReview::classify(double winLoss, bool wasBest) {
    if (wasBest || winLoss <= 0.6) return MoveClass::Best;
    if (winLoss <= 2.5) return MoveClass::Excellent;
    if (winLoss <= 5.0) return MoveClass::Good;
    if (winLoss <= 10.0) return MoveClass::Inaccuracy;
    if (winLoss <= 20.0) return MoveClass::Mistake;
    return MoveClass::Blunder;
}

void LiveReview::reset() {
    *this = LiveReview{};
}

void LiveReview::addMove(const PlyRecord& ply) {
    if (waiting_.size() >= 6) waiting_.erase(waiting_.begin()); // Never let an ungradable move pile up
    waiting_.push_back(ply);
}

bool LiveReview::update(const Lookup& lookup, char userSide) {
    bool changed = false;
    for (size_t i = 0; i < waiting_.size();) {
        const PlyRecord& ply = waiting_[i];
        AnalysisResult before;
        if (!lookup(ply.beforeFen, before) || before.lines.empty()) {
            ++i;
            continue;
        }
        const double best = winPct(before.lines.front());
        double played = 0.0;
        // Same search, same depth: comparing inside one result avoids noise between two searches.
        if (const PvLine* l = playedLine(before, ply.uci)) {
            played = winPct(*l);
        } else {
            AnalysisResult after;
            if (!lookup(ply.afterFen, after) || after.lines.empty()) {
                ++i;
                continue;
            }
            played = 100.0 - winPct(after.lines.front());
        }
        const double loss = std::max(0.0, best - played);
        const MoveClass cls = classify(loss, ply.uci == before.lines.front().uciMove);
        sum_[ply.isWhite] += std::clamp(103.1668 * std::exp(-0.04354 * loss) - 3.1669, 0.0, 100.0);
        ++count_[ply.isWhite];
        last_ = {true, ply.afterFen, ply.toR, ply.toC, cls};

        const char moveSide = ply.isWhite ? 'w' : 'b';
        if ((userSide == 'w' || userSide == 'b') && moveSide == userSide &&
            (cls == MoveClass::Mistake || cls == MoveClass::Blunder)) {
            BoardState beforeState;
            BoardState tmpAfter;
            const std::string playedUci = normalizeUci(ply.uci);
            if (BoardState::fromFen(ply.beforeFen, beforeState) &&
                beforeState.validateForStockfish().valid &&
                beforeState.sideToMove == moveSide &&
                isValidPracticeUci(beforeState, playedUci) &&
                beforeState.afterMove(playedUci, tmpAfter)) {
                struct ValidLine {
                    std::string uci;
                    double win = 0.0;
                    bool isMateWin = false;
                };
                std::vector<ValidLine> valid;
                valid.reserve(before.lines.size());
                for (const auto& l : before.lines) {
                    if (l.uciMove.empty()) continue;
                    const std::string u = normalizeUci(l.uciMove);
                    if (!isValidPracticeUci(beforeState, u) || !beforeState.afterMove(u, tmpAfter)) continue;
                    bool dup = false;
                    for (const auto& existing : valid) {
                        if (existing.uci == u) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        valid.push_back({u, winPct(l), l.isMate && l.mateIn > 0});
                    }
                }
                if (!valid.empty()) {
                    auto bestIt = std::max_element(valid.begin(), valid.end(),
                        [](const ValidLine& a, const ValidLine& b) { return a.win < b.win; });
                    if (bestIt != valid.begin()) {
                        std::iter_swap(valid.begin(), bestIt);
                    }
                    MistakeSample sample;
                    sample.beforeFen = ply.beforeFen;
                    sample.playedUci = playedUci;
                    sample.cls = cls;
                    sample.winLoss = loss;
                    sample.bestWinPct = valid.front().win;
                    sample.bestIsMate = valid.front().isMateWin;
                    sample.lines.reserve(valid.size());
                    for (const auto& v : valid) {
                        sample.lines.push_back({v.uci, std::max(0.0, sample.bestWinPct - v.win)});
                    }
                    mistakes_.push_back(std::move(sample));
                }
            }
        }

        waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(i));
        changed = true;
    }
    return changed;
}

std::vector<MistakeSample> LiveReview::takeMistakes() {
    std::vector<MistakeSample> out = std::move(mistakes_);
    mistakes_.clear();
    return out;
}

std::vector<std::string> LiveReview::missing(const Lookup& lookup) const {
    std::vector<std::string> out;
    for (const auto& ply : waiting_) {
        AnalysisResult before, after;
        if (!lookup(ply.beforeFen, before)) out.push_back(ply.beforeFen);
        else if (!playedLine(before, ply.uci) && !lookup(ply.afterFen, after)) out.push_back(ply.afterFen);
    }
    return out;
}
