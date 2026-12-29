#include "vision/piece_recognizer.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <queue>

namespace fs = std::filesystem;

namespace {

// Index mapping: 0..5 = P,N,B,R,Q,K; 6..11 = p,n,b,r,q,k
constexpr char kPieceChars[12] = {'P', 'N', 'B', 'R', 'Q', 'K', 'p', 'n', 'b', 'r', 'q', 'k'};

int pieceToIndex(char p) {
    for (int i = 0; i < 12; ++i) {
        if (kPieceChars[i] == p) return i;
    }
    return -1;
}

char filenameToPiece(const std::string& stem) {
    if (stem.size() != 2) return 0;
    char col = static_cast<char>(std::tolower(static_cast<unsigned char>(stem[0])));
    char typ = static_cast<char>(std::toupper(static_cast<unsigned char>(stem[1])));
    if (typ != 'P' && typ != 'N' && typ != 'B' && typ != 'R' && typ != 'Q' && typ != 'K') return 0;
    if (col == 'w') return typ;
    if (col == 'b') return static_cast<char>(std::tolower(static_cast<unsigned char>(typ)));
    return 0;
}

struct RGBf {
    float r = 0, g = 0, b = 0;
};

inline RGBf sampleBilinearRGB(const FrameBGRA& frame, float fx, float fy) {
    fx = std::clamp(fx, 0.0f, static_cast<float>(frame.width - 1));
    fy = std::clamp(fy, 0.0f, static_cast<float>(frame.height - 1));
    int x0 = static_cast<int>(fx);
    int y0 = static_cast<int>(fy);
    int x1 = std::min(x0 + 1, frame.width - 1);
    int y1 = std::min(y0 + 1, frame.height - 1);
    float tx = fx - x0;
    float ty = fy - y0;

    auto at = [&](int x, int y) -> RGBf {
        size_t idx = (static_cast<size_t>(y) * frame.width + x) * 4;
        return {
            static_cast<float>(frame.data[idx + 2]),
            static_cast<float>(frame.data[idx + 1]),
            static_cast<float>(frame.data[idx + 0])
        };
    };

    RGBf p00 = at(x0, y0), p10 = at(x1, y0), p01 = at(x0, y1), p11 = at(x1, y1);
    float w00 = (1 - tx) * (1 - ty);
    float w10 = tx * (1 - ty);
    float w01 = (1 - tx) * ty;
    float w11 = tx * ty;
    return {
        p00.r * w00 + p10.r * w10 + p01.r * w01 + p11.r * w11,
        p00.g * w00 + p10.g * w10 + p01.g * w01 + p11.g * w11,
        p00.b * w00 + p10.b * w10 + p01.b * w01 + p11.b * w11
    };
}

inline float rgbLum(const RGBf& c) {
    return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
}

inline float rgbDist(const RGBf& a, const RGBf& b) {
    float dr = a.r - b.r;
    float dg = a.g - b.g;
    float db = a.b - b.b;
    return std::sqrt(dr * dr + dg * dg + db * db);
}

void normalizeZeroMeanUnitNorm(std::array<float, PieceRecognizer::kPatchPixels>& arr) {
    double sum = 0.0;
    for (float v : arr) sum += v;
    double mean = sum / arr.size();
    double sqSum = 0.0;
    for (float& v : arr) {
        v = static_cast<float>(v - mean);
        sqSum += static_cast<double>(v) * v;
    }
    double norm = std::sqrt(sqSum);
    if (norm > 1e-5) {
        float inv = static_cast<float>(1.0 / norm);
        for (float& v : arr) v *= inv;
    }
}

float dotProduct(const std::array<float, PieceRecognizer::kPatchPixels>& a,
                 const std::array<float, PieceRecognizer::kPatchPixels>& b) {
    double s = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        s += static_cast<double>(a[i]) * b[i];
    }
    return static_cast<float>(s);
}

} // namespace

bool PieceRecognizer::loadPieceBank(const std::string& piecesDir) {
    bankPrototypes_.clear();
    std::error_code ec;
    if (!fs::exists(piecesDir, ec) || !fs::is_directory(piecesDir, ec)) {
        return false;
    }

    for (const auto& entry : fs::recursive_directory_iterator(piecesDir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".png") continue;

        char piece = filenameToPiece(entry.path().stem().string());
        if (piece == 0) continue;

        int w = 0, h = 0, ch = 0;
        unsigned char* rgba = stbi_load(entry.path().string().c_str(), &w, &h, &ch, 4);
        if (!rgba || w <= 0 || h <= 0) {
            if (rgba) stbi_image_free(rgba);
            continue;
        }

        Prototype proto;
        proto.piece = piece;
        std::vector<float> fgLums;
        fgLums.reserve(kPatchPixels);
        std::array<float, kPatchPixels> rawLum{};
        std::array<float, kPatchPixels> rawSil{};

        for (int py = 0; py < kPatchSize; ++py) {
            float fy = h * (0.12f + 0.76f * (py + 0.5f) / kPatchSize);
            int y0 = std::clamp(static_cast<int>(fy), 0, h - 1);
            int y1 = std::min(y0 + 1, h - 1);
            float ty = fy - y0;
            for (int px = 0; px < kPatchSize; ++px) {
                float fx = w * (0.12f + 0.76f * (px + 0.5f) / kPatchSize);
                int x0 = std::clamp(static_cast<int>(fx), 0, w - 1);
                int x1 = std::min(x0 + 1, w - 1);
                float tx = fx - x0;

                auto pxAt = [&](int x, int y, int c) -> float {
                    return static_cast<float>(rgba[(static_cast<size_t>(y) * w + x) * 4 + c]);
                };
                auto interp = [&](int c) -> float {
                    float a00 = pxAt(x0, y0, c), a10 = pxAt(x1, y0, c);
                    float a01 = pxAt(x0, y1, c), a11 = pxAt(x1, y1, c);
                    return a00 * (1 - tx) * (1 - ty) + a10 * tx * (1 - ty) +
                           a01 * (1 - tx) * ty + a11 * tx * ty;
                };

                float r = interp(0), g = interp(1), b = interp(2), a = interp(3);
                float sil = std::clamp(a / 255.0f, 0.0f, 1.0f);
                float lum = 0.299f * r + 0.587f * g + 0.114f * b;

                int idx = py * kPatchSize + px;
                rawSil[idx] = (sil > 0.25f) ? 1.0f : 0.0f;
                rawLum[idx] = lum;
                if (sil > 0.25f) {
                    fgLums.push_back(lum);
                }
            }
        }
        stbi_image_free(rgba);

        if (fgLums.empty()) continue;
        double sumLum = 0.0;
        for (float l : fgLums) sumLum += l;
        float meanLum = static_cast<float>(sumLum / fgLums.size());

        proto.silhouette = rawSil;
        for (int i = 0; i < kPatchPixels; ++i) {
            proto.detail[i] = (rawSil[i] > 0.25f) ? ((rawLum[i] - meanLum) * rawSil[i]) : 0.0f;
        }
        normalizeZeroMeanUnitNorm(proto.silhouette);
        normalizeZeroMeanUnitNorm(proto.detail);
        bankPrototypes_.push_back(proto);
    }

    return !bankPrototypes_.empty();
}

