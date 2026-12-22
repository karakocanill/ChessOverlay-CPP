#include "vision/board_detector.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

struct RGBf {
    float r = 0, g = 0, b = 0;
};

inline RGBf samplePixelRGB(const FrameBGRA& frame, int x, int y) {
    x = std::clamp(x, 0, frame.width - 1);
    y = std::clamp(y, 0, frame.height - 1);
    const size_t idx = (static_cast<size_t>(y) * frame.width + x) * 4;
    return {
        static_cast<float>(frame.data[idx + 2]),
        static_cast<float>(frame.data[idx + 1]),
        static_cast<float>(frame.data[idx + 0])
    };
}

inline float colorDist(const RGBf& a, const RGBf& b) {
    float dr = a.r - b.r;
    float dg = a.g - b.g;
    float db = a.b - b.b;
    return std::sqrt(dr * dr + dg * dg + db * db);
}

RGBf medianColor(std::vector<RGBf> vals) {
    if (vals.empty()) return {};
    std::vector<float> rs, gs, bs;
    rs.reserve(vals.size());
    gs.reserve(vals.size());
    bs.reserve(vals.size());
    for (const auto& v : vals) {
        rs.push_back(v.r);
        gs.push_back(v.g);
        bs.push_back(v.b);
    }
    size_t mid = vals.size() / 2;
    std::nth_element(rs.begin(), rs.begin() + mid, rs.end());
    std::nth_element(gs.begin(), gs.begin() + mid, gs.end());
    std::nth_element(bs.begin(), bs.begin() + mid, bs.end());
    return {rs[mid], gs[mid], bs[mid]};
}

float evaluateCheckerboard(const FrameBGRA& frame, int x0, int y0, int size) {
    if (x0 < 0 || y0 < 0 || size < 160 || x0 + size > frame.width || y0 + size > frame.height) {
        return 0.0f;
    }

    float sq = static_cast<float>(size) / 8.0f;
    std::vector<RGBf> groupA;
    std::vector<RGBf> groupB;
    groupA.reserve(32);
    groupB.reserve(32);

    std::array<RGBf, 64> sqColors{};
    int consistentCorners = 0;

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            float sx = x0 + c * sq;
            float sy = y0 + r * sq;
            int o1 = std::max(2, static_cast<int>(sq * 0.10f));
            int o2 = std::max(o1 + 1, static_cast<int>(sq * 0.90f));

            RGBf c0 = samplePixelRGB(frame, static_cast<int>(sx) + o1, static_cast<int>(sy) + o1);
            RGBf c1 = samplePixelRGB(frame, static_cast<int>(sx) + o2, static_cast<int>(sy) + o1);
            RGBf c2 = samplePixelRGB(frame, static_cast<int>(sx) + o1, static_cast<int>(sy) + o2);
            RGBf c3 = samplePixelRGB(frame, static_cast<int>(sx) + o2, static_cast<int>(sy) + o2);

            RGBf avg{
                (c0.r + c1.r + c2.r + c3.r) * 0.25f,
                (c0.g + c1.g + c2.g + c3.g) * 0.25f,
                (c0.b + c1.b + c2.b + c3.b) * 0.25f
            };
            float spread = (colorDist(c0, avg) + colorDist(c1, avg) + colorDist(c2, avg) + colorDist(c3, avg)) * 0.25f;
            if (spread < 22.0f) {
                ++consistentCorners;
            }

            sqColors[r * 8 + c] = avg;
            if (((r + c) & 1) == 0) {
                groupA.push_back(avg);
            } else {
                groupB.push_back(avg);
            }
        }
    }

    if (consistentCorners < 42) {
        return 0.0f;
    }

    RGBf medA = medianColor(groupA);
    RGBf medB = medianColor(groupB);
    float contrast = colorDist(medA, medB);
    if (contrast < 16.0f) {
        return 0.0f;
    }

    int inliers = 0;
    int rowInliers[8]{};
    int colInliers[8]{};
    float inlierErr = 0.0f;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const RGBf& col = sqColors[r * 8 + c];
            const RGBf& expected = (((r + c) & 1) == 0) ? medA : medB;
            const RGBf& opposite = (((r + c) & 1) == 0) ? medB : medA;
            float dExp = colorDist(col, expected);
            float dOpp = colorDist(col, opposite);
            if (dExp < dOpp && dExp < std::max(32.0f, contrast * 0.48f)) {
                ++inliers;
                ++rowInliers[r];
                ++colInliers[c];
                inlierErr += dExp;
            }
        }
    }

    if (inliers < 48) {
        return 0.0f;
    }
    for (int i = 0; i < 8; ++i) {
        if (rowInliers[i] < 4 || colInliers[i] < 4) {
            return 0.0f;
        }
    }

    // Penalize shifting onto a sub-grid when the checkerboard clearly continues outside on any edge
    float outsidePenalty = 0.0f;
    int o1 = std::max(2, static_cast<int>(sq * 0.12f));
    auto checkOutsideEdge = [&](int startX, int startY, int stepX, int stepY, int parityOffset) {
        int samples = 0, matches = 0;
        for (int i = 0; i < 8; ++i) {
            int sx = startX + i * stepX;
            int sy = startY + i * stepY;
            if (sx >= 0 && sx < frame.width && sy >= 0 && sy < frame.height) {
                RGBf col = samplePixelRGB(frame, sx, sy);
                const RGBf& expCol = (((i + parityOffset) & 1) == 0) ? medA : medB;
                if (colorDist(col, expCol) < 16.0f) ++matches;
                ++samples;
            }
        }
        return (samples >= 6 && matches >= samples - 2);
    };
    int sqI = static_cast<int>(sq);
    if (checkOutsideEdge(x0 - sqI + o1, y0 + o1, 0, sqI, 1) ||
        checkOutsideEdge(x0 + size + o1, y0 + o1, 0, sqI, 8) ||
        checkOutsideEdge(x0 + o1, y0 - sqI + o1, sqI, 0, 1) ||
        checkOutsideEdge(x0 + o1, y0 + size + o1, sqI, 0, 8)) {
        outsidePenalty = 600.0f;
    }

    float avgErr = inlierErr / std::max(1, inliers);
    float score = (static_cast<float>(inliers) * 20.0f) + std::min(contrast, 180.0f) +
                  std::min(size, 1400) * 0.12f - avgErr * 4.0f - outsidePenalty;
    return std::max(0.0f, score);
}

