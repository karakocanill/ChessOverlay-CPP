#pragma once

#include "capture/screen_capture.h"
#include "vision/board_detector.h"

#include <array>
#include <string>
#include <utility>
#include <vector>

class PieceRecognizer {
public:
    static constexpr int kPatchSize = 32;
    static constexpr int kPatchPixels = kPatchSize * kPatchSize;

    struct SquarePatch {
        bool occupied = false;
        bool isWhite = false;
        float occupancy = 0.0f;
        float medianFgLum = 0.0f;
        std::array<float, kPatchPixels> silhouette{};
        std::array<float, kPatchPixels> detail{};
    };

    PieceRecognizer() = default;

    // Loads multi-theme PNG piece prototypes from piecesDir (e.g., bin/pieces/<theme>/<wp..bk>.png).
    bool loadPieceBank(const std::string& piecesDir);
    int bankCount() const { return static_cast<int>(bankPrototypes_.size()); }
    bool hasBank() const { return !bankPrototypes_.empty(); }

    // Attempts to calibrate all 12 piece types from a starting position on screen.
    bool tryAutoCalibrate(const FrameBGRA& frame, const BoardRect& rect, bool& outFlipped);

    // Recognizes all 64 squares into chess board[rankIdx][fileIdx] ('.' for empty).
    // Uses PNG bank + live calibration + hard legality constraints (1 K, 1 k, no pawns on rank 1/8).
    bool recognize(const FrameBGRA& frame, const BoardRect& rect, bool& ioFlipped, bool autoFlipDetect, char outBoard[8][8]);

    // Reads a resting board again and corrects pieces in `board` that clearly look like something else.
    // Only the kind of piece is corrected, never whether a square is occupied. Returns true if anything changed.
    // When outFresh is non-null, writes the freshly recognized board into it on a successful read.
    bool correctPieces(const FrameBGRA& frame, const BoardRect& rect, bool flipped, char board[8][8], char outFresh[8][8] = nullptr);

    // Computes per-square occupancy on curr and lists squares whose piece changed vs prev.
    void detectOccupancyAndChanges(
        const FrameBGRA& prev,
        const FrameBGRA& curr,
        const BoardRect& rect,
        bool flipped,
        bool outOccupied[8][8],
        std::vector<std::pair<int, int>>& outChangedSquares
    ) const;

    // Detects whose turn it is ('w', 'b', or 0 if unknown) from Chess.com/Lichess last-move square highlights.
    char detectSideToMoveFromHighlight(const FrameBGRA& frame, const BoardRect& rect, bool flipped) const;

    bool isCalibrated() const { return calibrated_; }
    void resetCalibration();

    static double frameDiff(const FrameBGRA& a, const FrameBGRA& b, const BoardRect& rect);
    static double maxSquareDiff(const FrameBGRA& a, const FrameBGRA& b, const BoardRect& rect);

private:
    struct Prototype {
        char piece = '.';
        std::array<float, kPatchPixels> silhouette{};
        std::array<float, kPatchPixels> detail{};
    };

    SquarePatch extractSquare(const FrameBGRA& frame, const BoardRect& rect, int sr, int sc) const;
    std::array<float, 12> scoreAllTypes(const SquarePatch& patch) const;
    char classifyHeuristic(const SquarePatch& patch) const;

    bool calibrated_ = false;
    float whiteLumThreshold_ = 128.0f;
    std::vector<Prototype> prototypes_;
    std::vector<Prototype> bankPrototypes_;
};