void PieceRecognizer::resetCalibration() {
    calibrated_ = false;
    whiteLumThreshold_ = 128.0f;
    prototypes_.clear();
}

double PieceRecognizer::frameDiff(const FrameBGRA& a, const FrameBGRA& b, const BoardRect& rect) {
    if (!rect.valid || a.empty() || b.empty() || a.width != b.width || a.height != b.height) {
        return 1e9;
    }
    int x0 = std::clamp(rect.x, 0, a.width - 1);
    int y0 = std::clamp(rect.y, 0, a.height - 1);
    int x1 = std::clamp(rect.x + rect.size, 0, a.width);
    int y1 = std::clamp(rect.y + rect.size, 0, a.height);

    double sum = 0.0;
    int count = 0;
    for (int y = y0; y < y1; y += 4) {
        const uint8_t* ra = a.data.data() + static_cast<size_t>(y) * a.width * 4;
        const uint8_t* rb = b.data.data() + static_cast<size_t>(y) * b.width * 4;
        for (int x = x0; x < x1; x += 4) {
            int db = std::abs(static_cast<int>(ra[x * 4 + 0]) - static_cast<int>(rb[x * 4 + 0]));
            int dg = std::abs(static_cast<int>(ra[x * 4 + 1]) - static_cast<int>(rb[x * 4 + 1]));
            int dr = std::abs(static_cast<int>(ra[x * 4 + 2]) - static_cast<int>(rb[x * 4 + 2]));
            sum += (db + dg + dr) / 3.0;
            ++count;
        }
    }
    return count > 0 ? (sum / count) : 0.0;
}

double PieceRecognizer::maxSquareDiff(const FrameBGRA& a, const FrameBGRA& b, const BoardRect& rect) {
    if (!rect.valid || a.empty() || b.empty() || a.width != b.width || a.height != b.height) {
        return 1e9;
    }
    float sq = static_cast<float>(rect.size) / 8.0f;
    double maxDiff = 0.0;

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            float x0 = rect.x + sc * sq;
            float y0 = rect.y + sr * sq;
            double diffSum = 0.0;
            int samples = 0;
            for (int py = 0; py < 10; ++py) {
                int y = std::clamp(static_cast<int>(y0 + sq * (0.16f + 0.68f * (py + 0.5f) / 10.0f)), 0, a.height - 1);
                const uint8_t* ra = a.data.data() + static_cast<size_t>(y) * a.width * 4;
                const uint8_t* rb = b.data.data() + static_cast<size_t>(y) * b.width * 4;
                for (int px = 0; px < 10; ++px) {
                    int x = std::clamp(static_cast<int>(x0 + sq * (0.16f + 0.68f * (px + 0.5f) / 10.0f)), 0, a.width - 1);
                    int db = std::abs(static_cast<int>(ra[x * 4 + 0]) - static_cast<int>(rb[x * 4 + 0]));
                    int dg = std::abs(static_cast<int>(ra[x * 4 + 1]) - static_cast<int>(rb[x * 4 + 1]));
                    int dr = std::abs(static_cast<int>(ra[x * 4 + 2]) - static_cast<int>(rb[x * 4 + 2]));
                    diffSum += (db + dg + dr) / 3.0;
                    ++samples;
                }
            }
            if (samples > 0) {
                maxDiff = std::max(maxDiff, diffSum / samples);
            }
        }
    }
    return maxDiff;
}

