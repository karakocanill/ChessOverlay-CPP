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

float evaluateCheckerboard(const FrameBGRA& frame, int x0, int y0, int size, bool* outHasOutside = nullptr) {
    if (outHasOutside) *outHasOutside = false;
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
        if (outHasOutside) *outHasOutside = true;
    }

    float avgErr = inlierErr / std::max(1, inliers);
    float score = (static_cast<float>(inliers) * 20.0f) + std::min(contrast, 180.0f) +
                  std::min(size, 1400) * 0.12f - avgErr * 4.0f - outsidePenalty;
    return std::max(0.0f, score);
}

// Estimates the two alternating square colors from flat interior samples inside the rough board.
bool estimateBoardColors(const FrameBGRA& frame, int rx, int ry, int rsize, RGBf& outColA, RGBf& outColB) {
    if (frame.empty() || frame.width < 16 || frame.height < 16 || rsize < 80) return false;
    const int inset = std::max(4, rsize / 10);
    const int x0 = std::clamp(rx + inset, 2, frame.width - 3);
    const int y0 = std::clamp(ry + inset, 2, frame.height - 3);
    const int x1 = std::clamp(rx + rsize - inset, 2, frame.width - 3);
    const int y1 = std::clamp(ry + rsize - inset, 2, frame.height - 3);
    if (x1 - x0 < 32 || y1 - y0 < 32) return false;

    struct Cluster {
        double r = 0.0, g = 0.0, b = 0.0;
        int count = 0;
        RGBf mean() const {
            const double inv = 1.0 / std::max(1, count);
            return {static_cast<float>(r * inv), static_cast<float>(g * inv), static_cast<float>(b * inv)};
        }
    };
    std::vector<Cluster> clusters;
    clusters.reserve(32);

    const int w = frame.width;
    const uint8_t* data = frame.data.data();
    auto pxAt = [&](int x, int y) -> RGBf {
        const size_t idx = (static_cast<size_t>(y) * w + x) * 4;
        return {static_cast<float>(data[idx + 2]), static_cast<float>(data[idx + 1]), static_cast<float>(data[idx + 0])};
    };

    auto addSample = [&](const RGBf& c) {
        int bestIdx = -1;
        float bestD = 12.0f;
        for (size_t i = 0; i < clusters.size(); ++i) {
            const float d = colorDist(c, clusters[i].mean());
            if (d < bestD) {
                bestD = d;
                bestIdx = static_cast<int>(i);
            }
        }
        if (bestIdx >= 0) {
            clusters[bestIdx].r += c.r;
            clusters[bestIdx].g += c.g;
            clusters[bestIdx].b += c.b;
            ++clusters[bestIdx].count;
        } else if (clusters.size() < 32) {
            clusters.push_back({c.r, c.g, c.b, 1});
        }
    };

    constexpr int kGrid = 22;
    int flatCount = 0;
    for (int gy = 0; gy < kGrid; ++gy) {
        const int y = y0 + (gy * (y1 - y0)) / (kGrid - 1);
        for (int gx = 0; gx < kGrid; ++gx) {
            const int x = x0 + (gx * (x1 - x0)) / (kGrid - 1);
            const RGBf c = pxAt(x, y);
            if (colorDist(c, pxAt(x + 2, y)) < 12.0f && colorDist(c, pxAt(x, y + 2)) < 12.0f) {
                addSample(c);
                ++flatCount;
            }
        }
    }

    if (flatCount >= 40 && clusters.size() >= 2) {
        std::sort(clusters.begin(), clusters.end(), [](const Cluster& a, const Cluster& b) {
            return a.count > b.count;
        });
        outColA = clusters[0].mean();
        const int minSecond = std::max(10, clusters[0].count / 5);
        for (size_t i = 1; i < clusters.size(); ++i) {
            if (clusters[i].count < minSecond) break;
            const RGBf cand = clusters[i].mean();
            if (colorDist(outColA, cand) >= 15.0f) {
                outColB = cand;
                return true;
            }
        }
    }

    // Fallback for heavily textured boards: take per-parity medians from rough square corners
    std::vector<RGBf> groupA, groupB;
    groupA.reserve(32);
    groupB.reserve(32);
    const float sq = static_cast<float>(rsize) / 8.0f;
    const int o1 = std::max(2, static_cast<int>(sq * 0.12f));
    const int o2 = std::max(o1 + 1, static_cast<int>(sq * 0.88f));
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            const int sx = rx + static_cast<int>(c * sq);
            const int sy = ry + static_cast<int>(r * sq);
            const RGBf c0 = samplePixelRGB(frame, sx + o1, sy + o1);
            const RGBf c1 = samplePixelRGB(frame, sx + o2, sy + o1);
            const RGBf c2 = samplePixelRGB(frame, sx + o1, sy + o2);
            const RGBf c3 = samplePixelRGB(frame, sx + o2, sy + o2);
            const RGBf avg{
                (c0.r + c1.r + c2.r + c3.r) * 0.25f,
                (c0.g + c1.g + c2.g + c3.g) * 0.25f,
                (c0.b + c1.b + c2.b + c3.b) * 0.25f
            };
            if (((r + c) & 1) == 0) groupA.push_back(avg);
            else groupB.push_back(avg);
        }
    }
    outColA = medianColor(groupA);
    outColB = medianColor(groupB);
    return colorDist(outColA, outColB) >= 15.0f;
}