// Measures full-resolution X-corner alignment across all 49 internal grid intersections.
float xCornerGridEnergy(const FrameBGRA& frame, int x0, int y0, int size) {
    if (x0 < 8 || y0 < 8 || x0 + size + 8 >= frame.width || y0 + size + 8 >= frame.height) {
        return 0.0f;
    }
    float total = 0.0f;
    for (int j = 1; j <= 7; ++j) {
        int cy = y0 + (size * j) / 8;
        for (int i = 1; i <= 7; ++i) {
            int cx = x0 + (size * i) / 8;
            // Tight d=1..2 span across the exact pixel boundary gives 1-px precision
            RGBf tl = samplePixelRGB(frame, cx - 1, cy - 1);
            RGBf tr = samplePixelRGB(frame, cx,     cy - 1);
            RGBf bl = samplePixelRGB(frame, cx - 1, cy);
            RGBf br = samplePixelRGB(frame, cx,     cy);

            float s1 = colorDist(tl, br);
            float s2 = colorDist(tr, bl);
            float cross = std::min(std::min(colorDist(tl, tr), colorDist(tl, bl)),
                                   std::min(colorDist(br, tr), colorDist(br, bl)));
            if (cross > 14.0f && s1 < cross * 0.55f && s2 < cross * 0.55f) {
                total += (cross - 0.5f * (s1 + s2)) * 2.0f;
            }

            // Wider d=4 span for tolerance against 1-2px anti-aliased grid borders
            RGBf wtl = samplePixelRGB(frame, cx - 4, cy - 4);
            RGBf wtr = samplePixelRGB(frame, cx + 3, cy - 4);
            RGBf wbl = samplePixelRGB(frame, cx - 4, cy + 3);
            RGBf wbr = samplePixelRGB(frame, cx + 3, cy + 3);
            float ws1 = colorDist(wtl, wbr);
            float ws2 = colorDist(wtr, wbl);
            float wcross = std::min(std::min(colorDist(wtl, wtr), colorDist(wtl, wbl)),
                                    std::min(colorDist(wbr, wtr), colorDist(wbr, wbl)));
            if (wcross > 16.0f && ws1 < wcross * 0.55f && ws2 < wcross * 0.55f) {
                total += (wcross - 0.5f * (ws1 + ws2));
            }
        }
    }
    return total;
}

