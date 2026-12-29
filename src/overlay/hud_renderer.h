#pragma once

#include "analysis/chesscom_fetcher.h"
#include "analysis/coach_engine.h"
#include "analysis/game_analyzer.h"
#include "analysis/hint_ladder.h"
#include "analysis/live_review.h"
#include "analysis/player_analyzer.h"
#include "chess/board_state.h"
#include "engine/stockfish_uci.h"
#include "overlay/dx11_overlay.h"
#include "overlay/fun_games.h"
#include "vision/board_detector.h"

#include <array>
#include <string>
#include <vector>

#include "imgui.h"

struct OverlayConfig {
    bool showPanel = true;
    bool antiObs = true;           // F10: WDA_EXCLUDEFROMCAPTURE
    bool showArrows = true;
    bool showEvalBar = true;
    bool showThreat = true;        // Red arrow: what the opponent does if you ignore it
    bool showMoveBadge = true;     // Quality badge on the last move
    bool showBoardBounds = false;  // OFF by default so no lock trace remains on screen

    bool autoDetectBoard = true;
    bool selectingRegion = false;
    bool flipped = false;
    bool autoFlip = true;
    bool snapManualSelection = true;

    int myColor = 0; // 0 = Auto, 1 = White, 2 = Black, 3 = Both

    int targetElo = 3000;   // 0..3000 (3000 = Max Stockfish power)
    int arrowCount = 3;     // 1..10 (controls both MultiPV & arrows drawn)
    float arrowOpacity = 0.88f;

    // Coach Mode (Legitimate / Koç Modu)
    bool coachMode = false;
    bool hintLadder = false;
    bool coachShowBoardBox = true;
    bool coachTrapTests = true;
    int coachTargetElo = 1000;
    double coachPlayerAccuracy = 65.0;
    int coachArrowCount = 1; // 1..3 max recommendations
    std::string coachUsername;

    std::string activeProfile = "Varsayilan";
};

struct OverlayStatus {
    bool boardLocked = false;
    bool boardVisible = true;
    bool calibrated = false;
    bool stockfishRunning = false;
    int pieceBankCount = 0;
    std::string captureBackend = "Unknown";
    std::string currentFen;
    char sideToMove = 'w';
    char detectedBoard[8][8]{};
    char seenBoard[8][8]{};           // Pieces most recently recognized directly from the board pixels
    bool hasSeenBoard = false;
    bool fenValid = false;
    std::string fenError;
    std::string lastEventMsg;
    BoardRect boardRect{};
    AnalysisResult analysis{};
    float captureHz = 0.0f;

    std::vector<std::string> savedProfiles;
    GameReviewResult gameReview;
    PlayerAnalysisResult playerAnalysis;
    void* playerAvatarTex = nullptr;
    int liveRecordedPlies = 0;
    std::string threatUci;            // Opponent's threat in currentFen, empty when there is none
    MoveVerdict lastVerdict;
    double liveAccuracy[2]{};         // [0] black, [1] white
    int liveGraded[2]{};
    CoachDecision coachDecision;
    std::vector<PvLine> displayLines; // Stabilized suggestions for arrows and the move list
    HintView hint;
    std::vector<RemoteGameSummary> fetchedGames;
    bool fetchingGames = false;
    std::string fetchStatus;
    std::string fetchError;
};

struct OverlayActions {
    bool applyEngineConfig = false;
    bool clearHash = false;
    bool restartEngine = false;
    bool antiObsChanged = false;
    bool configChanged = false;
    bool rescanBoard = false;
    bool calibrateStartPos = false;
    bool manualAnalyzeNow = false;
    bool toggleSideToMove = false;
    bool exitRequested = false;
    bool manualRectCommitted = false;
    BoardRect manualRect{};

    bool saveProfileRequested = false;
    std::string saveProfileName;
    bool loadProfileRequested = false;
    std::string loadProfileName;
    bool deleteProfileRequested = false;
    std::string deleteProfileName;
    bool resetDefaultConfig = false;

