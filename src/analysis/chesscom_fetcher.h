#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct RemoteGameSummary {
    std::string url;
    std::string white;
    std::string black;
    std::string whiteElo;
    std::string blackElo;
    std::string result;
    std::string date;
    std::string eco;
    std::string openingName;
    std::string timeClass;
    double cachedWhiteAcc = -1.0;
    double cachedBlackAcc = -1.0;
    std::string pgn;
};

struct ChessComPlayerProfile {
    std::string username;
    std::string displayName;
    std::string title;
    std::string countryCode;
    std::string status;
    std::string league;
    std::string avatarUrl;
    std::vector<uint8_t> avatarBytes;
    int followers = 0;

    int rapidRating = 0;
    int rapidBest = 0;
    int blitzRating = 0;
    int blitzBest = 0;
    int bulletRating = 0;
    int bulletBest = 0;
    int dailyRating = 0;
    int puzzleHighest = 0;

    int totalWins = 0;
    int totalLosses = 0;
    int totalDraws = 0;
};

class ChessComFetcher {
public:
    static bool fetchPgnFromUrl(const std::string& url, std::string& outPgn, std::string& outError);
    static bool fetchRecentGames(const std::string& username, std::vector<RemoteGameSummary>& outGames, std::string& outError, int maxGames = 20);
    static bool fetchPlayerProfile(const std::string& username, ChessComPlayerProfile& outProfile, std::string& outError);
    static bool fetchBinaryUrl(const std::string& fullUrl, std::vector<uint8_t>& outBytes, std::string& outError);
};