BoardRect refineBoardRect(const FrameBGRA& frame, int x0, int y0, int size, int searchRadius) {
    int bx = x0, by = y0, bsz = size;
    float bestE = -1.0f;

    auto searchStage = [&](int cx, int cy, int csz, int rad, int step) {
        for (int dsz = -rad; dsz <= rad; dsz += step) {
            int sz = csz + dsz;
            if (sz < 160) continue;
            for (int dx = -rad; dx <= rad; dx += step) {
                int tx = cx + dx;
                if (tx < 0 || tx + sz > frame.width) continue;
                for (int dy = -rad; dy <= rad; dy += step) {
                    int ty = cy + dy;
                    if (ty < 0 || ty + sz > frame.height) continue;
                    float e = xCornerGridEnergy(frame, tx, ty, sz);
                    if (e > bestE) {
                        bestE = e;
                        bx = tx;
                        by = ty;
                        bsz = sz;
                    }
                }
            }
        }
    };

    if (searchRadius >= 20) {
        searchStage(x0, y0, size, searchRadius, 4);
        searchStage(bx, by, bsz, 4, 2);
        searchStage(bx, by, bsz, 2, 1);
    } else if (searchRadius > 8) {
        searchStage(x0, y0, size, searchRadius, 2);
        searchStage(bx, by, bsz, 2, 1);
    } else {
        searchStage(x0, y0, size, searchRadius, 1);
    }

    BoardRect out;
    out.x = bx;
    out.y = by;
    out.size = bsz;
    float cb = evaluateCheckerboard(frame, bx, by, bsz);
    out.valid = (cb > 0.0f);
    out.confidence = cb;
    return out;
}

struct XCornerPt {
    int x = 0;
    int y = 0;
    float resp = 0.0f;
};

struct CandidateRect {
    int x = 0;
    int y = 0;
    int size = 0;
    float latticeScore = 0.0f;
};

