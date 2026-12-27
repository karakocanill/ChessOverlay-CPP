#pragma once

#include "chess/board_state.h"

#include <string>
#include <unordered_map>
#include <vector>

struct PlyRecord {
    int plyIndex = 0;       // 0-based
    int moveNumber = 1;     // 1-based chess move number
    bool isWhite = true;
    std::string san;
    std::string uci;
    int fromR = 0, fromC = 0;
    int toR = 0, toC = 0;
    char movedPiece = '.';
    char capturedPiece = '.';
    char promoPiece = 0;
    std::string beforeFen;
    std::string afterFen;
    char boardAfter[8][8]{};

    bool isCheckmate() const { return san.find('#') != std::string::npos; }
};

struct ParsedGame {
    std::string white = "Beyaz";
    std::string black = "Siyah";
    std::string whiteElo;
    std::string blackElo;
    std::string result = "*";
    std::string date;
    std::string eco;
    std::string initialFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    std::unordered_map<std::string, std::string> headers;
    std::vector<PlyRecord> plies;
};

class PgnParser {
public:
    static bool parse(const std::string& pgnText, ParsedGame& outGame, std::string& outError);
};
