#pragma once

#include "engine/stockfish_uci.h"

#include <string>

struct CoachDecision {
    bool active = false;
    std::string recommendedUci;
    std::string secondUci;
    std::string thirdUci;
    std::string hiddenBestUci;
    bool hasHiddenSharpMove = false;
    bool isTrapTest = false;
    std::string headline;
    std::string coachNote;
    std::string threatWarning;
    int recommendedScoreCp = 0;
    int bestScoreCp = 0;
    int targetBandMinAcc = 0;
    int targetBandMaxAcc = 100;
};

class CoachEngine {
public:
    static CoachDecision evaluate(
        const std::string& fen,
        const AnalysisResult& analysis,
        int targetElo,
        double playerAccuracyPct,
        bool enableTrapTests
    );
};