struct Peak1D {
    double pos = 0.0;
    float strength = 0.0f;
};

std::vector<Peak1D> extractPeaks1D(const std::vector<float>& prof, int baseCoord, double approxSq) {
    std::vector<Peak1D> out;
    const int n = static_cast<int>(prof.size());
    if (n < 16) return out;

    float maxVal = 0.0f;
    for (float v : prof) {
        if (v > maxVal) maxVal = v;
    }
    if (maxVal < 24.0f) return out;

    const float minPeak = std::max(16.0f, maxVal * 0.18f);
    std::vector<int> cands;
    cands.reserve(64);
    for (int i = 1; i < n - 1; ++i) {
        const float v = prof[i];
        if (v >= minPeak && v >= prof[i - 1] && v >= prof[i + 1]) {
            cands.push_back(i);
        }
    }
    std::sort(cands.begin(), cands.end(), [&](int a, int b) {
        return prof[a] > prof[b];
    });

    const int minSep = std::max(8, static_cast<int>(approxSq * 0.45));
    std::vector<int> kept;
    kept.reserve(16);
    for (int idx : cands) {
        bool near = false;
        for (int k : kept) {
            if (std::abs(idx - k) < minSep) {
                near = true;
                break;
            }
        }
        if (!near) {
            kept.push_back(idx);
            if (kept.size() >= 16) break;
        }
    }

    for (int idx : kept) {
        const float thresh = prof[idx] * 0.20f;
        double wSum = 0.0;
        double xSum = 0.0;
        for (int d = -2; d <= 2; ++d) {
            const int j = idx + d;
            if (j >= 0 && j < n && prof[j] >= thresh) {
                wSum += prof[j];
                xSum += static_cast<double>(baseCoord + j) * prof[j];
            }
        }
        const double pos = (wSum > 0.0) ? (xSum / wSum) : static_cast<double>(baseCoord + idx);
        out.push_back({pos, prof[idx]});
    }

    std::sort(out.begin(), out.end(), [](const Peak1D& a, const Peak1D& b) {
        return a.pos < b.pos;
    });
    return out;
}

