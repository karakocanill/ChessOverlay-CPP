#include "analysis/chesscom_fetcher.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <regex>

namespace {

std::wstring toWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool httpsGetBytes(const std::string& host, const std::string& path, std::vector<uint8_t>& outBytes, std::string& outError) {
    outBytes.clear();
    HINTERNET hSession = WinHttpOpen(L"ChessOverlay/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        outError = "WinHttpOpen basarisiz";
        return false;
    }

    WinHttpSetTimeouts(hSession, 6000, 6000, 6000, 12000);

    std::wstring wHost = toWide(host);
    std::wstring wPath = toWide(path);
    HINTERNET hConnect = WinHttpConnect(hSession, wHost.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        outError = "Sunucuya baglanilamadi: " + host;
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", wPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        outError = "HTTP istegi olusturulamadi";
        return false;
    }

    BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) {
        ok = WinHttpReceiveResponse(hRequest, nullptr);
    }
    if (!ok) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        outError = "Baglanti zaman asimi veya ag hatasi";
        return false;
    }

    DWORD statusCode = 0;
    DWORD sz = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &sz, WINHTTP_NO_HEADER_INDEX);

    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
        size_t curSize = outBytes.size();
        outBytes.resize(curSize + avail);
        DWORD read = 0;
        if (WinHttpReadData(hRequest, outBytes.data() + curSize, avail, &read) && read > 0) {
            outBytes.resize(curSize + read);
        } else {
            outBytes.resize(curSize);
            break;
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (statusCode < 200 || statusCode >= 300) {
        outError = "HTTP Hata " + std::to_string(statusCode) + " (" + path + ")";
        return false;
    }
    return true;
}

bool httpsGet(const std::string& host, const std::string& path, std::string& outBody, std::string& outError) {
    std::vector<uint8_t> bytes;
    if (!httpsGetBytes(host, path, bytes, outError)) {
        outBody.clear();
        return false;
    }
    outBody.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

std::string unescapeJsonString(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            char nxt = raw[++i];
            switch (nxt) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'u':
                    if (i + 4 < raw.size()) {
                        out += ' ';
                        i += 4;
                    }
                    break;
                default: out += nxt; break;
            }
        } else {
            out += raw[i];
        }
    }
    return out;
}

bool extractJsonStringField(const std::string& json, const std::string& key, size_t searchFrom, std::string& outVal, size_t& outEndPos, size_t maxPos = std::string::npos) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, searchFrom);
    if (pos == std::string::npos || pos >= maxPos) return false;
    size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos || colon >= maxPos) return false;
    size_t q1 = colon + 1;
    while (q1 < json.size() && std::isspace(static_cast<unsigned char>(json[q1]))) ++q1;
    if (q1 >= json.size() || json[q1] != '"') return false;

    std::string raw;
    size_t i = q1 + 1;
    while (i < json.size()) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            raw += json[i];
            raw += json[i + 1];
            i += 2;
            continue;
        }
        if (json[i] == '"') {
            outEndPos = i + 1;
            outVal = unescapeJsonString(raw);
            return true;
        }
        raw += json[i++];
    }
    return false;
}

bool extractJsonNumberField(const std::string& json, const std::string& key, size_t searchFrom, double& outVal, size_t maxPos = std::string::npos) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, searchFrom);
    if (pos == std::string::npos || pos >= maxPos) return false;
    size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos || colon >= maxPos) return false;
    size_t i = colon + 1;
    while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
    if (i >= json.size() || (!std::isdigit(static_cast<unsigned char>(json[i])) && json[i] != '-')) return false;

    char* endPtr = nullptr;
    double v = std::strtod(json.c_str() + i, &endPtr);
    if (endPtr == json.c_str() + i) return false;
    outVal = v;
    return true;
}

