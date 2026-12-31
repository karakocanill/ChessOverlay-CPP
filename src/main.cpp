#include "analysis/chesscom_fetcher.h"
#include "analysis/coach_engine.h"
#include "analysis/game_analyzer.h"
#include "analysis/hint_ladder.h"
#include "analysis/live_review.h"
#include "analysis/mistake_book.h"
#include "analysis/mistake_reason.h"
#include "analysis/move_story.h"
#include "analysis/move_stabilizer.h"
#include "analysis/player_analyzer.h"
#include "analysis/trap_book.h"
#include "analysis/trap_elo.h"
#include "capture/screen_capture.h"
#include "chess/board_state.h"
#include "chess/pgn_parser.h"
#include "config/config_manager.h"
#include "engine/stockfish_uci.h"
#include "input/hold_trigger.h"
#include "overlay/dx11_overlay.h"
#include "overlay/hud_renderer.h"
#include "overlay/trap_wheel.h"
#include "vision/board_detector.h"
#include "vision/piece_recognizer.h"

#include "imgui.h"
#include "stb_image.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string findStockfishPath() {
    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    fs::path exeDir = fs::path(exePath).parent_path();

    const fs::path candidates[] = {
        exeDir / "stockfish.exe",
        fs::current_path() / "bin" / "stockfish.exe",
        fs::current_path() / "stockfish.exe"
    };
    for (const auto& p : candidates) {
        if (fs::exists(p)) {
            return p.string();
        }
    }
    return "";
}

std::string findPiecesDir() {
    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    fs::path exeDir = fs::path(exePath).parent_path();

    const fs::path candidates[] = {
        exeDir / "pieces",
        fs::current_path() / "bin" / "pieces",
        fs::current_path() / "pieces"
    };
    for (const auto& p : candidates) {
        if (fs::exists(p) && fs::is_directory(p)) {
            return p.string();
        }
    }
    return "";
}

std::string findConfigsDir() {
    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    fs::path exeDir = fs::path(exePath).parent_path();
    return (exeDir / "configs").string();
}

// Keeps a short local record of every time the tracked position and the visible board disagreed.
void logMismatch(const BoardState& tracked, const BoardState& seen, bool corrected, bool calibrated, bool flipped,
                 const std::string& source, const std::string& lastEvent) {
    const fs::path file = fs::path(findConfigsDir()) / "tas_hatalari.txt";
    std::error_code ec;
    if (fs::exists(file, ec) && fs::file_size(file, ec) > 200 * 1024) fs::remove(file, ec);
    std::ofstream out(file, std::ios::app);
    const std::time_t now = std::time(nullptr);
    out << std::put_time(std::localtime(&now), "%Y-%m-%d %H:%M:%S") << " | tracked " << tracked.toFen() << " | seen "
        << seen.piecePlacement() << " | corrected " << corrected << " | calibrated " << calibrated << " | flipped "
        << flipped << " | " << source << " | " << lastEvent << "\n";
}

// Tracking assumes that the piece which left one square is the one that appeared on the other. After a takeback
// or a jump to another position that can be a different piece, so the picture has to agree.
bool movedPiecesMatch(const BoardState& next, const std::vector<std::pair<int, int>>& changed, const char seen[8][8]) {
    for (const auto& [r, c] : changed) {
        if (next.board[r][c] != seen[r][c]) return false;
    }
    return true;
}

// The engine always runs at full strength: Stockfish's own Elo/Skill options pick a random weaker
// move on every search, which made arrows jump. MoveStabilizer handles the Elo level instead.
int overlayMultiPV(const OverlayConfig& cfg) {
    if (cfg.coachMode) return 8;
    if (cfg.targetElo >= 3000) return std::min(10, cfg.arrowCount + 2); // Spares keep near-equal moves tracked
    return std::max(8, cfg.arrowCount);
}

void configureStockfishForOverlay(StockfishUCI& sf, const OverlayConfig& cfg) {
    sf.configure(StockfishUCI::recommendedThreads(), 256, false, 3000, 20, overlayMultiPV(cfg), 10);
}

// At full strength arrows appear while the search still runs, so it may take longer.
// Below that the move is only picked at the end, and picking a level-appropriate one needs no extra depth.
int searchTimeMs(const OverlayConfig& cfg) {
    return (!cfg.coachMode && cfg.targetElo >= 3000) ? 600 : 300;
}

// The side the suggestions are for; 0 when both sides get them
char mySideOf(const OverlayConfig& cfg) {
    switch (cfg.myColor) {
        case 0:  return cfg.flipped ? 'b' : 'w';
        case 1:  return 'w';
        case 2:  return 'b';
        default: return 0;
    }
}

// The position as if the side to move passed: the engine's best move there is the opponent's threat.
std::string passedFen(const BoardState& st) {
    BoardState p = st;
    p.sideToMove = (st.sideToMove == 'w') ? 'b' : 'w';
    p.epSquare = "-";
    return p.validateForStockfish().valid ? p.toFen() : std::string(); // Invalid while in check
}

// Empty unless ignoring the move would really hurt. Both results are from their own side's view.
std::string seriousThreat(const AnalysisResult& mine, const AnalysisResult& theirs) {
    if (mine.lines.empty() || theirs.lines.empty()) return "";
    const PvLine& threat = theirs.lines.front();
    const PvLine& best = mine.lines.front();
    if (best.isMate && best.mateIn > 0) return "";
    if (threat.isMate) return threat.mateIn > 0 ? threat.uciMove : "";
    if (best.isMate) return "";
    return best.scoreCp + threat.scoreCp >= 200 ? threat.uciMove : ""; // A tempo alone is worth well under a pawn
}

CaptureRegion boardRegion(const BoardRect& r) {
    constexpr int kMargin = 20;
    return {r.x - kMargin, r.y - kMargin, r.size + 2 * kMargin, r.size + 2 * kMargin};
}

bool sameFrameGeom(const FrameBGRA& a, const FrameBGRA& b) {
    return !a.empty() && !b.empty() &&
           a.width == b.width && a.height == b.height &&
           a.originX == b.originX && a.originY == b.originY;
}

// Cuts the board out of a full-screen frame, matching what capture() returns for the same region
void cropFrame(FrameBGRA& f, CaptureRegion r) {
    const int x0 = std::max(r.x, f.originX), y0 = std::max(r.y, f.originY);
    const int x1 = std::min(r.x + r.w, f.originX + f.width), y1 = std::min(r.y + r.h, f.originY + f.height);
    if (x1 <= x0 || y1 <= y0 || (x1 - x0 == f.width && y1 - y0 == f.height)) return;
    FrameBGRA out;
    out.width = x1 - x0;
    out.height = y1 - y0;
    out.originX = x0;
    out.originY = y0;
    out.data.resize(static_cast<size_t>(out.width) * out.height * 4);
    for (int y = 0; y < out.height; ++y) {
        const size_t src = (static_cast<size_t>(y0 - f.originY + y) * f.width + (x0 - f.originX)) * 4;
        std::memcpy(out.data.data() + static_cast<size_t>(y) * out.width * 4, f.data.data() + src, static_cast<size_t>(out.width) * 4);
    }
    f = std::move(out);
}

void triggerStockfishAnalyze(StockfishUCI& sf, const std::string& fen, const OverlayConfig& cfg, bool useCache = true) {
    if (fen.empty()) return;
    sf.analyzeFen(fen, 18, searchTimeMs(cfg), false, useCache);
}

void initLiveGameFromState(ParsedGame& game, const BoardState& st, bool flipped) {
    game = ParsedGame{};
    game.white = flipped ? "Bot (Beyaz)" : "Sen (Beyaz)";
    game.black = flipped ? "Sen (Siyah)" : "Bot (Siyah)";
    game.result = "*";
    game.initialFen = st.toFen();
}

void recordLivePly(const BoardState& prev, const BoardState& next, ParsedGame& game) {
    struct D { int r, c; char b, a; };
    std::vector<D> diffs;
    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            if (prev.board[r][c] != next.board[r][c]) {
                diffs.push_back({r, c, prev.board[r][c], next.board[r][c]});
            }
        }
    }
    if (diffs.size() < 2 || diffs.size() > 4) return;

    int fr = -1, fc = -1, tr = -1, tc = -1;
    std::string san;
    char movedP = '.';
    char capP = '.';
    char promoP = 0;

    if (diffs.size() == 4) {
        for (const auto& d : diffs) {
            if (std::tolower(static_cast<unsigned char>(d.b)) == 'k' && d.a == '.') { fr = d.r; fc = d.c; movedP = d.b; }
            if (std::tolower(static_cast<unsigned char>(d.a)) == 'k' && d.b == '.') { tr = d.r; tc = d.c; }
        }
        if (fr < 0 || tr < 0) return;
        san = (tc - fc == 2) ? "O-O" : "O-O-O";
    } else if (diffs.size() == 2) {
        const D* fromD = (diffs[0].a == '.' && diffs[1].a != '.') ? &diffs[0]
                       : (diffs[1].a == '.' && diffs[0].a != '.') ? &diffs[1] : nullptr;
        const D* toD = (fromD == &diffs[0]) ? &diffs[1] : &diffs[0];
        if (!fromD) return;
        fr = fromD->r; fc = fromD->c;
        tr = toD->r;   tc = toD->c;
        movedP = fromD->b;
        capP = toD->b;
        if (std::tolower(static_cast<unsigned char>(movedP)) == 'p' &&
            std::tolower(static_cast<unsigned char>(toD->a)) != 'p') {
            promoP = static_cast<char>(std::toupper(static_cast<unsigned char>(toD->a)));
        }
        char up = static_cast<char>(std::toupper(static_cast<unsigned char>(movedP)));
        std::string dstSq = {static_cast<char>('a' + tc), static_cast<char>('8' - tr)};
        if (up == 'P') {
            if (capP != '.') san += static_cast<char>('a' + fc);
            if (capP != '.') san += 'x';
            san += dstSq;
            if (promoP) { san += '='; san += promoP; }
        } else {
            san += up;
            if (capP != '.') san += 'x';
            san += dstSq;
        }
    } else {
        // En passant: the captured pawn stood on another square than the one moved to
        for (const auto& d : diffs) {
            if (d.b == '.' && std::tolower(static_cast<unsigned char>(d.a)) == 'p') { tr = d.r; tc = d.c; movedP = d.a; }
        }
        for (const auto& d : diffs) {
            if (movedP != '.' && d.a == '.' && d.b == movedP) { fr = d.r; fc = d.c; }
            else if (d.a == '.') capP = d.b;
        }
        if (fr < 0 || tr < 0 || std::tolower(static_cast<unsigned char>(capP)) != 'p') return;
        san = std::string{static_cast<char>('a' + fc), 'x', static_cast<char>('a' + tc), static_cast<char>('8' - tr)};
    }

    PlyRecord rec;
    rec.plyIndex = static_cast<int>(game.plies.size());
    rec.moveNumber = prev.fullmove;
    rec.isWhite = (movedP >= 'A' && movedP <= 'Z');
    rec.san = san;
    rec.uci = std::string{
        static_cast<char>('a' + fc), static_cast<char>('8' - fr),
        static_cast<char>('a' + tc), static_cast<char>('8' - tr)
    };
    if (promoP) rec.uci += static_cast<char>(std::tolower(static_cast<unsigned char>(promoP)));
    rec.fromR = fr; rec.fromC = fc; rec.toR = tr; rec.toC = tc;
    rec.movedPiece = movedP;
    rec.capturedPiece = capP;
    rec.promoPiece = promoP;
    rec.beforeFen = prev.toFen();
    rec.afterFen = next.toFen();
    std::memcpy(rec.boardAfter, next.board, sizeof(rec.boardAfter));
    game.plies.push_back(std::move(rec));
}

void drawSyntheticBoard(
    FrameBGRA& frame,
    int width, int height,
    int bx, int by, int sqSize,
    const char board[8][8],
    int hlR1 = -1, int hlC1 = -1,
    int hlR2 = -1, int hlC2 = -1,
    bool clutteredBrowser = false,
    const std::string& pngThemeDir = ""
) {
    frame.width = width;
    frame.height = height;
    frame.data.resize(static_cast<size_t>(width) * height * 4);

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            size_t idx = (static_cast<size_t>(y) * width + x) * 4;
            frame.data[idx + 0] = static_cast<uint8_t>(38 + (y * 12) / height);
            frame.data[idx + 1] = static_cast<uint8_t>(34 + (x * 10) / width);
            frame.data[idx + 2] = 30;
            frame.data[idx + 3] = 255;
        }
    }

    auto setPx = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b) {
        if (x < 0 || y < 0 || x >= width || y >= height) return;
        size_t idx = (static_cast<size_t>(y) * width + x) * 4;
        frame.data[idx + 0] = b;
        frame.data[idx + 1] = g;
        frame.data[idx + 2] = r;
        frame.data[idx + 3] = 255;
    };

    auto fillRect = [&](int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
        for (int y = y0; y < y0 + h; ++y) {
            for (int x = x0; x < x0 + w; ++x) {
                setPx(x, y, r, g, b);
            }
        }
    };

    auto fillCircle = [&](float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b) {
        int x0 = static_cast<int>(cx - rad - 1);
        int x1 = static_cast<int>(cx + rad + 1);
        int y0 = static_cast<int>(cy - rad - 1);
        int y1 = static_cast<int>(cy + rad + 1);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                float dx = x - cx, dy = y - cy;
                if (dx * dx + dy * dy <= rad * rad) setPx(x, y, r, g, b);
            }
        }
    };

    if (clutteredBrowser) {
        fillRect(0, 0, width, 96, 48, 52, 60);
        fillRect(140, 18, 320, 34, 70, 76, 88);
        fillRect(220, 60, width - 440, 28, 28, 30, 36);
        fillRect(0, 96, 220, height - 96, 32, 34, 38);
        for (int i = 0; i < 8; ++i) {
            fillRect(24, 140 + i * 74, 168, 42, 54, 58, 66);
        }
        int rx = bx + sqSize * 8 + 48;
        if (rx + 360 < width) {
            fillRect(rx, by, 420, sqSize * 8, 42, 44, 50);
            fillRect(rx + 18, by + 20, 384, 56, 230, 234, 240);
            for (int row = 0; row < 12; ++row) {
                uint8_t c = (row % 2 == 0) ? 55 : 68;
                fillRect(rx + 18, by + 100 + row * 48, 180, 36, c, c, static_cast<uint8_t>(c + 6));
                fillRect(rx + 210, by + 100 + row * 48, 180, 36, static_cast<uint8_t>(c + 4), c, c);
            }
        }
    }

    for (int r = 0; r < 8; ++r) {
        for (int c = 0; c < 8; ++c) {
            bool light = ((r + c) % 2) == 0;
            uint8_t sr = light ? 238 : 118;
            uint8_t sg = light ? 238 : 150;
            uint8_t sb = light ? 210 : 86;
            if ((r == hlR1 && c == hlC1) || (r == hlR2 && c == hlC2)) {
                sr = light ? 246 : 186;
                sg = light ? 246 : 202;
                sb = light ? 105 : 68;
            }
            int x0 = bx + c * sqSize;
            int y0 = by + r * sqSize;
            fillRect(x0, y0, sqSize, sqSize, sr, sg, sb);

            char p = board[r][c];
            if (p == '.') continue;

            if (!pngThemeDir.empty()) {
                bool isWhite = (p >= 'A' && p <= 'Z');
                char typ = static_cast<char>(std::tolower(static_cast<unsigned char>(p)));
                std::string fname = std::string(isWhite ? "w" : "b") + typ + ".png";
                fs::path pPath = fs::path(pngThemeDir) / fname;
                int pw = 0, ph = 0, pch = 0;
                unsigned char* rgba = stbi_load(pPath.string().c_str(), &pw, &ph, &pch, 4);
                if (rgba && pw > 0 && ph > 0) {
                    for (int py = 0; py < sqSize; ++py) {
                        int sy = std::clamp((py * ph) / sqSize, 0, ph - 1);
                        for (int px = 0; px < sqSize; ++px) {
                            int sx = std::clamp((px * pw) / sqSize, 0, pw - 1);
                            size_t pidx = (static_cast<size_t>(sy) * pw + sx) * 4;
                            float a = rgba[pidx + 3] / 255.0f;
                            if (a <= 0.02f) continue;
                            uint8_t rr = static_cast<uint8_t>(rgba[pidx + 0] * a + sr * (1.0f - a));
                            uint8_t gg = static_cast<uint8_t>(rgba[pidx + 1] * a + sg * (1.0f - a));
                            uint8_t bb = static_cast<uint8_t>(rgba[pidx + 2] * a + sb * (1.0f - a));
                            setPx(x0 + px, y0 + py, rr, gg, bb);
                        }
                    }
                    stbi_image_free(rgba);
                    continue;
                }
                if (rgba) stbi_image_free(rgba);
            }

            bool isWhite = (p >= 'A' && p <= 'Z');
            char type = static_cast<char>(std::toupper(static_cast<unsigned char>(p)));

            uint8_t pr = isWhite ? 248 : 30;
            uint8_t pg = isWhite ? 248 : 30;
            uint8_t pb = isWhite ? 245 : 34;
            uint8_t or_ = isWhite ? 40 : 210;
            uint8_t og_ = isWhite ? 40 : 210;
            uint8_t ob_ = isWhite ? 40 : 210;

            float cx = x0 + sqSize * 0.5f;
            float cy = y0 + sqSize * 0.5f;
            float s = static_cast<float>(sqSize);

            auto drawPiece = [&](uint8_t fr, uint8_t fg, uint8_t fb, float scale) {
                if (type == 'P') {
                    fillCircle(cx, cy - s * 0.10f, s * 0.14f * scale, fr, fg, fb);
                    fillRect(static_cast<int>(cx - s * 0.18f * scale), static_cast<int>(cy + s * 0.05f),
                             static_cast<int>(s * 0.36f * scale), static_cast<int>(s * 0.24f * scale), fr, fg, fb);
                } else if (type == 'R') {
                    fillRect(static_cast<int>(cx - s * 0.24f * scale), static_cast<int>(cy - s * 0.25f * scale),
                             static_cast<int>(s * 0.48f * scale), static_cast<int>(s * 0.54f * scale), fr, fg, fb);
                    if (scale < 1.01f) {
                        fillRect(static_cast<int>(cx - s * 0.10f), static_cast<int>(cy - s * 0.26f),
                                 static_cast<int>(s * 0.07f), static_cast<int>(s * 0.10f), sr, sg, sb);
                        fillRect(static_cast<int>(cx + s * 0.03f), static_cast<int>(cy - s * 0.26f),
                                 static_cast<int>(s * 0.07f), static_cast<int>(s * 0.10f), sr, sg, sb);
                    }
                } else if (type == 'N') {
                    fillRect(static_cast<int>(cx - s * 0.22f * scale), static_cast<int>(cy + s * 0.10f),
                             static_cast<int>(s * 0.44f * scale), static_cast<int>(s * 0.20f * scale), fr, fg, fb);
                    fillCircle(cx + s * 0.06f, cy - s * 0.06f, s * 0.19f * scale, fr, fg, fb);
                    fillRect(static_cast<int>(cx - s * 0.24f * scale), static_cast<int>(cy - s * 0.22f * scale),
                             static_cast<int>(s * 0.26f * scale), static_cast<int>(s * 0.14f * scale), fr, fg, fb);
                } else if (type == 'B') {
                    fillCircle(cx, cy - s * 0.22f, s * 0.06f * scale, fr, fg, fb);
                    fillCircle(cx, cy - s * 0.02f, s * 0.17f * scale, fr, fg, fb);
                    fillRect(static_cast<int>(cx - s * 0.22f * scale), static_cast<int>(cy + s * 0.15f),
                             static_cast<int>(s * 0.44f * scale), static_cast<int>(s * 0.14f * scale), fr, fg, fb);
                } else if (type == 'Q') {
                    fillCircle(cx - s * 0.20f, cy - s * 0.20f, s * 0.06f * scale, fr, fg, fb);
                    fillCircle(cx, cy - s * 0.25f, s * 0.06f * scale, fr, fg, fb);
                    fillCircle(cx + s * 0.20f, cy - s * 0.20f, s * 0.06f * scale, fr, fg, fb);
                    fillRect(static_cast<int>(cx - s * 0.22f * scale), static_cast<int>(cy - s * 0.12f * scale),
                             static_cast<int>(s * 0.44f * scale), static_cast<int>(s * 0.40f * scale), fr, fg, fb);
                } else if (type == 'K') {
                    fillRect(static_cast<int>(cx - s * 0.04f * scale), static_cast<int>(cy - s * 0.34f * scale),
                             static_cast<int>(s * 0.08f * scale), static_cast<int>(s * 0.16f * scale), fr, fg, fb);
                    fillRect(static_cast<int>(cx - s * 0.11f * scale), static_cast<int>(cy - s * 0.28f * scale),
                             static_cast<int>(s * 0.22f * scale), static_cast<int>(s * 0.06f * scale), fr, fg, fb);
                    fillRect(static_cast<int>(cx - s * 0.25f * scale), static_cast<int>(cy - s * 0.14f * scale),
                             static_cast<int>(s * 0.50f * scale), static_cast<int>(s * 0.42f * scale), fr, fg, fb);
                }
            };

            drawPiece(or_, og_, ob_, 1.12f);
            drawPiece(pr, pg, pb, 0.94f);
        }
    }
}