bool estimateSquareSize(const std::vector<Peak1D>& px, const std::vector<Peak1D>& py,
                        double approxSq, double minSq, double maxSq, double& outSq) {
    std::vector<double> votes;
    votes.reserve(32);

    auto collect = [&](const std::vector<Peak1D>& pts) {
        for (size_t i = 0; i < pts.size(); ++i) {
            for (size_t j = i + 1; j < pts.size() && j <= i + 2; ++j) {
                const double diff = pts[j].pos - pts[i].pos;
                if (diff >= minSq && diff <= maxSq) {
                    votes.push_back(diff);
                    break;
                }
                if (j == i + 1 && diff >= 2.0 * minSq && diff <= 2.0 * maxSq) {
                    votes.push_back(diff * 0.5);
                    break;
                }
            }
        }
    };
    collect(px);
    collect(py);
    if (votes.size() < 4) return false;

    int bestCount = 0;
    double bestApproxDiff = 1e9;
    std::vector<double> bestCluster;
    for (double v : votes) {
        std::vector<double> cl;
        for (double u : votes) {
            if (std::abs(u - v) <= 1.6) cl.push_back(u);
        }
        const int cnt = static_cast<int>(cl.size());
        const double dApprox = std::abs(v - approxSq);
        if (cnt > bestCount || (cnt == bestCount && dApprox < bestApproxDiff)) {
            bestCount = cnt;
            bestApproxDiff = dApprox;
            bestCluster = std::move(cl);
        }
    }
    if (bestCount < 4) return false;

    std::sort(bestCluster.begin(), bestCluster.end());
    outSq = bestCluster[bestCluster.size() / 2];
    return outSq >= minSq && outSq <= maxSq;
}

struct MatchedLine {
    int idx = 0; // 1..7
    double pos = 0.0;
    float strength = 0.0f;
};

std::vector<MatchedLine> assignAxisLines(const std::vector<Peak1D>& peaks, double sq,
                                         double roughOrigin, double maxOriginShift, double lineTol) {
    std::vector<MatchedLine> bestLines;
    int bestHits = 0;
    double bestScore = -1e18;

    for (const auto& anchor : peaks) {
        for (int aIdx = 1; aIdx <= 7; ++aIdx) {
            const double candOrigin = anchor.pos - aIdx * sq;
            if (std::abs(candOrigin - roughOrigin) > maxOriginShift) continue;

            std::vector<MatchedLine> cur;
            cur.reserve(7);
            double strengthSum = 0.0;
            double errSum = 0.0;
            for (int idx = 1; idx <= 7; ++idx) {
                const double expected = candOrigin + idx * sq;
                int bestP = -1;
                double bestD = lineTol;
                for (size_t pi = 0; pi < peaks.size(); ++pi) {
                    const double d = std::abs(peaks[pi].pos - expected);
                    if (d <= bestD) {
                        bestD = d;
                        bestP = static_cast<int>(pi);
                    }
                }
                if (bestP >= 0) {
                    cur.push_back({idx, peaks[bestP].pos, peaks[bestP].strength});
                    strengthSum += peaks[bestP].strength;
                    errSum += bestD;
                }
            }

            const int hits = static_cast<int>(cur.size());
            const double score = strengthSum - 2.0 * errSum - 0.5 * std::abs(candOrigin - roughOrigin);
            if (hits > bestHits || (hits == bestHits && score > bestScore)) {
                bestHits = hits;
                bestScore = score;
                bestLines = std::move(cur);
            }
        }
    }
    return bestLines;
}