// Finds balanced {...} object bounds starting right after `"key":`
bool findJsonObjectSpan(const std::string& json, const std::string& key, size_t searchFrom, size_t maxPos, size_t& outStart, size_t& outEnd) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, searchFrom);
    if (pos == std::string::npos || pos >= maxPos) return false;
    size_t colon = json.find(':', pos + needle.size());
    if (colon == std::string::npos || colon >= maxPos) return false;
    size_t brace = json.find('{', colon + 1);
    if (brace == std::string::npos || brace >= maxPos) return false;

    int depth = 0;
    bool inStr = false;
    for (size_t i = brace; i < json.size() && i < maxPos; ++i) {
        char ch = json[i];
        if (ch == '\\' && inStr && i + 1 < json.size()) {
            ++i;
            continue;
        }
        if (ch == '"') {
            inStr = !inStr;
            continue;
        }
        if (!inStr) {
            if (ch == '{') ++depth;
            else if (ch == '}') {
                --depth;
                if (depth == 0) {
                    outStart = brace;
                    outEnd = i + 1;
                    return true;
                }
            }
        }
    }
    return false;
}

std::string extractPgnHeader(const std::string& pgn, const std::string& key) {
    std::string pat = "[" + key + " \"";
    size_t p = pgn.find(pat);
    if (p == std::string::npos) return "";
    size_t start = p + pat.size();
    size_t end = pgn.find('"', start);
    if (end == std::string::npos) return "";
    return pgn.substr(start, end - start);
}

std::string extractOpeningNameFromEcoUrl(const std::string& ecoUrl, const std::string& ecoCode) {
    if (!ecoUrl.empty()) {
        size_t pos = ecoUrl.rfind("/openings/");
        std::string slug = (pos != std::string::npos) ? ecoUrl.substr(pos + 10) : ecoUrl;
        // Stop at move suffix if present (e.g. "Sicilian-Defense-2.Nf3..." or "...-1.e4...")
        std::string readable;
        int words = 0;
        for (size_t i = 0; i < slug.size(); ++i) {
            char ch = slug[i];
            if (ch == '?' || ch == '#') break;
            if (ch == '-') {
                if (i + 1 < slug.size() && std::isdigit(static_cast<unsigned char>(slug[i + 1]))) {
                    break;
                }
                if (words >= 3) break;
                readable += ' ';
                ++words;
            } else {
                readable += ch;
            }
        }
        if (!readable.empty()) {
            return readable;
        }
    }
    if (!ecoCode.empty()) {
        return "ECO " + ecoCode;
    }
    return "Standart Acilis";
}

std::string toLowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string sanitizeUsername(std::string u) {
    u = toLowerStr(std::move(u));
    u.erase(std::remove_if(u.begin(), u.end(), [](unsigned char c) { return std::isspace(c); }), u.end());
    return u;
}

bool parseArchiveGames(const std::string& archiveJson, std::vector<RemoteGameSummary>& outGames) {
    size_t pos = 0;
    while (true) {
        std::string url;
        size_t nextPos = 0;
        if (!extractJsonStringField(archiveJson, "url", pos, url, nextPos)) {
            break;
        }
        pos = nextPos;
        if (url.find("chess.com/game/") == std::string::npos) {
            continue;
        }

        size_t nextUrl = archiveJson.find("\"url\"", pos);
        size_t maxBound = (nextUrl == std::string::npos) ? archiveJson.size() : nextUrl;

        std::string rules;
        size_t dummyEnd = 0;
        if (extractJsonStringField(archiveJson, "rules", pos, rules, dummyEnd, maxBound) &&
            !rules.empty() && rules != "chess") {
            continue; // Skip variants like chess960/bughouse so PGN stays standard chess
        }

        std::string pgn;
        size_t pgnEnd = 0;
        if (extractJsonStringField(archiveJson, "pgn", pos, pgn, pgnEnd, maxBound)) {
            RemoteGameSummary g;
            g.url = url;
            g.pgn = pgn;
            g.white = extractPgnHeader(pgn, "White");
            g.black = extractPgnHeader(pgn, "Black");
            g.whiteElo = extractPgnHeader(pgn, "WhiteElo");
            g.blackElo = extractPgnHeader(pgn, "BlackElo");
            g.result = extractPgnHeader(pgn, "Result");
            g.date = extractPgnHeader(pgn, "Date");
            g.eco = extractPgnHeader(pgn, "ECO");
            std::string ecoUrl = extractPgnHeader(pgn, "ECOUrl");
            g.openingName = extractOpeningNameFromEcoUrl(ecoUrl, g.eco);
            extractJsonStringField(archiveJson, "time_class", pos, g.timeClass, dummyEnd, maxBound);

            size_t accS = 0, accE = 0;
            if (findJsonObjectSpan(archiveJson, "accuracies", pos, maxBound, accS, accE)) {
                double wAcc = -1.0, bAcc = -1.0;
                if (extractJsonNumberField(archiveJson, "white", accS, wAcc, accE)) g.cachedWhiteAcc = wAcc;
                if (extractJsonNumberField(archiveJson, "black", accS, bAcc, accE)) g.cachedBlackAcc = bAcc;
            }

            outGames.push_back(std::move(g));
            pos = pgnEnd;
        }
    }
    return !outGames.empty();
}

} // namespace