PieceRecognizer::SquarePatch PieceRecognizer::extractSquare(
    const FrameBGRA& frame, const BoardRect& rect, int sr, int sc) const {
    SquarePatch patch;
    if (!rect.valid || frame.empty()) return patch;

    float sq = static_cast<float>(rect.size) / 8.0f;
    float x0 = rect.x + sc * sq;
    float y0 = rect.y + sr * sq;

    RGBf corners[4] = {
        sampleBilinearRGB(frame, x0 + sq * 0.08f, y0 + sq * 0.08f),
        sampleBilinearRGB(frame, x0 + sq * 0.92f, y0 + sq * 0.08f),
        sampleBilinearRGB(frame, x0 + sq * 0.08f, y0 + sq * 0.92f),
        sampleBilinearRGB(frame, x0 + sq * 0.92f, y0 + sq * 0.92f)
    };
    float rs[4] = {corners[0].r, corners[1].r, corners[2].r, corners[3].r};
    float gs[4] = {corners[0].g, corners[1].g, corners[2].g, corners[3].g};
    float bs[4] = {corners[0].b, corners[1].b, corners[2].b, corners[3].b};
    std::sort(rs, rs + 4);
    std::sort(gs, gs + 4);
    std::sort(bs, bs + 4);
    RGBf bg{(rs[1] + rs[2]) * 0.5f, (gs[1] + gs[2]) * 0.5f, (bs[1] + bs[2]) * 0.5f};

    std::array<float, kPatchPixels> rawDist{};
    std::array<float, kPatchPixels> rawLum{};
    std::array<bool, kPatchPixels> edgeMask{};

    for (int py = 0; py < kPatchSize; ++py) {
        float fy = y0 + sq * (0.12f + 0.76f * (py + 0.5f) / kPatchSize);
        for (int px = 0; px < kPatchSize; ++px) {
            float fx = x0 + sq * (0.12f + 0.76f * (px + 0.5f) / kPatchSize);
            RGBf c = sampleBilinearRGB(frame, fx, fy);
            float dist = rgbDist(c, bg);
            // Ignore vivid right-click planning arrows/highlights (orange/red/cyan/neon-green)
            float maxC = std::max({c.r, c.g, c.b});
            float minC = std::min({c.r, c.g, c.b});
            float sat = maxC - minC;
            if (sat > 95.0f) {
                dist = 0.0f;
            }
            float lum = rgbLum(c);
            int idx = py * kPatchSize + px;
            rawDist[idx] = dist;
            rawLum[idx] = lum;
            edgeMask[idx] = (dist > 20.0f);
        }
    }

    // Flood-fill background from the outer rim so white pieces on bright squares
    // don't collapse to hollow dark outlines!
    std::array<bool, kPatchPixels> visitedBg{};
    std::queue<int> q;
    int borderBgCount = 0;
    for (int py = 0; py < kPatchSize; ++py) {
        for (int px = 0; px < kPatchSize; ++px) {
            if (py == 0 || py == kPatchSize - 1 || px == 0 || px == kPatchSize - 1) {
                int idx = py * kPatchSize + px;
                if (!edgeMask[idx]) {
                    visitedBg[idx] = true;
                    q.push(idx);
                    ++borderBgCount;
                }
            }
        }
    }

    while (!q.empty()) {
        int cur = q.front();
        q.pop();
        int cx = cur % kPatchSize;
        int cy = cur / kPatchSize;
        const int dx[4] = {-1, 1, 0, 0};
        const int dy[4] = {0, 0, -1, 1};
        for (int k = 0; k < 4; ++k) {
            int nx = cx + dx[k];
            int ny = cy + dy[k];
            if (nx < 0 || nx >= kPatchSize || ny < 0 || ny >= kPatchSize) continue;
            int nidx = ny * kPatchSize + nx;
            if (!visitedBg[nidx] && !edgeMask[nidx]) {
                visitedBg[nidx] = true;
                q.push(nidx);
            }
        }
    }

    bool useEnclosedFill = (borderBgCount >= 84);
    std::vector<float> fgLums;
    fgLums.reserve(kPatchPixels);
    int fgCount = 0;
    int centerFgCount = 0;
    int baseFgCount = 0;

    for (int i = 0; i < kPatchPixels; ++i) {
        bool isFg = (rawDist[i] > 24.0f) || (useEnclosedFill && !visitedBg[i]);
        patch.silhouette[i] = isFg ? 1.0f : 0.0f;
        patch.detail[i] = isFg ? rawLum[i] : 0.0f;
        if (isFg) {
            ++fgCount;
            fgLums.push_back(rawLum[i]);
            int px = i % kPatchSize;
            int py = i / kPatchSize;
            if (px >= 3 && px <= 28 && py >= 3 && py <= 28) {
                ++centerFgCount;
            }
            if (px >= 3 && px <= 28 && py >= 21 && py <= 30) {
                ++baseFgCount;
            }
        }
    }

    patch.occupancy = static_cast<float>(fgCount) / static_cast<float>(kPatchPixels);
    float centerOcc = static_cast<float>(centerFgCount) / (26.0f * 26.0f);
    patch.occupied = (patch.occupancy >= 0.085f && centerOcc >= 0.055f && baseFgCount >= 12);

    if (patch.occupied && !fgLums.empty()) {
        // Use 60th percentile luminance: white pieces have bright interiors (>160),
        // black pieces have dark interiors (<90), even with white/black outlines.
        size_t pctIdx = (fgLums.size() * 60) / 100;
        if (pctIdx >= fgLums.size()) pctIdx = fgLums.size() - 1;
        std::nth_element(fgLums.begin(), fgLums.begin() + pctIdx, fgLums.end());
        patch.medianFgLum = fgLums[pctIdx];
        patch.isWhite = (patch.medianFgLum >= whiteLumThreshold_);

        double sumLum = 0.0;
        for (float l : fgLums) sumLum += l;
        float meanLum = static_cast<float>(sumLum / fgLums.size());
        for (int i = 0; i < kPatchPixels; ++i) {
            if (patch.silhouette[i] > 0.25f) {
                patch.detail[i] = (patch.detail[i] - meanLum) * patch.silhouette[i];
            } else {
                patch.detail[i] = 0.0f;
            }
        }
    }

    normalizeZeroMeanUnitNorm(patch.silhouette);
    normalizeZeroMeanUnitNorm(patch.detail);
    return patch;
}

