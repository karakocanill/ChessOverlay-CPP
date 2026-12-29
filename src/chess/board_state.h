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

    // Plays a move given as "e2e4" / "e7e8q", including castling and en passant.
    // Only checks that the piece can move that way and that the resulting position is legal.
    bool afterMove(const std::string& uci, BoardState& out) const;
    // Explains newBoard as one legal move from prev, or as two when the bot answered before the board was
    // read again (hasMiddle, middle). Then turn, castling and en passant of next are known for certain.
    static bool explain(const BoardState& prev, const char newBoard[8][8], BoardState& next,
                        bool& hasMiddle, BoardState& middle);

    bool isSquareAttacked(int r, int c, char byColor) const;
    ValidationResult validateForStockfish() const;

    // Checks whether the piece standing on the move's start square in `b` can physically make `uci`
    // (movement pattern, unobstructed path, friendly-piece collision, pawn capture/en-passant, castling).
    // When expectedSide is 'w' or 'b', the piece must also belong to that side.
    static bool canMovePiece(const char b[8][8], const std::string& uci, char expectedSide = 0);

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
