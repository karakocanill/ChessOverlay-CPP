#pragma once

#include "capture/screen_capture.h"

struct BoardRect {
    int x = 0;
    int y = 0;
    int size = 0; // Square width == height == size
    bool valid = false;
    float confidence = 0.0f;
};

class BoardDetector {
public:
    // Automatically locates an 8x8 chessboard inside the given BGRA frame using 2D X-corners.
    BoardRect detect(const FrameBGRA& frame) const;

    // Snaps a rough manual selection rect onto the nearest 8x8 checkerboard grid (±32 px).
    BoardRect snapToGrid(const FrameBGRA& frame, const BoardRect& roughRect) const;

    // Refits a nearly right board rectangle to the exact grid.
    // Returns true only when confident and rect changed by at least 1 px.
    bool realign(const FrameBGRA& frame, BoardRect& rect) const;

    // Verifies whether a locked 8x8 checkerboard is still visibly rendered at rect (not hidden/navigated away).
    static bool isBoardPresent(const FrameBGRA& frame, const BoardRect& rect);
};