bool PieceRecognizer::tryAutoCalibrate(const FrameBGRA& frame, const BoardRect& rect, bool& outFlipped) {
    if (!rect.valid || frame.empty()) return false;

    std::array<SquarePatch, 64> patches;
    int topBottomOccupied = 0;
    int middleOccupied = 0;
    double topLumSum = 0.0;
    int topLumCount = 0;
    double botLumSum = 0.0;
    int botLumCount = 0;

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            SquarePatch p = extractSquare(frame, rect, sr, sc);
            patches[sr * 8 + sc] = p;
            if (sr <= 1 || sr >= 6) {
                if (p.occupied) {
                    ++topBottomOccupied;
                    if (sr <= 1) {
                        topLumSum += p.medianFgLum;
                        ++topLumCount;
                    } else {
                        botLumSum += p.medianFgLum;
                        ++botLumCount;
                    }
                }
            } else {
                if (p.occupied) ++middleOccupied;
            }
        }
    }

    if (topBottomOccupied < 30 || middleOccupied > 1 || topLumCount < 14 || botLumCount < 14) {
        return false;
    }

    double topMean = topLumSum / topLumCount;
    double botMean = botLumSum / botLumCount;
    if (std::abs(botMean - topMean) < 25.0) {
        return false;
    }

    outFlipped = (topMean > botMean);
    whiteLumThreshold_ = static_cast<float>((topMean + botMean) * 0.5);

    static const char* startRows[8] = {
        "rnbqkbnr",
        "pppppppp",
        "........",
        "........",
        "........",
        "........",
        "PPPPPPPP",
        "RNBQKBNR"
    };

    // When the PNG bank clearly recognizes this piece theme, verify that the board matches
    // the standard starting layout and skip any square whose piece contradicts its home label.
    bool useBankGuard = false;
    std::array<std::array<float, 12>, 64> bankScores{};
    if (!bankPrototypes_.empty()) {
        int matchedBank = 0;
        int strongBank = 0;
        for (int sr = 0; sr < 8; ++sr) {
            for (int sc = 0; sc < 8; ++sc) {
                int r = outFlipped ? (7 - sr) : sr;
                int c = outFlipped ? (7 - sc) : sc;
                char expected = startRows[r][c];
                const SquarePatch& p = patches[sr * 8 + sc];
                if (expected == '.' || !p.occupied) continue;

                const bool expWhite = (expected >= 'A' && expected <= 'Z');
                const int tStart = expWhite ? 0 : 6;
                const int tEnd = tStart + 6;
                auto& scArr = bankScores[sr * 8 + sc];
                scArr.fill(-1e6f);
                for (const auto& proto : bankPrototypes_) {
                    int idx = pieceToIndex(proto.piece);
                    if (idx < tStart || idx >= tEnd) continue;
                    float scVal = 0.70f * dotProduct(p.silhouette, proto.silhouette)
                                + 0.30f * dotProduct(p.detail, proto.detail);
                    if (scVal > scArr[idx]) scArr[idx] = scVal;
                }
                int bestIdx = -1;
                float bestVal = -1e6f;
                for (int t = tStart; t < tEnd; ++t) {
                    if (scArr[t] > bestVal) {
                        bestVal = scArr[t];
                        bestIdx = t;
                    }
                }
                if (bestVal >= 0.72f) {
                    ++strongBank;
                    if (bestIdx == pieceToIndex(expected)) {
                        ++matchedBank;
                    }
                }
            }
        }
        if (strongBank >= 24) {
            if (matchedBank < 22) {
                return false;
            }
            useBankGuard = true;
        }
    }

    prototypes_.clear();
    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            int r = outFlipped ? (7 - sr) : sr;
            int c = outFlipped ? (7 - sc) : sc;
            char expected = startRows[r][c];
            if (expected != '.' && patches[sr * 8 + sc].occupied) {
                if (useBankGuard) {
                    const bool expWhite = (expected >= 'A' && expected <= 'Z');
                    const int tStart = expWhite ? 0 : 6;
                    const int tEnd = tStart + 6;
                    const int expIdx = pieceToIndex(expected);
                    const auto& scArr = bankScores[sr * 8 + sc];
                    float bestOther = -1e6f;
                    for (int t = tStart; t < tEnd; ++t) {
                        if (t != expIdx) bestOther = std::max(bestOther, scArr[t]);
                    }
                    if (bestOther - scArr[expIdx] >= 0.12f) continue;
                }
                Prototype proto;
                proto.piece = expected;
                proto.silhouette = patches[sr * 8 + sc].silhouette;
                proto.detail = patches[sr * 8 + sc].detail;
                prototypes_.push_back(proto);
            }
        }
    }

    calibrated_ = (prototypes_.size() >= 28);
    return calibrated_;
}

std::array<float, 12> PieceRecognizer::scoreAllTypes(const SquarePatch& patch) const {
    std::array<float, 12> scores;
    scores.fill(-1e6f);
    if (!patch.occupied) return scores;

    auto accumulate = [&](const std::vector<Prototype>& protos, float bonus) {
        for (const auto& proto : protos) {
            int idx = pieceToIndex(proto.piece);
            if (idx < 0) continue;
            float silSim = dotProduct(patch.silhouette, proto.silhouette);
            float detSim = dotProduct(patch.detail, proto.detail);
            float sc = 0.70f * silSim + 0.30f * detSim + bonus;
            if (sc > scores[idx]) {
                scores[idx] = sc;
            }
        }
    };

    if (!prototypes_.empty()) {
        accumulate(prototypes_, 0.08f);
    }
    if (!bankPrototypes_.empty()) {
        accumulate(bankPrototypes_, 0.0f);
    }

    // Apply color prior based on foreground interior luminance
    bool borderline = (patch.medianFgLum > 92.0f && patch.medianFgLum < 162.0f);
    float whiteBonus = patch.isWhite ? (borderline ? 0.12f : 0.45f) : (borderline ? -0.12f : -0.45f);
    for (int i = 0; i < 6; ++i) scores[i] += whiteBonus;
    for (int i = 6; i < 12; ++i) scores[i] -= whiteBonus;

    // If neither live prototypes nor PNG bank are loaded, populate heuristic preference
    if (prototypes_.empty() && bankPrototypes_.empty()) {
        char h = classifyHeuristic(patch);
        int hi = pieceToIndex(h);
        if (hi >= 0) scores[hi] = 0.85f;
        for (int i = 0; i < 12; ++i) {
            if (scores[i] < -1e5f) {
                bool iw = (i < 6);
                scores[i] = (iw == patch.isWhite) ? 0.10f : -0.50f;
            }
        }
    }

    return scores;
}

