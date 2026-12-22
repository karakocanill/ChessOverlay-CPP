#pragma once

#include <array>
#include <string>
#include <utility>
#include <vector>

struct BoardState {
    struct ValidationResult {
        bool valid = false;
        std::string reason;
    };

    // board[rankIdx][fileIdx]: rankIdx 0 = rank 8, rankIdx 7 = rank 1; fileIdx 0 = 'a', 7 = 'h'
    char board[8][8]{};
    char sideToMove = 'w';
    std::string castling = "KQkq";
    std::string epSquare = "-";
    int halfmove = 0;
    int fullmove = 1;
    bool flipped = false; // false = White at bottom, true = Black at bottom

    static BoardState startingPosition();
    static bool fromFen(const std::string& fen, BoardState& out);
    std::string toFen() const;
    std::string piecePlacement() const;

    bool samePieces(const char other[8][8]) const;
    static bool isStartingBoard(const char b[8][8]);
    static std::string inferCastlingFromHomeSquares(const char b[8][8]);

    bool isSquareAttacked(int r, int c, char byColor) const;
    ValidationResult validateForStockfish() const;

    // Infers move directly from visually changed squares using prev board knowledge.
    static bool inferMoveFromChangedSquares(
        const BoardState& prev,
        const std::vector<std::pair<int, int>>& changedSquares,
        const bool occupied[8][8],
        const char recognized[8][8],
        BoardState& out
    );

    // Infers state transition from prev to newBoard. Returns true if board changed.
    static bool inferTransition(const BoardState& prev, const char newBoard[8][8], BoardState& out);
};