bool ChessComFetcher::fetchBinaryUrl(const std::string& fullUrl, std::vector<uint8_t>& outBytes, std::string& outError) {
    outBytes.clear();
    outError.clear();
    std::regex urlRe("^https?://([^/]+)(/.*)?$", std::regex::icase);
    std::smatch m;
    if (!std::regex_match(fullUrl, m, urlRe)) {
        outError = "Gecersiz gorsel adresi";
        return false;
    }
    std::string host = m[1].str();
    std::string path = m[2].matched ? m[2].str() : "/";
    return httpsGetBytes(host, path, outBytes, outError);
}

bool ChessComFetcher::fetchPgnFromUrl(const std::string& url, std::string& outPgn, std::string& outError) {
    outPgn.clear();
    outError.clear();

    if (url.find("/computer/") != std::string::npos) {
        outError = "Chess.com bot mac linkleri (/game/computer/) oturum istedigi icin API'den acilamaz. "
                   "Yukaridan 'Bot Maci' modunu secip Canli Kayit veya Pano PGN ile 1 tikla analiz edebilirsin!";
        return false;
    }

    std::string type = "live";
    if (url.find("/daily/") != std::string::npos) {
        type = "daily";
    }

    std::smatch m;
    std::regex idRe("(\\d{6,16})");
    if (!std::regex_search(url, m, idRe)) {
        outError = "Gecerli bir Chess.com mac linki veya ID bulunamadi";
        return false;
    }
    std::string gameId = m[1].str();

    std::string cbJson;
    std::string cbPath = "/callback/" + type + "/game/" + gameId;
    if (!httpsGet("www.chess.com", cbPath, cbJson, outError)) {
        if (type == "live") {
            if (!httpsGet("www.chess.com", "/callback/daily/game/" + gameId, cbJson, outError)) {
                return false;
            }
        } else {
            return false;
        }
    }

    std::string whiteUser, dateStr;
    size_t dummy = 0;
    if (!extractJsonStringField(cbJson, "White", 0, whiteUser, dummy) || whiteUser.empty()) {
        outError = "Mac bilgilerinde oyuncu adi bulunamadi";
        return false;
    }
    extractJsonStringField(cbJson, "Date", 0, dateStr, dummy);

    std::string userLower = sanitizeUsername(whiteUser);

    std::string yyyy = "2026", mm = "12";
    if (dateStr.size() >= 7 && dateStr[4] == '.') {
        yyyy = dateStr.substr(0, 4);
        mm = dateStr.substr(5, 2);
    }

    auto tryMonth = [&](const std::string& y, const std::string& mStr) -> bool {
        std::string archJson, err;
        std::string path = "/pub/player/" + userLower + "/games/" + y + "/" + mStr;
        if (!httpsGet("api.chess.com", path, archJson, err)) {
            return false;
        }
        std::vector<RemoteGameSummary> games;
        parseArchiveGames(archJson, games);
        for (const auto& g : games) {
            if (g.url.find(gameId) != std::string::npos && !g.pgn.empty()) {
                outPgn = g.pgn;
                return true;
            }
        }
        return false;
    };

    if (tryMonth(yyyy, mm)) return true;

    std::string archivesJson, err2;
    if (httpsGet("api.chess.com", "/pub/player/" + userLower + "/games/archives", archivesJson, err2)) {
        std::regex archRe("https://api\\.chess\\.com(/pub/player/[^\"\\s]+)");
        std::vector<std::string> archPaths;
        for (std::sregex_iterator it(archivesJson.begin(), archivesJson.end(), archRe), end; it != end; ++it) {
            archPaths.push_back((*it)[1].str());
        }
        int checked = 0;
        for (auto it = archPaths.rbegin(); it != archPaths.rend() && checked < 3; ++it, ++checked) {
            std::string archJson, err3;
            if (httpsGet("api.chess.com", *it, archJson, err3)) {
                std::vector<RemoteGameSummary> games;
                parseArchiveGames(archJson, games);
                for (const auto& g : games) {
                    if (g.url.find(gameId) != std::string::npos && !g.pgn.empty()) {
                        outPgn = g.pgn;
                        return true;
                    }
                }
            }
        }
    }

    outError = "Bu macin PGN kaydi arsivde henuz yayinlanmamis veya bulunamadi";
    return false;
}