char PieceRecognizer::classifyHeuristic(const SquarePatch& patch) const {
    if (!patch.occupied) return '.';

    int minX = kPatchSize, maxX = -1, minY = kPatchSize, maxY = -1;
    int topMass = 0;
    int leftMass = 0, rightMass = 0;
    int totalMass = 0;

    for (int y = 0; y < kPatchSize; ++y) {
        for (int x = 0; x < kPatchSize; ++x) {
            if (patch.silhouette[y * kPatchSize + x] > 0.0f) {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
                ++totalMass;
                if (y < 10) ++topMass;
                if (x < kPatchSize / 2) ++leftMass;
                else ++rightMass;
            }
        }
    }

    if (totalMass == 0) return '.';

    float height = static_cast<float>(maxY - minY + 1) / kPatchSize;
    float width = static_cast<float>(maxX - minX + 1) / kPatchSize;
    float topRatio = static_cast<float>(topMass) / totalMass;
    float asym = std::abs(static_cast<float>(leftMass - rightMass)) / totalMass;

    char type = 'P';
    if (height < 0.68f && patch.occupancy < 0.28f) {
        type = 'P';
    } else if (asym > 0.14f) {
        type = 'N';
    } else if (topRatio > 0.24f && width > 0.58f) {
        type = 'R';
    } else if (height > 0.80f && topRatio > 0.16f) {
        type = 'K';
    } else if (patch.occupancy > 0.36f) {
        type = 'Q';
    } else {
        type = 'B';
    }

    return patch.isWhite ? type : static_cast<char>(type + ('a' - 'A'));
}