int runSelfTest() {
    std::cout << "=== ChessOverlay C++ Self-Test ===\n";

    // 1. Stockfish UCI Test (MultiPV=10 + WDL + Infinite + Tactical Mate-1)
    std::string sfPath = findStockfishPath();
    if (sfPath.empty()) {
        std::cerr << "[FAIL] stockfish.exe not found.\n";
        return 1;
    }
    std::cout << "[INFO] Stockfish path: " << sfPath << "\n";

    StockfishUCI sf;
    if (!sf.start(sfPath)) {
        std::cerr << "[FAIL] Could not start Stockfish UCI.\n";
        return 1;
    }
    sf.configure(4, 64, false, 2200, 20, 10, 10);

    sf.analyzeFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 9, 0, false);
    for (int i = 0; i < 120; ++i) {
        auto res = sf.getResult();
        if (!res.searching && !res.bestMove.empty() && res.lines.size() == 10) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    auto res1 = sf.getResult();
    if (res1.lines.size() != 10 || res1.bestMove.size() < 4 || !res1.lines[0].hasWdl) {
        std::cerr << "[FAIL] Stockfish MultiPV=10/WDL startpos failed. lines="
                  << res1.lines.size() << " hasWdl=" << (res1.lines.empty() ? 0 : res1.lines[0].hasWdl) << "\n";
        return 1;
    }
    std::cout << "[PASS] Stockfish MultiPV=10 + WDL startpos: #1=" << res1.lines[0].uciMove
              << " (W=" << res1.lines[0].wdlWin << " D=" << res1.lines[0].wdlDraw << " L=" << res1.lines[0].wdlLoss << ")\n";

    // Test Infinite start/stop
    sf.analyzeFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 20, 0, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    sf.stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (sf.getResult().lines.empty()) {
        std::cerr << "[FAIL] Stockfish infinite start/stop failed.\n";
        return 1;
    }
    std::cout << "[PASS] Stockfish infinite mode start/stop.\n";

    sf.configure(4, 64, false, 2200, 20, 1, 10);
    sf.analyzeFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4", 8, 0, false);
    for (int i = 0; i < 100; ++i) {
        auto res = sf.getResult();
        if (!res.searching && !res.bestMove.empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    auto res2 = sf.getResult();
    if (res2.bestMove != "h5f7" || res2.lines.empty() || !res2.lines[0].isMate || res2.lines[0].mateIn != 1) {
        std::cerr << "[FAIL] Stockfish mate-in-1 test failed. bestMove=" << res2.bestMove << "\n";
        return 1;
    }
    std::cout << "[PASS] Stockfish mate-in-1 tactical test: " << res2.bestMove << " (M1)\n";

    // Test auto-recovery after process termination + user screenshot FEN analysis
    sf.shutdown();
    sf.analyzeFen("2r1kb1r/pb2nppp/2n5/B1P5/Q2P4/5N2/PP3PPP/R3KB1R w KQk - 0 1", 10, 0, false);
    for (int i = 0; i < 120; ++i) {
        auto res = sf.getResult();
        if (!res.searching && !res.bestMove.empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    auto resRec = sf.getResult();
    if (!sf.isRunning() || resRec.bestMove.size() < 4 || resRec.lines.empty()) {
        std::cerr << "[FAIL] Stockfish auto-recovery / user FEN test failed.\n";
        return 1;
    }
    std::cout << "[PASS] Stockfish auto-recovery + user FEN bestmove: " << resRec.bestMove << "\n";
    sf.shutdown();

    // 2. PNG Piece Bank Loading Test (60 PNGs)
    std::string piecesDir = findPiecesDir();
    PieceRecognizer bankRec;
    if (piecesDir.empty() || !bankRec.loadPieceBank(piecesDir) || bankRec.bankCount() < 60) {
        std::cerr << "[FAIL] Piece bank load failed. dir=" << piecesDir << " count=" << bankRec.bankCount() << "\n";
        return 1;
    }
    std::cout << "[PASS] Loaded PNG piece bank: " << bankRec.bankCount() << " templates from " << piecesDir << "\n";

    // 3. Uncalibrated Mid-Game Real-PNG Recognition Test (Chess.com Neo theme, no starting position!)
    {
        BoardState midState;
        const std::string midFen = "r2q1rk1/ppp2ppp/2npbn2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1 w - - 0 8";
        BoardState::fromFen(midFen, midState);

        FrameBGRA midFrame;
        const int mbx = 420, mby = 180, msq = 108;
        std::string neoDir = (fs::path(piecesDir) / "neo").string();
        drawSyntheticBoard(midFrame, 2560, 1600, mbx, mby, msq, midState.board, 2, 2, 4, 2, true, neoDir);

        BoardDetector det;
        BoardRect mRect = det.detect(midFrame);
        if (!mRect.valid || std::abs(mRect.x - mbx) > 3 || std::abs(mRect.y - mby) > 3 || std::abs(mRect.size - msq * 8) > 3) {
            std::cerr << "[FAIL] Midgame 2560x1600 BoardDetector failed.\n";
            return 1;
        }

        char recBoard[8][8]{};
        bool flipped = false;
        if (!bankRec.recognize(midFrame, mRect, flipped, true, recBoard) || flipped) {
            std::cerr << "[FAIL] Uncalibrated midgame recognition failed.\n";
            return 1;
        }
        BoardState outMid;
        std::memcpy(outMid.board, recBoard, sizeof(recBoard));
        outMid.sideToMove = 'w';
        auto val = outMid.validateForStockfish();
        if (!val.valid) {
            std::cerr << "[FAIL] Midgame FEN invalid: " << val.reason << " | placement=" << outMid.piecePlacement() << "\n";
            return 1;
        }
        if (outMid.piecePlacement() != "r2q1rk1/ppp2ppp/2npbn2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1") {
            std::cerr << "[FAIL] Midgame placement mismatch:\n  got:      " << outMid.piecePlacement()
                      << "\n  expected: r2q1rk1/ppp2ppp/2npbn2/2b1p3/2B1P3/2NP1N2/PPP2PPP/R1BQ1RK1\n";
            return 1;
        }
        std::cout << "[PASS] Uncalibrated midgame real-PNG recognition: " << outMid.piecePlacement() << "\n";
    }

    // 3b. Non-multiple-of-32 board sizes (including 1320) and BoardDetector::realign()
    {
        BoardState testPos;
        BoardState::fromFen("3r1k2/5p2/b1p3n1/1p2R1q1/4B2N/2Q4P/PP3PP1/3R2K1 w - - 0 1", testPos);
        const std::string neoDir = (fs::path(piecesDir) / "neo").string();
        BoardDetector det;
        struct SizeCase { int ox, oy, sq; };
        const SizeCase cases[] = {
            {180, 40, 165}, // 1320 px
            {220, 62, 123}, // 984 px
            {310, 95,  91}, // 728 px
            {440, 110, 67}  // 536 px
        };
        for (const auto& tc : cases) {
            const int sz = tc.sq * 8;
            FrameBGRA f;
            drawSyntheticBoard(f, 2560, 1440, tc.ox, tc.oy, tc.sq, testPos.board, 3, 4, 3, 6, true, neoDir);
            const BoardRect r = det.detect(f);
            const int edgeErr = !r.valid ? 999 : std::max({
                std::abs(r.x - tc.ox),
                std::abs(r.y - tc.oy),
                std::abs((r.x + r.size) - (tc.ox + sz)),
                std::abs((r.y + r.size) - (tc.oy + sz))
            });
            if (edgeErr > 2) {
                std::cerr << "[FAIL] BoardDetector non-32 size " << sz << " edgeErr=" << edgeErr
                          << " got=(" << r.x << "," << r.y << "," << r.size << ")\n";
                return 1;
            }
            char recBoard[8][8]{};
            bool fl = false;
            if (!bankRec.recognize(f, r, fl, true, recBoard) || fl ||
                std::memcmp(recBoard, testPos.board, sizeof(recBoard)) != 0) {
                std::cerr << "[FAIL] Non-32 size " << sz << " had misread square(s).\n";
                return 1;
            }

            if (sz == 1320) {
                BoardRect shifted{tc.ox + 6, tc.oy + 6, sz + 12, true, 1.0f};
                if (!det.realign(f, shifted) ||
                    std::abs(shifted.x - tc.ox) > 2 ||
                    std::abs(shifted.y - tc.oy) > 2 ||
                    std::abs((shifted.x + shifted.size) - (tc.ox + sz)) > 2 ||
                    std::abs((shifted.y + shifted.size) - (tc.oy + sz)) > 2) {
                    std::cerr << "[FAIL] BoardDetector::realign failed to repair shifted/enlarged 1320 rect.\n";
                    return 1;
                }
                BoardRect again = shifted;
                if (det.realign(f, again) || again.x != shifted.x || again.y != shifted.y || again.size != shifted.size) {
                    std::cerr << "[FAIL] BoardDetector::realign moved an already aligned rect.\n";
                    return 1;
                }
                BoardRect exact{tc.ox, tc.oy, sz, true, 1.0f};
                if (det.realign(f, exact) || exact.x != tc.ox || exact.y != tc.oy || exact.size != sz) {
                    std::cerr << "[FAIL] BoardDetector::realign altered an exact rect.\n";
                    return 1;
                }
                // Verify realign works inside a boardRegion()-cropped frame with originX/originY offset
                FrameBGRA cropped = f;
                BoardRect badScreen{tc.ox + 6, tc.oy + 6, sz + 12, true, 1.0f};
                cropFrame(cropped, boardRegion(badScreen));
                BoardRect view = badScreen;
                view.x -= cropped.originX;
                view.y -= cropped.originY;
                if (!det.realign(cropped, view) ||
                    std::abs((view.x + cropped.originX) - tc.ox) > 2 ||
                    std::abs((view.y + cropped.originY) - tc.oy) > 2 ||
                    std::abs((view.x + cropped.originX + view.size) - (tc.ox + sz)) > 2 ||
                    std::abs((view.y + cropped.originY + view.size) - (tc.oy + sz)) > 2) {
                    std::cerr << "[FAIL] BoardDetector::realign failed on boardRegion()-cropped frame.\n";
                    return 1;
                }
            }
        }
        std::cout << "[PASS] Non-multiple-of-32 board detection (536..1320) + realign() checks.\n";
    }

    // 4. BoardState Legality Validation Tests
    {
        BoardState validS = BoardState::startingPosition();
        if (!validS.validateForStockfish().valid) {
            std::cerr << "[FAIL] Valid startpos rejected.\n";
            return 1;
        }
        BoardState missingKing;
        BoardState::fromFen("rnbq1bnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", missingKing);
        if (missingKing.validateForStockfish().valid) {
            std::cerr << "[FAIL] Missing black king accepted.\n";
            return 1;
        }
        BoardState twoKings;
        BoardState::fromFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKKNR w KQkq - 0 1", twoKings);
        if (twoKings.validateForStockfish().valid) {
            std::cerr << "[FAIL] Two white kings accepted.\n";
            return 1;
        }
        BoardState nonMovingInCheck;
        BoardState::fromFen("4k3/4Q3/8/8/8/8/8/4K3 w - - 0 1", nonMovingInCheck);
        if (nonMovingInCheck.validateForStockfish().valid) {
            std::cerr << "[FAIL] Non-moving king in check accepted.\n";
            return 1;
        }
        BoardState promoBudgetFail;
        BoardState::fromFen("3BRR2/n1nnn3/ppn3N1/2n3KR/2k2nqq/r1NN4/R1nR2b1/1BQBr3 w - - 0 1", promoBudgetFail);
        if (promoBudgetFail.validateForStockfish().valid) {
            std::cerr << "[FAIL] Promotion-budget overflow FEN accepted.\n";
            return 1;
        }
        std::cout << "[PASS] BoardState legality validation checks.\n";
    }

    // 5. Hybrid Move-Diff Tracking 4-Ply Sequence (1. e4 e5 2. Nf3 Nc6)
    BoardDetector detector;
    BoardState state = BoardState::startingPosition();
    FrameBGRA framePrev, frameCurr;
    const int bx = 340, by = 88, sq = 68;
    drawSyntheticBoard(framePrev, 1280, 720, bx, by, sq, state.board);

    BoardRect detected = detector.detect(framePrev);
    if (!detected.valid || std::abs(detected.x - bx) > 2 || std::abs(detected.y - by) > 2 || std::abs(detected.size - sq * 8) > 2) {
        std::cerr << "[FAIL] 1280x720 BoardDetector failed.\n";
        return 1;
    }

    PieceRecognizer recognizer;
    recognizer.loadPieceBank(piecesDir);
    bool flipped = false;
    char recognized[8][8]{};
    if (!recognizer.recognize(framePrev, detected, flipped, true, recognized) || !recognizer.isCalibrated() || flipped) {
        std::cerr << "[FAIL] PieceRecognizer calibration failed.\n";
        return 1;
    }

    // Verify BoardDetector::isBoardPresent positive/negative & inverted-orientation recovery
    {
        FrameBGRA blankFrame;
        blankFrame.width = 1280;
        blankFrame.height = 720;
        blankFrame.data.resize(static_cast<size_t>(1280) * 720 * 4, 30);
        if (!BoardDetector::isBoardPresent(framePrev, detected) || BoardDetector::isBoardPresent(blankFrame, detected)) {
            std::cerr << "[FAIL] BoardDetector::isBoardPresent check failed.\n";
            return 1;
        }
        PieceRecognizer invRec;
        invRec.loadPieceBank(piecesDir);
        bool invFlipped = true;
        char invBoard[8][8]{};
        if (!invRec.recognize(framePrev, detected, invFlipped, false, invBoard) || !invRec.isCalibrated() || invFlipped) {
            std::cerr << "[FAIL] Inverted-orientation auto-correction failed.\n";
            return 1;
        }
        std::cout << "[PASS] Board presence & inverted-orientation self-correction checks.\n";
    }

    // A piece that was misread once must be put right, and a correct board must be left alone
    {
        char wrong[8][8];
        std::memcpy(wrong, state.board, sizeof(wrong));
        const bool untouched = !recognizer.correctPieces(framePrev, detected, false, wrong);
        wrong[7][2] = 'R';
        wrong[0][3] = 'b';
        if (!untouched || !recognizer.correctPieces(framePrev, detected, false, wrong) ||
            std::memcmp(wrong, state.board, sizeof(wrong)) != 0) {
            std::cerr << "[FAIL] Misread pieces were not corrected.\n";
            return 1;
        }
        std::cout << "[PASS] Misread pieces are corrected on the resting board.\n";
    }

    // A rook that vanished and a bishop that appeared elsewhere are not a rook move
    {
        BoardState before, after, next;
        BoardState::fromFen("6k1/5ppp/8/8/8/8/5PPP/R5K1 w - - 0 1", before);
        BoardState::fromFen("6k1/5ppp/8/8/8/8/5PPP/2B3K1 w - - 0 1", after);
        const std::vector<std::pair<int, int>> changed = {{7, 0}, {7, 2}};
        bool occupied[8][8]{};
        for (int r = 0; r < 8; ++r) {
            for (int c = 0; c < 8; ++c) occupied[r][c] = after.board[r][c] != '.';
        }
        const bool inferred = BoardState::inferMoveFromChangedSquares(before, changed, occupied, after.board, next);
        if (inferred && movedPiecesMatch(next, changed, after.board)) {
            std::cerr << "[FAIL] A different piece was taken for a move.\n";
            return 1;
        }
    }

    // Last line of defence & bishop-on-c1 regression checks
    {
        BoardState ev1, ev2, cast, ep;
        BoardState::fromFen("r2q1rk1/p1p1p1bp/2p1pn2/6P1/4N3/8/PPPPQPP1/R1B2RK1 w - - 0 12", ev1);
        BoardState::fromFen("6k1/5ppp/8/8/8/8/1P3PPP/R1B3K1 w - - 0 1", ev2);
        BoardState::fromFen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", cast);
        BoardState::fromFen("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", ep);
        if (BoardState::canMovePiece(ev1.board, "c1e1", 'w') ||
            BoardState::canMovePiece(ev1.board, "c1c2", 'w') ||
            !BoardState::canMovePiece(ev1.board, "e4c5", 'w') ||
            !BoardState::canMovePiece(ev1.board, "f6e4", 'b') ||
            BoardState::canMovePiece(ev2.board, "c1c2", 'w') ||
            !BoardState::canMovePiece(ev2.board, "c1d2", 'w') ||
            !BoardState::canMovePiece(cast.board, "e1g1", 'w') ||
            !BoardState::canMovePiece(cast.board, "e1c1", 'w') ||
            !BoardState::canMovePiece(ep.board, "e5d6", 'w') ||
            BoardState::canMovePiece(state.board, "a1a3", 'w')) {
            std::cerr << "[FAIL] BoardState::canMovePiece check failed.\n";
            return 1;
        }

        // Impossible 2-square bishop move (Bc1-e1) must be rejected by inferMoveFromChangedSquares
        BoardState bBefore, bAfter, bNext;
        BoardState::fromFen("6k1/5ppp/8/8/8/8/5PPP/2B3K1 w - - 0 1", bBefore);
        BoardState::fromFen("6k1/5ppp/8/8/8/8/5PPP/4B1K1 w - - 0 1", bAfter);
        bool bOcc[8][8]{};
        for (int r = 0; r < 8; ++r) {
            for (int c = 0; c < 8; ++c) bOcc[r][c] = bAfter.board[r][c] != '.';
        }
        if (BoardState::inferMoveFromChangedSquares(bBefore, {{7, 2}, {7, 4}}, bOcc, bAfter.board, bNext)) {
            std::cerr << "[FAIL] Illegal Bc1-e1 move was accepted by inferMoveFromChangedSquares.\n";
            return 1;
        }

        // 1-pixel noise outside the board must not block resting-board stillness or piece correction
        FrameBGRA noisyBorder = framePrev;
        const size_t marginIdx = (static_cast<size_t>(by - 2) * noisyBorder.width + (bx - 2)) * 4;
        noisyBorder.data[marginIdx] ^= 0x05;
        char wrong[8][8]{};
        char freshSeen[8][8]{};
        std::memcpy(wrong, state.board, sizeof(wrong));
        wrong[7][2] = 'R';
        if (noisyBorder.data == framePrev.data ||
            PieceRecognizer::maxSquareDiff(framePrev, noisyBorder, detected) >= 2.0 ||
            !recognizer.correctPieces(noisyBorder, detected, false, wrong, freshSeen) ||
            wrong[7][2] != 'B' || freshSeen[7][2] != 'B') {
            std::cerr << "[FAIL] Resting-board audit failed with 1-pixel outer border change.\n";
            return 1;
        }

        // A swapped/non-standard starting board must not poison live calibration prototypes (B stored as R)
        const std::string neoDir = (fs::path(piecesDir) / "neo").string();
        const BoardRect exactRect{bx, by, sq * 8, true, 1.0f};
        char swappedStart[8][8]{};
        std::memcpy(swappedStart, state.board, sizeof(swappedStart));
        std::swap(swappedStart[7][0], swappedStart[7][2]); // B on a1, R on c1
        FrameBGRA swappedFrame, ev1Frame;
        drawSyntheticBoard(swappedFrame, 1280, 720, bx, by, sq, swappedStart, -1, -1, -1, -1, false, neoDir);
        drawSyntheticBoard(ev1Frame, 1280, 720, bx, by, sq, ev1.board, 2, 7, 1, 6, false, neoDir);
        PieceRecognizer calGuardRec;
        calGuardRec.loadPieceBank(piecesDir);
        bool calFlipped = false;
        char tmpGrid[8][8]{};
        calGuardRec.recognize(swappedFrame, exactRect, calFlipped, true, tmpGrid);
        char ev1Rec[8][8]{};
        calGuardRec.recognize(ev1Frame, exactRect, calFlipped, false, ev1Rec);
        char ev1Wrong[8][8]{};
        std::memcpy(ev1Wrong, ev1.board, sizeof(ev1Wrong));
        ev1Wrong[7][2] = 'R';
        if (ev1Rec[7][2] != 'B' || !calGuardRec.correctPieces(ev1Frame, exactRect, false, ev1Wrong) || ev1Wrong[7][2] != 'B') {
            std::cerr << "[FAIL] Poisoned calibration caused bishop on c1 to be read as " << ev1Rec[7][2] << ".\n";
            return 1;
        }

        // A calibrated recognizer must still auto-flip when a new game starts from the opposite side
        char rotStart[8][8]{};
        for (int r = 0; r < 8; ++r) {
            for (int c = 0; c < 8; ++c) rotStart[r][c] = state.board[7 - r][7 - c];
        }
        FrameBGRA flippedStartFrame;
        drawSyntheticBoard(flippedStartFrame, 1280, 720, bx, by, sq, rotStart);
        bool newGameFlipped = false;
        char flippedOut[8][8]{};
        if (!recognizer.recognize(flippedStartFrame, detected, newGameFlipped, true, flippedOut) ||
            !newGameFlipped || std::memcmp(flippedOut, state.board, sizeof(flippedOut)) != 0) {
            std::cerr << "[FAIL] Calibrated recognizer failed to auto-flip on opposite-side new game.\n";
            return 1;
        }
        std::cout << "[PASS] Bishop-on-c1 regression checks (arrow guard, resting audit, calibration guard, new-game auto-flip).\n";
    }

    BoardState tracked;
    std::memcpy(tracked.board, recognized, sizeof(recognized));
    tracked.sideToMove = 'w';
    tracked.castling = "KQkq";

    struct PlyStep {
        int fr, fc, tr, tc;
        const char* expectedFen;
    };
    const PlyStep plies[4] = {
        {6, 4, 4, 4, "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1"},
        {1, 4, 3, 4, "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq e6 0 2"},
        {7, 6, 5, 5, "rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2"},
        {0, 1, 2, 2, "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3"}
    };

    char simBoard[8][8];
    std::memcpy(simBoard, state.board, sizeof(simBoard));
    for (int pIdx = 0; pIdx < 4; ++pIdx) {
        const auto& ply = plies[pIdx];
        simBoard[ply.tr][ply.tc] = simBoard[ply.fr][ply.fc];
        simBoard[ply.fr][ply.fc] = '.';
        drawSyntheticBoard(frameCurr, 1280, 720, bx, by, sq, simBoard, ply.fr, ply.fc, ply.tr, ply.tc);

        bool occ[8][8]{};
        std::vector<std::pair<int, int>> changed;
        recognizer.detectOccupancyAndChanges(framePrev, frameCurr, detected, flipped, occ, changed);
        recognizer.recognize(frameCurr, detected, flipped, false, recognized);

        BoardState nextState;
        if (!BoardState::inferMoveFromChangedSquares(tracked, changed, occ, recognized, nextState)) {
            std::cerr << "[FAIL] Hybrid move-diff failed at ply " << (pIdx + 1)
                      << " changed=" << changed.size() << "\n";
            return 1;
        }
        char hlSide = recognizer.detectSideToMoveFromHighlight(frameCurr, detected, flipped);
        char expectedHl = (pIdx % 2 == 0) ? 'b' : 'w';
        if (hlSide != expectedHl) {
            std::cerr << "[FAIL] Highlight turn detection mismatch at ply " << (pIdx + 1)
                      << " got=" << (hlSide ? hlSide : '?') << " expected=" << expectedHl << "\n";
            return 1;
        }
        tracked = nextState;
        if (tracked.toFen() != ply.expectedFen) {
            std::cerr << "[FAIL] Ply " << (pIdx + 1) << " FEN mismatch: got=" << tracked.toFen()
                      << " expected=" << ply.expectedFen << "\n";
            return 1;
        }
        framePrev = frameCurr;
    }
    std::cout << "[PASS] Hybrid move-diff + highlight turn 4-ply sequence (1.e4 e5 2.Nf3 Nc6): " << tracked.toFen() << "\n";

    // Test 2-ply simultaneous reply (1.e4 e5 in a single jump) preserves turn & exact FEN
    {
        BoardState start = BoardState::startingPosition();
        BoardState after2Ply;
        char jumped[8][8];
        std::memcpy(jumped, start.board, sizeof(jumped));
        jumped[6][4] = '.'; jumped[4][4] = 'P';
        jumped[1][4] = '.'; jumped[3][4] = 'p';
        if (!BoardState::inferTransition(start, jumped, after2Ply) ||
            after2Ply.sideToMove != 'w' ||
            after2Ply.piecePlacement() != "rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR") {
            std::cerr << "[FAIL] 2-ply simultaneous transition test failed. fen=" << after2Ply.toFen() << "\n";
            return 1;
        }
        std::cout << "[PASS] 2-ply simultaneous reply turn preservation: " << after2Ply.toFen() << "\n";
    }

    // 6. Live Screen Capture Test
    ScreenCapture cap;
    if (!cap.init()) {
        std::cerr << "[FAIL] ScreenCapture::init() failed.\n";
        return 1;
    }
    FrameBGRA desktopFrame;
    if (!cap.capture(desktopFrame) || desktopFrame.empty() ||
        desktopFrame.data.size() != static_cast<size_t>(desktopFrame.width) * desktopFrame.height * 4) {
        std::cerr << "[FAIL] ScreenCapture::capture() failed.\n";
        return 1;
    }
    std::cout << "[PASS] ScreenCapture (" << cap.backendName() << "): "
              << desktopFrame.width << "x" << desktopFrame.height << "\n";
    cap.shutdown();

    // 7. ConfigManager Save/Load Round-Trip Test
    {
        fs::path tmpDir = fs::temp_directory_path() / "chess_overlay_test_cfg";
        std::error_code ec;
        fs::remove_all(tmpDir, ec);

        ConfigManager cm(tmpDir.string());
        OverlayConfig c1;
        if (!c1.showMistakeReason) {
            std::cerr << "[FAIL] OverlayConfig::showMistakeReason default should be true.\n";
            return 1;
        }
        c1.targetElo = 400;
        c1.arrowCount = 5;
        c1.antiObs = false;
        c1.showBoardBounds = true;
        c1.hintLadder = true;
        c1.showMistakeReason = false;
        if (!cm.saveProfile("400_elo", c1)) {
            std::cerr << "[FAIL] ConfigManager saveProfile failed.\n";
            return 1;
        }
        OverlayConfig c2;
        if (!cm.loadLastConfig(c2) || c2.targetElo != 400 || c2.arrowCount != 5 || c2.antiObs || !c2.showBoardBounds || !c2.hintLadder || c2.showMistakeReason) {
            std::cerr << "[FAIL] ConfigManager loadLastConfig mismatch.\n";
            return 1;
        }
        OverlayConfig c3;
        if (!cm.loadProfile("400_elo", c3) || c3.targetElo != 400 || !c3.hintLadder || c3.showMistakeReason || cm.listProfiles().size() != 1) {
            std::cerr << "[FAIL] ConfigManager loadProfile/listProfiles failed.\n";
            return 1;
        }
        fs::remove_all(tmpDir, ec);
        std::cout << "[PASS] ConfigManager save/load round-trip (400 Elo persisted).\n";
    }

    // 8. PgnParser Test (Castling, Captures, Disambiguation, Promotion)
    {
        const std::string testPgn = R"(
[Event "Test"]
[White "TestW"]
[Black "TestB"]
[Result "1-0"]

1. e4 e5 2. Nf3 Nc6 3. Bb5 a6 4. Ba4 Nf6 5. O-O Be7 6. d4 exd4 7. e5 Ne4 8. Nxd4 O-O 9. Nf5 d5 10. Nxe7+ Nxe7 11. c4 c6 12. cxd5 cxd5 13. Nc3 Nxc3 14. bxc3 Qa5 15. Ba3 Qxa4 16. Qxa4 1-0
)";
        ParsedGame pg;
        std::string perr;
        if (!PgnParser::parse(testPgn, pg, perr) || pg.plies.size() != 31 || pg.plies.back().san != "Qxa4") {
            std::cerr << "[FAIL] PgnParser failed: " << perr << " plies=" << pg.plies.size() << "\n";
            return 1;
        }
        std::cout << "[PASS] PgnParser parsed " << pg.plies.size() << " plies cleanly.\n";
    }

    // 9. GameAnalyzer (Stockfish Review) Test on Scholar's Mate
    {
        const std::string shortPgn = R"(
[White "Player1"]
[Black "Player2"]
[Result "1-0"]

1. e4 e5 2. Qh5 Nc6 3. Bc4 Nf6 4. Qxf7# 1-0
)";
        ParsedGame pg;
        std::string perr;
        if (!PgnParser::parse(shortPgn, pg, perr)) {
            std::cerr << "[FAIL] Short PGN parse failed: " << perr << "\n";
            return 1;
        }
        GameAnalyzer analyzer;
        analyzer.startAnalysis(sfPath, pg, 70);
        GameReviewResult rev;
        for (int i = 0; i < 120; ++i) {
            rev = analyzer.getResult();
            if (rev.complete && !rev.running) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (!rev.complete || rev.moves.size() != 7 || rev.whiteAccuracy <= 0.0 ||
            rev.moves[5].classification != MoveClass::Blunder ||
            rev.moves[6].classification != MoveClass::Best ||
            rev.moves[6].accuracy < 99.0 || rev.moves[6].winPctAfter < 100.0) {
            std::cerr << "[FAIL] GameAnalyzer Scholar's Mate test failed. complete=" << rev.complete
                      << " moves=" << rev.moves.size()
                      << " wAcc=" << rev.whiteAccuracy << "\n";
            return 1;
        }
        std::cout << "[PASS] GameAnalyzer review: WhiteAcc=" << rev.whiteAccuracy
                  << "% BlackAcc=" << rev.blackAccuracy << "% (Nf6?? + Qxf7# Best)\n";
    }

    // 10. Chess.com Live Game Fetch Test
    {
        std::string fetchedPgn, ferr;
        if (!ChessComFetcher::fetchPgnFromUrl("https://www.chess.com/game/live/190317191078", fetchedPgn, ferr)) {
            std::cerr << "[FAIL] ChessComFetcher failed: " << ferr << "\n";
            return 1;
        }
        ParsedGame pg;
        std::string perr;
        if (!PgnParser::parse(fetchedPgn, pg, perr) || pg.plies.empty()) {
            std::cerr << "[FAIL] Fetched Chess.com PGN parse failed: " << perr << "\n";
            return 1;
        }
        std::cout << "[PASS] ChessComFetcher live game fetched & parsed: "
                  << pg.white << " vs " << pg.black << " (" << pg.plies.size() << " plies)\n";
    }

    // 11. Chess.com Live Player Profile + Stats + Avatar Fetch Test
    {
        ChessComPlayerProfile prof;
        std::string profErr;
        if (!ChessComFetcher::fetchPlayerProfile("magnuscarlsen", prof, profErr) || prof.username.empty()) {
            std::cerr << "[FAIL] ChessComFetcher::fetchPlayerProfile failed: " << profErr << "\n";
            return 1;
        }
        std::cout << "[PASS] ChessComFetcher profile: " << prof.username
                  << " (Blitz=" << prof.blitzRating << ", Bullet=" << prof.bulletRating
                  << ", AvatarBytes=" << prof.avatarBytes.size() << ")\n";

        PlayerAnalyzer pa;
        pa.startAnalysis(sfPath, prof.username, 2);
        PlayerAnalysisResult pr;
        for (int i = 0; i < 400; ++i) {
            pr = pa.getResult();
            if ((pr.complete || !pr.errorMsg.empty()) && !pr.running) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (!pr.complete || pr.gamesAnalyzed == 0 || pr.avgAccuracy <= 0.0 || pr.topOpenings.empty() || pr.verdictTitle.empty()) {
            std::cerr << "[FAIL] PlayerAnalyzer failed. err=" << pr.errorMsg << " complete=" << pr.complete << "\n";
            return 1;
        }
        std::cout << "[PASS] PlayerAnalyzer: " << pr.gamesAnalyzed << " games, AvgAcc=" << pr.avgAccuracy
                  << "%, Top1=" << pr.top1MatchPct << "%, Risk=" << pr.cheatRiskScore
                  << "% (" << pr.topOpenings.front().name << ")\n";
    }

    // 12. CoachEngine Threat Detection & Sharp-Move Filtering Test
    {
        AnalysisResult res;
        res.sideToMove = 'w';
        PvLine l0, l1;
        l0.rank = 1; l0.uciMove = "c4f7"; l0.scoreCp = 120; // Sharp sacrifice into enemy king zone (attacked by black king)
        l1.rank = 2; l1.uciMove = "b1c3"; l1.scoreCp = 85;  // Safe developing move
        res.lines = {l0, l1};

        // Hanging white Knight on e4 attacked by black rook on e8 + Bxf7# sacrifice check
        const std::string threatFen = "4r1k1/5ppp/8/8/2B1N3/8/PPPP1PPP/RNBQK2R w KQ - 0 1";
        CoachDecision cd = CoachEngine::evaluate(threatFen, res, 1000, 62.0, false);
        if (!cd.active || cd.threatWarning.empty() || !cd.hasHiddenSharpMove || cd.recommendedUci != "b1c3" || cd.hiddenBestUci != "c4f7" || cd.secondUci != "c4f7") {
            std::cerr << "[FAIL] CoachEngine check failed. active=" << cd.active
                      << " threat=" << cd.threatWarning
                      << " sharp=" << cd.hasHiddenSharpMove
                      << " rec=" << cd.recommendedUci << " second=" << cd.secondUci << "\n";
            return 1;
        }
        PvLine l2;
        l2.rank = 3; l2.uciMove = "d2d3"; l2.scoreCp = 80;
        res.lines.push_back(l2);
        cd = CoachEngine::evaluate(threatFen, res, 1000, 62.0, false);
        if (cd.secondUci.empty() || cd.thirdUci.empty() || cd.thirdUci == cd.secondUci ||
            cd.thirdUci == cd.recommendedUci || cd.secondUci == cd.recommendedUci) {
            std::cerr << "[FAIL] CoachEngine: three different suggestions expected\n";
            return 1;
        }
        std::cout << "[PASS] CoachEngine: safe=" << cd.recommendedUci
                  << " hiddenSharp=" << cd.hiddenBestUci
                  << " warning='" << cd.threatWarning << "'\n";
    }

    // 13. MoveStabilizer: calm arrows, fixed Elo pick, coach lock
    {
        const std::string fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
        auto mk = [&](uint64_t id, bool done, std::vector<std::pair<std::string, int>> mv) {
            AnalysisResult r;
            r.fen = fen; r.searchId = id; r.complete = done; r.searching = !done; r.maxDepth = 14;
            for (auto& [uci, cp] : mv) {
                PvLine l; l.uciMove = uci; l.scoreCp = cp; l.rank = static_cast<int>(r.lines.size()) + 1;
                r.lines.push_back(l);
            }
            return r;
        };
        auto fail = [](const char* what) { std::cerr << "[FAIL] MoveStabilizer: " << what << "\n"; return 1; };

        MoveStabilizer st;
        if (st.update(fen, mk(1, false, {{"e2e4", 30}, {"d2d4", 28}, {"g1f3", 20}}), 3000, 2)[0].uciMove != "e2e4") return fail("initial #1");
        auto close = st.update(fen, mk(1, false, {{"d2d4", 35}, {"e2e4", 30}, {"g1f3", 29}}), 3000, 2);
        if (close.size() != 2 || close[0].uciMove != "e2e4" || close[1].uciMove != "d2d4") return fail("near-equal moves must not swap");
        if (st.update(fen, mk(1, true, {{"d2d4", 90}, {"e2e4", 30}, {"g1f3", 29}}), 3000, 2)[0].uciMove != "d2d4") return fail("clearly better move must take over");

        MoveStabilizer lv;
        if (!lv.update(fen, mk(1, false, {{"e2e4", 30}, {"a2a3", -40}}), 750, 1).empty()) return fail("Elo pick shown before search end");
        const std::string pick = lv.update(fen, mk(1, true, {{"e2e4", 30}, {"g1f3", 5}, {"a2a3", -40}, {"f2f3", -100}, {"g2g4", -900}}), 750, 1)[0].uciMove;
        if (pick == "g2g4") return fail("Elo pick exceeded the allowed loss");
        for (uint64_t id = 2; id < 10; ++id) {
            const int d = (id % 2) ? 12 : -12;
            if (lv.update(fen, mk(id, true, {{"g1f3", 5 + d}, {"e2e4", 30}, {"f2f3", -100 + d}, {"a2a3", -40 - d}}), 750, 1)[0].uciMove != pick) return fail("Elo pick changed on re-search");
        }

        if (lv.update(fen, mk(10, true, {{"b1c3", 28}, {"d2d4", 25}}), 750, 1)[0].uciMove != pick) return fail("Elo pick lost when it left the top lines");

        MoveStabilizer co;
        if (co.updateCoach(fen, mk(1, false, {{"e2e4", 30}, {"d2d4", 28}}), 550, 52.0, false).active) return fail("coach decided before search end");
        const std::string cm = co.updateCoach(fen, mk(1, true, {{"e2e4", 30}, {"d2d4", 28}}), 550, 52.0, false).recommendedUci;
        if (cm.empty() || co.updateCoach(fen, mk(2, true, {{"d2d4", 31}, {"e2e4", 29}}), 550, 52.0, false).recommendedUci != cm) return fail("coach move changed on re-search");
        std::cout << "[PASS] MoveStabilizer: calm order, fixed 750-Elo pick=" << pick << ", coach lock=" << cm << "\n";
    }

    // 14. A reply that interrupts the running search must still end with arrows for the new position
    {
        StockfishUCI eng;
        if (!eng.start(sfPath)) {
            std::cerr << "[FAIL] Interrupted search: engine did not start\n";
            return 1;
        }
        eng.configure(2, 64, false, 3000, 20, 8, 10);
        const std::string fens[2] = {
            "rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2",
            "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3"
        };
        for (int i = 0; i < 6; ++i) {
            eng.analyzeFen(fens[i % 2], 18, 400, false, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(60 + 40 * i));
            const std::string& next = fens[(i + 1) % 2];
            eng.analyzeFen(next, 18, 200, false, false);
            AnalysisResult r;
            for (int t = 0; t < 200; ++t) {
                r = eng.getResult();
                if (!r.searching) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            MoveStabilizer st;
            if (!r.complete || r.fen != next || st.update(next, r, 750, 3).size() != 3) {
                std::cerr << "[FAIL] Interrupted search left no arrows (round " << i << ")\n";
                return 1;
            }
        }
        std::cout << "[PASS] Interrupted search still gives arrows for the new position\n";
    }

    // 15. An interrupted search followed by a known position, and searching ahead in the background
    {
        StockfishUCI eng;
        auto fail = [](const char* what) { std::cerr << "[FAIL] Search ahead: " << what << "\n"; return 1; };
        if (!eng.start(sfPath)) return fail("engine did not start");
        eng.configure(2, 64, false, 3000, 20, 8, 10);
        auto wait = [&](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
        BoardState st = BoardState::startingPosition(), after, reply;
        if (!st.afterMove("e2e4", after) || !after.afterMove("e7e5", reply)) return fail("could not play e4 e5");
        const std::string a = st.toFen(), b = after.toFen(), c = reply.toFen();
        eng.analyzeFen(a, 18, 80, false, true);
        for (int t = 0; t < 200 && eng.getResult().searching; ++t) wait(5);
        for (int i = 0; i < 5; ++i) {
            eng.analyzeFen(b, 18, 400, false, false);
            wait(40);
            eng.analyzeFen(a, 18, 80, false, true);
            wait(40);
            AnalysisResult r = eng.getResult();
            if (r.fen != a || !r.complete || r.lines.empty()) return fail("known position lost its result");
        }
        for (int t = 0; t < 200 && !eng.analyzeBackground(c, 100); ++t) wait(5);
        wait(20);
        if (eng.getResult().fen != a || !eng.getResult().complete) return fail("background search replaced the shown result");
        AnalysisResult ready;
        for (int t = 0; t < 200 && !eng.cachedResult(c, ready); ++t) wait(5);
        eng.analyzeFen(c, 18, 400, false, true);
        if (!eng.getResult().complete || eng.getResult().lines.size() != 8) return fail("prepared answer was not instant");
        eng.configure(2, 64, false, 3000, 20, 8, 10);
        if (!eng.cachedResult(c, ready)) return fail("unchanged settings wiped the prepared answers");
        std::cout << "[PASS] Known positions keep their result, prepared answers are instant\n";
    }

    // 16. Two moves in one jump, special moves and live grading
    {
        auto fail = [](const char* what) { std::cerr << "[FAIL] Live game: " << what << "\n"; return 1; };
        struct Pair { const char* fen; const char* m1; const char* m2; };
        const Pair pairs[] = {
            {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", "e2e4", "e7e5"},
            {"rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2", "e4d5", "d8d5"},          // recapture on one square
            {"r3k2r/pppq1ppp/8/8/8/8/PPPQ1PPP/R3K2R w KQkq - 0 1", "e1g1", "e8c8"},                      // both castle
            {"rnbqkbnr/ppp1pppp/8/8/3pP3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 3", "d4e3", "f2e3"}             // en passant
        };
        for (const auto& p : pairs) {
            BoardState s0, s1, s2, mid, end;
            bool two = false;
            BoardState::fromFen(p.fen, s0);
            if (!s0.afterMove(p.m1, s1) || !s1.afterMove(p.m2, s2)) return fail(p.fen);
            if (!BoardState::explain(s0, s2.board, end, two, mid) || !two || mid.toFen() != s1.toFen() || end.toFen() != s2.toFen()) return fail(p.m1);
            if (!BoardState::explain(s0, s1.board, end, two, mid) || two || end.toFen() != s1.toFen()) return fail("single move not explained");
            ParsedGame g;
            recordLivePly(s0, s1, g);
            recordLivePly(s1, s2, g);
            if (g.plies.size() != 2 || g.plies[0].uci != p.m1 || g.plies[1].uci != p.m2) return fail("recorded moves differ");
        }
        BoardState s, n;
        BoardState::fromFen("4k3/P7/8/8/8/8/8/R3K3 w - - 0 1", s);
        if (!s.afterMove("a7a8n", n) || n.board[0][0] != 'N') return fail("promotion");
        if (s.afterMove("e1c1", n) || s.afterMove("a1a8", n) || s.afterMove("e8e7", n)) return fail("illegal move accepted");

        ParsedGame g;
        BoardState s0 = BoardState::startingPosition(), s1;
        s0.afterMove("g2g4", s1);
        recordLivePly(s0, s1, g);
        LiveReview rev;
        rev.addMove(g.plies[0]);
        const LiveReview::Lookup look = [&](const std::string& f, AnalysisResult& r) {
            PvLine l;
            l.uciMove = f == s0.toFen() ? "e2e4" : "d7d5";
            l.scoreCp = f == s0.toFen() ? 30 : 150;
            r.lines = {l};
            return true;
        };
        if (!rev.update(look) || rev.last().cls != MoveClass::Mistake || rev.gradedMoves(true) != 1 || rev.gradedMoves(false) != 0) return fail("grading");

        AnalysisResult mine, theirs;
        PvLine m, t;
        m.uciMove = "a2a3"; m.scoreCp = 20; t.uciMove = "h4e1"; t.scoreCp = 60;
        mine.lines = {m}; theirs.lines = {t};
        if (!seriousThreat(mine, theirs).empty()) return fail("a mere tempo shown as a threat");
        theirs.lines[0].scoreCp = 480;
        if (seriousThreat(mine, theirs) != "h4e1") return fail("threat missed");
        std::cout << "[PASS] Live game: double moves split, special moves, grading and threats\n";
    }

    // 17. Hint Ladder: stage resets, no leaks below stage 3, full at stage 3, off unchanged, all hintIdea categories
    {
        auto fail = [](const char* what) { std::cerr << "[FAIL] HintLadder: " << what << "\n"; return 1; };

        // 17a. Stage reset rules
        HintLadderState hl;
        const std::string f1 = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
        const std::string f1Later = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 4 19";
        const std::string f1Black = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1";
        const std::string f2 = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1";

        hl.sync(false, f1);
        if (hl.advance(true) || hl.stage() != 0) return fail("advanced while disabled");
        hl.sync(true, f1);
        if (hl.stage() != 0) return fail("not 0 when turned on");
        if (hl.advance(false) || hl.stage() != 0) return fail("advanced when not ready");
        if (!hl.advance(true) || hl.stage() != 1) return fail("failed 0->1");
        hl.sync(true, f1Later);
        if (hl.stage() != 1) return fail("reset on same positionKey");
        hl.sync(true, "");
        hl.sync(true, f1);
        if (hl.stage() != 1) return fail("reset by a momentary unreadable board");
        if (!hl.advance(true) || hl.stage() != 2) return fail("failed 1->2");
        if (!hl.advance(true) || hl.stage() != 3) return fail("failed 2->3");
        if (hl.advance(true) || hl.stage() != 3) return fail("advanced past stage 3");

        hl.sync(true, f1Black);
        if (hl.stage() != 0) return fail("did not reset on side-to-move change");
        hl.advance(true);
        hl.advance(true);
        hl.sync(true, f2);
        if (hl.stage() != 0) return fail("did not reset on piece change");
        hl.advance(true);
        hl.advance(true);
        hl.sync(false, f2);
        hl.sync(true, f2);
        if (hl.stage() != 0) return fail("did not reset when switched back on");

        // 17b. Filtering: no leak below stage 3, full at stage 3, off unchanged
        const std::string testFen = "4r1k1/5ppp/8/8/2B1N3/8/PPPP1PPP/RNBQK2R w KQ - 0 1";
        AnalysisResult raw;
        raw.fen = testFen;
        raw.sideToMove = 'w';
        raw.complete = true;
        raw.bestMove = "c4f7";
        PvLine l0, l1;
        l0.rank = 1; l0.uciMove = "c4f7"; l0.pv = "c4f7 g8f7 e4d6"; l0.scoreCp = 120;
        l0.hasWdl = true; l0.wdlWin = 620; l0.wdlDraw = 280; l0.wdlLoss = 100;
        l1.rank = 2; l1.uciMove = "b1c3"; l1.pv = "b1c3 d7d6"; l1.scoreCp = 85;
        l1.hasWdl = true; l1.wdlWin = 560; l1.wdlDraw = 320; l1.wdlLoss = 120;
        raw.lines = {l0, l1};

        const CoachDecision coachDec = CoachEngine::evaluate(testFen, raw, 1000, 62.0, false);
        const std::vector<std::string> forbidden = {"b1c3", "c4f7", "e4d6", "d7d6"};
        auto hasLeak = [&](const HintFilterOutput& o) -> bool {
            auto checkStr = [&](const std::string& s) {
                for (const auto& bad : forbidden) {
                    if (s.find(bad) != std::string::npos) return true;
                }
                return false;
            };
            if (checkStr(o.analysis.bestMove)) return true;
            for (const auto& ln : o.analysis.lines) {
                if (checkStr(ln.uciMove) || checkStr(ln.pv)) return true;
            }
            for (const auto& ln : o.displayLines) {
                if (checkStr(ln.uciMove) || checkStr(ln.pv)) return true;
            }
            if (checkStr(o.coachDecision.recommendedUci) || checkStr(o.coachDecision.secondUci) ||
                checkStr(o.coachDecision.thirdUci) || checkStr(o.coachDecision.hiddenBestUci) ||
                checkStr(o.coachDecision.headline) || checkStr(o.coachDecision.coachNote) ||
                checkStr(o.coachDecision.threatWarning)) {
                return true;
            }
            if (checkStr(o.hint.idea) || checkStr(o.hint.fromSquare)) return true;
            return false;
        };

        for (bool coachMode : {false, true}) {
            HintFilterInput in;
            in.currentFen = testFen;
            in.coachMode = coachMode;
            in.analysis = raw;
            in.coachDecision = coachDec;
            in.displayLines = {l1, l0}; // Best suggestion is "b1c3" in both modes

            // Off = unchanged
            const HintFilterOutput off = applyHintLadder(in, false, 0);
            if (off.hint.enabled || off.hint.ready || !off.hint.idea.empty() || !off.hint.fromSquare.empty() ||
                off.displayLines.size() != 2 || off.displayLines[0].uciMove != "b1c3" ||
                off.analysis.bestMove != "c4f7" || off.analysis.lines[0].pv != l0.pv ||
                !off.coachDecision.active || off.coachDecision.recommendedUci != "b1c3") {
                return fail("ladder off altered data");
            }

            // Stages 0..2: zero leak, scores & threatWarning preserved
            for (int st = 0; st < 3; ++st) {
                const HintFilterOutput o = applyHintLadder(in, true, st);
                if (!o.hint.enabled || !o.hint.ready || o.hint.stage != st) return fail("hint metadata wrong");
                if (hasLeak(o)) return fail("move leaked below stage 3");
                if (!o.displayLines.empty() || o.coachDecision.active) return fail("displayLines or coach active below stage 3");
                if (!o.coachDecision.headline.empty() || !o.coachDecision.coachNote.empty() ||
                    !o.coachDecision.hiddenBestUci.empty()) return fail("coach text leaked below stage 3");
                if (o.coachDecision.threatWarning != coachDec.threatWarning) return fail("threatWarning lost");
                if (o.analysis.lines.size() != 2 || o.analysis.lines[0].scoreCp != 120 || !o.analysis.lines[0].hasWdl) {
                    return fail("eval scores/WDL lost");
                }
                if (st == 0 && (!o.hint.idea.empty() || !o.hint.fromSquare.empty())) return fail("stage 0 revealed hint");
                if (st == 1 && (o.hint.idea.empty() || !o.hint.fromSquare.empty())) return fail("stage 1 idea/square wrong");
                if (st == 2 && (o.hint.idea.empty() || o.hint.fromSquare != "b1")) return fail("stage 2 square wrong");
                if (o.hint.idea.find("b1") != std::string::npos || o.hint.idea.find("c3") != std::string::npos) {
                    return fail("stage idea named a square");
                }
            }

            // Stage 3: full data restored
            const HintFilterOutput s3 = applyHintLadder(in, true, 3);
            if (!s3.hint.enabled || !s3.hint.ready || s3.hint.stage != 3 ||
                s3.displayLines.size() != 2 || s3.displayLines[0].uciMove != "b1c3" ||
                s3.analysis.bestMove != "c4f7" || s3.analysis.lines[0].pv != l0.pv ||
                !s3.coachDecision.active || s3.coachDecision.recommendedUci != "b1c3" ||
                s3.coachDecision.coachNote != coachDec.coachNote) {
                return fail("stage 3 missing full data");
            }
        }

        // Changing suggestion on the same position at stage 2 follows the new move
        {
            HintFilterInput in;
            in.currentFen = testFen;
            in.coachMode = false;
            in.analysis = raw;
            PvLine saveLine;
            saveLine.rank = 1; saveLine.uciMove = "e4c3"; saveLine.scoreCp = 90;
            in.displayLines = {saveLine};
            const HintFilterOutput followed = applyHintLadder(in, true, 2);
            if (followed.hint.fromSquare != "e4" || followed.hint.idea.find("kurtar") == std::string::npos) {
                return fail("stage 2 did not follow changed suggestion");
            }
        }

        // 17c. hintIdea for every category in priority order
        struct IdeaCase {
            const char* name;
            const char* fen;
            const char* uci;
            bool mate;
            const char* mustContain;
            const char* mustNotContain;
        };
        const IdeaCase cases[] = {
            {"mate",        "6k1/5ppp/8/8/8/8/5PPP/4R1K1 w - - 0 1",                             "e1e8",  true,  "mat",          nullptr},
            {"castling",    "r3k2r/pppq1ppp/2np1n2/2b1p3/2B1P3/2NP1N2/PPPQ1PPP/R3K2R w KQkq - 0 8", "e1g1", false, "Rok",       nullptr},
            {"promotion",   "4k3/P7/8/8/8/8/8/4K3 w - - 0 1",                                     "a7a8q", false, "terfi",       nullptr},
            {"saveHanging", "4r1k1/5ppp/8/8/4N3/8/5PPP/6K1 w - - 0 1",                            "e4c3",  false, "kurtar",      nullptr},
            {"capHanging",  "6k1/5ppp/8/3n4/8/8/5PPP/3R2K1 w - - 0 1",                            "d1d5",  false, "boştaki",     nullptr},
            {"capOther",    "6k1/5ppp/4p3/3n4/2P5/8/5PPP/6K1 w - - 0 1",                          "c4d5",  false, "almayı",      "boştaki"},
            {"check",       "6k1/5pp1/7p/8/8/8/5PPP/4R1K1 w - - 0 1",                             "e1e8",  false, "Şah çek",     nullptr},
            {"devKnight",   "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 1",         "g1f3",  false, "Atını oyuna", nullptr},
            {"devBishop",   "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 1",         "f1c4",  false, "Filini oyuna",nullptr},
            {"capOverSave", "r4rk1/1pBnqppp/2n5/pBp5/3pP3/P4b2/1PQ2PPP/2RR2K1 w - - 0 17",        "g2f3",  false, "filini al",   "kurtar"},
            {"attack",      "6k1/5ppp/8/3r4/8/8/4BPPP/6K1 w - - 0 1",                            "e2f3",  false, "kalesini tehdit", nullptr},
            {"rook",        "4k3/ppp2ppp/8/8/8/8/PPP2PPP/R3K2R w KQ - 0 1",                       "a1d1",  false, "Kaleni",      nullptr},
            {"centrePawn",  "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",           "e2e4",  false, "Merkezde",    nullptr},
            {"endgameKing", "4k3/5ppp/8/8/8/8/5PPP/4K3 w - - 0 1",                                "e1e2",  false, "Oyun sonunda",nullptr},
            {"fallback",    "r1bqkbnr/pppppppp/2n5/8/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3",     "a2a3",  false, "Konumunu",    nullptr},
        };
        for (const auto& tc : cases) {
            BoardState bs;
            if (!BoardState::fromFen(tc.fen, bs)) return fail(tc.name);
            const std::string idea = hintIdea(bs, tc.uci, tc.mate);
            const std::string fromSq = std::string(tc.uci).substr(0, 2);
            const std::string toSq = std::string(tc.uci).substr(2, 2);
            if (idea.find(tc.mustContain) == std::string::npos ||
                (tc.mustNotContain && idea.find(tc.mustNotContain) != std::string::npos) ||
                idea.find(fromSq) != std::string::npos ||
                idea.find(toSq) != std::string::npos) {
                std::cerr << "[FAIL] HintLadder hintIdea(" << tc.name << ") got: " << idea << "\n";
                return 1;
            }
        }
        std::cout << "[PASS] HintLadder: resets, leak-free filtering, stage 3 restore, all hintIdea categories\n";
    }

    // 18. Mistake Practice ("Hata tekrarı"): recording, store, spaced repetition, judging, blackout
    {
        auto fail = [](const char* what) { std::cerr << "[FAIL] MistakePractice: " << what << "\n"; return 1; };

        // 18a. Recording: user's side only, right data, good moves & invalid lines filtered
        {
            BoardState s0 = BoardState::startingPosition(), s1, s2;
            s0.afterMove("g2g4", s1); // White blunder
            s1.afterMove("e7e5", s2); // Black good reply
            BoardState s3;
            s2.afterMove("f2f3", s3); // White blunder #2

            ParsedGame g;
            recordLivePly(s0, s1, g);
            recordLivePly(s1, s2, g);
            recordLivePly(s2, s3, g);

            const LiveReview::Lookup look = [&](const std::string& f, AnalysisResult& r) {
                if (f == s0.toFen()) {
                    PvLine l0, lBad1, lBad2, l1;
                    l0.rank = 1; l0.uciMove = "e2e4"; l0.scoreCp = 30;
                    lBad1.rank = 2; lBad1.uciMove = ""; lBad1.scoreCp = 25;
                    lBad2.rank = 3; lBad2.uciMove = "e2e5"; lBad2.scoreCp = 24; // Illegal
                    l1.rank = 4; l1.uciMove = "d2d4"; l1.scoreCp = 10;
                    r.lines = {l0, lBad1, lBad2, l1};
                    return true;
                }
                if (f == s1.toFen()) {
                    PvLine l0;
                    l0.rank = 1; l0.uciMove = "e7e5"; l0.scoreCp = 350; // White lost huge win%
                    r.lines = {l0};
                    return true;
                }
                if (f == s2.toFen()) {
                    PvLine l0;
                    l0.rank = 1; l0.uciMove = "d2d4"; l0.scoreCp = -250;
                    r.lines = {l0};
                    return true;
                }
                if (f == s3.toFen()) {
                    PvLine l0;
                    l0.rank = 1; l0.uciMove = "d8h4"; l0.isMate = true; l0.mateIn = 1;
                    r.lines = {l0};
                    return true;
                }
                return false;
            };

            LiveReview rev;
            rev.addMove(g.plies[0]); // White blunder
            rev.addMove(g.plies[1]); // Black best move
            if (!rev.update(look, 'w')) return fail("LiveReview update(w) failed");
            auto mW = rev.takeMistakes();
            if (mW.size() != 1) return fail("expected exactly 1 mistake for White");
            if (!rev.takeMistakes().empty()) return fail("takeMistakes did not drain");
            if (mW[0].beforeFen != s0.toFen() || mW[0].playedUci != "g2g4" ||
                mW[0].cls != MoveClass::Blunder || mW[0].winLoss <= 20.0 ||
                mW[0].lines.size() != 2 || mW[0].lines[0].uci != "e2e4" ||
                mW[0].lines[1].uci != "d2d4" || mW[0].lines[0].loss != 0.0 || mW[0].lines[1].loss <= 0.0 ||
                mW[0].bestWinPct <= 50.0) {
                return fail("recorded mistake data mismatch");
            }

            // Opponent blunder must NOT be recorded when userSide is Black
            LiveReview revOpp;
            revOpp.addMove(g.plies[0]); // White blunder, but user is Black
            if (!revOpp.update(look, 'b') || !revOpp.takeMistakes().empty()) {
                return fail("opponent blunder was recorded");
            }

            // Good move by user must NOT be recorded
            LiveReview revGood;
            revGood.addMove(g.plies[1]); // Black best move, user is Black
            if (!revGood.update(look, 'b') || !revGood.takeMistakes().empty()) {
                return fail("good move was recorded");
            }

            // Mistake (10 < loss <= 20) by Black when userSide is Black must be recorded as MoveClass::Mistake
            {
                BoardState b0 = BoardState::startingPosition(), b1, b2;
                b0.afterMove("e2e4", b1);
                b1.afterMove("a7a6", b2);
                ParsedGame bg;
                recordLivePly(b0, b1, bg);
                recordLivePly(b1, b2, bg);
                const LiveReview::Lookup mistakeLook = [&](const std::string& f, AnalysisResult& r) {
                    if (f == b1.toFen()) {
                        PvLine l0, l1;
                        l0.rank = 1; l0.uciMove = "e7e5"; l0.scoreCp = 0;    // 50.0%
                        l1.rank = 2; l1.uciMove = "a7a6"; l1.scoreCp = -170; // ~34.8%, loss ~15.2% -> Mistake
                        r.lines = {l0, l1};
                        return true;
                    }
                    return false;
                };
                LiveReview revMistake;
                revMistake.addMove(bg.plies[1]);
                if (!revMistake.update(mistakeLook, 'b')) return fail("Mistake update(b) failed");
                auto mB = revMistake.takeMistakes();
                if (mB.size() != 1 || mB[0].cls != MoveClass::Mistake || mB[0].playedUci != "a7a6") {
                    return fail("Black Mistake not recorded with MoveClass::Mistake");
                }
            }

            // Invalid/empty engine lines or illegal played move must NOT be recorded
            LiveReview revBad;
            PlyRecord badPly = g.plies[0];
            badPly.uci = "h1h8"; // Illegal and not in before.lines -> evaluates as Blunder, rejected by afterMove
            revBad.addMove(badPly);
            revBad.update(look, 'w');
            if (!revBad.takeMistakes().empty()) return fail("illegal played move was recorded");

            LiveReview revNoLines;
            revNoLines.addMove(g.plies[0]);
            const LiveReview::Lookup badLinesLook = [&](const std::string& f, AnalysisResult& r) {
                if (f == s0.toFen()) {
                    PvLine bad; bad.uciMove = "a1a8"; bad.scoreCp = 30; // Illegal line only
                    r.lines = {bad};
                    return true;
                }
                return look(f, r);
            };
            revNoLines.update(badLinesLook, 'w');
            if (!revNoLines.takeMistakes().empty()) return fail("record without valid lines was stored");

            // Fallback when mySideOf == 0 (myColor == 3): use bottom side
            OverlayConfig bothCfg;
            bothCfg.myColor = 3;
            bothCfg.flipped = false;
            char side = mySideOf(bothCfg);
            if (side == 0) side = bothCfg.flipped ? 'b' : 'w';
            if (side != 'w') return fail("myColor==3 unflipped fallback not white");
            bothCfg.flipped = true;
            side = mySideOf(bothCfg);
            if (side == 0) side = bothCfg.flipped ? 'b' : 'w';
            if (side != 'b') return fail("myColor==3 flipped fallback not black");
        }

        // 18b & 18c. MistakeBook: round-trip, broken lines, unreadable file, duplicates, 200 limit, spaced repetition
        {
            fs::path tmpDir = fs::temp_directory_path() / "chess_overlay_test_mistakes";
            std::error_code ec;
            fs::remove_all(tmpDir, ec);
            fs::create_directories(tmpDir, ec);

            const fs::path bookPath = tmpDir / "hata_tekrari.txt";
            const int64_t T = 1700000000;

            MistakeSample sA;
            sA.beforeFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
            sA.playedUci = "g2g4";
            sA.cls = MoveClass::Blunder;
            sA.winLoss = 25.0;
            sA.bestWinPct = 53.0;
            sA.lines = {{"e2e4", 0.0}, {"d2d4", 1.2}};

            MistakeSample sB;
            sB.beforeFen = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1";
            sB.playedUci = "f7f5";
            sB.cls = MoveClass::Mistake;
            sB.winLoss = 14.0;
            sB.bestWinPct = 49.0;
            sB.lines = {{"e7e5", 0.0}, {"c7c5", 0.8}};

            {
                MistakeBook book(bookPath.string());
                if (book.readFailed()) return fail("fresh MistakeBook marked readFailed");
                if (!book.addMistake(sA, T) || !book.addMistake(sB, T)) return fail("addMistake failed");
                if (book.totalCount() != 2 || book.dueCount(T) != 2 || book.learnedCount() != 0) {
                    return fail("initial counts wrong");
                }

                // Duplicate with different move counters raises seen and makes it due now
                MistakeSample sADup = sA;
                sADup.beforeFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 4 12";
                if (!book.addMistake(sADup, T + 10)) return fail("duplicate addMistake failed");
                if (book.totalCount() != 2) return fail("duplicate created second record");
                auto recs = book.allRecords();
                auto itA = std::find_if(recs.begin(), recs.end(),
                    [&](const MistakeRecord& r) { return r.key == StockfishUCI::positionKey(sA.beforeFen); });
                if (itA == recs.end() || itA->seen != 2 || itA->dueAt != T + 10) {
                    return fail("duplicate did not bump seen/dueAt");
                }
            }

            // Round-trip reload + broken lines tolerance
            {
                std::ofstream app(bookPath, std::ios::app | std::ios::binary);
                app << "this is a broken line\n";
                app << "invalid_fen\tg2g4\t8\t25.0\t53.0\t0\t1\t0\t100\t100\t99\te2e4:0.0\n";
                app << sA.beforeFen << "\tg2g4\t8\t250.0\t53.0\t0\t1\t9\t100\t100\t99\te2e4:0.0\n"; // out-of-range
            }
            {
                MistakeBook reloaded(bookPath.string());
                if (reloaded.readFailed() || reloaded.totalCount() != 2) {
                    return fail("round-trip with broken lines failed");
                }
                MistakeRecord picked;
                if (!reloaded.pickDue(T + 10, picked) || picked.key != StockfishUCI::positionKey(sB.beforeFen)) {
                    return fail("expected sB due before sA (dueAt T < T+10)");
                }
            }

            // Unreadable file must NEVER be overwritten
            {
                const fs::path lockedPath = tmpDir / "locked.txt";
                const std::string sentinel = "DO_NOT_OVERWRITE_SENTINEL\n";
                {
                    std::ofstream out(lockedPath, std::ios::binary | std::ios::trunc);
                    out << sentinel;
                }
                HANDLE hLock = CreateFileW(
                    lockedPath.c_str(),
                    GENERIC_READ | GENERIC_WRITE,
                    0, // Exclusive lock: no read/write sharing
                    nullptr,
                    OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL,
                    nullptr
                );
                if (hLock == INVALID_HANDLE_VALUE) return fail("could not lock test file");
                MistakeBook lockedBook(lockedPath.string());
                const bool failedRead = lockedBook.readFailed();
                const bool saved = lockedBook.addMistake(sA, T);
                CloseHandle(hLock);
                std::ifstream in(lockedPath, std::ios::binary);
                std::ostringstream ss;
                ss << in.rdbuf();
                const std::string contents = ss.str();
                if (!failedRead || saved || contents != sentinel) {
                    return fail("unreadable file was overwritten or not detected");
                }
            }

            // Level and due rules with fake times
            {
                MistakeBook sr((tmpDir / "sr.txt").string());
                sr.addMistake(sA, T);
                sr.addMistake(sB, T);
                const std::string keyA = StockfishUCI::positionKey(sA.beforeFen);
                const std::string keyB = StockfishUCI::positionKey(sB.beforeFen);

                MistakeRecord p;
                if (!sr.pickDue(T, p) || p.key != keyA) return fail("sr initial pick should be A");

                // Wrong try puts A to level 0, due now, behind B
                sr.recordFailure(keyA, T);
                if (sr.dueCount(T) != 2 || !sr.pickDue(T, p) || p.key != keyB) {
                    return fail("failed record not moved behind other due records");
                }

                // Hint solve on B: does not raise level, due in 1 day
                sr.recordSuccess(keyB, T, true);
                if (sr.dueCount(T) != 1 || sr.nextDueTime(T) != T) return fail("after hint solve on B, A should be due");
                {
                    auto recs = sr.allRecords();
                    auto itB = std::find_if(recs.begin(), recs.end(), [&](const MistakeRecord& r) { return r.key == keyB; });
                    if (itB == recs.end() || itB->level != 0 || itB->dueAt != T + MistakeBook::kSecondsPerDay) {
                        return fail("hint solve changed level or wrong dueAt");
                    }
                }

                // Clean solves on A: 1, 3, 7, 21 days; level 4 = learned, not asked again
                const int expectedDays[4] = {1, 3, 7, 21};
                int64_t curT = T;
                for (int step = 0; step < 4; ++step) {
                    if (!sr.recordSuccess(keyA, curT, false)) return fail("recordSuccess failed");
                    const int64_t expectedDue = curT + static_cast<int64_t>(expectedDays[step]) * MistakeBook::kSecondsPerDay;
                    auto recs = sr.allRecords();
                    auto itA = std::find_if(recs.begin(), recs.end(), [&](const MistakeRecord& r) { return r.key == keyA; });
                    if (itA == recs.end() || itA->level != step + 1 || itA->dueAt != expectedDue) {
                        return fail("spaced repetition interval mismatch");
                    }
                    if (step < 3) {
                        if (sr.dueCount(expectedDue - 1) != (expectedDue - 1 >= T + MistakeBook::kSecondsPerDay ? 1 : 0)) {
                            return fail("record became due too early");
                        }
                    }
                    curT = expectedDue;
                }
                if (sr.learnedCount() != 1) return fail("level 4 not counted as learned");
                // Even 1000 days later, learned A must not be picked
                sr.remove(keyB);
                if (sr.dueCount(curT + 1000 * MistakeBook::kSecondsPerDay) != 0 ||
                    sr.pickDue(curT + 1000 * MistakeBook::kSecondsPerDay, p)) {
                    return fail("learned level-4 position was asked again");
                }
            }

            // 200-record limit: drop solved-most / oldest first
            {
                MistakeBook lim((tmpDir / "limit.txt").string());
                std::vector<std::string> keys;
                int64_t ts = T;
                // Generate 205 distinct legal FENs with white king a1, black king h8, white rook + black rook
                for (int wr = 0; wr < 8 && keys.size() < 205; ++wr) {
                    for (int wc = 0; wc < 8 && keys.size() < 205; ++wc) {
                        if (wr == 7 && wc == 0) continue; // White king
                        if (wr == 0 && wc == 7) continue; // Black king
                        if (wr == 0 || wc == 7) continue; // Avoid giving check to black king on h8
                        for (int bc = 0; bc < 7 && keys.size() < 205; ++bc) {
                            int br = 4;
                            if (br == wr && bc == wc) continue;
                            BoardState bs;
                            for (int r = 0; r < 8; ++r)
                                for (int c = 0; c < 8; ++c) bs.board[r][c] = '.';
                            bs.board[7][0] = 'K';
                            bs.board[0][7] = 'k';
                            bs.board[wr][wc] = 'R';
                            bs.board[br][bc] = 'n';
                            bs.sideToMove = 'w';
                            bs.castling = "-";
                            if (!bs.validateForStockfish().valid) continue;
                            auto targets = legalTargetsFrom(bs, 7, 0);
                            if (targets.empty()) continue;
                            std::string move = {
                                'a', '1',
                                static_cast<char>('a' + targets[0].second),
                                static_cast<char>('8' - targets[0].first)
                            };
                            MistakeSample ms;
                            ms.beforeFen = bs.toFen();
                            ms.playedUci = move;
                            ms.cls = MoveClass::Mistake;
                            ms.winLoss = 12.0;
                            ms.bestWinPct = 90.0;
                            ms.lines = {{move, 0.0}};
                            if (!lim.addMistake(ms, ts)) return fail("limit addMistake failed");
                            const std::string k = StockfishUCI::positionKey(ms.beforeFen);
                            keys.push_back(k);
                            // Promote key #50 to level 4 (learned) and key #60 to level 2
                            if (keys.size() == 51) {
                                for (int s = 0; s < 4; ++s) lim.recordSuccess(k, ts, false);
                            } else if (keys.size() == 61) {
                                for (int s = 0; s < 2; ++s) lim.recordSuccess(k, ts, false);
                            }
                            ts += 10;
                        }
                    }
                }
                if (keys.size() != 205 || lim.totalCount() != static_cast<int>(MistakeBook::kMaxRecords)) {
                    return fail("200-record cap not enforced");
                }
                auto hasKey = [&](const std::string& k) {
                    auto all = lim.allRecords();
                    return std::any_of(all.begin(), all.end(), [&](const MistakeRecord& r) { return r.key == k; });
                };
                // Solved-most (#50 level 4, #60 level 2) and oldest level-0 (#0, #1, #2) must be dropped; newest kept
                if (hasKey(keys[50]) || hasKey(keys[60]) || hasKey(keys[0]) || hasKey(keys[1]) || hasKey(keys[2]) ||
                    !hasKey(keys[3]) || !hasKey(keys.back())) {
                    return fail("eviction did not drop solved-most / oldest first");
                }
            }

            fs::remove_all(tmpDir, ec);
        }

        // 18d. Judging every outcome
        {
            MistakeRecord rec;
            rec.beforeFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
            rec.playedUci = "g2g4";
            rec.bestWinPct = 53.0;
            rec.lines = {{"e2e4", 0.0}, {"d2d4", 4.5}, {"h2h4", 6.5}};

            if (judgePracticeTry(rec, "e2e5").verdict != TryVerdict::Illegal) return fail("illegal not rejected");
            auto jBest = judgePracticeTry(rec, "e2e4");
            if (jBest.verdict != TryVerdict::Right || !jBest.isBest) return fail("best move not Right+isBest");
            auto jGood = judgePracticeTry(rec, "d2d4");
            if (jGood.verdict != TryVerdict::Right || jGood.isBest) return fail("good move not Right+!isBest");
            if (judgePracticeTry(rec, "h2h4").verdict != TryVerdict::Wrong) return fail("losing stored move not Wrong");
            // Unstored move when worst stored > 5.0 -> Wrong
            if (judgePracticeTry(rec, "g1f3").verdict != TryVerdict::Wrong) return fail("unstored with worst>5 not Wrong");

            // Unstored move when worst stored <= 5.0 -> Unknown
            rec.lines = {{"e2e4", 0.0}, {"d2d4", 3.0}};
            auto jUnk = judgePracticeTry(rec, "g1f3");
            if (jUnk.verdict != TryVerdict::Unknown || jUnk.afterFen.empty()) return fail("unstored with worst<=5 not Unknown");

            // judgePracticeReply: loss = bestWinPct - (100 - replyWinPct)
            AnalysisResult replyGood;
            PvLine r1; r1.uciMove = "d7d5"; r1.scoreCp = 0; // replyWinPct = 50 -> playedWinPct = 50 -> loss = 3.0 <= 5.0
            replyGood.lines = {r1};
            if (judgePracticeReply(rec, "g1f3", replyGood).verdict != TryVerdict::Right) {
                return fail("judgePracticeReply good move not Right");
            }
            AnalysisResult replyBad;
            PvLine r2; r2.uciMove = "d7d5"; r2.scoreCp = 250; // replyWinPct ~ 71.5 -> played ~ 28.5 -> loss ~ 24.5 > 5.0
            replyBad.lines = {r2};
            if (judgePracticeReply(rec, "g1f3", replyBad).verdict != TryVerdict::Wrong) {
                return fail("judgePracticeReply bad move not Wrong");
            }

            // Checkmate is always right, even if not in stored lines and worst stored > 5.0
            MistakeRecord mateRec;
            mateRec.beforeFen = "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4";
            mateRec.playedUci = "h5e2";
            mateRec.bestWinPct = 100.0;
            mateRec.lines = {{"c4f7", 0.0}, {"h5e2", 45.0}}; // h5f7 intentionally omitted
            auto jMate = judgePracticeTry(mateRec, "h5f7");
            if (jMate.verdict != TryVerdict::Right || !jMate.isBest) return fail("checkmate not always Right");
        }

        // 18e. Blackout with negative monitor coordinates, clamping, and BoardDetector immunity
        {
            const ScreenRect sr = overlayClientRectToScreen(10.2f, 20.5f, 100.0f, 80.0f, true, -1920, -100);
            if (!sr.active || sr.x != -1910 || sr.y != -80 || sr.w != 101 || sr.h != 81) {
                return fail("overlayClientRectToScreen negative-origin conversion failed");
            }

            FrameBGRA f;
            f.width = 200;
            f.height = 120;
            f.originX = -1920;
            f.originY = -40;
            f.data.assign(static_cast<size_t>(f.width) * f.height * 4, 180);
            blackoutScreenRect(f, sr); // Maps to x in [10, 111), y in [-40, 41) -> clamped to y in [0, 41)

            auto isBlack = [&](int x, int y) {
                const size_t idx = (static_cast<size_t>(y) * f.width + x) * 4;
                return f.data[idx] == 0 && f.data[idx + 1] == 0 && f.data[idx + 2] == 0;
            };
            if (!isBlack(10, 0) || !isBlack(110, 40) || isBlack(9, 0) || isBlack(111, 40) || isBlack(50, 41)) {
                return fail("blackout clamping boundaries wrong");
            }

            // Completely off-frame rect must not alter pixels or crash
            FrameBGRA fBefore = f;
            blackoutScreenRect(f, ScreenRect{-5000, -5000, 300, 300, true});
            blackoutScreenRect(f, ScreenRect{5000, 5000, 300, 300, true});
            if (f.data != fBefore.data) return fail("off-frame blackout altered frame");

            // A board inside the masked panel rectangle must not be detected by BoardDetector
            FrameBGRA menuBoardFrame;
            BoardState st = BoardState::startingPosition();
            drawSyntheticBoard(menuBoardFrame, 1280, 720, 340, 88, 68, st.board);
            BoardDetector det;
            if (!det.detect(menuBoardFrame).valid) return fail("unmasked synthetic board not detected");
            blackoutScreenRect(menuBoardFrame, ScreenRect{320, 60, 600, 600, true});
            if (det.detect(menuBoardFrame).valid) return fail("blacked-out panel board was still detected");
        }

        std::cout << "[PASS] MistakePractice: recording, MistakeBook, spaced repetition, judging, blackout\n";
    }

    // 19. Mistake Reason ("Neden hata?"): all kinds, edge cases, black as user, V1 load, late reason
    {
        auto fail = [](const char* what) { std::cerr << "[FAIL] MistakeReason: " << what << "\n"; return 1; };

        auto checkNoBest = [&](const MistakeReason& r, const std::string& bestUci, bool checkSquares) {
            if (r.text.empty()) return false;
            if (!bestUci.empty() && r.text.find(bestUci) != std::string::npos) return false;
            if (checkSquares && bestUci.size() >= 4) {
                if (r.text.find(bestUci.substr(0, 2)) != std::string::npos) return false;
                if (r.text.find(bestUci.substr(2, 2)) != std::string::npos) return false;
            }
            return true;
        };

        // 19a. All 8 MistakeReasonKind cases with real legal positions
        {
            BoardState bs;

            // 1. OpponentMate (mate in 1 & mate in 2)
            BoardState::fromFen("rnbqkbnr/pppp1ppp/8/4p3/6P1/8/PPPPPP1P/RNBQKBNR w KQkq - 0 2", bs);
            auto r1 = explainMistake(bs, "f2f3", "b1c3", "d8h4", true, 1, false);
            if (r1.kind != MistakeReasonKind::OpponentMate || r1.replyUci != "d8h4" || r1.line.size() != 1 ||
                r1.text.find("1") == std::string::npos || r1.text.find("mat") == std::string::npos ||
                !checkNoBest(r1, "b1c3", true)) {
                return fail("OpponentMate (M1)");
            }

            BoardState::fromFen("4r1k1/5ppp/8/8/8/8/3q2PP/R6K w - - 0 1", bs);
            auto r1b = explainMistake(bs, "a1b1", "h2h3", "e8e1 b1e1 d2e1", true, 2, false);
            if (r1b.kind != MistakeReasonKind::OpponentMate || r1b.replyUci != "e8e1" || r1b.line.size() != 3 ||
                r1b.text.find("2") == std::string::npos || r1b.text.find("mat") == std::string::npos ||
                !checkNoBest(r1b, "h2h3", true)) {
                return fail("OpponentMate (M2)");
            }

            // 2. MissedMate
            BoardState::fromFen("r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4", bs);
            auto r2 = explainMistake(bs, "h5e2", "h5f7", "f8c5 g1f3 d7d6 d2d3", false, 0, true);
            if (r2.kind != MistakeReasonKind::MissedMate || r2.replyUci != "f8c5" || r2.line.size() != 4 ||
                r2.text.find("mat") == std::string::npos || !checkNoBest(r2, "h5f7", true)) {
                return fail("MissedMate");
            }

            // 3. MovedPieceLost
            BoardState::fromFen("rnbqkb1r/pppp1ppp/5n2/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3", bs);
            auto r3 = explainMistake(bs, "d1h5", "b1c3", "f6h5 g1f3 b8c6 d2d3", false, 0, false);
            if (r3.kind != MistakeReasonKind::MovedPieceLost || r3.replyUci != "f6h5" || r3.line.size() != 4 ||
                r3.text.find("vezir") == std::string::npos || !checkNoBest(r3, "b1c3", true)) {
                return fail("MovedPieceLost");
            }

            // 4. OtherPieceLost
            BoardState::fromFen("4r1k1/5ppp/8/8/4N3/8/5PPP/6K1 w - - 0 1", bs);
            auto r4 = explainMistake(bs, "g1f1", "e4c3", "e8e4 g2g3 g7g6 h2h3", false, 0, false);
            if (r4.kind != MistakeReasonKind::OtherPieceLost || r4.replyUci != "e8e4" || r4.line.size() != 4 ||
                r4.text.find("at") == std::string::npos || !checkNoBest(r4, "e4c3", true)) {
                return fail("OtherPieceLost");
            }

            // 5. BadTrade
            BoardState::fromFen("6k1/5ppp/3p4/4n3/8/8/5PPP/4R1K1 w - - 0 1", bs);
            auto r5 = explainMistake(bs, "e1e5", "g1f1", "d6e5 g1f1 g7g6 f1e2", false, 0, false);
            if (r5.kind != MistakeReasonKind::BadTrade || r5.replyUci != "d6e5" || r5.line.size() != 4 ||
                r5.text.find("kale") == std::string::npos || r5.text.find("at") == std::string::npos ||
                !checkNoBest(r5, "g1f1", true)) {
                return fail("BadTrade");
            }

            // 6. Fork
            BoardState::fromFen("6k1/5ppp/8/8/3n4/8/5PPP/R3K3 w Q - 0 1", bs);
            auto r6 = explainMistake(bs, "h2h3", "a1a2", "d4c2 e1d1 c2a1 d1c1", false, 0, false);
            if (r6.kind != MistakeReasonKind::Fork || r6.replyUci != "d4c2" || r6.line.size() != 4 ||
                r6.text.find("çatal") == std::string::npos || r6.text.find("kale") == std::string::npos ||
                !checkNoBest(r6, "a1a2", true)) {
                return fail("Fork");
            }

            // 7. MissedCapture
            BoardState::fromFen("6k1/5ppp/8/3n4/8/8/P4PPP/3R2K1 w - - 0 1", bs);
            auto r7 = explainMistake(bs, "a2a3", "d1d5", "d5f6 g1f1 g7g6 f1e2", false, 0, false);
            if (r7.kind != MistakeReasonKind::MissedCapture || r7.replyUci != "d5f6" || r7.line.size() != 4 ||
                r7.text.find("at") == std::string::npos || r7.text.find("kaçırdın") == std::string::npos ||
                !checkNoBest(r7, "d1d5", true)) {
                return fail("MissedCapture");
            }

            // 8. Fallback
            BoardState::fromFen("r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3", bs);
            auto r8 = explainMistake(bs, "a2a3", "f1b5", "g8f6 b1c3 f8c5 f1c4", false, 0, false);
            if (r8.kind != MistakeReasonKind::Fallback || r8.replyUci != "g8f6" || r8.line.size() != 4 ||
                r8.text.find("Rakibin en iyi cevabı") == std::string::npos || !checkNoBest(r8, "f1b5", true)) {
                return fail("Fallback");
            }
        }

        // 19b. Edge cases: recaptured piece (not a loss), too short line, illegal line, >4 ply cap, black as user
        {
            BoardState bs;

            // Taken back one move later, after a check in between -> NOT a material loss either
            BoardState::fromFen("6k1/5p1p/6p1/3b4/4N3/3B4/P4PPP/1R4K1 w - - 0 1", bs);
            auto rDelay = explainMistake(bs, "a2a3", "e4c3", "d5e4 b1b8 g8g7 d3e4", false, 0, false);
            if (rDelay.kind != MistakeReasonKind::Fallback) return fail("piece taken back after a check called lost");

            // Capture that is recaptured -> NOT a material loss
            BoardState::fromFen("rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2", bs);
            auto rRecap = explainMistake(bs, "d2d4", "g1f3", "e5d4 d1d4 b8c6 d4a4", false, 0, false);
            if (rRecap.kind != MistakeReasonKind::Fallback || rRecap.replyUci != "e5d4" || rRecap.line.size() != 4 ||
                !checkNoBest(rRecap, "g1f3", true)) {
                return fail("recaptured piece treated as loss");
            }

            // Too short line (only 1 ply ending in capture) -> Fallback
            BoardState::fromFen("rnbqkb1r/pppp1ppp/5n2/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3", bs);
            auto rShort = explainMistake(bs, "d1h5", "b1c3", "f6h5", false, 0, false);
            if (rShort.kind != MistakeReasonKind::Fallback || rShort.replyUci != "f6h5" || rShort.line.size() != 1) {
                return fail("too short line did not fall back");
            }

            // Completely illegal line -> empty line, empty replyUci, Fallback
            auto rIllAll = explainMistake(bs, "d1h5", "b1c3", "a8a1 e2e4", false, 0, false);
            if (rIllAll.kind != MistakeReasonKind::Fallback || !rIllAll.replyUci.empty() || !rIllAll.line.empty()) {
                return fail("illegal line not stopped at first illegal ply");
            }

            // Legal first ply, illegal second ply -> stops at illegal ply (size 1), Fallback
            auto rIllMid = explainMistake(bs, "d1h5", "b1c3", "f6h5 a1a8 b8c6", false, 0, false);
            if (rIllMid.kind != MistakeReasonKind::Fallback || rIllMid.replyUci != "f6h5" || rIllMid.line.size() != 1) {
                return fail("mid-line illegal move not stopped cleanly");
            }

            // More than 4 legal plies -> line capped to 4
            auto rCap = explainMistake(bs, "d1h5", "b1c3", "f6h5 g1f3 b8c6 d2d3 f8c5 f1e2", false, 0, false);
            if (rCap.kind != MistakeReasonKind::MovedPieceLost || rCap.line.size() != 4) {
                return fail("line was not capped to 4 plies");
            }

            // Black as the user: MovedPieceLost + MissedCapture
            BoardState::fromFen("rnbqkbnr/pppp1ppp/8/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 1 2", bs);
            auto rBlkLost = explainMistake(bs, "d8h4", "b8c6", "f3h4 d7d6 d2d3 g8f6", false, 0, false);
            if (rBlkLost.kind != MistakeReasonKind::MovedPieceLost || rBlkLost.replyUci != "f3h4" ||
                rBlkLost.line.size() != 4 || rBlkLost.text.find("vezir") == std::string::npos ||
                !checkNoBest(rBlkLost, "b8c6", true)) {
                return fail("black as user MovedPieceLost");
            }

            BoardState::fromFen("3r2k1/5ppp/8/3N4/8/8/5PPP/6K1 b - - 0 1", bs);
            auto rBlkCap = explainMistake(bs, "g8f8", "d8d5", "d5e3 g7g6 g1f1 f8e7", false, 0, false);
            if (rBlkCap.kind != MistakeReasonKind::MissedCapture || rBlkCap.replyUci != "d5e3" ||
                rBlkCap.text.find("at") == std::string::npos || !checkNoBest(rBlkCap, "d8d5", true)) {
                return fail("black as user MissedCapture");
            }
        }

        // 19c. Old-format MistakeBook (12 columns, MISTAKE_BOOK_V1) loads cleanly with empty reason
        //      and late reason from LiveReview updates MistakeBook without resetting level or dueAt.
        {
            fs::path tmpDir = fs::temp_directory_path() / "chess_overlay_test_mistake_reason";
            std::error_code ec;
            fs::remove_all(tmpDir, ec);
            fs::create_directories(tmpDir, ec);

            const fs::path v1Path = tmpDir / "old_v1.txt";
            {
                std::ofstream out(v1Path, std::ios::binary | std::ios::trunc);
                out << "MISTAKE_BOOK_V1\n";
                out << "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1\tg2g4\t8\t25.00\t53.00\t0\t2\t2\t1700086400\t1700000000\t5\te2e4:0.00,d2d4:1.20\n";
            }
            {
                MistakeBook oldBook(v1Path.string());
                if (oldBook.readFailed() || oldBook.totalCount() != 1) {
                    return fail("old MISTAKE_BOOK_V1 file did not load");
                }
                const auto recs = oldBook.allRecords();
                if (recs[0].hasReason() || !recs[0].refutationPv.empty() || recs[0].refutationMates ||
                    recs[0].refutationMateIn != 0 || recs[0].level != 2 || recs[0].dueAt != 1700086400 ||
                    recs[0].seen != 2 || recs[0].lines.size() != 2) {
                    return fail("old V1 record fields or empty reason mismatch");
                }
            }

            // Late reason via LiveReview + MistakeBook::updateReason preserves level and due date
            BoardState s0, s1;
            BoardState::fromFen("rnbqkb1r/pppp1ppp/5n2/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3", s0);
            s0.afterMove("d1h5", s1);
            ParsedGame g;
            recordLivePly(s0, s1, g);

            bool haveAfter = false;
            const LiveReview::Lookup lateLook = [&](const std::string& f, AnalysisResult& r) {
                if (StockfishUCI::positionKey(f) == StockfishUCI::positionKey(s0.toFen())) {
                    PvLine l0, l1;
                    l0.rank = 1; l0.uciMove = "b1c3"; l0.scoreCp = 30;
                    l1.rank = 2; l1.uciMove = "d1h5"; l1.scoreCp = -900;
                    r.lines = {l0, l1};
                    return true;
                }
                if (haveAfter && StockfishUCI::positionKey(f) == StockfishUCI::positionKey(s1.toFen())) {
                    PvLine l0;
                    l0.rank = 1; l0.uciMove = "f6h5"; l0.scoreCp = 900;
                    l0.pv = "f6h5 g1f3 b8c6 d2d3";
                    r.lines = {l0};
                    return true;
                }
                return false;
            };

            LiveReview rev;
            rev.addMove(g.plies[0]);
            if (!rev.update(lateLook, 'w')) return fail("LiveReview did not grade without afterFen");
            if (!rev.last().valid || rev.last().cls != MoveClass::Blunder || rev.gradedMoves(true) != 1) {
                return fail("grading waited for afterFen");
            }
            auto mis = rev.takeMistakes();
            if (mis.size() != 1 || !mis[0].refutationPv.empty()) {
                return fail("initial mistake sample unexpected");
            }
            auto need = rev.missing(lateLook);
            if (need.size() != 1 || StockfishUCI::positionKey(need[0]) != StockfishUCI::positionKey(s1.toFen())) {
                return fail("missing() did not request afterFen for pending reason");
            }
            if (rev.lastMistake().valid) return fail("lastMistake valid before afterFen arrived");

            const fs::path latePath = tmpDir / "late_reason.txt";
            const int64_t T = 1700000000;
            const std::string recKey = StockfishUCI::positionKey(s0.toFen());
            int64_t expectedDue = 0;
            {
                MistakeBook book(latePath.string());
                if (!book.addMistake(mis[0], T)) return fail("late test addMistake failed");
                // Advance level to 2 before late reason arrives
                if (!book.recordSuccess(recKey, T, false)) return fail("recordSuccess 1 failed");
                const int64_t T1 = T + MistakeBook::kSecondsPerDay;
                if (!book.recordSuccess(recKey, T1, false)) return fail("recordSuccess 2 failed");
                expectedDue = T1 + 3 * MistakeBook::kSecondsPerDay;

                // Now afterFen arrives in lookup
                haveAfter = true;
                if (!rev.update(lateLook, 'w')) return fail("LiveReview did not resolve late reason");
                if (!rev.missing(lateLook).empty()) return fail("missing() still asked after resolution");
                if (!rev.lastMistake().valid || rev.lastMistake().reason.kind != MistakeReasonKind::MovedPieceLost) {
                    return fail("lastMistake not produced on late arrival");
                }
                const uint64_t firstId = rev.lastMistake().id;
                LiveReview nextGame = rev;
                nextGame.reset();
                if (nextGame.lastMistake().valid) return fail("reset kept the old notice");
                nextGame.addMove(g.plies[0]);
                nextGame.update(lateLook, 'w');
                if (!nextGame.lastMistake().valid || nextGame.lastMistake().id == firstId) {
                    return fail("a new game reused a mistake id");
                }
                auto updates = rev.takeReasonUpdates();
                if (updates.size() != 1) return fail("takeReasonUpdates expected 1 update");
                if (!book.updateReason(updates[0].key, updates[0].playedUci,
                                       updates[0].refutationPv, updates[0].refutationMates,
                                       updates[0].refutationMateIn)) {
                    return fail("MistakeBook::updateReason failed");
                }
            }
            {
                MistakeBook reloaded(latePath.string());
                if (reloaded.readFailed() || reloaded.totalCount() != 1) return fail("reloaded late book failed");
                const auto recs = reloaded.allRecords();
                if (!recs[0].hasReason() || recs[0].refutationPv != "f6h5 g1f3 b8c6 d2d3" ||
                    recs[0].level != 2 || recs[0].dueAt != expectedDue) {
                    return fail("updateReason reset level/dueAt or lost refutationPv");
                }
            }

            fs::remove_all(tmpDir, ec);
        }

        std::cout << "[PASS] MistakeReason: all 8 kinds, edge cases, black as user, V1 load, late reason\n";
    }

    // 20. Trap Wheel: book validation, mate verification, TrapSession, HoldGesture, pickSlice, config
    {
        auto fail = [](const char* what) { std::cerr << "[FAIL] TrapWheel: " << what << "\n"; return 1; };

        // 20a. Book legality, no conflicts, 6 per side, user's side right, mate lines really mate
        std::string bookErr;
        if (!trap::validateBook(bookErr)) {
            std::cerr << "[FAIL] TrapWheel book validation: " << bookErr << "\n";
            return 1;
        }
        const auto whiteTraps = trap::trapsFor('w');
        const auto blackTraps = trap::trapsFor('b');
        if (whiteTraps.size() != 12 || blackTraps.size() != 12) return fail("expected 12 traps per side");

        // Wheel contents: default, order kept, bad / doubled / other-side ids skipped, at most 8
        if (trap::wheelTraps("", 'w').size() != 6 || trap::wheelTraps("coban_mati", 'w').size() != 6) return fail("default wheel");
        if (trap::wheelIds(trap::wheelTraps("petrov_tuzagi,yok,coban_mati,petrov_tuzagi,englund_gambiti", 'w')) != "petrov_tuzagi,coban_mati") {
            return fail("wheel id list");
        }
        if (trap::wheelTraps(trap::wheelIds(blackTraps), 'b').size() != 8) return fail("wheel holds more than 8");

        auto isCheckmatePos = [](const BoardState& bs) -> bool {
            const char kingCh = (bs.sideToMove == 'w') ? 'K' : 'k';
            const char oppCol = (bs.sideToMove == 'w') ? 'b' : 'w';
            int kr = -1, kc = -1;
            for (int r = 0; r < 8; ++r) {
                for (int c = 0; c < 8; ++c) {
                    if (bs.board[r][c] == kingCh) { kr = r; kc = c; }
                }
            }
            if (kr < 0 || !bs.isSquareAttacked(kr, kc, oppCol)) return false;
            for (int r = 0; r < 8; ++r) {
                for (int c = 0; c < 8; ++c) {
                    const char p = bs.board[r][c];
                    const bool own = (bs.sideToMove == 'w') ? (p >= 'A' && p <= 'Z') : (p >= 'a' && p <= 'z');
                    if (own && !legalTargetsFrom(bs, r, c).empty()) return false;
                }
            }
            return true;
        };

        int mateLineCount = 0;
        for (const auto& t : trap::allTraps()) {
            for (const auto& line : t.lines) {
                BoardState st = BoardState::startingPosition();
                char lastMover = 0;
                for (const auto& uci : line) {
                    lastMover = st.sideToMove;
                    BoardState next;
                    if (!st.afterMove(uci, next)) return fail("illegal move in trap line");
                    st = next;
                }
                if (lastMover != t.side) return fail("trap line does not end with user's move");
                if (isCheckmatePos(st)) ++mateLineCount;
            }
        }
        // Verify known mate lines really checkmate
        auto checkMateLine = [&](const char* id, size_t lineIdx) -> bool {
            const trap::Trap* t = trap::find(id);
            if (!t || lineIdx >= t->lines.size()) return false;
            BoardState st = BoardState::startingPosition();
            for (const auto& uci : t->lines[lineIdx]) {
                BoardState next;
                if (!st.afterMove(uci, next)) return false;
                st = next;
            }
            return isCheckmatePos(st);
        };
        if (!checkMateLine("coban_mati", 0) || !checkMateLine("kizarmis_ciger", 0) ||
            !checkMateLine("legal_mati", 0) || !checkMateLine("danimarka_gambiti", 3) ||
            !checkMateLine("stafford_gambiti", 0) || !checkMateLine("blackburne_tuzagi", 0) ||
            !checkMateLine("olta_tuzagi", 0) || !checkMateLine("englund_gambiti", 0) ||
            !checkMateLine("budapeste_gambiti", 0) || mateLineCount < 20) {
            return fail("mate line did not checkmate");
        }

        // 20b. TrapSession state machine
        {
            trap::TrapSession sess;
            const BoardState s0 = BoardState::startingPosition();
            BoardState s1, s2, s3, s4, s5, s6, s7, devOpp, devUser;
            s0.afterMove("e2e4", s1);
            s1.afterMove("e7e5", s2);
            s2.afterMove("d1h5", s3);
            s3.afterMove("b8c6", s4);
            s4.afterMove("f1c4", s5);
            s5.afterMove("g8f6", s6);
            s6.afterMove("h5f7", s7);
            s1.afterMove("c7c5", devOpp); // Opponent deviates (Sicilian)
            s2.afterMove("g1f3", devUser); // User deviates from Scholar's Mate

            // Armed before board read, then at startpos
            sess.update("", false, 'w');
            if (!sess.select("coban_mati")) return fail("select coban_mati before board read failed");
            if (!sess.view().active || sess.view().status != trap::TrapStatus::Armed) return fail("not Armed before board");

            auto v = sess.update(s0.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Armed || v.moveUci != "e2e4") return fail("Armed at startpos wrong");

            // Following
            v = sess.update(s1.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Following || !v.moveUci.empty() || v.expectedReplies.empty()) {
                return fail("Following after 1.e4 wrong");
            }
            v = sess.update(s2.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Following || v.moveUci != "d1h5" || v.step != 2) {
                return fail("Following after 1...e5 wrong");
            }

            // Invalid reading keeps last state (no flicker, not Broken)
            v = sess.update("", false, 'w');
            if (v.status != trap::TrapStatus::Following || v.moveUci != "d1h5") {
                return fail("invalid reading altered TrapSession state");
            }

            // Opponent deviates -> Broken (Opponent) with no move
            v = sess.update(devOpp.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Broken || v.brokenBy != trap::BrokenBy::Opponent || !v.moveUci.empty()) {
                return fail("opponent deviation not Broken(Opponent)");
            }

            // Take-back back into tree -> Following again
            v = sess.update(s2.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Following || v.moveUci != "d1h5") {
                return fail("take-back did not restore Following");
            }

            // User deviates -> Broken (User) with no move
            v = sess.update(devUser.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Broken || v.brokenBy != trap::BrokenBy::User || !v.moveUci.empty()) {
                return fail("user deviation not Broken(User)");
            }

            // Back to tree and complete line -> Completed with no move
            sess.update(s6.toFen(), true, 'w');
            v = sess.update(s7.toFen(), true, 'w');
            if (v.status != trap::TrapStatus::Completed || !v.moveUci.empty()) {
                return fail("end of line not Completed");
            }

            // New game (startpos after game moved on) clears selection
            v = sess.update(s0.toFen(), true, 'w');
            if (v.active || v.status != trap::TrapStatus::None) {
                return fail("new game did not clear active trap");
            }

            // Unreachable trap refused with message
            sess.update(devOpp.toFen(), true, 'w');
            std::string refuse;
            if (sess.select("coban_mati", &refuse) || refuse.empty() || sess.view().active) {
                return fail("unreachable trap was not refused");
            }

            // Re-selecting active trap turns it off
            sess.update(s0.toFen(), true, 'w');
            if (!sess.select("coban_mati") || !sess.view().active) return fail("re-select setup failed");
            if (!sess.select("coban_mati") || sess.view().active) return fail("re-selecting active trap did not turn it off");

            // Changing userSide clears selection
            if (!sess.select("coban_mati") || !sess.view().active) return fail("side change setup failed");
            v = sess.update(s0.toFen(), true, 'b');
            if (v.active) return fail("changing userSide did not clear trap");
        }

        // 20b2. Whoever left the line first stays the one named, also after the next moves
        {
            trap::TrapSession ts;
            BoardState pos = BoardState::startingPosition();
            ts.update(pos.toFen(), true, 'w');
            if (!ts.select("coban_mati")) return fail("TrapSession select for blame test");
            for (const char* mv : {"e2e4", "e7e5", "d1h5", "b8c6", "f1c4", "g7g6", "h5f3"}) {
                BoardState next;
                if (!pos.afterMove(mv, next)) return fail("blame test move");
                pos = next;
                ts.update(pos.toFen(), true, 'w');
            }
            if (ts.view().status != trap::TrapStatus::Broken || ts.view().brokenBy != trap::BrokenBy::Opponent) {
                return fail("TrapSession blamed the user for the opponent's deviation");
            }
        }

        // 20b3. Every move of every line has its sentence, and lines that end in mate say so
        for (const auto& t : trap::allTraps()) {
            for (const auto& line : t.lines) {
                if (tellLine(BoardState::startingPosition(), line, t.side).size() != line.size()) return fail("move story is incomplete");
            }
        }
        {
            const auto story = tellLine(BoardState::startingPosition(), {"e2e4", "e7e5", "d1h5", "b8c6", "f1c4", "g8f6", "h5f7"}, 'w');
            if (story.back() != "Vezirinle f7'deki piyonu alırsın. Şah mat!" || story[4].find("f7'de mat tehdidin var") == std::string::npos) {
                return fail("move story wording");
            }
        }

        // 20b4. Wheel by rating: complete, best first, changes with the rating, own list when off
        for (char side : {'w', 'b'}) {
            for (int elo = trap::kMinElo; elo <= trap::kMaxElo; elo += 50) {
                const auto r = trap::rankedTraps(side, elo);
                if (r.size() != 12) return fail("rating ranking is incomplete");
                for (size_t i = 0; i < r.size(); ++i) {
                    if (i > 0 && trap::eloFit(*r[i], elo) > trap::eloFit(*r[i - 1], elo)) return fail("rating ranking is not sorted");
                    if (!*trap::eloReason(*r[i], elo)) return fail("trap has no reason for a rating");
                }
                if (trap::eloFit(*r[0], elo) < 50) return fail("no useful trap for a rating");
            }
            if (trap::activeWheel("", 3, 600, side).size() != 3 || trap::activeWheel("", 6, 1300, side).size() != 6 ||
                trap::activeWheel("", 3, 600, side) == trap::activeWheel("", 3, 1600, side) ||
                trap::activeWheel("", 0, 600, side) != trap::wheelTraps("", side)) {
                return fail("wheel by rating");
            }
        }

        // 20c. HoldGesture: short click replayed, drag replayed, hold opens, disarm while held
        {
            // Short click (< 180 ms)
            input::HoldGesture g1;
            auto a = g1.onDown(100, 100, 1000, true);
            if (!a.swallow || a.replayClick) return fail("HoldGesture short click down");
            a = g1.onUp(1080);
            if (!a.swallow || !a.replayClick || a.opened || a.closed) return fail("HoldGesture short click up");

            // Drag (> 12 px before 180 ms)
            input::HoldGesture g2;
            g2.onDown(100, 100, 2000, true);
            a = g2.onMove(120, 100, 2050);
            if (!a.replayDown || a.opened) return fail("HoldGesture drag did not replay down");
            a = g2.onUp(2300);
            if (!a.swallow || !a.replayUp || a.replayClick || a.closed) return fail("HoldGesture drag up was not replayed after the press");

            // Hold (>= 180 ms)
            input::HoldGesture g3;
            g3.onDown(100, 100, 3000, true);
            a = g3.onTick(3179);
            if (a.opened) return fail("HoldGesture opened before 180 ms");
            a = g3.onTick(3180);
            if (!a.opened || !g3.isOpen()) return fail("HoldGesture did not open at 180 ms");
            a = g3.onUp(3500);
            if (!a.swallow || !a.closed || g3.isOpen()) return fail("HoldGesture hold up did not close+swallow");

            // A longer hold time set in the menu
            input::HoldGesture g6;
            g6.setHoldMs(400);
            g6.onDown(100, 100, 3000, true);
            if (g6.onTick(3399).opened || !g6.onTick(3400).opened) return fail("HoldGesture ignored the chosen hold time");

            // Disarm while Pending replays down and passes through up
            input::HoldGesture g4;
            g4.onDown(100, 100, 4000, true);
            a = g4.onDisarm();
            if (!a.replayDown) return fail("HoldGesture disarm while Pending did not replay down");
            a = g4.onUp(4100);
            if (!a.swallow || !a.replayUp) return fail("HoldGesture up after Pending disarm was not replayed");

            // Disarm while Active closes and swallows the orphan up
            input::HoldGesture g5;
            g5.onDown(100, 100, 5000, true);
            g5.onTick(5200);
            a = g5.onDisarm();
            if (!a.closed || g5.isOpen()) return fail("HoldGesture disarm while Active did not close");
            a = g5.onUp(5400);
            if (!a.swallow) return fail("HoldGesture orphan up after Active disarm was not swallowed");
        }

        // 20d. pickSlice at dead zone and slice borders (6 slices, slice 0 at top, clockwise)
        {
            if (overlay::pickSlice(0.0f, 0.0f, 6, 96.0f) != -1 ||
                overlay::pickSlice(0.0f, -96.0f, 6, 96.0f) != -1 ||
                overlay::pickSlice(0.0f, -97.0f, 6, 96.0f) != 0 ||
                overlay::pickSlice(0.0f, -5000.0f, 6, 96.0f) != 0) {
                return fail("pickSlice deadZone / top check failed");
            }
            constexpr float kDeg = 3.14159265358979323846f / 180.0f;
            auto atDeg = [&](float degClockwiseFromTop) {
                const float r = 200.0f;
                const float rad = degClockwiseFromTop * kDeg;
                return overlay::pickSlice(r * std::sin(rad), -r * std::cos(rad), 6, 96.0f);
            };
            if (atDeg(0.0f) != 0 || atDeg(29.0f) != 0 || atDeg(31.0f) != 1 ||
                atDeg(89.0f) != 1 || atDeg(91.0f) != 2 ||
                atDeg(149.0f) != 2 || atDeg(151.0f) != 3 ||
                atDeg(209.0f) != 3 || atDeg(211.0f) != 4 ||
                atDeg(269.0f) != 4 || atDeg(271.0f) != 5 ||
                atDeg(329.0f) != 5 || atDeg(331.0f) != 0) {
                return fail("pickSlice border angles wrong");
            }
        }

        // 20e. Config round-trip, clamping and old-file defaults
        {
            fs::path tmpDir = fs::temp_directory_path() / "chess_overlay_test_trap_cfg";
            std::error_code ec;
            fs::remove_all(tmpDir, ec);
            fs::create_directories(tmpDir, ec);

            ConfigManager cm(tmpDir.string());
            OverlayConfig def;
            if (!def.trapWheel || def.trapTriggerVk != VK_MBUTTON) return fail("OverlayConfig trap defaults wrong");

            OverlayConfig c1;
            c1.trapWheel = false;
            c1.trapTriggerVk = VK_XBUTTON1;
            c1.trapWheelBlack = "mortimer,stafford_gambiti,from_gambiti";
            c1.trapHoldMs = 300;
            c1.trapElo = 650;
            c1.trapAutoWhite = 3;
            c1.trapWheelSize = 1.25f;
            c1.trapWheelDim = 0.1f;
            c1.trapWheelTags = false;
            if (!cm.saveLastConfig(c1)) return fail("trap config save failed");
            OverlayConfig c2;
            if (!cm.loadLastConfig(c2) || c2.trapWheelBlack != c1.trapWheelBlack || c2.trapWheel || c2.trapTriggerVk != VK_XBUTTON1 ||
                c2.trapElo != 650 || c2.trapAutoWhite != 3 || c2.trapAutoBlack != 0 || c2.trapHoldMs != 300 || std::abs(c2.trapWheelSize - 1.25f) > 0.001f || std::abs(c2.trapWheelDim - 0.1f) > 0.001f || c2.trapWheelTags) {
                return fail("trap config round-trip failed");
            }

            // Old file without trapWheel / trapTriggerVk uses defaults
            {
                std::ofstream oldOut(tmpDir / "last_config.ini", std::ios::trunc);
                oldOut << "targetElo=1500\narrowCount=2\n";
            }
            OverlayConfig oldCfg;
            if (!cm.loadLastConfig(oldCfg) || oldCfg.targetElo != 1500 ||
                !oldCfg.trapWheel || oldCfg.trapTriggerVk != VK_MBUTTON) {
                return fail("old config file trap defaults failed");
            }

            // Disallowed VK is sanitized back to VK_MBUTTON
            {
                std::ofstream badOut(tmpDir / "last_config.ini", std::ios::trunc);
                badOut << "trapTriggerVk=" << static_cast<int>('A') << "\n";
            }
            OverlayConfig badCfg;
            if (!cm.loadLastConfig(badCfg) || badCfg.trapTriggerVk != VK_MBUTTON) {
                return fail("disallowed trapTriggerVk was not clamped to VK_MBUTTON");
            }

            fs::remove_all(tmpDir, ec);
        }

        std::cout << "[PASS] TrapWheel: 24 traps legal & conflict-free (" << mateLineCount
                  << " mate lines), TrapSession, HoldGesture, pickSlice, config\n";
    }

    std::cout << "=== ALL SELF-TESTS PASSED ===\n";
    return 0;
}

int runTestImage(const std::string& imagePath) {
    int w = 0, h = 0, ch = 0;
    unsigned char* rgba = stbi_load(imagePath.c_str(), &w, &h, &ch, 4);
    if (!rgba || w <= 0 || h <= 0) {
        std::cerr << "[FAIL] Could not load image: " << imagePath << "\n";
        return 1;
    }

    FrameBGRA frame;
    frame.width = w;
    frame.height = h;
    frame.data.resize(static_cast<size_t>(w) * h * 4);
    for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
        frame.data[i * 4 + 0] = rgba[i * 4 + 2]; // B
        frame.data[i * 4 + 1] = rgba[i * 4 + 1]; // G
        frame.data[i * 4 + 2] = rgba[i * 4 + 0]; // R
        frame.data[i * 4 + 3] = rgba[i * 4 + 3]; // A
    }
    stbi_image_free(rgba);

    std::cout << "[INFO] Image loaded: " << w << "x" << h << "\n";

    BoardDetector detector;
    auto t0 = std::chrono::steady_clock::now();
    BoardRect rect = detector.detect(frame);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "[INFO] BoardDetector (" << ms << "ms): valid=" << rect.valid
              << " rect=(" << rect.x << ", " << rect.y << ", " << rect.size << ") conf=" << rect.confidence << "\n";
    if (!rect.valid) {
        return 1;
    }

    PieceRecognizer rec;
    std::string piecesDir = findPiecesDir();
    if (!piecesDir.empty()) {
        rec.loadPieceBank(piecesDir);
    }
    std::cout << "[INFO] Piece bank templates: " << rec.bankCount() << "\n";

    char board[8][8]{};
    bool flipped = false;
    rec.recognize(frame, rect, flipped, true, board);

    std::cout << "[INFO] Flipped: " << (flipped ? "true" : "false")
              << " | Calibrated: " << (rec.isCalibrated() ? "true" : "false") << "\n";
    for (int r = 0; r < 8; ++r) {
        std::cout << "  " << (8 - r) << "  ";
        for (int c = 0; c < 8; ++c) {
            std::cout << board[r][c] << ' ';
        }
        std::cout << "\n";
    }
    std::cout << "     a b c d e f g h\n";

    BoardState bs;
    std::memcpy(bs.board, board, sizeof(board));
    char hlSide = rec.detectSideToMoveFromHighlight(frame, rect, flipped);
    bs.sideToMove = (hlSide == 'w' || hlSide == 'b') ? hlSide : 'w';
    bs.castling = BoardState::inferCastlingFromHomeSquares(board);
    auto val = bs.validateForStockfish();
    if (!val.valid) {
        BoardState alt = bs;
        alt.sideToMove = 'b';
        auto altVal = alt.validateForStockfish();
        if (altVal.valid) {
            bs = alt;
            val = altVal;
        }
    }
    std::cout << "[INFO] Placement: " << bs.piecePlacement() << "\n";
    std::cout << "[INFO] FEN: " << bs.toFen() << "\n";
    std::cout << "[INFO] Validation: " << (val.valid ? "VALID" : ("INVALID: " + val.reason)) << "\n";
    return val.valid ? 0 : 1;
}

class HotkeyEdge {
public:
    bool pressed(int vk) {
        bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        bool edge = down && !prev_;
        prev_ = down;
        return edge;
    }
private:
    bool prev_ = false;
};

} // namespace

int main(int argc, char** argv) {
    if (HMODULE user32 = GetModuleHandleA("user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        if (auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"))) {
            fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)));
        }
    }

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--self-test") {
            return runSelfTest();
        }
        if (arg == "--test-image" && i + 1 < argc) {
            return runTestImage(argv[i + 1]);
        }
    }

    // A second copy would draw its arrows over the first and share the processor with it.
    // Opening the program again just brings up the menu of the one that runs.
    HANDLE showMenuEvent = CreateEventW(nullptr, FALSE, FALSE, L"Local\\ChessOverlayShowMenu");
    if (showMenuEvent && GetLastError() == ERROR_ALREADY_EXISTS) {
        SetEvent(showMenuEvent);
        CloseHandle(showMenuEvent);
        return 0;
    }

    std::string sfPath = findStockfishPath();
    if (sfPath.empty()) {
        MessageBoxA(nullptr, "stockfish.exe bulunamadi! bin/stockfish.exe dosyasinin yaninda oldugundan emin olun.",
                    "ChessOverlay Hatasi", MB_ICONERROR | MB_OK);
        return 1;
    }

    StockfishUCI stockfish;
    if (!stockfish.start(sfPath)) {
        MessageBoxA(nullptr, "Stockfish baslatilamadi!", "ChessOverlay Hatasi", MB_ICONERROR | MB_OK);
        return 1;
    }

    ConfigManager configMgr(findConfigsDir());
    MistakeBook mistakeBook((fs::path(findConfigsDir()) / "hata_tekrari.txt").string());
    OverlayConfig cfg;
    configMgr.loadLastConfig(cfg);
    configureStockfishForOverlay(stockfish, cfg);

    ScreenCapture capture;
    capture.init();
    capture.setPreferGdiNoLayered(!cfg.antiObs);

    DX11Overlay overlay;
    if (!overlay.init(L"ChessOverlay C++")) {
        MessageBoxA(nullptr, "DirectX 11 overlay penceresi baslatilamadi!", "ChessOverlay Hatasi", MB_ICONERROR | MB_OK);
        stockfish.shutdown();
        return 1;
    }
    overlay.setAntiObs(cfg.antiObs);

    std::string piecesDir = findPiecesDir();
    if (!piecesDir.empty()) {
        overlay.loadPieceTextures(piecesDir);
    }

    SetConsoleOutputCP(CP_UTF8);
    SetConsoleTitleW(L"ChessOverlay C++ | Aktif Edildi");
    std::cout << "========================================================\n"
              << "  ChessOverlay C++ | Stockfish 19 Basariyla Aktif Edildi!\n"
              << "========================================================\n"
              << "  Aktif Profil : " << cfg.activeProfile << "\n"
              << "  Hedef Elo    : " << cfg.targetElo << " (" << cfg.arrowCount << " ok)\n"
              << "  Anti-OBS     : " << (cfg.antiObs ? "ACIK" : "KAPALI") << "\n"
              << "--------------------------------------------------------\n"
              << "  Kisa Yollar:\n"
              << "    Insert / F9 : Menuyu Ac / Gizle\n"
              << "    F3          : Tahtayi Elle Sec\n"
              << "    F4          : Ipucu Merdiveni (Sonraki Adim)\n"
              << "    Enter       : Tahtayi Otomatik Bul\n"
              << "    F5          : Hamle Sirasini Degis\n"
              << "    F6          : Tahta Yonunu Cevir\n"
              << "    F7          : Oklari Ac / Kapat\n"
              << "    F8          : Motoru Yenile\n"
              << "    F10         : Tam Cikis (Uygulamayi Kapat)\n"
              << "    F11         : Anti-OBS Ac / Kapat\n"
              << "========================================================\n"
              << "  Bu pencere 3 saniye sonra kapanacak ve arka planda calismaya devam edecek...\n"
              << std::flush;

    std::mutex stateMutex;
    OverlayConfig sharedCfg = cfg;
    OverlayStatus sharedStatus;
    ScreenRect sharedPanelScreenRect{};
    PracticeEvalRequest sharedPracticeReq{};
    PracticeEvalResult sharedPracticeRes{};
    sharedStatus.stockfishRunning = stockfish.isRunning();
    sharedStatus.captureBackend = capture.backendName();
    sharedStatus.lastEventMsg = "Tahta araniyor...";
    sharedStatus.savedProfiles = configMgr.listProfiles();
    std::memset(sharedStatus.detectedBoard, '.', sizeof(sharedStatus.detectedBoard));
    std::memset(sharedStatus.seenBoard, '.', sizeof(sharedStatus.seenBoard));

    std::atomic<bool> workerStop{false};
    std::thread consoleCloserThread([&workerStop]() {
        for (int i = 0; i < 60 && !workerStop.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (!workerStop.load()) {
            if (HWND conHwnd = GetConsoleWindow()) {
                ShowWindow(conHwnd, SW_HIDE);
            }
            FreeConsole();
        }
    });
    std::atomic<bool> rescanRequested{true};
    std::atomic<bool> calibrateRequested{false};
    std::atomic<bool> manualAnalyzeRequested{false};
    std::atomic<bool> toggleSideRequested{false};
    std::atomic<bool> resetLiveGameRequested{false};
    std::atomic<bool> manualRectCommitted{false};
    std::atomic<int> activeTrapIndex{-1};
    BoardRect pendingManualRect{};

    std::mutex liveGameMutex;
    ParsedGame sharedLiveGame;
    sharedLiveGame.white = "Beyaz";
    sharedLiveGame.black = "Siyah";

    std::thread visionThread([&]() {
        using loopClock = std::chrono::steady_clock;
        BoardDetector detector;
        PieceRecognizer recognizer;
        if (!piecesDir.empty()) {
            recognizer.loadPieceBank(piecesDir);
        }

        BoardState boardState = BoardState::startingPosition();
        bool hasBoardState = false;
        ParsedGame liveGame;
        initLiveGameFromState(liveGame, boardState, false);
        bool liveGameActive = false;
        bool boardVisible = false;
        int missingBoardTicks = 0;
        int presenceTickCounter = 0;
        std::string lastAnalyzedFen;
        BoardRect lockedRect{};
        FrameBGRA frame, prevFrame, lastSettledFrame;
        bool hadChange = false;
        int stableCount = 0;
        auto lastDetectTry = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        auto lastTick = std::chrono::steady_clock::now();
        float smoothHz = 0.0f;
        LiveReview review;
        uint64_t lastServedPracticeReqId = 0;
        uint64_t practiceSeenId = 0;
        auto practiceSince = loopClock::now();
        std::deque<std::string> ahead;   // Positions worth searching while the engine is idle
        uint64_t plannedFor = 0;
        AnalysisResult live;             // Engine result for the position on the board
        uint64_t liveRev = ~0ull;
        std::string threatUci;
        int badReads = 0;
        auto retryAt = loopClock::now();
        FrameBGRA restFrame;   // Last picture waiting to be checked, or already checked
        bool restChecked = false;
        auto auditAt = loopClock::now();
        auto recheckAt = loopClock::now();
        std::string loggedMismatch;
        auto changeSince = loopClock::now();
        auto healAt = loopClock::now();
        std::string healedFen;
        int healTries = 0;
        const LiveReview::Lookup lookup = [&](const std::string& fen, AnalysisResult& out) {
            return stockfish.cachedResult(fen, out);
        };
        auto recordPly = [&](const BoardState& from, const BoardState& to) {
            const size_t had = liveGame.plies.size();
            BoardState next, middle;
            bool two = false;
            if (BoardState::explain(from, to.board, next, two, middle) && two) {
                recordLivePly(from, middle, liveGame);
                recordLivePly(middle, to, liveGame);
            } else {
                recordLivePly(from, to, liveGame);
            }
            for (size_t i = had; i < liveGame.plies.size(); ++i) review.addMove(liveGame.plies[i]);
        };
        std::string eventMsg = "Tahta araniyor...";
        BoardState::ValidationResult lastValidation{false, ""};
        char previewBoard[8][8]{};
        std::memset(previewBoard, '.', sizeof(previewBoard));
        char seenBoard[8][8]{};
        std::memset(seenBoard, '.', sizeof(seenBoard));
        bool hasSeenBoard = false;

        while (!workerStop) {
            bool pendingFlipPublish = false;
            auto loopStart = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(loopStart - lastTick).count();
            lastTick = loopStart;
            if (dt > 0.001f) {
                float instHz = 1.0f / dt;
                smoothHz = (smoothHz <= 0.1f) ? instHz : (0.85f * smoothHz + 0.15f * instHz);
            }

            OverlayConfig localCfg;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                localCfg = sharedCfg;
            }

            // Once the board is known only its own rectangle is read. While it is being looked for,
            // the full screen is read just as often as it is searched.
            const bool boardJob = manualRectCommitted.load() || rescanRequested.load();
            const bool searchDue = !lockedRect.valid && loopStart - lastDetectTry >= std::chrono::milliseconds(350);
            bool captured = false;
            if (lockedRect.valid && !boardJob) captured = capture.capture(frame, boardRegion(lockedRect));
            else if (manualRectCommitted.load() && !rescanRequested.load()) {
                BoardRect around = pendingManualRect; // Enough room for snapToGrid; leaves the menu and dimming out
                around.x -= 60;
                around.y -= 60;
                around.size += 120;
                captured = capture.capture(frame, boardRegion(around));
            }
            else if (boardJob || (searchDue && localCfg.autoDetectBoard)) captured = capture.capture(frame);

            if (manualRectCommitted.exchange(false)) {
                BoardRect chosen = pendingManualRect;
                if (localCfg.snapManualSelection && captured && !frame.empty()) {
                    chosen.x -= frame.originX;
                    chosen.y -= frame.originY;
                    chosen = detector.snapToGrid(frame, chosen);
                    chosen.x += frame.originX;
                    chosen.y += frame.originY;
                }
                lockedRect = chosen;
                boardVisible = true;
                missingBoardTicks = 0;
                lastAnalyzedFen.clear();
                recognizer.resetCalibration();
                hasBoardState = false;
                liveGameActive = false;
                prevFrame = FrameBGRA{};
                lastSettledFrame = FrameBGRA{};
                restFrame = FrameBGRA{};
                restChecked = false;
                hasSeenBoard = false;
                std::memset(seenBoard, '.', sizeof(seenBoard));
                manualAnalyzeRequested = true;
                {
                    std::lock_guard<std::mutex> lock(stateMutex);
                    sharedCfg.autoFlip = true;
                    localCfg.autoFlip = true;
                }
                char msg[96];
                std::snprintf(msg, sizeof(msg), "Manuel tahta secildi (%dx%d)", lockedRect.size, lockedRect.size);
                eventMsg = msg;
            }

            if (rescanRequested.exchange(false)) {
                lockedRect.valid = false;
                boardVisible = false;
                missingBoardTicks = 0;
                lastAnalyzedFen.clear();
                recognizer.resetCalibration();
                hasBoardState = false;
                prevFrame = FrameBGRA{};
                lastSettledFrame = FrameBGRA{};
                restFrame = FrameBGRA{};
                restChecked = false;
                hasSeenBoard = false;
                std::memset(seenBoard, '.', sizeof(seenBoard));
                lastDetectTry = loopStart - std::chrono::seconds(10);
                {
                    std::lock_guard<std::mutex> lock(stateMutex);
                    sharedCfg.autoFlip = true;
                    localCfg.autoFlip = true;
                }
                eventMsg = "Tahta yeniden taraniyor...";
            }

            if (calibrateRequested.exchange(false)) {
                recognizer.resetCalibration();
                hasBoardState = false;
                liveGameActive = false;
                lastAnalyzedFen.clear();
                missingBoardTicks = 0;
                lastSettledFrame = FrameBGRA{};
                restFrame = FrameBGRA{};
                restChecked = false;
                hasSeenBoard = false;
                std::memset(seenBoard, '.', sizeof(seenBoard));
                manualAnalyzeRequested = true;
                {
                    std::lock_guard<std::mutex> lock(stateMutex);
                    sharedCfg.autoFlip = true;
                    localCfg.autoFlip = true;
                }
                eventMsg = "Kalibrasyon sifirlandi, tahta okunuyor...";
            }

            if (resetLiveGameRequested.exchange(false)) {
                initLiveGameFromState(liveGame, boardState, localCfg.flipped);
                review.reset();
                std::lock_guard<std::mutex> glock(liveGameMutex);
                sharedLiveGame = liveGame;
            }

            if (captured && !frame.empty()) {
                if (localCfg.autoDetectBoard && !lockedRect.valid) {
                    if (loopStart - lastDetectTry >= std::chrono::milliseconds(350)) {
                        lastDetectTry = loopStart;
                        ScreenRect panelMask;
                        {
                            std::lock_guard<std::mutex> lock(stateMutex);
                            panelMask = sharedPanelScreenRect;
                        }
                        BoardRect found;
                        if (panelMask.active) {
                            FrameBGRA masked = frame;
                            blackoutScreenRect(masked, panelMask);
                            found = detector.detect(masked);
                        } else {
                            found = detector.detect(frame);
                        }
                        if (found.valid) {
                            found.x += frame.originX;
                            found.y += frame.originY;
                            lockedRect = found;
                            boardVisible = true;
                            missingBoardTicks = 0;
                            lastAnalyzedFen.clear();
                            prevFrame = FrameBGRA{};
                            lastSettledFrame = FrameBGRA{};
                            restFrame = FrameBGRA{};
                            restChecked = false;
                            hasSeenBoard = false;
                            std::memset(seenBoard, '.', sizeof(seenBoard));
                            char msg[96];
                            std::snprintf(msg, sizeof(msg), "Otomatik tahta bulundu (%dx%d)", found.size, found.size);
                            eventMsg = msg;
                        }
                    }
                }

                if (lockedRect.valid) {
                    cropFrame(frame, boardRegion(lockedRect));
                    BoardRect view = lockedRect; // The board inside the captured frame
                    view.x -= frame.originX;
                    view.y -= frame.originY;
                    double sqDiff = !sameFrameGeom(prevFrame, frame)
                        ? 100.0
                        : PieceRecognizer::maxSquareDiff(prevFrame, frame, view);

                    if (++presenceTickCounter >= 4 || sqDiff > 8.0) {
                        presenceTickCounter = 0;
                        if (!BoardDetector::isBoardPresent(frame, view)) {
                            ++missingBoardTicks;
                            if (missingBoardTicks >= 3) {
                                boardVisible = false;
                                hasBoardState = false;
                                lastAnalyzedFen.clear();
                                prevFrame = FrameBGRA{};
                                lastSettledFrame = FrameBGRA{};
                                restFrame = FrameBGRA{};
                                restChecked = false;
                                hasSeenBoard = false;
                                std::memset(seenBoard, '.', sizeof(seenBoard));
                                recognizer.resetCalibration();
                                stockfish.stop();
                                eventMsg = "Tahta ekranda degil, bekleniyor...";
                                if (localCfg.autoDetectBoard) {
                                    lockedRect.valid = false;
                                }
                            }
                        } else {
                            missingBoardTicks = 0;
                            if (!boardVisible) {
                                boardVisible = true;
                                manualAnalyzeRequested = true;
                            }
                        }
                    }

                    // Something else is where the board was: reading it would only produce a nonsense position
                    if (lockedRect.valid && boardVisible && missingBoardTicks == 0) {
                        bool forceManualReanalyze = manualAnalyzeRequested.exchange(false);
                        bool lbuttonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
                        bool shouldRecognize = false;

                        if (!hadChange || lbuttonDown) changeSince = loopStart;
                        if (lbuttonDown) {
                            hadChange = true;
                            stableCount = 0;
                        } else if (!sameFrameGeom(prevFrame, frame)) {
                            shouldRecognize = true;
                            hadChange = false;
                            stableCount = 0;
                        } else {
                            if (sqDiff > 8.0) {
                                hadChange = true;
                                stableCount = 0;
                            } else if (hadChange) {
                                ++stableCount;
                                if (stableCount >= 3) {
                                    shouldRecognize = true;
                                    hadChange = false;
                                    stableCount = 0;
                                }
                            } else if (sameFrameGeom(lastSettledFrame, frame) &&
                                       PieceRecognizer::maxSquareDiff(lastSettledFrame, frame, view) > 8.5) {
                                // Catch slow slide animations or missed frame transitions once settled
                                shouldRecognize = true;
                            }
                        }
                        prevFrame = frame;
                        if (!lbuttonDown && !shouldRecognize) {
                            if (hadChange && loopStart - changeSince > std::chrono::milliseconds(900)) {
                                // Something on the board never stops moving; do not wait for it forever
                                shouldRecognize = true;
                                changeSince = loopStart;
                            } else if (!hadChange && badReads > 0 && loopStart >= retryAt) {
                                // A misread board used to stay wrong until the next move. Read it again from scratch.
                                shouldRecognize = true;
                                lastSettledFrame = FrameBGRA{};
                            }
                        }

                    // Tracking carries a wrong piece along from move to move. Whenever the picture has stood still
                    // for a moment, compare every piece with what is really on the board.
                    bool checkPieces = false;
                    if (hasBoardState && !shouldRecognize && !hadChange && !lbuttonDown && loopStart >= auditAt) {
                        auditAt = loopStart + std::chrono::milliseconds(150);
                        const bool still = sameFrameGeom(restFrame, frame) &&
                                           PieceRecognizer::maxSquareDiff(restFrame, frame, view) < 2.0;
                        // Repeated while the board rests, so that one failed check can never leave a wrong piece for good
                        checkPieces = still && (!restChecked || loopStart >= recheckAt);
                        if (checkPieces) recheckAt = loopStart + std::chrono::milliseconds(1000);
                        restChecked = still;
                        if (!still) restFrame = frame;
                    }
                    // The page can scroll or zoom under a locked board. Fit the squares again before anything is read, so
                    // that neither the position nor the calibration ever comes from pieces cut out off their squares.
                    bool realigned = false;
                    if ((checkPieces || shouldRecognize || (forceManualReanalyze && !lbuttonDown)) &&
                        detector.realign(frame, view)) {
                        realigned = true;
                        lockedRect.x = view.x + frame.originX;
                        lockedRect.y = view.y + frame.originY;
                        lockedRect.size = view.size;
                        lockedRect.confidence = view.confidence;
                        prevFrame = FrameBGRA{};
                        lastSettledFrame = FrameBGRA{};
                        restFrame = FrameBGRA{};
                        restChecked = false;
                        loggedMismatch.clear();
                        eventMsg = "Tahta yeniden hizalandi";
                    }
                    if (checkPieces) {
                        BoardState fixed = boardState;
                        char freshSeen[8][8]{};
                        const bool corrected = recognizer.correctPieces(frame, view, localCfg.flipped, fixed.board, freshSeen);
                        if (freshSeen[0][0] != 0) {
                            std::memcpy(seenBoard, freshSeen, sizeof(seenBoard));
                            hasSeenBoard = true;
                            BoardState seen;
                            std::memcpy(seen.board, freshSeen, sizeof(freshSeen));
                            const std::string pair = boardState.piecePlacement() + " " + seen.piecePlacement();
                            if (!boardState.samePieces(freshSeen) && pair != loggedMismatch) {
                                loggedMismatch = pair;
                                logMismatch(boardState, seen, corrected, recognizer.isCalibrated(), localCfg.flipped,
                                            capture.backendName(), eventMsg);
                            }
                        }
                        if (corrected) {
                            auto syncCastling = [](BoardState& st) {
                                const std::string home = BoardState::inferCastlingFromHomeSquares(st.board);
                                std::string rights;
                                for (char right : st.castling) {
                                    if (home.find(right) != std::string::npos) rights += right;
                                }
                                st.castling = rights.empty() ? "-" : rights;
                            };
                            syncCastling(fixed);
                            auto val = fixed.validateForStockfish();
                            if (!val.valid) {
                                BoardState alt = fixed;
                                alt.sideToMove = (fixed.sideToMove == 'w') ? 'b' : 'w';
                                const auto altVal = alt.validateForStockfish();
                                if (altVal.valid) {
                                    fixed = alt;
                                    val = altVal;
                                }
                            }
                            if (!val.valid) {
                                // A conflict on one square must not discard valid corrections on other squares.
                                BoardState partial = boardState;
                                bool anyApplied = false;
                                for (int r = 0; r < 8; ++r) {
                                    for (int c = 0; c < 8; ++c) {
                                        if (fixed.board[r][c] == partial.board[r][c]) continue;
                                        BoardState trial = partial;
                                        trial.board[r][c] = fixed.board[r][c];
                                        syncCastling(trial);
                                        if (trial.validateForStockfish().valid) {
                                            partial = trial;
                                            anyApplied = true;
                                        }
                                    }
                                }
                                if (anyApplied) {
                                    fixed = partial;
                                    val = fixed.validateForStockfish();
                                }
                            }
                            if (val.valid) {
                                boardState = fixed;
                                lastValidation = val;
                                std::memcpy(previewBoard, boardState.board, sizeof(previewBoard));
                                if (!realigned) lastSettledFrame = frame;
                                eventMsg = "Yanlış okunan taş düzeltildi";
                                if (liveGame.plies.empty()) initLiveGameFromState(liveGame, boardState, localCfg.flipped);
                                lastAnalyzedFen = boardState.toFen();
                                triggerStockfishAnalyze(stockfish, lastAnalyzedFen, localCfg);
                            }
                        }
                    }

                    if (toggleSideRequested.exchange(false) && hasBoardState) {
                        boardState.sideToMove = (boardState.sideToMove == 'w') ? 'b' : 'w';
                        lastValidation = boardState.validateForStockfish();
                        if (lastValidation.valid) {
                            std::string newFen = boardState.toFen();
                            triggerStockfishAnalyze(stockfish, newFen, localCfg);
                            lastAnalyzedFen = newFen;
                            eventMsg = (boardState.sideToMove == 'w') ? "Sira Beyaza alindi" : "Sira Siyaha alindi";
                        } else {
                            eventMsg = "Sira degisti ama pozisyon gecersiz";
                        }
                    }

                    if (forceManualReanalyze && !lbuttonDown) {
                        shouldRecognize = true;
                    }

                    if (shouldRecognize) {
                        bool flipped = localCfg.flipped;
                        bool fenChanged = false;
                        bool handledByHybrid = false;

                        if (hasBoardState && recognizer.isCalibrated() && sameFrameGeom(lastSettledFrame, frame)) {
                            bool occ[8][8]{};
                            std::vector<std::pair<int, int>> changed;
                            recognizer.detectOccupancyAndChanges(lastSettledFrame, frame, view, flipped, occ, changed);

                            if (changed.size() >= 2 && changed.size() <= 4) {
                                char rec[8][8]{};
                                if (recognizer.recognize(frame, view, flipped, false, rec)) {
                                    std::memcpy(seenBoard, rec, sizeof(seenBoard));
                                    hasSeenBoard = true;
                                }
                                BoardState nextState;
                                if (BoardState::inferMoveFromChangedSquares(boardState, changed, occ, rec, nextState) &&
                                    movedPiecesMatch(nextState, changed, rec)) {
                                    // Strictly verify all 64 squares against live occupancy so ghost pieces never accumulate
                                    bool occMatch = true;
                                    for (int rr = 0; rr < 8 && occMatch; ++rr) {
                                        for (int cc = 0; cc < 8; ++cc) {
                                            if ((nextState.board[rr][cc] != '.') != occ[rr][cc]) {
                                                occMatch = false;
                                                break;
                                            }
                                        }
                                    }
                                    if (occMatch) {
                                        // Whose turn it is follows from who moved. The highlight colours are only a
                                        // guess and used to overrule this, leaving arrows up on the bot's turn.
                                        BoardState prevTracked = boardState;
                                        boardState = nextState;
                                        boardState.flipped = flipped;
                                        std::memcpy(previewBoard, boardState.board, sizeof(previewBoard));
                                        lastValidation = {true, "Gecerli"};
                                        fenChanged = true;
                                        handledByHybrid = true;
                                        eventMsg = "Hamle algilandi ve analiz ediliyor";
                                        if (BoardState::isStartingBoard(boardState.board) || !liveGameActive) {
                                            initLiveGameFromState(liveGame, boardState, flipped);
                                            review.reset();
                                            liveGameActive = true;
                                        } else {
                                            recordPly(prevTracked, boardState);
                                        }
                                    }
                                }
                            } else if (changed.empty()) {
                                handledByHybrid = true;
                            }
                        }

                        if (!handledByHybrid) {
                            char grid[8][8]{};
                            if (recognizer.recognize(frame, view, flipped, localCfg.autoFlip, grid)) {
                                const bool flippedChanged = (flipped != localCfg.flipped);
                                if (flippedChanged) {
                                    localCfg.flipped = flipped;
                                    pendingFlipPublish = true;
                                }

                                // Every legal chess move empties at least one square. When every square has
                                // identical occupancy as before (and orientation did not change), do not let
                                // a mid-animation single-square misread mutate boardState; checkPieces will
                                // reconcile any true resting-board discrepancy once the picture settles.
                                bool sameOccupancy = hasBoardState && lastValidation.valid && !forceManualReanalyze && !flippedChanged;
                                if (sameOccupancy) {
                                    for (int r = 0; r < 8 && sameOccupancy; ++r) {
                                        for (int c = 0; c < 8; ++c) {
                                            if ((boardState.board[r][c] != '.') != (grid[r][c] != '.')) {
                                                sameOccupancy = false;
                                                break;
                                            }
                                        }
                                    }
                                }

                                if (!sameOccupancy) {
                                    std::memcpy(seenBoard, grid, sizeof(seenBoard));
                                    hasSeenBoard = true;
                                    std::memcpy(previewBoard, grid, sizeof(previewBoard));
                                    BoardState candidate;
                                    bool updated = false;
                                    bool turnKnown = false;
                                    if (!hasBoardState || flippedChanged) {
                                        std::memcpy(candidate.board, grid, sizeof(grid));
                                        candidate.sideToMove = 'w';
                                        candidate.castling = BoardState::inferCastlingFromHomeSquares(grid);
                                        candidate.epSquare = "-";
                                        candidate.halfmove = 0;
                                        candidate.fullmove = 1;
                                        candidate.flipped = flipped;
                                        updated = true;
                                    } else {
                                        BoardState middle;
                                        bool two = false;
                                        turnKnown = !BoardState::isStartingBoard(grid) &&
                                                    BoardState::explain(boardState, grid, candidate, two, middle);
                                        updated = turnKnown || BoardState::inferTransition(boardState, grid, candidate);
                                        candidate.flipped = flipped;
                                    }

                                    if (updated) {
                                        char hlSide = turnKnown ? 0 : recognizer.detectSideToMoveFromHighlight(frame, view, flipped);
                                        if (hlSide == 'w' || hlSide == 'b') {
                                            BoardState hlCand = candidate;
                                            hlCand.sideToMove = hlSide;
                                            if (hlCand.validateForStockfish().valid) {
                                                candidate.sideToMove = hlSide;
                                            }
                                        }

                                        auto val = candidate.validateForStockfish();
                                        // Auto-fix side to move on mid-game snapshots or re-syncs if the other king is in check
                                        if (!val.valid) {
                                            BoardState alt = candidate;
                                            alt.sideToMove = (candidate.sideToMove == 'w') ? 'b' : 'w';
                                            auto altVal = alt.validateForStockfish();
                                            if (altVal.valid) {
                                                candidate = alt;
                                                val = altVal;
                                            }
                                        }

                                        lastValidation = val;
                                        if (val.valid) {
                                            BoardState prevTracked = boardState;
                                            bool wasValidBefore = hasBoardState;
                                            boardState = candidate;
                                            hasBoardState = true;
                                            fenChanged = true;
                                            eventMsg = recognizer.isCalibrated()
                                                ? "Pozisyon kalibre edildi ve okundu"
                                                : "Pozisyon PNG bankasi ile okundu";
                                            if (BoardState::isStartingBoard(boardState.board) || !liveGameActive || !wasValidBefore) {
                                                initLiveGameFromState(liveGame, boardState, flipped);
                                                review.reset();
                                                liveGameActive = true;
                                            } else if (!prevTracked.samePieces(boardState.board)) {
                                                recordPly(prevTracked, boardState);
                                            }
                                        } else {
                                            eventMsg = "Okuma dogrulanamadi: " + val.reason;
                                        }
                                    }
                                }
                            }
                        }

                        // Always settle the reference frame after a recognition pass so static boards never spin in a loop.
                        lastSettledFrame = frame;
                        restChecked = false;
                        if (lastValidation.valid) {
                            badReads = 0;
                        } else {
                            ++badReads;
                            retryAt = loopStart + std::chrono::milliseconds(std::min(1500, 200 * badReads));
                        }

                        if (fenChanged && lastValidation.valid) {
                            std::string newFen = boardState.toFen();
                            if (newFen != lastAnalyzedFen || forceManualReanalyze) {
                                triggerStockfishAnalyze(stockfish, newFen, localCfg);
                                lastAnalyzedFen = newFen;
                            }
                        }
                    }
                    }
                }
            }

            PracticeEvalRequest practiceReq;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                practiceReq = sharedPracticeReq;
            }
            if (practiceReq.id != practiceSeenId) {
                practiceSeenId = practiceReq.id;
                practiceSince = loopStart;
            } else if (loopStart - practiceSince > std::chrono::seconds(5)) {
                lastServedPracticeReqId = practiceReq.id; // The menu gave up too; the live game gets the engine back
            }
            const bool hasPendingPractice = (practiceReq.id != 0 &&
                                             practiceReq.id != lastServedPracticeReqId &&
                                             !practiceReq.fen.empty());

            bool liveNeedsEngine = false;
            if (hasBoardState && boardVisible && lastValidation.valid) {
                const std::string fen = boardState.toFen();
                if (!stockfish.covers(fen)) {
                    // Whatever interrupted this search (settings, engine restart), the board must not stay without arrows
                    if (healedFen != fen) {
                        healedFen = fen;
                        healTries = 0;
                        healAt = loopStart + std::chrono::milliseconds(250);
                    } else if (healTries < 3 && loopStart >= healAt) {
                        ++healTries;
                        healAt = loopStart + std::chrono::milliseconds(1000);
                        triggerStockfishAnalyze(stockfish, fen, localCfg);
                        lastAnalyzedFen = fen;
                    }
                } else {
                    healedFen.clear();
                }

                if (const uint64_t rev = stockfish.revision(); rev != liveRev) {
                    liveRev = rev;
                    live = stockfish.getResult();
                }
                char userSide = mySideOf(localCfg);
                if (userSide == 0) userSide = localCfg.flipped ? 'b' : 'w';
                review.update(lookup, userSide);
                const trap::Trap* activeTrap = trap::byIndex(activeTrapIndex.load(std::memory_order_acquire));
                auto newMistakes = review.takeMistakes();
                if (!newMistakes.empty()) {
                    const int64_t nowTs = static_cast<int64_t>(std::time(nullptr));
                    for (const auto& m : newMistakes) {
                        if (activeTrap && trap::isTrapMove(*activeTrap, m.beforeFen, m.playedUci)) {
                            continue;
                        }
                        mistakeBook.addMistake(m, nowTs);
                    }
                }
                auto lateReasons = review.takeReasonUpdates();
                if (!lateReasons.empty()) {
                    for (const auto& u : lateReasons) {
                        mistakeBook.updateReason(u.key, u.playedUci, u.refutationPv, u.refutationMates, u.refutationMateIn);
                    }
                }

                if (live.fen != fen || !live.complete) {
                    liveNeedsEngine = true;
                    ahead.clear();
                    threatUci.clear();
                } else {
                    const char me = mySideOf(localCfg);
                    const bool myTurn = me == 0 || me == boardState.sideToMove;
                    const std::string passed = (myTurn && localCfg.showThreat) ? passedFen(boardState) : std::string();
                    if (plannedFor != live.searchId) {
                        // The engine is free now. Prepare the threat and the answers to every likely move,
                        // so that the next arrows are ready the moment that move is played.
                        plannedFor = live.searchId;
                        ahead.clear();
                        for (const auto& need : review.missing(lookup)) ahead.push_back(need);
                        if (!passed.empty()) ahead.push_back(passed);
                        size_t replies = myTurn ? 3 : 8;
                        for (const auto& line : live.lines) {
                            BoardState next;
                            if (replies == 0) break;
                            if (boardState.afterMove(line.uciMove, next)) {
                                ahead.push_back(next.toFen());
                                --replies;
                            }
                        }
                    } else if (ahead.empty()) {
                        for (const auto& need : review.missing(lookup)) ahead.push_back(need);
                    }
                    if (!hasPendingPractice && !ahead.empty() && stockfish.analyzeBackground(ahead.front(), searchTimeMs(localCfg))) {
                        ahead.pop_front();
                    }
                    AnalysisResult theirs;
                    threatUci = (!passed.empty() && lookup(passed, theirs)) ? seriousThreat(live, theirs) : std::string();
                }
            } else {
                threatUci.clear();
            }

            if (hasPendingPractice) {
                AnalysisResult pRes;
                if (stockfish.cachedResult(practiceReq.fen, pRes) && !pRes.lines.empty()) {
                    lastServedPracticeReqId = practiceReq.id;
                    std::lock_guard<std::mutex> lock(stateMutex);
                    if (sharedPracticeReq.id == practiceReq.id) {
                        sharedPracticeRes = {practiceReq.id, true, std::move(pRes)};
                    }
                } else if (!liveNeedsEngine) {
                    stockfish.analyzeBackground(practiceReq.fen, 250);
                }
            }

            {
                int recCount = 0;
                if (liveGameActive) {
                    std::lock_guard<std::mutex> glock(liveGameMutex);
                    sharedLiveGame = liveGame;
                    recCount = static_cast<int>(liveGame.plies.size());
                }
                std::lock_guard<std::mutex> lock(stateMutex);
                if (pendingFlipPublish) {
                    sharedCfg.flipped = localCfg.flipped;
                }
                sharedStatus.boardLocked = lockedRect.valid;
                sharedStatus.boardVisible = boardVisible;
                sharedStatus.liveRecordedPlies = recCount;
                sharedStatus.boardRect = lockedRect;
                sharedStatus.calibrated = recognizer.isCalibrated();
                sharedStatus.pieceBankCount = recognizer.bankCount();
                sharedStatus.stockfishRunning = stockfish.isRunning();
                sharedStatus.captureBackend = capture.backendName();
                sharedStatus.captureHz = smoothHz;
                sharedStatus.fenValid = lastValidation.valid;
                sharedStatus.fenError = lastValidation.reason;
                sharedStatus.lastEventMsg = eventMsg;
                std::memcpy(sharedStatus.detectedBoard, previewBoard, sizeof(previewBoard));
                std::memcpy(sharedStatus.seenBoard, seenBoard, sizeof(seenBoard));
                sharedStatus.hasSeenBoard = hasSeenBoard;
                sharedStatus.currentFen = hasBoardState ? boardState.toFen() : std::string(); // Never arrows for an old board
                if (hasBoardState) sharedStatus.sideToMove = boardState.sideToMove;
                sharedStatus.threatUci = threatUci;
                const trap::Trap* activeTrap = trap::byIndex(activeTrapIndex.load(std::memory_order_acquire));
                MoveVerdict verdict = review.last();
                // Only the user's own trap moves lose their badge; the opponent's mistakes are still marked.
                if (activeTrap && verdict.valid && trap::isOwnTrapPosition(*activeTrap, verdict.afterFen)) {
                    verdict = MoveVerdict{};
                }
                LiveMistakeNotice notice = review.lastMistake();
                if (activeTrap && notice.valid && trap::isOwnTrapPosition(*activeTrap, notice.afterFen)) {
                    notice = LiveMistakeNotice{};
                }
                sharedStatus.lastVerdict = verdict;
                sharedStatus.lastMistake = notice;
                for (int c = 0; c < 2; ++c) {
                    sharedStatus.liveAccuracy[c] = review.accuracy(c == 1);
                    sharedStatus.liveGraded[c] = review.gradedMoves(c == 1);
                }
            }

            // A steady beat: the time spent reading counts, so a slow capture does not add to the wait
            const auto spent = loopClock::now() - loopStart;
            const auto beat = std::chrono::milliseconds(lockedRect.valid ? 32 : 60);
            std::this_thread::sleep_for(std::max<loopClock::duration>(std::chrono::milliseconds(6), beat - spent));
        }
    });

    GameAnalyzer gameAnalyzer;
    PlayerAnalyzer playerAnalyzer;
    uint64_t uploadedAvatarRev = 0;
    bool coachCalibrationPending = false;
    std::mutex fetchMutex;
    std::thread fetchThread;
    bool fetchingGamesFlag = false;
    std::vector<RemoteGameSummary> fetchedGamesList;
    std::string fetchStatusMsg;
    std::string fetchErrorMsg;

    HudRenderer hud;
    MoveStabilizer stabilizer;
    HintLadderState hintLadder;
    trap::TrapSession trapSession;
    input::HoldTrigger holdTrigger;
    overlay::TrapWheel trapWheel;
    holdTrigger.configure(cfg.trapWheel, cfg.trapTriggerVk);
    bool lastTrapWheelEnabled = cfg.trapWheel;
    int lastTrapTriggerVk = cfg.trapTriggerVk;
    bool trapKeyCaptureActive = false;
    HotkeyEdge hkInsert, hkF9, hkF8, hkF7, hkF6, hkF5, hkF4, hkEnter, hkF3, hkF10, hkF11;

    OverlayStatus frameStatus;
    AnalysisResult uiAnalysis;
    uint64_t uiRev = ~0ull;
    while (overlay.beginFrame()) {
        if (showMenuEvent && WaitForSingleObject(showMenuEvent, 0) == WAIT_OBJECT_0) {
            std::lock_guard<std::mutex> lock(stateMutex);
            sharedCfg.showPanel = true;
        }
        if (!trapKeyCaptureActive && (hkInsert.pressed(VK_INSERT) || hkF9.pressed(VK_F9))) {
            std::lock_guard<std::mutex> lock(stateMutex);
            sharedCfg.showPanel = !sharedCfg.showPanel;
        }
        if (!trapKeyCaptureActive && hkF10.pressed(VK_F10)) {
            overlay.requestClose();
        }
        if (!trapKeyCaptureActive && hkF11.pressed(VK_F11)) {
            bool newAntiObs = true;
            OverlayConfig copyCfg;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                sharedCfg.antiObs = !sharedCfg.antiObs;
                newAntiObs = sharedCfg.antiObs;
                copyCfg = sharedCfg;
            }
            overlay.setAntiObs(newAntiObs);
            capture.setPreferGdiNoLayered(!newAntiObs);
            configMgr.saveLastConfig(copyCfg);
        }
        if (!trapKeyCaptureActive && hkF8.pressed(VK_F8)) {
            OverlayConfig copyCfg;
            OverlayStatus copyStatus;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                copyCfg = sharedCfg;
                copyStatus = sharedStatus;
            }
            stockfish.shutdown();
            if (stockfish.start(sfPath)) {
                configureStockfishForOverlay(stockfish, copyCfg);
                if (copyStatus.fenValid && !copyStatus.currentFen.empty()) {
                    triggerStockfishAnalyze(stockfish, copyStatus.currentFen, copyCfg);
                } else {
                    manualAnalyzeRequested = true;
                }
            }
        }
        if (!trapKeyCaptureActive && hkF7.pressed(VK_F7)) {
            OverlayConfig copyCfg;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                sharedCfg.showArrows = !sharedCfg.showArrows;
                copyCfg = sharedCfg;
            }
            configMgr.saveLastConfig(copyCfg);
        }
        if (!trapKeyCaptureActive && hkF6.pressed(VK_F6)) {
            OverlayConfig copyCfg;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                sharedCfg.flipped = !sharedCfg.flipped;
                sharedCfg.autoFlip = false;
                copyCfg = sharedCfg;
                manualAnalyzeRequested = true;
            }
            configMgr.saveLastConfig(copyCfg);
        }
        if (!trapKeyCaptureActive && hkF5.pressed(VK_F5)) {
            toggleSideRequested = true;
        }
        if (!trapKeyCaptureActive && hkF3.pressed(VK_F3)) {
            std::lock_guard<std::mutex> lock(stateMutex);
            sharedCfg.autoFlip = true;
            sharedCfg.selectingRegion = !sharedCfg.selectingRegion;
        }

        OverlayConfig frameCfg;
        {
            // The large results only change now and then; keep them instead of copying them every frame
            GameReviewResult gameReview = std::move(frameStatus.gameReview);
            PlayerAnalysisResult playerAnalysis = std::move(frameStatus.playerAnalysis);
            std::lock_guard<std::mutex> lock(stateMutex);
            frameCfg = sharedCfg;
            frameStatus = sharedStatus;
            frameStatus.practiceEvalResult = sharedPracticeRes;
            frameStatus.gameReview = std::move(gameReview);
            frameStatus.playerAnalysis = std::move(playerAnalysis);
        }
        frameStatus.dueMistakes = mistakeBook.dueCount(static_cast<int64_t>(std::time(nullptr)));
        const bool flippedBefore = frameCfg.flipped;
        const bool autoFlipBefore = frameCfg.autoFlip;
        {
            std::lock_guard<std::mutex> flock(fetchMutex);
            frameStatus.fetchingGames = fetchingGamesFlag;
            frameStatus.fetchedGames = fetchedGamesList;
            frameStatus.fetchStatus = fetchStatusMsg;
            frameStatus.fetchError = fetchErrorMsg;
        }
        if (const uint64_t rev = stockfish.revision(); rev != uiRev) {
            uiRev = rev;
            uiAnalysis = stockfish.getResult();
        }
        frameStatus.analysis = uiAnalysis;
        if (frameCfg.showPanel || coachCalibrationPending) {
            frameStatus.gameReview = gameAnalyzer.getResult();
            frameStatus.playerAnalysis = playerAnalyzer.getResult();
        }
        if (frameStatus.playerAnalysis.avatarRevision != uploadedAvatarRev) {
            uploadedAvatarRev = frameStatus.playerAnalysis.avatarRevision;
            if (!frameStatus.playerAnalysis.profile.avatarBytes.empty()) {
                overlay.setPlayerAvatarFromMemory(
                    frameStatus.playerAnalysis.profile.avatarBytes.data(),
                    frameStatus.playerAnalysis.profile.avatarBytes.size()
                );
            } else {
                overlay.clearPlayerAvatar();
            }
        }
        frameStatus.playerAvatarTex = overlay.playerAvatarTexture();
        if (coachCalibrationPending && frameStatus.playerAnalysis.complete && !frameStatus.playerAnalysis.running) {
            coachCalibrationPending = false;
            const auto& pa = frameStatus.playerAnalysis;
            OverlayConfig updated;
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                sharedCfg.coachUsername = pa.profile.username;
                sharedCfg.coachPlayerAccuracy = pa.avgAccuracy;
                int baseElo = (pa.playerElo > 0) ? pa.playerElo : 1000;
                sharedCfg.coachTargetElo = std::clamp(((baseElo + 125) / 50) * 50, 400, 2600);
                frameCfg = sharedCfg;
                updated = sharedCfg;
            }
            configMgr.saveLastConfig(updated);
        }
        if (frameCfg.coachMode) {
            frameStatus.displayLines = frameStatus.analysis.lines;
            if (frameStatus.fenValid && !frameStatus.currentFen.empty()) {
                frameStatus.coachDecision = stabilizer.updateCoach(
                    frameStatus.currentFen,
                    frameStatus.analysis,
                    frameCfg.coachTargetElo,
                    frameCfg.coachPlayerAccuracy,
                    frameCfg.coachTrapTests && !frameCfg.hintLadder
                );
            }
        } else if (!frameStatus.currentFen.empty()) {
            frameStatus.displayLines = stabilizer.update(
                frameStatus.currentFen, frameStatus.analysis, frameCfg.targetElo, frameCfg.arrowCount);
        }

        const std::string hintFen = frameStatus.fenValid ? frameStatus.currentFen : std::string();
        hintLadder.sync(frameCfg.hintLadder, hintFen);

        const HintFilterInput hintIn{
            hintFen,
            frameCfg.coachMode,
            frameStatus.analysis,
            frameStatus.coachDecision,
            frameStatus.displayLines
        };
        HintFilterOutput hintOut = applyHintLadder(hintIn, hintLadder.enabled(), hintLadder.stage());

        const bool f4Pressed = !trapKeyCaptureActive && hkF4.pressed(VK_F4);
        const bool altDown = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        if (f4Pressed && !altDown && !ImGui::GetIO().WantTextInput &&
            hintLadder.advance(hintOut.hint.ready)) {
            hintOut = applyHintLadder(hintIn, hintLadder.enabled(), hintLadder.stage());
        }

        frameStatus.analysis = std::move(hintOut.analysis);
        frameStatus.coachDecision = std::move(hintOut.coachDecision);
        frameStatus.displayLines = std::move(hintOut.displayLines);
        frameStatus.hint = std::move(hintOut.hint);

        char trapUserSide = mySideOf(frameCfg);
        if (trapUserSide == 0) trapUserSide = frameCfg.flipped ? 'b' : 'w';
        frameStatus.trap = trapSession.update(frameStatus.currentFen, frameStatus.fenValid, trapUserSide);
        activeTrapIndex.store(trapSession.activeIndex(), std::memory_order_release);

        OverlayActions actions;
        InteractiveRect panelRect{};
        hud.render(frameCfg, frameStatus, actions, panelRect, overlay.dpiScale(), overlay.pieceTextures(), &mistakeBook);

        trapKeyCaptureActive = actions.trapCapturingKey;
        if (actions.clearTrapRequested) {
            trapSession.clear();
            frameStatus.trap = trapSession.view();
            activeTrapIndex.store(-1, std::memory_order_release);
        }

        // An open wheel stays open when one frame of the board could not be read.
        const bool canOpenTrapWheel =
            frameCfg.trapWheel && ((frameStatus.boardLocked && frameStatus.boardVisible) || trapWheel.isOpen()) &&
            !frameCfg.selectingRegion && !ImGui::GetIO().WantTextInput && !trapKeyCaptureActive;
        holdTrigger.setHoldMs(frameCfg.trapHoldMs);
        holdTrigger.setArmed(canOpenTrapWheel);
        const bool triggerHeld = holdTrigger.isHeld();
        const overlay::TrapWheelOutput wheelOut = trapWheel.updateAndDraw(
            triggerHeld, canOpenTrapWheel,
            trap::activeWheel(trapUserSide == 'b' ? frameCfg.trapWheelBlack : frameCfg.trapWheelWhite,
                              trapUserSide == 'b' ? frameCfg.trapAutoBlack : frameCfg.trapAutoWhite, frameCfg.trapElo, trapUserSide),
            trapSession,
            overlay.hwnd(), overlay.dpiScale(), overlay.pieceTextures(),
            {frameCfg.trapWheelSize, frameCfg.trapWheelDim, frameCfg.trapWheelTags}
        );
        if (wheelOut.cancelled) {
            holdTrigger.cancelCurrentHold();
        }
        if (wheelOut.committed && !wheelOut.selectedId.empty()) {
            trapSession.select(wheelOut.selectedId);
            frameStatus.trap = trapSession.view();
            activeTrapIndex.store(trapSession.activeIndex(), std::memory_order_release);
        }

        POINT overlayOrigin{0, 0};
        if (overlay.hwnd()) {
            ClientToScreen(overlay.hwnd(), &overlayOrigin);
        }
        const ScreenRect panelScreenRect = overlayClientRectToScreen(
            panelRect.x, panelRect.y, panelRect.w, panelRect.h, panelRect.active,
            overlayOrigin.x, overlayOrigin.y
        );

        if (actions.advanceHintRequested) {
            hintLadder.advance(frameStatus.hint.ready);
        }

        // Enter is also typed in chats and search boxes. With the menu closed it only acts when there is no board yet.
        if (hkEnter.pressed(VK_RETURN) && !ImGui::GetIO().WantTextInput && !actions.suppressEnterHotkey &&
            (frameCfg.showPanel || !frameStatus.boardLocked || !frameStatus.boardVisible)) {
            frameCfg.autoDetectBoard = true;
            frameCfg.autoFlip = true;
            rescanRequested = true;
        }

        {
            std::lock_guard<std::mutex> lock(stateMutex);
            // The vision thread may have found the board's direction while this frame was drawn.
            // Writing the old value back would turn every arrow around.
            if (frameCfg.flipped == flippedBefore) frameCfg.flipped = sharedCfg.flipped;
            else manualAnalyzeRequested = true;
            if (frameCfg.autoFlip == autoFlipBefore) frameCfg.autoFlip = sharedCfg.autoFlip;
            sharedCfg = frameCfg;
            sharedPanelScreenRect = panelScreenRect;
            if (actions.practiceEvalRequested) {
                sharedPracticeReq = actions.practiceEvalReq;
                sharedPracticeRes = PracticeEvalResult{};
            }
            if (actions.manualRectCommitted) {
                pendingManualRect = actions.manualRect;
                manualRectCommitted = true;
            }
        }

        auto applyFullConfig = [&](const OverlayConfig& c) {
            overlay.setAntiObs(c.antiObs);
            capture.setPreferGdiNoLayered(!c.antiObs);
            configureStockfishForOverlay(stockfish, c);
            if (frameStatus.fenValid && !frameStatus.currentFen.empty()) {
                triggerStockfishAnalyze(stockfish, frameStatus.currentFen, c);
            }
        };

        if (actions.saveProfileRequested) {
            configMgr.saveProfile(actions.saveProfileName, frameCfg);
            std::lock_guard<std::mutex> lock(stateMutex);
            sharedCfg = frameCfg;
            sharedStatus.savedProfiles = configMgr.listProfiles();
        }
        if (actions.loadProfileRequested) {
            if (configMgr.loadProfile(actions.loadProfileName, frameCfg)) {
                {
                    std::lock_guard<std::mutex> lock(stateMutex);
                    sharedCfg = frameCfg;
                }
                applyFullConfig(frameCfg);
            }
        }
        if (actions.deleteProfileRequested) {
            configMgr.deleteProfile(actions.deleteProfileName);
            std::lock_guard<std::mutex> lock(stateMutex);
            sharedStatus.savedProfiles = configMgr.listProfiles();
        }
        if (actions.resetDefaultConfig) {
            ConfigManager::resetDefaults(frameCfg);
            configMgr.saveLastConfig(frameCfg);
            {
                std::lock_guard<std::mutex> lock(stateMutex);
                sharedCfg = frameCfg;
            }
            applyFullConfig(frameCfg);
        }
        if (actions.configChanged) {
            configMgr.saveLastConfig(frameCfg);
        }

        if (actions.analyzeUrlRequested) {
            if (fetchThread.joinable()) fetchThread.join();
            std::string url = actions.analyzeUrlInput;
            {
                std::lock_guard<std::mutex> flock(fetchMutex);
                fetchingGamesFlag = true;
                fetchErrorMsg.clear();
                fetchStatusMsg = "Chess.com uzerinden mac indiriliyor...";
            }
            fetchThread = std::thread([&, url]() {
                std::string pgn, err;
                if (ChessComFetcher::fetchPgnFromUrl(url, pgn, err)) {
                    ParsedGame pg;
                    std::string perr;
                    if (PgnParser::parse(pgn, pg, perr)) {
                        {
                            std::lock_guard<std::mutex> flock(fetchMutex);
                            fetchingGamesFlag = false;
                            fetchErrorMsg.clear();
                            fetchStatusMsg = pg.white + " vs " + pg.black + " analiz ediliyor...";
                        }
                        gameAnalyzer.startAnalysis(sfPath, pg, 85);
                    } else {
                        std::lock_guard<std::mutex> flock(fetchMutex);
                        fetchingGamesFlag = false;
                        fetchErrorMsg = "PGN okunamadi: " + perr;
                    }
                } else {
                    std::lock_guard<std::mutex> flock(fetchMutex);
                    fetchingGamesFlag = false;
                    fetchErrorMsg = err;
                }
            });
        }

        if (actions.fetchUserGamesRequested) {
            if (fetchThread.joinable()) fetchThread.join();
            std::string uname = actions.fetchUsernameInput;
            {
                std::lock_guard<std::mutex> flock(fetchMutex);
                fetchingGamesFlag = true;
                fetchErrorMsg.clear();
                fetchStatusMsg = "Son maclar cekiliyor...";
            }
            fetchThread = std::thread([&, uname]() {
                std::vector<RemoteGameSummary> games;
                std::string err;
                bool ok = ChessComFetcher::fetchRecentGames(uname, games, err);
                std::lock_guard<std::mutex> flock(fetchMutex);
                fetchingGamesFlag = false;
                if (ok) {
                    fetchedGamesList = std::move(games);
                    fetchErrorMsg.clear();
                    fetchStatusMsg = std::to_string(fetchedGamesList.size()) + " mac bulundu. Analiz etmek istedigine tikla.";
                } else {
                    fetchErrorMsg = err;
                }
            });
        }

        if (actions.analyzePgnRequested) {
            ParsedGame pg;
            std::string perr;
            if (PgnParser::parse(actions.analyzePgnInput, pg, perr)) {
                {
                    std::lock_guard<std::mutex> flock(fetchMutex);
                    fetchErrorMsg.clear();
                    fetchStatusMsg = pg.white + " vs " + pg.black + " analiz ediliyor...";
                }
                gameAnalyzer.startAnalysis(sfPath, pg, 85);
            } else {
                std::lock_guard<std::mutex> flock(fetchMutex);
                fetchErrorMsg = "PGN hatasi: " + perr;
            }
        }

        if (actions.analyzePlayerRequested) {
            coachCalibrationPending = false;
            playerAnalyzer.startAnalysis(sfPath, actions.analyzePlayerUsername, actions.analyzePlayerScopeGames);
        }
        if (actions.cancelPlayerAnalysis) {
            coachCalibrationPending = false;
            playerAnalyzer.cancel();
        }
        if (actions.resetLiveBotGameRequested) {
            resetLiveGameRequested = true;
        }
        if (actions.analyzeLiveBotGameRequested) {
            ParsedGame liveCopy;
            {
                std::lock_guard<std::mutex> glock(liveGameMutex);
                liveCopy = sharedLiveGame;
            }
            if (liveCopy.plies.empty()) {
                std::lock_guard<std::mutex> flock(fetchMutex);
                fetchErrorMsg = "Henuz canli bot maci hamlesi kaydedilmedi! Tahta acikken oyna veya Panodan PGN yukle.";
            } else {
                {
                    std::lock_guard<std::mutex> flock(fetchMutex);
                    fetchErrorMsg.clear();
                    fetchStatusMsg = "Canli Bot Maci (" + std::to_string(liveCopy.plies.size()) + " hamle) analiz ediliyor...";
                }
                gameAnalyzer.startAnalysis(sfPath, liveCopy, 75);
            }
        }
        if (actions.coachCalibrateRequested) {
            coachCalibrationPending = true;
            playerAnalyzer.startAnalysis(sfPath, actions.coachCalibrateUsername, 10);
        }

        if (actions.antiObsChanged) {
            overlay.setAntiObs(frameCfg.antiObs);
            capture.setPreferGdiNoLayered(!frameCfg.antiObs);
        }
        if (actions.clearHash) {
            stockfish.clearHash();
            if (frameStatus.fenValid && !frameStatus.currentFen.empty()) {
                triggerStockfishAnalyze(stockfish, frameStatus.currentFen, frameCfg);
            }
        }
        if (actions.restartEngine) {
            stockfish.shutdown();
            if (stockfish.start(sfPath)) {
                configureStockfishForOverlay(stockfish, frameCfg);
                if (frameStatus.fenValid && !frameStatus.currentFen.empty()) {
                    triggerStockfishAnalyze(stockfish, frameStatus.currentFen, frameCfg);
                }
            }
        }
        if (actions.applyEngineConfig) {
            configureStockfishForOverlay(stockfish, frameCfg);
            if (frameStatus.fenValid && !frameStatus.currentFen.empty()) {
                triggerStockfishAnalyze(stockfish, frameStatus.currentFen, frameCfg);
            }
        }
        if (actions.rescanBoard) rescanRequested = true;
        if (actions.calibrateStartPos) calibrateRequested = true;
        if (actions.manualAnalyzeNow) {
            if (frameStatus.fenValid && !frameStatus.currentFen.empty()) {
                triggerStockfishAnalyze(stockfish, frameStatus.currentFen, frameCfg, false);
            } else {
                manualAnalyzeRequested = true;
            }
        }
        if (actions.toggleSideToMove) toggleSideRequested = true;
        if (actions.exitRequested) overlay.requestClose();

        if (frameCfg.trapWheel != lastTrapWheelEnabled || frameCfg.trapTriggerVk != lastTrapTriggerVk) {
            lastTrapWheelEnabled = frameCfg.trapWheel;
            lastTrapTriggerVk = frameCfg.trapTriggerVk;
            if (!frameCfg.trapWheel) {
                trapWheel.forceClose();
            }
            holdTrigger.configure(frameCfg.trapWheel, frameCfg.trapTriggerVk);
        }

        overlay.endFrame(frameCfg.selectingRegion || wheelOut.open, panelRect);
    }

    trapWheel.forceClose();
    holdTrigger.shutdown();

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        configMgr.saveLastConfig(sharedCfg);
    }
    gameAnalyzer.cancel();
    playerAnalyzer.cancel();
    if (fetchThread.joinable()) {
        fetchThread.join();
    }
    workerStop = true;
    if (visionThread.joinable()) {
        visionThread.join();
    }
    if (consoleCloserThread.joinable()) {
        consoleCloserThread.join();
    }
    overlay.shutdown();
    capture.shutdown();
    stockfish.shutdown();
    if (showMenuEvent) CloseHandle(showMenuEvent);
    return 0;
}