void findCandidatesAtScale(const FrameBGRA& frame, int ds, int minPlayableSize, std::vector<CandidateRect>& outCandidates) {
    const int dW = frame.width / ds;
    const int dH = frame.height / ds;
    if (dW < 80 || dH < 80) return;

    // Downsample RGB directly (fast strided sampling)
    std::vector<RGBf> smallImg(static_cast<size_t>(dW) * dH);
    for (int y = 0; y < dH; ++y) {
        const uint8_t* row = frame.data.data() + static_cast<size_t>(y * ds) * frame.width * 4;
        for (int x = 0; x < dW; ++x) {
            const uint8_t* p = row + static_cast<size_t>(x * ds) * 4;
            smallImg[static_cast<size_t>(y) * dW + x] = {
                static_cast<float>(p[2]),
                static_cast<float>(p[1]),
                static_cast<float>(p[0])
            };
        }
    }

    const int d = (ds >= 4) ? 2 : 3;
    std::vector<float> respMap(static_cast<size_t>(dW) * dH, 0.0f);

    for (int y = d; y < dH - d; ++y) {
        for (int x = d; x < dW - d; ++x) {
            const RGBf& tl = smallImg[static_cast<size_t>(y - d) * dW + (x - d)];
            const RGBf& tr = smallImg[static_cast<size_t>(y - d) * dW + (x + d)];
            const RGBf& bl = smallImg[static_cast<size_t>(y + d) * dW + (x - d)];
            const RGBf& br = smallImg[static_cast<size_t>(y + d) * dW + (x + d)];

            float s1 = colorDist(tl, br);
            float s2 = colorDist(tr, bl);
            float c1 = colorDist(tl, tr);
            float c2 = colorDist(tl, bl);
            float c3 = colorDist(br, tr);
            float c4 = colorDist(br, bl);
            float cross = std::min(std::min(c1, c2), std::min(c3, c4));

            if (cross > 20.0f && s1 < cross * 0.48f && s2 < cross * 0.48f) {
                float baseResp = cross - 0.5f * (s1 + s2);
                // 1-pixel tie-breaker peaks sharply at the exact corner pixel without flat plateaus
                const RGBf& ctl = smallImg[static_cast<size_t>(y - 1) * dW + (x - 1)];
                const RGBf& ctr = smallImg[static_cast<size_t>(y - 1) * dW + x];
                const RGBf& cbl = smallImg[static_cast<size_t>(y) * dW + (x - 1)];
                const RGBf& cbr = smallImg[static_cast<size_t>(y) * dW + x];
                float cs1 = colorDist(ctl, cbr);
                float cs2 = colorDist(ctr, cbl);
                float ccross = std::min(std::min(colorDist(ctl, ctr), colorDist(ctl, cbl)),
                                        std::min(colorDist(cbr, ctr), colorDist(cbr, cbl)));
                if (ccross > 16.0f && cs1 < ccross * 0.55f && cs2 < ccross * 0.55f) {
                    baseResp += 0.25f * (ccross - 0.5f * (cs1 + cs2));
                }
                respMap[static_cast<size_t>(y) * dW + x] = baseResp;
            }
        }
    }

    // 5x5 Non-Maximum Suppression with greedy plateau suppression
    std::vector<XCornerPt> rawPts;
    rawPts.reserve(1024);
    for (int y = d + 2; y < dH - d - 2; ++y) {
        for (int x = d + 2; x < dW - d - 2; ++x) {
            float v = respMap[static_cast<size_t>(y) * dW + x];
            if (v <= 0.0f) continue;
            bool isMax = true;
            for (int ny = -2; ny <= 2 && isMax; ++ny) {
                for (int nx = -2; nx <= 2; ++nx) {
                    if (nx == 0 && ny == 0) continue;
                    if (respMap[static_cast<size_t>(y + ny) * dW + (x + nx)] > v) {
                        isMax = false;
                        break;
                    }
                }
            }
            if (isMax) {
                rawPts.push_back({x, y, v});
            }
        }
    }

    std::sort(rawPts.begin(), rawPts.end(), [](const XCornerPt& a, const XCornerPt& b) {
        return a.resp > b.resp;
    });

    std::vector<XCornerPt> pts;
    pts.reserve(420);
    for (const auto& rp : rawPts) {
        bool nearExisting = false;
        for (const auto& ep : pts) {
            if (std::abs(ep.x - rp.x) <= 3 && std::abs(ep.y - rp.y) <= 3) {
                nearExisting = true;
                break;
            }
        }
        if (!nearExisting) {
            pts.push_back(rp);
            if (pts.size() >= 420) break;
        }
    }

    const int minS = std::max(8, (minPlayableSize / 8) / ds);
    const int maxS = std::min(dW, dH) / 8;
    if (maxS < minS) return;

    // Build spacing histogram between aligned pairs
    std::vector<float> hist(static_cast<size_t>(maxS + 2), 0.0f);
    for (size_t i = 0; i < pts.size(); ++i) {
        for (size_t j = i + 1; j < pts.size(); ++j) {
            int dx = std::abs(pts[i].x - pts[j].x);
            int dy = std::abs(pts[i].y - pts[j].y);
            if (dy <= 2 && dx >= minS && dx <= maxS) {
                hist[dx] += 1.0f;
                if (dx > minS) hist[dx - 1] += 0.35f;
                if (dx < maxS) hist[dx + 1] += 0.35f;
            }
            if (dx <= 2 && dy >= minS && dy <= maxS) {
                hist[dy] += 1.0f;
                if (dy > minS) hist[dy - 1] += 0.35f;
                if (dy < maxS) hist[dy + 1] += 0.35f;
            }
        }
    }

    // Collect top candidate square sizes S
    std::vector<std::pair<float, int>> sPeaks;
    for (int s = minS; s <= maxS; ++s) {
        if (hist[s] >= 6.0f) {
            sPeaks.push_back({hist[s], s});
        }
    }
    std::sort(sPeaks.begin(), sPeaks.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });
    if (sPeaks.size() > 10) sPeaks.resize(10);

    // For each candidate S, cluster corners into a 7x7 internal corner lattice
    const size_t anchorLimit = std::min<size_t>(pts.size(), 90);
    for (const auto& peak : sPeaks) {
        int S = peak.second;
        for (size_t ai = 0; ai < anchorLimit; ++ai) {
            int ax = pts[ai].x;
            int ay = pts[ai].y;

            // Count hits on an unbounded integer lattice anchored at (ax, ay) with spacing S
            int minKx = 0, maxKx = 0, minKy = 0, maxKy = 0;
            struct GridHit { int kx, ky; float resp; };
            std::vector<GridHit> hits;
            hits.reserve(64);

            int tol = std::max(2, S / 12);
            for (const auto& p : pts) {
                int rx = p.x - ax;
                int ry = p.y - ay;
                int kx = static_cast<int>(std::lround(static_cast<double>(rx) / S));
                int ky = static_cast<int>(std::lround(static_cast<double>(ry) / S));
                if (std::abs(rx - kx * S) <= tol && std::abs(ry - ky * S) <= tol &&
                    std::abs(kx) <= 6 && std::abs(ky) <= 6) {
                    hits.push_back({kx, ky, p.resp});
                    minKx = std::min(minKx, kx);
                    maxKx = std::max(maxKx, kx);
                    minKy = std::min(minKy, ky);
                    maxKy = std::max(maxKy, ky);
                }
            }

            if (hits.size() < 16) continue;

            // Slide a 7x7 window across [minKx..maxKx] x [minKy..maxKy]
            int bestWinHits = 0;
            int bestStartKx = minKx, bestStartKy = minKy;
            int endSkx = std::max(minKx, maxKx - 6);
            int endSky = std::max(minKy, maxKy - 6);
            for (int skx = minKx; skx <= endSkx; ++skx) {
                for (int sky = minKy; sky <= endSky; ++sky) {
                    int cnt = 0;
                    for (const auto& h : hits) {
                        if (h.kx >= skx && h.kx <= skx + 6 && h.ky >= sky && h.ky <= sky + 6) {
                            ++cnt;
                        }
                    }
                    if (cnt > bestWinHits) {
                        bestWinHits = cnt;
                        bestStartKx = skx;
                        bestStartKy = sky;
                    }
                }
            }

            if (bestWinHits >= 16) {
                int xFirst = ax + bestStartKx * S;
                int yFirst = ay + bestStartKy * S;
                int fullX = (xFirst - S) * ds;
                int fullY = (yFirst - S) * ds;
                int fullSize = 8 * S * ds;
                if (fullSize >= minPlayableSize && fullX >= 0 && fullY >= 0 &&
                    fullX + fullSize <= frame.width && fullY + fullSize <= frame.height) {
                    outCandidates.push_back({fullX, fullY, fullSize, static_cast<float>(bestWinHits)});
                }
            }
        }
    }
}

} // namespace

