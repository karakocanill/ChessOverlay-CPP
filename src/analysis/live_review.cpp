#include "analysis/live_review.h"
#include "chess/board_state.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace {

constexpr size_t kMaxPendingReasons = 4;
constexpr int kMaxPendingReasonPolls = 600;
constexpr auto kMaxPendingReasonAge = std::chrono::seconds(15);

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
    // Mistake ids go on across games: the overlay times its box by id, so a reused id would never be shown.
    const uint64_t nextId = nextMistakeId_;
    *this = LiveReview{};
    nextMistakeId_ = nextId;
}

void LiveReview::addMove(const PlyRecord& ply) {
    const char plySide = ply.isWhite ? 'w' : 'b';
    const std::string beforeKey = StockfishUCI::positionKey(ply.beforeFen);

    if (lastMistake_.valid) {
        if (plySide == lastMistake_.userSide) {
            lastMistake_ = LiveMistakeNotice{};
            activeMistakeId_ = 0;
        } else if (beforeKey == StockfishUCI::positionKey(lastMistake_.afterFen)) {
            lastMistake_.oppReplyAfterFen = ply.afterFen;
        }
    }
    for (auto& p : pendingReasons_) {
        if (plySide == p.userSide) {
            if (p.mistakeId == activeMistakeId_) {
                activeMistakeId_ = 0;
            }
        } else if (beforeKey == StockfishUCI::positionKey(p.afterFen)) {
            p.oppReplyAfterFen = ply.afterFen;
        }
    }
    lastOppFromKey_ = beforeKey;
    lastOppAfterFen_ = ply.afterFen;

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
        AnalysisResult after;
        bool hasAfter = false;
        // Same search, same depth: comparing inside one result avoids noise between two searches.
        if (const PvLine* l = playedLine(before, ply.uci)) {
            played = winPct(*l);
        } else {
            if (!lookup(ply.afterFen, after) || after.lines.empty()) {
                ++i;
                continue;
            }
            hasAfter = true;
            played = 100.0 - winPct(after.lines.front());
        }
        const double loss = std::max(0.0, best - played);
        const MoveClass cls = classify(loss, ply.uci == before.lines.front().uciMove);
        sum_[ply.isWhite] += std::clamp(103.1668 * std::exp(-0.04354 * loss) - 3.1669, 0.0, 100.0);
        ++count_[ply.isWhite];
        last_ = {true, ply.afterFen, ply.toR, ply.toC, cls};

        const char moveSide = ply.isWhite ? 'w' : 'b';
        const std::string plyBeforeKey = StockfishUCI::positionKey(ply.beforeFen);
        if ((userSide == 'w' || userSide == 'b') && moveSide != userSide) {
            if (lastMistake_.valid && plyBeforeKey == StockfishUCI::positionKey(lastMistake_.afterFen)) {
                lastMistake_.oppReplyAfterFen = ply.afterFen;
            }
            for (auto& p : pendingReasons_) {
                if (plyBeforeKey == StockfishUCI::positionKey(p.afterFen)) {
                    p.oppReplyAfterFen = ply.afterFen;
                }
            }
        } else if ((userSide == 'w' || userSide == 'b') && moveSide == userSide) {
            if (cls == MoveClass::Mistake || cls == MoveClass::Blunder) {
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

                        // Re-compute afterPlayed since tmpAfter was reused in the loop above.
                        BoardState afterPlayed;
                        beforeState.afterMove(playedUci, afterPlayed);

                        // Check if a subsequent move by user or opponent is already known.
                        const std::string afterKey = StockfishUCI::positionKey(ply.afterFen);
                        std::string oppReplyAfterFen;
                        bool laterUserMoveQueued = false;
                        for (size_t j = i + 1; j < waiting_.size(); ++j) {
                            const char jSide = waiting_[j].isWhite ? 'w' : 'b';
                            if (jSide == userSide) {
                                laterUserMoveQueued = true;
                            } else if (oppReplyAfterFen.empty() &&
                                       StockfishUCI::positionKey(waiting_[j].beforeFen) == afterKey) {
                                oppReplyAfterFen = waiting_[j].afterFen;
                            }
                        }
                        if (oppReplyAfterFen.empty() && lastOppFromKey_ == afterKey) {
                            oppReplyAfterFen = lastOppAfterFen_;
                        }

                        const uint64_t mid = nextMistakeId_++;
                        if (!laterUserMoveQueued) {
                            activeMistakeId_ = mid;
                            lastMistake_ = LiveMistakeNotice{};
                        }

                        if (!hasAfter) {
                            hasAfter = lookup(ply.afterFen, after) && !after.lines.empty();
                        }

                        if (hasAfter && !after.lines.empty()) {
                            const PvLine& l0 = after.lines.front();
                            const std::string rawPv = !l0.pv.empty() ? l0.pv : l0.uciMove;
                            const std::string cleanPv = sanitizeRefutationPv(afterPlayed, rawPv, 6);
                            const bool refMates = l0.isMate && l0.mateIn > 0;
                            const int refMateIn = refMates ? l0.mateIn : 0;
                            sample.refutationPv = cleanPv;
                            sample.refutationMates = refMates;
                            sample.refutationMateIn = refMateIn;

                            if (!laterUserMoveQueued && (!cleanPv.empty() || refMates)) {
                                MistakeReason mr = explainMistake(
                                    beforeState, playedUci, valid.front().uci,
                                    cleanPv, refMates, refMateIn, sample.bestIsMate
                                );
                                if (mr.kind != MistakeReasonKind::None && !mr.text.empty()) {
                                    lastMistake_ = {true, ply.afterFen, oppReplyAfterFen, userSide, cls, std::move(mr), mid};
                                }
                            }
                        } else {
                            // Grading must not wait for afterFen; queue it for a late reason.
                            const std::string posKey = StockfishUCI::positionKey(ply.beforeFen);
                            pendingReasons_.erase(
                                std::remove_if(pendingReasons_.begin(), pendingReasons_.end(),
                                               [&](const PendingReason& pr) { return pr.key == posKey; }),
                                pendingReasons_.end()
                            );
                            if (pendingReasons_.size() >= kMaxPendingReasons) {
                                pendingReasons_.erase(pendingReasons_.begin());
                            }
                            PendingReason pr;
                            pr.key = posKey;
                            pr.beforeFen = ply.beforeFen;
                            pr.afterFen = ply.afterFen;
                            pr.oppReplyAfterFen = oppReplyAfterFen;
                            pr.playedUci = playedUci;
                            pr.bestUci = valid.front().uci;
                            pr.bestIsMate = sample.bestIsMate;
                            pr.userSide = userSide;
                            pr.cls = cls;
                            pr.mistakeId = mid;
                            pr.polls = 0;
                            pr.createdAt = std::chrono::steady_clock::now();
                            pendingReasons_.push_back(std::move(pr));
                        }

                        mistakes_.push_back(std::move(sample));
                    }
                }
            }
        }

        waiting_.erase(waiting_.begin() + static_cast<std::ptrdiff_t>(i));
        changed = true;
    }

    // Resolve any pending mistake reasons whose afterFen analysis has now arrived.
    const auto now = std::chrono::steady_clock::now();
    for (size_t i = 0; i < pendingReasons_.size();) {
        PendingReason& p = pendingReasons_[i];
        AnalysisResult after;
        if (lookup(p.afterFen, after) && !after.lines.empty()) {
            BoardState beforeState;
            BoardState afterPlayed;
            if (BoardState::fromFen(p.beforeFen, beforeState) &&
                beforeState.afterMove(p.playedUci, afterPlayed)) {
                const PvLine& l0 = after.lines.front();
                const std::string rawPv = !l0.pv.empty() ? l0.pv : l0.uciMove;
                const std::string cleanPv = sanitizeRefutationPv(afterPlayed, rawPv, 6);
                const bool refMates = l0.isMate && l0.mateIn > 0;
                const int refMateIn = refMates ? l0.mateIn : 0;
                if (!cleanPv.empty() || refMates) {
                    reasonUpdates_.push_back({p.key, p.playedUci, cleanPv, refMates, refMateIn});
                    if (p.mistakeId == activeMistakeId_) {
                        MistakeReason mr = explainMistake(
                            beforeState, p.playedUci, p.bestUci,
                            cleanPv, refMates, refMateIn, p.bestIsMate
                        );
                        if (mr.kind != MistakeReasonKind::None && !mr.text.empty()) {
                            lastMistake_ = {true, p.afterFen, p.oppReplyAfterFen, p.userSide, p.cls, std::move(mr), p.mistakeId};
                        }
                    }
                    changed = true;
                }
            }
            pendingReasons_.erase(pendingReasons_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++p.polls;
        if (p.polls >= kMaxPendingReasonPolls || (now - p.createdAt) >= kMaxPendingReasonAge) {
            pendingReasons_.erase(pendingReasons_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }

    return changed;
}

std::vector<MistakeSample> LiveReview::takeMistakes() {
    std::vector<MistakeSample> out = std::move(mistakes_);
    mistakes_.clear();
    return out;
}

std::vector<MistakeReasonUpdate> LiveReview::takeReasonUpdates() {
    std::vector<MistakeReasonUpdate> out = std::move(reasonUpdates_);
    reasonUpdates_.clear();
    return out;
}

std::vector<std::string> LiveReview::missing(const Lookup& lookup) const {
    std::vector<std::string> out;
    auto addUnique = [&](const std::string& fen) {
        const std::string k = StockfishUCI::positionKey(fen);
        for (const auto& existing : out) {
            if (StockfishUCI::positionKey(existing) == k) return;
        }
        out.push_back(fen);
    };
    for (const auto& ply : waiting_) {
        AnalysisResult before, after;
        if (!lookup(ply.beforeFen, before)) addUnique(ply.beforeFen);
        else if (!playedLine(before, ply.uci) && !lookup(ply.afterFen, after)) addUnique(ply.afterFen);
    }
    for (const auto& p : pendingReasons_) {
        AnalysisResult after;
        if (!lookup(p.afterFen, after)) addUnique(p.afterFen);
    }
    return out;
}