bool ChessComFetcher::fetchRecentGames(const std::string& username, std::vector<RemoteGameSummary>& outGames, std::string& outError, int maxGames) {
    outGames.clear();
    outError.clear();

    std::string userLower = sanitizeUsername(username);
    if (userLower.empty()) {
        outError = "Kullanici adi bos olamaz";
        return false;
    }

    std::string archivesJson;
    if (!httpsGet("api.chess.com", "/pub/player/" + userLower + "/games/archives", archivesJson, outError)) {
        return false;
    }

    std::regex archRe("https://api\\.chess\\.com(/pub/player/[^\"\\s]+)");
    std::vector<std::string> archPaths;
    for (std::sregex_iterator it(archivesJson.begin(), archivesJson.end(), archRe), end; it != end; ++it) {
        archPaths.push_back((*it)[1].str());
    }

    if (archPaths.empty()) {
        outError = "Bu kullanici icin kayitli mac bulunamadi";
        return false;
    }

    const size_t limit = (maxGames <= 0) ? 500u : static_cast<size_t>(std::clamp(maxGames, 1, 500));
    int monthsChecked = 0;
    const int maxMonths = (maxGames <= 0) ? 36 : 24;

    for (auto it = archPaths.rbegin(); it != archPaths.rend() && outGames.size() < limit && monthsChecked < maxMonths; ++it, ++monthsChecked) {
        std::string archJson;
        std::string monthErr;
        if (!httpsGet("api.chess.com", *it, archJson, monthErr)) {
            continue;
        }
        std::vector<RemoteGameSummary> monthGames;
        parseArchiveGames(archJson, monthGames);
        std::reverse(monthGames.begin(), monthGames.end());
        for (auto& g : monthGames) {
            outGames.push_back(std::move(g));
            if (outGames.size() >= limit) break;
        }
    }

    if (outGames.empty()) {
        outError = "Son maclarda standart satranc kaydi bulunamadi";
        return false;
    }
    return true;
}