BoardRect BoardDetector::detect(const FrameBGRA& frame) const {
    BoardRect best;
    if (frame.empty() || frame.width < 256 || frame.height < 256) {
        return best;
    }

    const int minPlayableSize = std::max(260, std::min(frame.width, frame.height) / 4);

    auto evaluateCandidates = [&](const std::vector<CandidateRect>& cands, float& outBestScore, CandidateRect& outWinner) -> bool {
        if (cands.empty()) return false;
        std::vector<CandidateRect> sorted = cands;
        std::sort(sorted.begin(), sorted.end(), [](const CandidateRect& a, const CandidateRect& b) {
            return a.latticeScore > b.latticeScore;
        });

        std::vector<CandidateRect> unique;
        for (const auto& c : sorted) {
            bool dup = false;
            for (const auto& u : unique) {
                if (std::abs(c.x - u.x) <= 16 && std::abs(c.y - u.y) <= 16 && std::abs(c.size - u.size) <= 16) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                unique.push_back(c);
                if (unique.size() >= 24) break;
            }
        }

        bool foundAny = false;
        for (size_t idx = 0; idx < unique.size(); ++idx) {
            const auto& c = unique[idx];
            if (c.size < minPlayableSize) continue;
            int sq = c.size / 8;
            const int shifts[5][2] = {{0, 0}, {0, -sq}, {0, sq}, {-sq, 0}, {sq, 0}};
            int maxShifts = (idx < 8) ? 5 : 1;
            for (int s = 0; s < maxShifts; ++s) {
                int tx = c.x + shifts[s][0];
                int ty = c.y + shifts[s][1];
                float sc = evaluateCheckerboard(frame, tx, ty, c.size);
                if (sc <= 0.0f && s == 0) {
                    BoardRect nudged = refineBoardRect(frame, tx, ty, c.size, 6);
                    if (nudged.valid && nudged.confidence > outBestScore) {
                        outBestScore = nudged.confidence;
                        outWinner = {nudged.x, nudged.y, nudged.size, c.latticeScore};
                        foundAny = true;
                    }
                } else if (sc > outBestScore) {
                    outBestScore = sc;
                    outWinner = {tx, ty, c.size, c.latticeScore};
                    foundAny = true;
                }
            }
        }
        return foundAny;
    };

    float bestScore = 0.0f;
    CandidateRect winner{};
    bool found = false;

    if (frame.width >= 1600) {
        std::vector<CandidateRect> cands4;
        cands4.reserve(128);
        findCandidatesAtScale(frame, 4, minPlayableSize, cands4);
        found = evaluateCandidates(cands4, bestScore, winner);
    }
    if (!found) {
        std::vector<CandidateRect> cands2;
        cands2.reserve(128);
        findCandidatesAtScale(frame, 2, minPlayableSize, cands2);
        found = evaluateCandidates(cands2, bestScore, winner);
    }

    if (!found) {
        return best;
    }

    BoardRect refined = refineBoardRect(frame, winner.x, winner.y, winner.size, 6);
    if (refined.valid) {
        return refined;
    }

    best.x = winner.x;
    best.y = winner.y;
    best.size = winner.size;
    best.valid = true;
    best.confidence = bestScore;
    return best;
}