bool solveJointOLS(const std::vector<MatchedLine>& xs, const std::vector<MatchedLine>& ys,
                   double& outX0, double& outY0, double& outSq,
                   double& outSx, double& outSy, double& outRms, double& outMaxRes) {
    if (xs.size() < 4 || ys.size() < 4) return false;
    double meanIx = 0.0, meanX = 0.0;
    for (const auto& l : xs) {
        meanIx += l.idx;
        meanX += l.pos;
    }
    meanIx /= static_cast<double>(xs.size());
    meanX /= static_cast<double>(xs.size());

    double meanIy = 0.0, meanY = 0.0;
    for (const auto& l : ys) {
        meanIy += l.idx;
        meanY += l.pos;
    }
    meanIy /= static_cast<double>(ys.size());
    meanY /= static_cast<double>(ys.size());

    double numX = 0.0, denX = 0.0;
    for (const auto& l : xs) {
        const double di = l.idx - meanIx;
        numX += di * (l.pos - meanX);
        denX += di * di;
    }
    double numY = 0.0, denY = 0.0;
    for (const auto& l : ys) {
        const double di = l.idx - meanIy;
        numY += di * (l.pos - meanY);
        denY += di * di;
    }
    if (denX < 2.0 || denY < 2.0) return false;

    outSx = numX / denX;
    outSy = numY / denY;
    outSq = (numX + numY) / (denX + denY);
    outX0 = meanX - outSq * meanIx;
    outY0 = meanY - outSq * meanIy;

    double sqErr = 0.0;
    double maxRes = 0.0;
    for (const auto& l : xs) {
        const double e = std::abs(outX0 + l.idx * outSq - l.pos);
        sqErr += e * e;
        maxRes = std::max(maxRes, e);
    }
    for (const auto& l : ys) {
        const double e = std::abs(outY0 + l.idx * outSq - l.pos);
        sqErr += e * e;
        maxRes = std::max(maxRes, e);
    }
    outRms = std::sqrt(sqErr / static_cast<double>(xs.size() + ys.size()));
    outMaxRes = maxRes;
    return true;
}