bool ChessComFetcher::fetchPlayerProfile(const std::string& username, ChessComPlayerProfile& outProfile, std::string& outError) {
    outProfile = ChessComPlayerProfile{};
    outError.clear();

    std::string userLower = sanitizeUsername(username);
    if (userLower.empty()) {
        outError = "Kullanici adi bos olamaz";
        return false;
    }

    std::string profileJson;
    if (!httpsGet("api.chess.com", "/pub/player/" + userLower, profileJson, outError)) {
        return false;
    }

    outProfile.username = userLower;
    size_t dummy = 0;
    std::string strVal;
    if (extractJsonStringField(profileJson, "username", 0, strVal, dummy) && !strVal.empty()) {
        outProfile.username = strVal;
    }
    if (extractJsonStringField(profileJson, "name", 0, strVal, dummy)) {
        outProfile.displayName = strVal;
    }
    if (extractJsonStringField(profileJson, "title", 0, strVal, dummy)) {
        outProfile.title = strVal;
    }
    if (extractJsonStringField(profileJson, "status", 0, strVal, dummy)) {
        outProfile.status = strVal;
    }
    if (extractJsonStringField(profileJson, "league", 0, strVal, dummy)) {
        outProfile.league = strVal;
    }
    if (extractJsonStringField(profileJson, "avatar", 0, strVal, dummy)) {
        outProfile.avatarUrl = strVal;
    }
    if (extractJsonStringField(profileJson, "country", 0, strVal, dummy)) {
        size_t sl = strVal.rfind('/');
        outProfile.countryCode = (sl != std::string::npos) ? strVal.substr(sl + 1) : strVal;
    }
    double dVal = 0.0;
    if (extractJsonNumberField(profileJson, "followers", 0, dVal)) {
        outProfile.followers = static_cast<int>(dVal);
    }

    std::string statsJson, statsErr;
    if (httpsGet("api.chess.com", "/pub/player/" + userLower + "/stats", statsJson, statsErr)) {
        auto parseMode = [&](const std::string& modeKey, int& outRating, int& outBest) {
            size_t ms = 0, me = 0;
            if (!findJsonObjectSpan(statsJson, modeKey, 0, statsJson.size(), ms, me)) return;
            size_t ls = 0, le = 0;
            if (findJsonObjectSpan(statsJson, "last", ms, me, ls, le)) {
                double r = 0;
                if (extractJsonNumberField(statsJson, "rating", ls, r, le)) outRating = static_cast<int>(r);
            }
            size_t bs = 0, be = 0;
            if (findJsonObjectSpan(statsJson, "best", ms, me, bs, be)) {
                double r = 0;
                if (extractJsonNumberField(statsJson, "rating", bs, r, be)) outBest = static_cast<int>(r);
            }
            size_t rs = 0, re = 0;
            if (findJsonObjectSpan(statsJson, "record", ms, me, rs, re)) {
                double w = 0, l = 0, d = 0;
                if (extractJsonNumberField(statsJson, "win", rs, w, re)) outProfile.totalWins += static_cast<int>(w);
                if (extractJsonNumberField(statsJson, "loss", rs, l, re)) outProfile.totalLosses += static_cast<int>(l);
                if (extractJsonNumberField(statsJson, "draw", rs, d, re)) outProfile.totalDraws += static_cast<int>(d);
            }
        };

        parseMode("chess_rapid", outProfile.rapidRating, outProfile.rapidBest);
        parseMode("chess_blitz", outProfile.blitzRating, outProfile.blitzBest);
        parseMode("chess_bullet", outProfile.bulletRating, outProfile.bulletBest);
        int dailyBest = 0;
        parseMode("chess_daily", outProfile.dailyRating, dailyBest);

        size_t ts = 0, te = 0;
        if (findJsonObjectSpan(statsJson, "tactics", 0, statsJson.size(), ts, te)) {
            size_t hs = 0, he = 0;
            if (findJsonObjectSpan(statsJson, "highest", ts, te, hs, he)) {
                double r = 0;
                if (extractJsonNumberField(statsJson, "rating", hs, r, he)) outProfile.puzzleHighest = static_cast<int>(r);
            }
        }
    }

    if (!outProfile.avatarUrl.empty()) {
        std::string imgErr;
        fetchBinaryUrl(outProfile.avatarUrl, outProfile.avatarBytes, imgErr);
    }

    return true;
}
