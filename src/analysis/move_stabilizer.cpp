#include "analysis/move_stabilizer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace {

constexpr int kSwapMarginCp = 25;       // A move must be this much better to overtake a shown one
constexpr int kCoachKeepMarginCp = 40;  // Tolerance before a repeated search may replace the coach move
constexpr int kMinDisplayDepth = 12;

uint32_t fnv1a(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

const PvLine* findMove(const std::vector<PvLine>& lines, const std::string& uci) {
    auto it = std::find_if(lines.begin(), lines.end(), [&](const PvLine& l) { return l.uciMove == uci; });
    return it == lines.end() ? nullptr : &*it;
}

// Keeps the previous order; a lower move only climbs when it beats the one above by the margin.
std::vector<PvLine> mergeOrder(const std::vector<PvLine>& previous, const std::vector<PvLine>& fresh) {
    std::vector<PvLine> out;
    out.reserve(fresh.size());
    for (const auto& old : previous) {
        if (const PvLine* l = findMove(fresh, old.uciMove)) out.push_back(*l);
    }
    for (const auto& l : fresh) {
        if (!findMove(out, l.uciMove)) out.push_back(l);
    }
    for (size_t i = 1; i < out.size(); ++i) {
        for (size_t j = i; j > 0 && out[j].scoreCp >= out[j - 1].scoreCp + kSwapMarginCp; --j) {
            std::swap(out[j], out[j - 1]);
        }
    }
    return out;
}

int bestScore(const std::vector<PvLine>& lines) {
    int best = lines.front().scoreCp;
    for (const auto& l : lines) best = std::max(best, l.scoreCp);
    return best;
}

std::string pickForElo(const std::vector<PvLine>& lines, const std::string& key, int maxLoss) {
    const int best = bestScore(lines);
    const double u = (fnv1a(key) % 1000u) / 1000.0;
    const double targetLoss = maxLoss * u * u; // Squared: small inaccuracies are more common than big ones
    const PvLine* pick = nullptr;
    double pickDist = 0.0;
    for (const auto& l : lines) {
        const int loss = best - l.scoreCp;
        if (loss > maxLoss) continue;
        const double dist = std::abs(loss - targetLoss);
        if (!pick || dist < pickDist) {
            pick = &l;
            pickDist = dist;
        }
    }
    return pick ? pick->uciMove : lines.front().uciMove;
}

} // namespace

int MoveStabilizer::maxCpLossForElo(int elo) {
    return (3000 - std::clamp(elo, 0, 3000)) * 220 / 3000;
}

std::vector<PvLine> MoveStabilizer::update(const std::string& fen, const AnalysisResult& raw,
                                           int targetElo, int arrowCount) {
    const std::string key = StockfishUCI::positionKey(fen) + "|" + std::to_string(targetElo);
    if (key != key_) {
        key_ = key;
        order_.clear();
        eloPick_.clear();
        pickSearchId_ = 0;
    }

    const bool usable = raw.fen == fen && !raw.lines.empty() &&
                        (raw.complete || (raw.searching && raw.maxDepth >= kMinDisplayDepth));
    if (usable) {
        std::vector<PvLine> fresh = raw.lines;
        // A weaker pick can fall out of the engine's top lines on a repeated search.
        // Keep it with its last known score so the arrow stays put.
        if (!eloPick_.empty() && !findMove(fresh, eloPick_)) {
            if (const PvLine* old = findMove(order_, eloPick_)) fresh.push_back(*old);
        }
        order_ = mergeOrder(order_, fresh);

        const int maxLoss = maxCpLossForElo(targetElo);
        if (maxLoss > 0 && raw.complete && raw.searchId != pickSearchId_) {
            pickSearchId_ = raw.searchId;
            const PvLine* kept = eloPick_.empty() ? nullptr : findMove(order_, eloPick_);
            if (!kept || bestScore(order_) - kept->scoreCp > maxLoss + kSwapMarginCp) {
                eloPick_ = pickForElo(order_, key, maxLoss);
            }
        }
    }

    std::vector<PvLine> shown = order_;
    if (maxCpLossForElo(targetElo) > 0) {
        if (eloPick_.empty()) return {}; // Level-appropriate move is only known once the search is done
        auto it = std::find_if(shown.begin(), shown.end(), [&](const PvLine& l) { return l.uciMove == eloPick_; });
        if (it != shown.end()) std::rotate(shown.begin(), it, it + 1);
    }
    if (static_cast<int>(shown.size()) > arrowCount) shown.resize(static_cast<size_t>(std::max(1, arrowCount)));
    for (size_t i = 0; i < shown.size(); ++i) shown[i].rank = static_cast<int>(i + 1);
    return shown;
}

CoachDecision MoveStabilizer::updateCoach(const std::string& fen, const AnalysisResult& raw,
                                          int targetElo, double playerAccuracyPct, bool enableTrapTests) {
    const std::string key = StockfishUCI::positionKey(fen) + "|" + std::to_string(targetElo) + "|" +
                            std::to_string(playerAccuracyPct) + "|" + (enableTrapTests ? "1" : "0");
    if (key != coachKey_) {
        coachKey_ = key;
        coachSearchId_ = 0;
        coach_ = CoachDecision{};
    }
    if (raw.fen != fen || !raw.complete || raw.searchId == coachSearchId_) {
        return coach_;
    }
    coachSearchId_ = raw.searchId;

    CoachDecision next = CoachEngine::evaluate(fen, raw, targetElo, playerAccuracyPct, enableTrapTests);
    if (coach_.active) {
        const PvLine* kept = findMove(raw.lines, coach_.recommendedUci);
        // Missing from the top lines: fall back to the score it had when it was chosen.
        const int keptScore = kept ? kept->scoreCp : coach_.recommendedScoreCp;
        if (next.recommendedScoreCp - keptScore <= kCoachKeepMarginCp) {
            return coach_;
        }
    }
    coach_ = next;
    return coach_;
}