bool PieceRecognizer::recognize(const FrameBGRA& frame, const BoardRect& rect, bool& ioFlipped, bool autoFlipDetect, char outBoard[8][8]) {
    if (!rect.valid || frame.empty()) return false;

    if (!calibrated_) {
        bool detectedFlipped = ioFlipped;
        if (tryAutoCalibrate(frame, rect, detectedFlipped)) {
            ioFlipped = detectedFlipped;
        }
    }

    // 1. Extract all 64 patches and compute per-type scores
    std::array<SquarePatch, 64> patches{};
    std::array<std::array<float, 12>, 64> allScores{};
    double topLum = 0.0, botLum = 0.0;
    int topCnt = 0, botCnt = 0;
    int middleCnt = 0;
    double whiteRowSum = 0.0, blackRowSum = 0.0;
    int whiteRowCnt = 0, blackRowCnt = 0;

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            SquarePatch p = extractSquare(frame, rect, sr, sc);
            patches[sr * 8 + sc] = p;
            if (p.occupied) {
                if (sr <= 1) { topLum += p.medianFgLum; ++topCnt; }
                else if (sr >= 6) { botLum += p.medianFgLum; ++botCnt; }
                else { ++middleCnt; }
                if (p.medianFgLum > 165.0f) { whiteRowSum += sr; ++whiteRowCnt; }
                else if (p.medianFgLum < 85.0f) { blackRowSum += sr; ++blackRowCnt; }
            }
        }
    }

    // Re-detect orientation on a new starting board even when already calibrated from an earlier game
    if (autoFlipDetect && topCnt >= 14 && botCnt >= 14 && middleCnt <= 1) {
        double tAvg = topLum / topCnt;
        double bAvg = botLum / botCnt;
        if (std::abs(bAvg - tAvg) > 25.0) {
            ioFlipped = (tAvg > bAvg);
        }
    } else if (!calibrated_ && autoFlipDetect) {
        if (topCnt >= 3 && botCnt >= 3) {
            double tAvg = topLum / topCnt;
            double bAvg = botLum / botCnt;
            if (std::abs(bAvg - tAvg) > 35.0) {
                ioFlipped = (tAvg > bAvg);
            }
        } else if (whiteRowCnt >= 3 && blackRowCnt >= 3) {
            double wAvgRow = whiteRowSum / whiteRowCnt;
            double bAvgRow = blackRowSum / blackRowCnt;
            if (std::abs(wAvgRow - bAvgRow) > 1.8) {
                ioFlipped = (wAvgRow < bAvgRow);
            }
        }
    }

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            int r = ioFlipped ? (7 - sr) : sr;
            int c = ioFlipped ? (7 - sc) : sc;
            int idx = r * 8 + c;
            const SquarePatch& p = patches[sr * 8 + sc];
            if (!p.occupied) {
                outBoard[r][c] = '.';
                continue;
            }
            allScores[idx] = scoreAllTypes(p);
            // Hard rule: pawns can NEVER sit on rank 8 (r==0) or rank 1 (r==7)
            if (r == 0 || r == 7) {
                allScores[idx][0] = -1e9f; // 'P'
                allScores[idx][6] = -1e9f; // 'p'
            }
        }
    }

    // 2. Enforce exact 1 White King (index 5) and 1 Black King (index 11)
    auto assignUniqueKing = [&](int kingIdx) -> int {
        int bestSq = -1;
        float bestMargin = -1e9f;
        for (int sq = 0; sq < 64; ++sq) {
            int sr = ioFlipped ? (7 - sq / 8) : (sq / 8);
            int sc = ioFlipped ? (7 - sq % 8) : (sq % 8);
            if (!patches[sr * 8 + sc].occupied) continue;

            float bestNonKing = -1e9f;
            for (int t = 0; t < 12; ++t) {
                if (t == 5 || t == 11) continue;
                bestNonKing = std::max(bestNonKing, allScores[sq][t]);
            }
            float margin = allScores[sq][kingIdx] - bestNonKing;
            if (margin > bestMargin) {
                bestMargin = margin;
                bestSq = sq;
            }
        }
        return bestSq;
    };

    int whiteKingSq = assignUniqueKing(5);
    int blackKingSq = assignUniqueKing(11);
    if (whiteKingSq == blackKingSq && whiteKingSq >= 0) {
        // Disambiguate if both pointed to same square
        blackKingSq = -1;
        float bestMargin = -1e9f;
        for (int sq = 0; sq < 64; ++sq) {
            if (sq == whiteKingSq) continue;
            int sr = ioFlipped ? (7 - sq / 8) : (sq / 8);
            int sc = ioFlipped ? (7 - sq % 8) : (sq % 8);
            if (!patches[sr * 8 + sc].occupied) continue;
            float bestNonKing = -1e9f;
            for (int t = 0; t < 12; ++t) {
                if (t == 5 || t == 11) continue;
                bestNonKing = std::max(bestNonKing, allScores[sq][t]);
            }
            float margin = allScores[sq][11] - bestNonKing;
            if (margin > bestMargin) {
                bestMargin = margin;
                blackKingSq = sq;
            }
        }
    }

    for (int sq = 0; sq < 64; ++sq) {
        int r = sq / 8;
        int c = sq % 8;
        int sr = ioFlipped ? (7 - r) : r;
        int sc = ioFlipped ? (7 - c) : c;
        if (!patches[sr * 8 + sc].occupied) {
            outBoard[r][c] = '.';
            continue;
        }
        if (sq == whiteKingSq) {
            outBoard[r][c] = 'K';
            continue;
        }
        if (sq == blackKingSq) {
            outBoard[r][c] = 'k';
            continue;
        }

        // Forbid kings on all other squares
        float bestSc = -1e9f;
        int bestType = 0;
        for (int t = 0; t < 12; ++t) {
            if (t == 5 || t == 11) continue;
            if (allScores[sq][t] > bestSc) {
                bestSc = allScores[sq][t];
                bestType = t;
            }
        }
        outBoard[r][c] = kPieceChars[bestType];
    }

    // 3. Enforce max 8 pawns per color
    auto enforcePawnCap = [&](bool white) {
        char pawnChar = white ? 'P' : 'p';
        int pawnIdx = white ? 0 : 6;
        int startT = white ? 1 : 7;
        int endT = white ? 5 : 11; // N, B, R, Q

        struct PawnCand {
            int sq;
            float margin;
            char fallbackChar;
        };
        std::vector<PawnCand> pawns;
        for (int sq = 0; sq < 64; ++sq) {
            int r = sq / 8, c = sq % 8;
            if (outBoard[r][c] != pawnChar) continue;
            float bestAlt = -1e9f;
            int bestAltIdx = startT;
            for (int t = startT; t < endT; ++t) {
                if (allScores[sq][t] > bestAlt) {
                    bestAlt = allScores[sq][t];
                    bestAltIdx = t;
                }
            }
            pawns.push_back({sq, allScores[sq][pawnIdx] - bestAlt, kPieceChars[bestAltIdx]});
        }
        if (pawns.size() > 8) {
            std::sort(pawns.begin(), pawns.end(), [](const PawnCand& a, const PawnCand& b) {
                return a.margin < b.margin;
            });
            size_t excess = pawns.size() - 8;
            for (size_t i = 0; i < excess; ++i) {
                int sq = pawns[i].sq;
                outBoard[sq / 8][sq % 8] = pawns[i].fallbackChar;
            }
        }
    };
    enforcePawnCap(true);
    enforcePawnCap(false);

    // 4. Enforce max 16 total pieces per color (drop lowest-occupancy noise)
    auto enforceTotalCap = [&](bool white) {
        struct PieceCand {
            int sq;
            float occ;
        };
        std::vector<PieceCand> pieces;
        int kingCount = 0;
        for (int sq = 0; sq < 64; ++sq) {
            int r = sq / 8, c = sq % 8;
            char ch = outBoard[r][c];
            if (ch == '.') continue;
            bool isW = (ch >= 'A' && ch <= 'Z');
            if (isW != white) continue;
            if (ch == 'K' || ch == 'k') {
                ++kingCount;
                continue;
            }
            int sr = ioFlipped ? (7 - r) : r;
            int sc = ioFlipped ? (7 - c) : c;
            pieces.push_back({sq, patches[sr * 8 + sc].occupancy});
        }
        int limit = 16 - kingCount;
        if (static_cast<int>(pieces.size()) > limit && limit >= 0) {
            std::sort(pieces.begin(), pieces.end(), [](const PieceCand& a, const PieceCand& b) {
                return a.occ < b.occ;
            });
            int excess = static_cast<int>(pieces.size()) - limit;
            for (int i = 0; i < excess; ++i) {
                int sq = pieces[i].sq;
                outBoard[sq / 8][sq % 8] = '.';
            }
        }
    };
    enforceTotalCap(true);
    enforceTotalCap(false);

    // 5. Enforce promotion budget (pawns + extra promoted pieces <= 8 per color)
    auto enforcePromoBudget = [&](bool white) {
        auto countTypes = [&](int& pawns, int& q, int& rCnt, int& b, int& n) {
            pawns = q = rCnt = b = n = 0;
            for (int r = 0; r < 8; ++r) {
                for (int c = 0; c < 8; ++c) {
                    char ch = outBoard[r][c];
                    if (ch == '.') continue;
                    bool isW = (ch >= 'A' && ch <= 'Z');
                    if (isW != white) continue;
                    char up = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                    if (up == 'P') ++pawns;
                    else if (up == 'Q') ++q;
                    else if (up == 'R') ++rCnt;
                    else if (up == 'B') ++b;
                    else if (up == 'N') ++n;
                }
            }
        };

        for (int iter = 0; iter < 16; ++iter) {
            int pawns, q, rCnt, b, n;
            countTypes(pawns, q, rCnt, b, n);
            int extra = std::max(0, q - 1) + std::max(0, rCnt - 2) + std::max(0, b - 2) + std::max(0, n - 2);
            if (pawns + extra <= 8) break;

            // Prefer converting the weakest excess extra-type piece to a missing base type or pawn
            int bestSq = -1;
            char bestReplacement = '.';
            float bestMargin = 1e9f;

            for (int sq = 0; sq < 64; ++sq) {
                int r = sq / 8, c = sq % 8;
                char ch = outBoard[r][c];
                if (ch == '.') continue;
                bool isW = (ch >= 'A' && ch <= 'Z');
                if (isW != white) continue;
                char up = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                bool isExtraType = (up == 'Q' && q > 1) || (up == 'R' && rCnt > 2) ||
                                   (up == 'B' && b > 2) || (up == 'N' && n > 2);
                if (!isExtraType) continue;

                int curIdx = pieceToIndex(ch);
                float curScore = (curIdx >= 0) ? allScores[sq][curIdx] : 0.0f;

                // Candidate non-extra replacements
                const std::pair<char, int> alts[4] = {
                    {white ? 'N' : 'n', n},
                    {white ? 'B' : 'b', b},
                    {white ? 'R' : 'r', rCnt},
                    {white ? 'Q' : 'q', q}
                };
                const int limits[4] = {2, 2, 2, 1};
                char candRep = '.';
                float candSc = -1e9f;
                for (int ai = 0; ai < 4; ++ai) {
                    if (alts[ai].second < limits[ai]) {
                        int idx = pieceToIndex(alts[ai].first);
                        if (idx >= 0 && allScores[sq][idx] > candSc) {
                            candSc = allScores[sq][idx];
                            candRep = alts[ai].first;
                        }
                    }
                }
                if (candRep == '.' && pawns < 8 && r >= 1 && r <= 6) {
                    candRep = white ? 'P' : 'p';
                    candSc = allScores[sq][pieceToIndex(candRep)];
                }
                float margin = curScore - candSc;
                if (margin < bestMargin) {
                    bestMargin = margin;
                    bestSq = sq;
                    bestReplacement = candRep;
                }
            }

            if (bestSq >= 0) {
                outBoard[bestSq / 8][bestSq % 8] = bestReplacement;
            } else {
                break;
            }
        }
    };
    enforcePromoBudget(true);
    enforcePromoBudget(false);

    return true;
}

