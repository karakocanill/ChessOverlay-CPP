#include "analysis/live_review.h"

#include <algorithm>
#include <cmath>

namespace {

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

bool LiveReview::update(const Lookup& lookup) {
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
        sum_[ply.isWhite] += std::clamp(103.1668 * std::exp(-0.04354 * loss) - 3.1669, 0.0, 100.0);
        ++count_[ply.isWhite];
        last_ = {true, ply.afterFen, ply.toR, ply.toC, classify(loss, ply.uci == before.lines.front().uciMove)};
        waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(i));
        changed = true;
    }
    return changed;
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