    bool analyzeUrlRequested = false;
    std::string analyzeUrlInput;
    bool fetchUserGamesRequested = false;
    std::string fetchUsernameInput;
    bool analyzePgnRequested = false;
    std::string analyzePgnInput;
    bool analyzePlayerRequested = false;
    std::string analyzePlayerUsername;
    int analyzePlayerScopeGames = 20;
    bool cancelPlayerAnalysis = false;
    bool analyzeLiveBotGameRequested = false;
    bool resetLiveBotGameRequested = false;
    bool coachCalibrateRequested = false;
    std::string coachCalibrateUsername;
    bool advanceHintRequested = false;
    bool suppressEnterHotkey = false;
};

class HudRenderer {
public:
    void render(
        OverlayConfig& cfg,
        const OverlayStatus& status,
        OverlayActions& actions,
        InteractiveRect& outPanelRect,
        float dpiScale = 1.0f,
        const std::array<void*, 12>& pieceTextures = {}
    );

private:
    void drawBoardOverlay(const OverlayConfig& cfg, const OverlayStatus& status, float dt, float dpiScale);
    void drawRegionSelector(OverlayConfig& cfg, OverlayActions& actions, float dpiScale);
    // Menu panel (menu_panel.cpp)
    void drawControlPanel(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, InteractiveRect& outPanelRect, float dt, const std::array<void*, 12>& pieceTextures);
    void drawRail(ImVec2 pos, float height, const std::array<void*, 12>& pieceTextures);
    void drawHeader(OverlayConfig& cfg, const OverlayStatus& status, float width);
    void drawFooter(const OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, ImVec2 pos, ImVec2 size);
    void drawLiveHero(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, const std::array<void*, 12>& pieceTextures);
    void drawMoveRows(const OverlayConfig& cfg, const OverlayStatus& status, const std::array<void*, 12>& pieceTextures);
    void drawLivePage(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions, const std::array<void*, 12>& pieceTextures);
    void drawEnginePage(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions);
    void drawCoachPage(OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions);
    void drawViewPage(OverlayConfig& cfg, OverlayActions& actions);
    void drawVisionPage(const OverlayConfig& cfg, const OverlayStatus& status, const std::array<void*, 12>& pieceTextures);
    void drawProfilesPage(const OverlayConfig& cfg, const OverlayStatus& status, OverlayActions& actions);
    void drawReviewPage(const OverlayStatus& status, OverlayActions& actions, float dt, const std::array<void*, 12>& pieceTextures);
    void drawCareerResult(const OverlayStatus& status, OverlayActions& actions);
    void drawGameResult(const GameReviewResult& rev, float dt, const std::array<void*, 12>& pieceTextures);
    void drawReviewBoard(const GameReviewResult& review, int plyIndex, bool flipped, float boardPx, float dt, float dpiScale, const std::array<void*, 12>& pieceTextures);

    int page_ = 0;
    bool compact_ = false;
    bool sizeChanged_ = false;
    float compactHeight_ = 300.0f;

    bool dragging_ = false;
    float dragStartX_ = 0.0f;
    float dragStartY_ = 0.0f;
    float dragEndX_ = 0.0f;
    float dragEndY_ = 0.0f;

    float panelAnim_ = 1.0f;
    float displayedWhiteFrac_ = 0.5f;
    float pulseClock_ = 0.0f;
    std::string shownArrows_;  // Position the arrows on screen belong to
    float arrowFade_ = 1.0f;

    // Config tab input buffer
    char profileNameBuf_[64] = "";

    // Game Review UI state
    int reviewSourceMode_ = 0; // 0=URL, 1=Son Maçlar, 2=Oyuncu Genel Analizi
    int playerScopeIdx_ = 1;   // 0=10, 1=20, 2=50, 3=100, 4=Tüm Kariyer
    char urlBuf_[512] = "";
    char usernameBuf_[128] = "";
    int selectedReviewPly_ = -1; // -1 = initial board, 0..N-1 = after move i
    int lastSelectedPly_ = -1;
    float moveSlideAnim_ = 1.0f; // 0..1 piece slide animation
    float badgePopAnim_ = 1.0f;  // 0..1 badge pop + sparkle animation
    bool autoPlayReview_ = false;
    float autoPlayTimer_ = 0.0f;
    bool reviewFlipped_ = false;
    int lastTotalPliesSeen_ = -1;
    int activeClassFilter_ = -1;
    FunGamesPanel funGames_;

    // Coach Mode UI state
    bool coachRevealHidden_ = false;
    std::string lastCoachFen_;
    char coachUserBuf_[128] = "";
    bool coachUserBufInit_ = false;
};