bool PieceRecognizer::correctPieces(const FrameBGRA& frame, const BoardRect& rect, bool flipped, char board[8][8], char outFresh[8][8]) {
    constexpr float kClearMargin = 0.08f; // Below this the two pieces look too alike to overrule the tracked one
    char fresh[8][8]{};
    bool readFlipped = flipped;
    if (!recognize(frame, rect, readFlipped, false, fresh) || readFlipped != flipped) return false;
    if (outFresh) {
        std::memcpy(outFresh, fresh, sizeof(fresh));
    }

    // Keep king counts valid (1 K, 1 k) so validateForStockfish() never discards unrelated fixes.
    auto canApplyKing = [&](char kChar, int& outOldR, int& outOldC, int& outNewR, int& outNewC) -> bool {
        outOldR = outOldC = outNewR = outNewC = -1;
        for (int r = 0; r < 8; ++r) {
            for (int c = 0; c < 8; ++c) {
                if (board[r][c] == kChar) { outOldR = r; outOldC = c; }
                if (fresh[r][c] == kChar) { outNewR = r; outNewC = c; }
            }
        }
        if (outOldR < 0 || outNewR < 0 || (outOldR == outNewR && outOldC == outNewC)) return false;
        if (fresh[outOldR][outOldC] == '.' || board[outNewR][outNewC] == '.') return false;
        const int fOldIdx = pieceToIndex(fresh[outOldR][outOldC]);
        const int bNewIdx = pieceToIndex(board[outNewR][outNewC]);
        const int kIdx = pieceToIndex(kChar);
        if (fOldIdx < 0 || bNewIdx < 0 || kIdx < 0) return false;
        const auto oldScores = scoreAllTypes(extractSquare(frame, rect, flipped ? 7 - outOldR : outOldR, flipped ? 7 - outOldC : outOldC));
        const auto newScores = scoreAllTypes(extractSquare(frame, rect, flipped ? 7 - outNewR : outNewR, flipped ? 7 - outNewC : outNewC));
        return (oldScores[fOldIdx] - oldScores[kIdx] >= kClearMargin) &&
               (newScores[kIdx] - newScores[bNewIdx] >= kClearMargin);
    };

    bool corrected = false;
    for (char kChar : {'K', 'k'}) {
        int oldR = -1, oldC = -1, newR = -1, newC = -1;
        if (canApplyKing(kChar, oldR, oldC, newR, newC)) {
            board[oldR][oldC] = fresh[oldR][oldC];
            board[newR][newC] = kChar;
            corrected = true;
        }
    }

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (fresh[r][c] == board[r][c] || fresh[r][c] == '.' || board[r][c] == '.') continue;
            if (fresh[r][c] == 'K' || fresh[r][c] == 'k' || board[r][c] == 'K' || board[r][c] == 'k') continue;
            const int fIdx = pieceToIndex(fresh[r][c]);
            const int bIdx = pieceToIndex(board[r][c]);
            if (fIdx < 0 || bIdx < 0) continue;
            const auto scores = scoreAllTypes(extractSquare(frame, rect, flipped ? 7 - r : r, flipped ? 7 - c : c));
            if (scores[fIdx] - scores[bIdx] < kClearMargin) continue;
            board[r][c] = fresh[r][c];
            corrected = true;
        }
    }
    return corrected;
}