// Fits the exact 8x8 grid from full-resolution light/dark transitions on both axes using joint least squares.
BoardRect fitBoardGrid(const FrameBGRA& frame, int rx, int ry, int rsize,
                       int maxShiftPx, int maxSizeDeltaPx, bool forRealign) {
    BoardRect out;
    if (frame.empty() || frame.width < 160 || frame.height < 160 || rsize < 160) return out;
    if (rx + rsize <= 0 || ry + rsize <= 0 || rx >= frame.width || ry >= frame.height) return out;

    RGBf colA, colB;
    if (!estimateBoardColors(frame, rx, ry, rsize, colA, colB)) return out;

    const float contrast = colorDist(colA, colB);
    if (contrast < 15.0f) return out;
    const float tol = std::clamp(contrast * 0.32f, 8.0f, 30.0f);
    const int tolSq = static_cast<int>(tol * tol);
    const int aR = static_cast<int>(std::lround(colA.r));
    const int aG = static_cast<int>(std::lround(colA.g));
    const int aB = static_cast<int>(std::lround(colA.b));
    const int bR = static_cast<int>(std::lround(colB.r));
    const int bG = static_cast<int>(std::lround(colB.g));
    const int bB = static_cast<int>(std::lround(colB.b));

    auto classifyPtr = [&](const uint8_t* p) -> uint8_t {
        const int r = p[2], g = p[1], b = p[0];
        const int dRa = r - aR, dGa = g - aG, dBa = b - aB;
        const int dA = dRa * dRa + dGa * dGa + dBa * dBa;
        const int dRb = r - bR, dGb = g - bG, dBb = b - bB;
        const int dB = dRb * dRb + dGb * dGb + dBb * dBb;
        if (dA <= tolSq && dA < dB) return 1;
        if (dB <= tolSq && dB < dA) return 2;
        return 0;
    };

    const int xMin = std::clamp(rx - maxShiftPx, 2, frame.width - 2);
    const int xMax = std::clamp(rx + rsize + maxShiftPx, 2, frame.width - 2);
    const int yMin = std::clamp(ry - maxShiftPx, 2, frame.height - 2);
    const int yMax = std::clamp(ry + rsize + maxShiftPx, 2, frame.height - 2);
    if (xMax - xMin < 80 || yMax - yMin < 80) return out;

    const int xLen = xMax - xMin + 1;
    const int yLen = yMax - yMin + 1;

    constexpr int kAxisSamples = 128;
    const int yInset = std::max(4, rsize / 12);
    const int yS0 = std::clamp(ry + yInset, 0, frame.height - 1);
    const int yS1 = std::clamp(ry + rsize - yInset, 0, frame.height - 1);
    const int xInset = std::max(4, rsize / 12);
    const int xS0 = std::clamp(rx + xInset, 0, frame.width - 1);
    const int xS1 = std::clamp(rx + rsize - xInset, 0, frame.width - 1);
    if (yS1 - yS0 < 32 || xS1 - xS0 < 32) return out;

    // 1-D vertical-line profile: count rows where colA and colB swap across each column x
    std::vector<int> abX(static_cast<size_t>(xLen), 0);
    std::vector<int> baX(static_cast<size_t>(xLen), 0);
    std::vector<uint8_t> rowCls(static_cast<size_t>(xLen + 3), 0);
    const uint8_t* img = frame.data.data();
    const size_t stride = static_cast<size_t>(frame.width) * 4;

    for (int s = 0; s < kAxisSamples; ++s) {
        const int y = yS0 + (s * (yS1 - yS0)) / (kAxisSamples - 1);
        const uint8_t* row = img + static_cast<size_t>(y) * stride + static_cast<size_t>(xMin - 2) * 4;
        for (int k = 0; k < xLen + 3; ++k) {
            rowCls[k] = classifyPtr(row + static_cast<size_t>(k) * 4);
        }
        for (int i = 0; i < xLen; ++i) {
            const uint8_t cL = rowCls[i + 1];
            const uint8_t cR = rowCls[i + 2];
            if (cL == 1 && cR == 2) abX[i] += 2;
            else if (cL == 2 && cR == 1) baX[i] += 2;

            const uint8_t wL = rowCls[i];
            const uint8_t wR = rowCls[i + 3];
            if (wL == 1 && wR == 2) abX[i] += 1;
            else if (wL == 2 && wR == 1) baX[i] += 1;
        }
    }

    std::vector<float> profX(static_cast<size_t>(xLen), 0.0f);
    for (int i = 0; i < xLen; ++i) {
        profX[i] = static_cast<float>(2 * std::min(abX[i], baX[i]));
    }

    // 1-D horizontal-line profile: scan forward row-by-row with a 4-row ring buffer for cache locality
    std::array<int, kAxisSamples> sampleXs{};
    for (int s = 0; s < kAxisSamples; ++s) {
        sampleXs[s] = xS0 + (s * (xS1 - xS0)) / (kAxisSamples - 1);
    }
    std::vector<float> profY(static_cast<size_t>(yLen), 0.0f);
    std::array<std::array<uint8_t, kAxisSamples>, 4> ring{};

    for (int k = 0; k < yLen + 3; ++k) {
        const int y = yMin - 2 + k;
        const uint8_t* row = img + static_cast<size_t>(y) * stride;
        auto& dst = ring[k & 3];
        for (int s = 0; s < kAxisSamples; ++s) {
            dst[s] = classifyPtr(row + static_cast<size_t>(sampleXs[s]) * 4);
        }
        if (k >= 3) {
            const auto& r0 = ring[(k - 3) & 3];
            const auto& r1 = ring[(k - 2) & 3];
            const auto& r2 = ring[(k - 1) & 3];
            const auto& r3 = ring[k & 3];
            int ab = 0, ba = 0;
            for (int s = 0; s < kAxisSamples; ++s) {
                if (r1[s] == 1 && r2[s] == 2) ab += 2;
                else if (r1[s] == 2 && r2[s] == 1) ba += 2;
                if (r0[s] == 1 && r3[s] == 2) ab += 1;
                else if (r0[s] == 2 && r3[s] == 1) ba += 1;
            }
            profY[k - 3] = static_cast<float>(2 * std::min(ab, ba));
        }
    }

    const double approxSq = static_cast<double>(rsize) / 8.0;
    const auto peaksX = extractPeaks1D(profX, xMin, approxSq);
    const auto peaksY = extractPeaks1D(profY, yMin, approxSq);
    if (peaksX.size() < 5 || peaksY.size() < 5) return out;

    const double minSq = std::max(20.0, static_cast<double>(rsize - maxSizeDeltaPx) / 8.0);
    const double maxSq = static_cast<double>(rsize + maxSizeDeltaPx) / 8.0;
    double sq0 = approxSq;
    if (!estimateSquareSize(peaksX, peaksY, approxSq, minSq, maxSq, sq0)) return out;

    const double lineTol = std::clamp(sq0 * 0.045, 2.5, 4.5);
    auto linesX = assignAxisLines(peaksX, sq0, static_cast<double>(rx), static_cast<double>(maxShiftPx), lineTol);
    auto linesY = assignAxisLines(peaksY, sq0, static_cast<double>(ry), static_cast<double>(maxShiftPx), lineTol);
    if (linesX.size() < 5 || linesY.size() < 5) return out;

    double x0 = 0.0, y0 = 0.0, sq = 0.0, sx = 0.0, sy = 0.0, rms = 0.0, maxRes = 0.0;
    if (!solveJointOLS(linesX, linesY, x0, y0, sq, sx, sy, rms, maxRes)) return out;

    // Tight second pass to drop any marginal line and re-solve
    auto rematch = [](const std::vector<Peak1D>& peaks, double origin, double step, double tolPx) {
        std::vector<MatchedLine> matched;
        matched.reserve(7);
        for (int idx = 1; idx <= 7; ++idx) {
            const double expected = origin + idx * step;
            int bestP = -1;
            double bestD = tolPx;
            for (size_t pi = 0; pi < peaks.size(); ++pi) {
                const double d = std::abs(peaks[pi].pos - expected);
                if (d <= bestD) {
                    bestD = d;
                    bestP = static_cast<int>(pi);
                }
            }
            if (bestP >= 0) matched.push_back({idx, peaks[bestP].pos, peaks[bestP].strength});
        }
        return matched;
    };
    linesX = rematch(peaksX, x0, sq, 2.5);
    linesY = rematch(peaksY, y0, sq, 2.5);
    if (linesX.size() < 5 || linesY.size() < 5) return out;
    if (!solveJointOLS(linesX, linesY, x0, y0, sq, sx, sy, rms, maxRes)) return out;

    const int totalLines = static_cast<int>(linesX.size() + linesY.size());
    const int minTotal = forRealign ? 11 : 10;
    const double maxRms = forRealign ? 1.2 : 1.5;
    const double maxPeakRes = forRealign ? 2.2 : 2.5;
    const double maxAxisDiff = forRealign ? 1.5 : 2.0;
    if (totalLines < minTotal || rms > maxRms || maxRes > maxPeakRes || std::abs(sx - sy) > maxAxisDiff) {
        return out;
    }

    const double fittedSize = 8.0 * sq;
    if (fittedSize < 160.0) return out;

    int fx = 0, fy = 0, fsz = 0;
    if (forRealign) {
        // Hysteresis prevents 1-px back-and-forth flicker when an edge lies near .5 px
        auto snapHyst = [](int cur, double fitted) -> int {
            return (std::abs(fitted - static_cast<double>(cur)) >= 0.70)
                ? static_cast<int>(std::lround(fitted))
                : cur;
        };
        fx = snapHyst(rx, x0);
        fy = snapHyst(ry, y0);
        fsz = snapHyst(rsize, fittedSize);
    } else {
        fx = static_cast<int>(std::lround(x0));
        fy = static_cast<int>(std::lround(y0));
        fsz = static_cast<int>(std::lround(fittedSize));
    }

    if (fsz < 160 || fx < 0 || fy < 0 || fx + fsz > frame.width || fy + fsz > frame.height) {
        return out;
    }

    bool hasOutside = false;
    const float cb = evaluateCheckerboard(frame, fx, fy, fsz, &hasOutside);
    if (cb <= 0.0f || hasOutside) {
        return out;
    }

    out.x = fx;
    out.y = fy;
    out.size = fsz;
    out.valid = true;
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
    const int maxS = (std::min(dW, dH) + 7) / 8;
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

            int tol = std::max(3, S / 10);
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
                const int edgeTol = 4 * ds;
                if (fullSize >= minPlayableSize &&
                    fullX >= -edgeTol && fullY >= -edgeTol &&
                    fullX + fullSize <= frame.width + edgeTol &&
                    fullY + fullSize <= frame.height + edgeTol) {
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
                if (sc <= 0.0f && s == 0 && idx < 4) {
                    const double rSq = static_cast<double>(c.size) / 8.0;
                    const int maxShift = std::min(std::max(36, c.size / 14), static_cast<int>(rSq * 0.58));
                    const int maxSizeDelta = std::max(40, c.size / 10);
                    BoardRect nudged = fitBoardGrid(frame, tx, ty, c.size, maxShift, maxSizeDelta, false);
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

    float fallbackScore = 0.0f;
    CandidateRect fallbackWinner{};
    bool hasFallback = false;

    auto tryScale = [&](int ds, BoardRect& outFitted) -> bool {
        std::vector<CandidateRect> cands;
        cands.reserve(128);
        findCandidatesAtScale(frame, ds, minPlayableSize, cands);
        float sc = 0.0f;
        CandidateRect win{};
        if (!evaluateCandidates(cands, sc, win)) return false;

        if (sc > fallbackScore) {
            fallbackScore = sc;
            fallbackWinner = win;
            hasFallback = true;
        }
        const double rSq = static_cast<double>(win.size) / 8.0;
        const int maxShift = std::min(std::max(36, win.size / 14), static_cast<int>(rSq * 0.58));
        const int maxSizeDelta = std::max(40, win.size / 10);
        BoardRect fitted = fitBoardGrid(frame, win.x, win.y, win.size, maxShift, maxSizeDelta, false);
        if (fitted.valid) {
            outFitted = fitted;
            return true;
        }
        return false;
    };

    BoardRect refined;
    if (frame.width >= 1600 && tryScale(4, refined)) {
        return refined;
    }
    if (tryScale(2, refined)) {
        return refined;
    }

    if (!hasFallback) {
        return best;
    }

    best.x = fallbackWinner.x;
    best.y = fallbackWinner.y;
    best.size = fallbackWinner.size;
    best.valid = true;
    best.confidence = fallbackScore;
    return best;
}

BoardRect BoardDetector::snapToGrid(const FrameBGRA& frame, const BoardRect& roughRect) const {
    if (!roughRect.valid || frame.empty() || roughRect.size < 160) {
        return roughRect;
    }

    const double rSq = static_cast<double>(roughRect.size) / 8.0;
    const int maxShift = std::min(std::max(40, roughRect.size / 10), static_cast<int>(rSq * 0.65));
    const int maxSizeDelta = std::max(48, roughRect.size / 8);
    BoardRect snapped = fitBoardGrid(frame, roughRect.x, roughRect.y, roughRect.size, maxShift, maxSizeDelta, false);
    if (snapped.valid) {
        return snapped;
    }
    return roughRect;
}

bool BoardDetector::realign(const FrameBGRA& frame, BoardRect& rect) const {
    if (!rect.valid || frame.empty() || rect.size < 160) {
        return false;
    }

    const double rSq = static_cast<double>(rect.size) / 8.0;
    const int maxShift = std::min(std::max(28, rect.size / 16), static_cast<int>(rSq * 0.45));
    const int maxSizeDelta = std::max(32, rect.size / 10);
    BoardRect fitted = fitBoardGrid(frame, rect.x, rect.y, rect.size, maxShift, maxSizeDelta, true);
    if (!fitted.valid) {
        return false;
    }
    if (fitted.x == rect.x && fitted.y == rect.y && fitted.size == rect.size) {
        return false;
    }
    rect = fitted;
    return true;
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
