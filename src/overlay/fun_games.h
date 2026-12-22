#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class FunGamesPanel {
public:
    FunGamesPanel();

    void render(float dt, float dpiScale, float panelW);

private:
    void renderSnake(float dt, float dpiScale, float panelW);
    void renderWordle(float dt, float dpiScale, float panelW);
    void renderRunner(float dt, float dpiScale, float panelW);

    void resetSnake();
    void spawnSnakeFood();
    void resetWordle();
    void submitWordleGuess();
    void resetRunner();

    int selectedGame_ = 0; // 0=Snake, 1=Wordle (4 Harf), 2=Sonsuz Kosu
    uint32_t rngState_ = 0x9E3779B9u;
    int nextRand(int maxExcl);

    // 1. Snake state (20x16)
    static constexpr int kSnakeW = 20;
    static constexpr int kSnakeH = 16;
    std::vector<std::pair<int, int>> snakeBody_;
    int snakeDirX_ = 1, snakeDirY_ = 0;
    int snakeNextX_ = 1, snakeNextY_ = 0;
    std::pair<int, int> snakeFood_{12, 8};
    std::pair<int, int> snakeBonus_{-1, -1};
    float snakeBonusTimer_ = 0.0f;
    float snakeStepTimer_ = 0.0f;
    float snakeStepInterval_ = 0.12f;
    bool snakeFastMode_ = false;
    bool snakeGameOver_ = false;
    bool snakePaused_ = false;
    int snakeScore_ = 0;
    int snakeBest_ = 0;

    // 2. Wordle state (4 letters x 6 guesses)
    std::string wordleTarget_;
    std::array<std::string, 6> wordleRows_{};
    int wordleCurRow_ = 0;
    int wordleState_ = 0; // 0=playing, 1=won, 2=lost
    int wordleStreak_ = 0;
    std::string wordleMsg_;

    // 3. Endless Runner state
    struct RunnerObs {
        float x = 0.0f;
        float y = 0.0f;
        float w = 26.0f;
        float h = 38.0f;
        int kind = 0; // 0=ground tower, 1=tall barrier, 2=flying drone
    };
    struct RunnerCoin {
        float x = 0.0f;
        float y = 0.0f;
        bool taken = false;
    };
    float runnerY_ = 0.0f;
    float runnerVy_ = 0.0f;
    int runnerJumpsLeft_ = 2;
    bool runnerDucking_ = false;
    float runnerSpeed_ = 300.0f;
    float runnerDist_ = 0.0f;
    int runnerCoins_ = 0;
    int runnerScore_ = 0;
    int runnerBest_ = 0;
    bool runnerGameOver_ = false;
    float runnerSpawnTimer_ = 0.6f;
    float runnerClock_ = 0.0f;
    std::vector<RunnerObs> runnerObs_;
    std::vector<RunnerCoin> runnerCoinsList_;
};