void PieceRecognizer::detectOccupancyAndChanges(
    const FrameBGRA& prev,
    const FrameBGRA& curr,
    const BoardRect& rect,
    bool flipped,
    bool outOccupied[8][8],
    std::vector<std::pair<int, int>>& outChangedSquares
) const {
    outChangedSquares.clear();
    if (!rect.valid || curr.empty()) return;

    bool hasPrev = (!prev.empty() && prev.width == curr.width && prev.height == curr.height);

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            SquarePatch currPatch = extractSquare(curr, rect, sr, sc);
            int r = flipped ? (7 - sr) : sr;
            int c = flipped ? (7 - sc) : sc;
            outOccupied[r][c] = currPatch.occupied;

            if (!hasPrev) continue;

            SquarePatch prevPatch = extractSquare(prev, rect, sr, sc);
            bool changed = false;
            if (prevPatch.occupied != currPatch.occupied) {
                changed = true;
            } else if (currPatch.occupied) {
                float silSim = dotProduct(prevPatch.silhouette, currPatch.silhouette);
                float detSim = dotProduct(prevPatch.detail, currPatch.detail);
                if (prevPatch.isWhite != currPatch.isWhite || silSim < 0.78f || detSim < 0.64f) {
                    changed = true;
                }
            }

            if (changed) {
                outChangedSquares.emplace_back(r, c);
            }
        }
    }
}

char PieceRecognizer::detectSideToMoveFromHighlight(const FrameBGRA& frame, const BoardRect& rect, bool /*flipped*/) const {
    if (!rect.valid || frame.empty()) return 0;

    float sq = static_cast<float>(rect.size) / 8.0f;
    std::array<RGBf, 64> bgs{};
    std::vector<float> lR, lG, lB, dR, dG, dB;
    lR.reserve(32); lG.reserve(32); lB.reserve(32);
    dR.reserve(32); dG.reserve(32); dB.reserve(32);

    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            float x0 = rect.x + sc * sq;
            float y0 = rect.y + sr * sq;
            RGBf corners[4] = {
                sampleBilinearRGB(frame, x0 + sq * 0.08f, y0 + sq * 0.08f),
                sampleBilinearRGB(frame, x0 + sq * 0.92f, y0 + sq * 0.08f),
                sampleBilinearRGB(frame, x0 + sq * 0.08f, y0 + sq * 0.92f),
                sampleBilinearRGB(frame, x0 + sq * 0.92f, y0 + sq * 0.92f)
            };
            float rs[4] = {corners[0].r, corners[1].r, corners[2].r, corners[3].r};
            float gs[4] = {corners[0].g, corners[1].g, corners[2].g, corners[3].g};
            float bs[4] = {corners[0].b, corners[1].b, corners[2].b, corners[3].b};
            std::sort(rs, rs + 4);
            std::sort(gs, gs + 4);
            std::sort(bs, bs + 4);
            RGBf bg{(rs[1] + rs[2]) * 0.5f, (gs[1] + gs[2]) * 0.5f, (bs[1] + bs[2]) * 0.5f};
            bgs[sr * 8 + sc] = bg;
            if (((sr + sc) & 1) == 0) {
                lR.push_back(bg.r); lG.push_back(bg.g); lB.push_back(bg.b);
            } else {
                dR.push_back(bg.r); dG.push_back(bg.g); dB.push_back(bg.b);
            }
        }
    }

    auto medRGB = [](std::vector<float>& rs, std::vector<float>& gs, std::vector<float>& bs) -> RGBf {
        size_t m = rs.size() / 2;
        std::nth_element(rs.begin(), rs.begin() + m, rs.end());
        std::nth_element(gs.begin(), gs.begin() + m, gs.end());
        std::nth_element(bs.begin(), bs.begin() + m, bs.end());
        return {rs[m], gs[m], bs[m]};
    };
    RGBf medLight = medRGB(lR, lG, lB);
    RGBf medDark = medRGB(dR, dG, dB);

    std::vector<std::pair<int, int>> highlighted;
    for (int sr = 0; sr < 8; ++sr) {
        for (int sc = 0; sc < 8; ++sc) {
            const RGBf& bg = bgs[sr * 8 + sc];
            const RGBf& expectedMed = (((sr + sc) & 1) == 0) ? medLight : medDark;
            if (rgbDist(bg, expectedMed) > 30.0f) {
                // Exclude red check-warning highlights or right-click red squares
                bool isRed = (bg.r > bg.g + 45.0f && bg.r > bg.b + 45.0f);
                if (!isRed) {
                    highlighted.emplace_back(sr, sc);
                }
            }
        }
    }

    if (highlighted.empty() || highlighted.size() > 4) {
        return 0;
    }

    char movedCol = 0;
    for (const auto& sqPos : highlighted) {
        SquarePatch patch = extractSquare(frame, rect, sqPos.first, sqPos.second);
        if (!patch.occupied) continue;
        char col = patch.isWhite ? 'w' : 'b';
        if (movedCol == 0) {
            movedCol = col;
        } else if (movedCol != col) {
            return 0;
        }
    }

    if (movedCol == 'w') return 'b';
    if (movedCol == 'b') return 'w';
    return 0;
}