BoardRect BoardDetector::snapToGrid(const FrameBGRA& frame, const BoardRect& roughRect) const {
    if (!roughRect.valid || frame.empty() || roughRect.size < 160) {
        return roughRect;
    }

    BoardRect snapped = refineBoardRect(frame, roughRect.x, roughRect.y, roughRect.size, 32);
    if (snapped.valid) {
        return snapped;
    }
    return roughRect;
}

bool BoardDetector::isBoardPresent(const FrameBGRA& frame, const BoardRect& rect) {
    if (!rect.valid || frame.empty() || rect.size < 160 ||
        rect.x < 0 || rect.y < 0 || rect.x + rect.size > frame.width || rect.y + rect.size > frame.height) {
        return false;
    }

    float sq = static_cast<float>(rect.size) / 8.0f;
    int o1 = std::max(2, static_cast<int>(sq * 0.10f));
    int o2 = std::max(o1 + 1, static_cast<int>(sq * 0.90f));

    std::vector<RGBf> groupA;
    std::vector<RGBf> groupB;
    groupA.reserve(32);
    groupB.reserve(32);
    std::array<RGBf, 64> sqColors{};

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            float sx = rect.x + c * sq;
            float sy = rect.y + r * sq;
            RGBf c0 = samplePixelRGB(frame, static_cast<int>(sx) + o1, static_cast<int>(sy) + o1);
            RGBf c1 = samplePixelRGB(frame, static_cast<int>(sx) + o2, static_cast<int>(sy) + o1);
            RGBf c2 = samplePixelRGB(frame, static_cast<int>(sx) + o1, static_cast<int>(sy) + o2);
            RGBf c3 = samplePixelRGB(frame, static_cast<int>(sx) + o2, static_cast<int>(sy) + o2);
            RGBf avg{
                (c0.r + c1.r + c2.r + c3.r) * 0.25f,
                (c0.g + c1.g + c2.g + c3.g) * 0.25f,
                (c0.b + c1.b + c2.b + c3.b) * 0.25f
            };
            sqColors[r * 8 + c] = avg;
            if (((r + c) & 1) == 0) {
                groupA.push_back(avg);
            } else {
                groupB.push_back(avg);
            }
        }
    }

    RGBf medA = medianColor(groupA);
    RGBf medB = medianColor(groupB);
    float contrast = colorDist(medA, medB);
    if (contrast < 15.0f) {
        return false;
    }

    int inliers = 0;
    float maxErr = std::max(42.0f, contrast * 0.55f);
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const RGBf& col = sqColors[r * 8 + c];
            const RGBf& expected = (((r + c) & 1) == 0) ? medA : medB;
            const RGBf& opposite = (((r + c) & 1) == 0) ? medB : medA;
            float dExp = colorDist(col, expected);
            float dOpp = colorDist(col, opposite);
            if (dExp < dOpp && dExp < maxErr) {
                ++inliers;
            }
        }
    }
    return inliers >= 26;
}
