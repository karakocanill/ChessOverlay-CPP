#include "overlay/fun_games.h"
#include "overlay/ui_kit.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

constexpr const char* kWordleWords[] = {
    "KALE", "SAHI", "MATI", "OYUN", "KUPA", "MAVI", "SARI", "KARA",
    "KEDI", "ATLI", "AGAC", "YENI", "ESKI", "UZUN", "KISA", "DERE",
    "YAZI", "OKUL", "KAPI", "MASA", "KASA", "ELMA", "ERIK", "UZUM",
    "KURU", "GECE", "SIRA", "ROKU", "PUAN", "KART", "ADIM", "ONUR",
    "UMUT", "DOST", "BABA", "ANNE", "DAMA", "KRAL", "AYNA", "LALE"
};
constexpr int kWordleCount = static_cast<int>(sizeof(kWordleWords) / sizeof(kWordleWords[0]));

} // namespace

int FunGamesPanel::nextRand(int maxExcl) {
    if (maxExcl <= 1) return 0;
    rngState_ ^= rngState_ << 13;
    rngState_ ^= rngState_ >> 17;
    rngState_ ^= rngState_ << 5;
    return static_cast<int>(rngState_ % static_cast<uint32_t>(maxExcl));
}

FunGamesPanel::FunGamesPanel() {
    resetSnake();
    resetWordle();
    resetRunner();
}

void FunGamesPanel::render(float dt, float dpiScale, float panelW) {
    static const char* const kTitles[3] = {"Yılan", "Kelime", "Koşu"};
    ui::segmented("games", kTitles, 3, &selectedGame_);
    ui::gap(14.0f);

    switch (selectedGame_) {
        case 0: renderSnake(dt, dpiScale, panelW); break;
        case 1: renderWordle(dt, dpiScale, panelW); break;
        case 2: renderRunner(dt, dpiScale, panelW); break;
    }
}

// ============================================================
// 1. NEON SNAKE
// ============================================================

void FunGamesPanel::resetSnake() {
    snakeBody_.clear();
    snakeBody_.push_back({10, 8});
    snakeBody_.push_back({9, 8});
    snakeBody_.push_back({8, 8});
    snakeDirX_ = 1;
    snakeDirY_ = 0;
    snakeNextX_ = 1;
    snakeNextY_ = 0;
    snakeScore_ = 0;
    snakeGameOver_ = false;
    snakePaused_ = false;
    snakeStepTimer_ = 0.0f;
    snakeBonus_ = {-1, -1};
    snakeBonusTimer_ = 0.0f;
    spawnSnakeFood();
}

void FunGamesPanel::spawnSnakeFood() {
    for (int tries = 0; tries < 200; ++tries) {
        int fx = nextRand(kSnakeW);
        int fy = nextRand(kSnakeH);
        bool hit = false;
        for (const auto& s : snakeBody_) {
            if (s.first == fx && s.second == fy) { hit = true; break; }
        }
        if (!hit && !(fx == snakeBonus_.first && fy == snakeBonus_.second)) {
            snakeFood_ = {fx, fy};
            return;
        }
    }
}

void FunGamesPanel::renderSnake(float dt, float dpiScale, float panelW) {
    ui::alignSmall();
    ImGui::Text("Skor %d     Rekor %d     Hız", snakeScore_, snakeBest_);
    ImGui::SameLine();
    if (ui::smallButton(snakeFastMode_ ? "Hızlı" : "Normal")) {
        snakeFastMode_ = !snakeFastMode_;
    }
    ImGui::SameLine();
    if (ui::smallButton(snakePaused_ ? "Devam Et" : "Duraklat")) {
        snakePaused_ = !snakePaused_;
    }
    ImGui::SameLine();
    if (ui::smallButton("Yeniden Başlat")) {
        resetSnake();
    }

    if (!ImGui::GetIO().WantTextInput) {
        if ((ImGui::IsKeyPressed(ImGuiKey_W) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)) && snakeDirY_ != 1) {
            snakeNextX_ = 0; snakeNextY_ = -1;
        } else if ((ImGui::IsKeyPressed(ImGuiKey_S) || ImGui::IsKeyPressed(ImGuiKey_DownArrow)) && snakeDirY_ != -1) {
            snakeNextX_ = 0; snakeNextY_ = 1;
        } else if ((ImGui::IsKeyPressed(ImGuiKey_A) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) && snakeDirX_ != 1) {
            snakeNextX_ = -1; snakeNextY_ = 0;
        } else if ((ImGui::IsKeyPressed(ImGuiKey_D) || ImGui::IsKeyPressed(ImGuiKey_RightArrow)) && snakeDirX_ != -1) {
            snakeNextX_ = 1; snakeNextY_ = 0;
        } else if (snakeGameOver_ && ImGui::IsKeyPressed(ImGuiKey_Space)) {
            resetSnake();
        }
    }

    snakeStepInterval_ = snakeFastMode_ ? 0.080f : 0.125f;
    if (!snakeGameOver_ && !snakePaused_) {
        if (snakeBonusTimer_ > 0.0f) {
            snakeBonusTimer_ -= dt;
            if (snakeBonusTimer_ <= 0.0f) {
                snakeBonus_ = {-1, -1};
            }
        }

        snakeStepTimer_ += dt;
        if (snakeStepTimer_ >= snakeStepInterval_) {
            snakeStepTimer_ -= snakeStepInterval_;
            snakeDirX_ = snakeNextX_;
            snakeDirY_ = snakeNextY_;

            int nx = snakeBody_.front().first + snakeDirX_;
            int ny = snakeBody_.front().second + snakeDirY_;

            if (nx < 0 || nx >= kSnakeW || ny < 0 || ny >= kSnakeH) {
                snakeGameOver_ = true;
            } else {
                bool ateFood = (nx == snakeFood_.first && ny == snakeFood_.second);
                bool ateBonus = (snakeBonusTimer_ > 0.0f && nx == snakeBonus_.first && ny == snakeBonus_.second);
                size_t checkLen = ateFood ? snakeBody_.size() : (snakeBody_.size() - 1);
                for (size_t i = 0; i < checkLen; ++i) {
                    if (snakeBody_[i].first == nx && snakeBody_[i].second == ny) {
                        snakeGameOver_ = true;
                        break;
                    }
                }

                if (!snakeGameOver_) {
                    snakeBody_.insert(snakeBody_.begin(), {nx, ny});
                    if (ateFood) {
                        snakeScore_ += 10;
                        snakeBest_ = std::max(snakeBest_, snakeScore_);
                        spawnSnakeFood();
                        if ((snakeScore_ % 50) == 0 && snakeBonusTimer_ <= 0.0f) {
                            snakeBonus_ = {nextRand(kSnakeW), nextRand(kSnakeH)};
                            snakeBonusTimer_ = 7.0f;
                        }
                    } else {
                        snakeBody_.pop_back();
                    }
                    if (ateBonus) {
                        snakeScore_ += 30;
                        snakeBest_ = std::max(snakeBest_, snakeScore_);
                        snakeBonus_ = {-1, -1};
                        snakeBonusTimer_ = 0.0f;
                    }
                }
            }
        }
    }

    float canvasW = panelW - 44.0f * dpiScale;
    float cell = std::floor(std::min(canvasW / kSnakeW, (376.0f * dpiScale) / kSnakeH));
    float boardW = cell * kSnakeW;
    float boardH = cell * kSnakeH;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (canvasW - boardW) * 0.5f));

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + boardW, p0.y + boardH), ui::kFeltDeep, 6.0f);

    for (int y = 0; y < kSnakeH; ++y) {
        for (int x = 0; x < kSnakeW; ++x) {
            if (((x + y) & 1) == 0) {
                ImVec2 a(p0.x + x * cell, p0.y + y * cell);
                dl->AddRectFilled(a, ImVec2(a.x + cell, a.y + cell), ui::kFeltSquare);
            }
        }
    }

    // Food & golden bonus
    {
        ImVec2 fc(p0.x + (snakeFood_.first + 0.5f) * cell, p0.y + (snakeFood_.second + 0.5f) * cell);
        dl->AddCircleFilled(fc, cell * 0.44f, IM_COL32(239, 68, 68, 70));
        dl->AddCircleFilled(fc, cell * 0.34f, IM_COL32(248, 82, 82, 255));
    }
    if (snakeBonusTimer_ > 0.0f && snakeBonus_.first >= 0) {
        ImVec2 bc(p0.x + (snakeBonus_.first + 0.5f) * cell, p0.y + (snakeBonus_.second + 0.5f) * cell);
        dl->AddCircleFilled(bc, cell * 0.48f, IM_COL32(250, 204, 21, 90));
        dl->AddCircleFilled(bc, cell * 0.36f, IM_COL32(250, 204, 21, 255));
    }

    // Snake body
    for (int i = static_cast<int>(snakeBody_.size()) - 1; i >= 0; --i) {
        float frac = (snakeBody_.size() > 1) ? (static_cast<float>(i) / (snakeBody_.size() - 1)) : 0.0f;
        int g = static_cast<int>(205 - 95 * frac);
        int b = static_cast<int>(137 - 50 * frac);
        ImU32 col = (i == 0) ? ui::kIvory : IM_COL32(static_cast<int>(86 - 40 * frac), g, b, 255);
        ImVec2 a(p0.x + snakeBody_[i].first * cell + 1.5f, p0.y + snakeBody_[i].second * cell + 1.5f);
        ImVec2 z(p0.x + (snakeBody_[i].first + 1) * cell - 1.5f, p0.y + (snakeBody_[i].second + 1) * cell - 1.5f);
        dl->AddRectFilled(a, z, col, cell * 0.25f);
        if (i == 0) {
            ImVec2 c((a.x + z.x) * 0.5f, (a.y + z.y) * 0.5f);
            dl->AddCircleFilled(ImVec2(c.x - 2.5f, c.y - 2.0f), 2.0f * dpiScale, IM_COL32(10, 14, 20, 255));
            dl->AddCircleFilled(ImVec2(c.x + 2.5f, c.y - 2.0f), 2.0f * dpiScale, IM_COL32(10, 14, 20, 255));
        }
    }

    dl->AddRect(p0, ImVec2(p0.x + boardW, p0.y + boardH), ui::kLine, 6.0f, 0, 1.8f);

    if (snakeGameOver_) {
        dl->AddRectFilled(p0, ImVec2(p0.x + boardW, p0.y + boardH), IM_COL32(8, 12, 18, 185), 6.0f);
        char overTxt[64];
        std::snprintf(overTxt, sizeof(overTxt), "OYUN BİTTİ! Skor: %d (Boşluk: Tekrar)", snakeScore_);
        ImVec2 ts = ImGui::CalcTextSize(overTxt);
        dl->AddText(ImVec2(p0.x + (boardW - ts.x) * 0.5f, p0.y + (boardH - ts.y) * 0.5f),
            IM_COL32(255, 255, 255, 255), overTxt);
    }

    ImGui::Dummy(ImVec2(boardW, boardH));
    ImGui::TextDisabled("Kontrol: W / A / S / D veya Yön Tuşları  •  Sarı yem +30 puan");
}

// ============================================================
// 2. WORDLE (4 LETTERS)
// ============================================================

void FunGamesPanel::resetWordle() {
    wordleTarget_ = kWordleWords[nextRand(kWordleCount)];
    for (auto& r : wordleRows_) r.clear();
    wordleCurRow_ = 0;
    wordleState_ = 0;
    wordleMsg_ = "4 harfli kelimeyi tahmin et. Türkçe harfler yerine I, U, O, S, G, C yaz.";
}

void FunGamesPanel::submitWordleGuess() {
    if (wordleState_ != 0 || wordleCurRow_ >= 6) return;
    const std::string& guess = wordleRows_[wordleCurRow_];
    if (guess.size() != 4) {
        wordleMsg_ = "4 harf doldurmalısın!";
        return;
    }
    if (guess == wordleTarget_) {
        ++wordleCurRow_;
        wordleState_ = 1;
        ++wordleStreak_;
        wordleMsg_ = "HARİKA! Kelimeyi bildin: " + wordleTarget_;
        return;
    }
    ++wordleCurRow_;
    if (wordleCurRow_ >= 6) {
        wordleState_ = 2;
        wordleStreak_ = 0;
        wordleMsg_ = "Bilemedin! Doğru kelime: " + wordleTarget_;
    } else {
        wordleMsg_.clear();
    }
}

void FunGamesPanel::renderWordle(float /*dt*/, float dpiScale, float panelW) {
    ui::alignSmall();
    ImGui::Text("Seri %d", wordleStreak_);
    ImGui::SameLine();
    if (ui::smallButton("Yeni Kelime")) {
        resetWordle();
    }
    if (!wordleMsg_.empty()) {
        ImVec4 mc = (wordleState_ == 1) ? ImVec4(0.133f, 0.827f, 0.400f, 1.0f)
                  : (wordleState_ == 2) ? ImVec4(0.984f, 0.443f, 0.522f, 1.0f)
                                        : ImGui::ColorConvertU32ToFloat4(ui::kMuted);
        ImGui::TextColored(mc, "%s", wordleMsg_.c_str());
    }

    auto evaluateRow = [&](int rowIdx) -> std::array<int, 4> {
        std::array<int, 4> res{0, 0, 0, 0};
        const std::string& g = wordleRows_[rowIdx];
        if (g.size() < 4) return res;
        int avail[26]{};
        for (int i = 0; i < 4; ++i) {
            if (g[i] == wordleTarget_[i]) {
                res[i] = 2;
            } else {
                avail[wordleTarget_[i] - 'A']++;
            }
        }
        for (int i = 0; i < 4; ++i) {
            if (res[i] == 2) continue;
            int idx = g[i] - 'A';
            if (idx >= 0 && idx < 26 && avail[idx] > 0) {
                res[i] = 1;
                --avail[idx];
            }
        }
        return res;
    };

    if (wordleState_ == 0 && !ImGui::GetIO().WantTextInput) {
        for (int k = 0; k < 26; ++k) {
            ImGuiKey key = static_cast<ImGuiKey>(ImGuiKey_A + k);
            if (ImGui::IsKeyPressed(key) && wordleRows_[wordleCurRow_].size() < 4) {
                wordleRows_[wordleCurRow_] += static_cast<char>('A' + k);
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !wordleRows_[wordleCurRow_].empty()) {
            wordleRows_[wordleCurRow_].pop_back();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            submitWordleGuess();
        }
    }

    int letterState[26];
    std::fill(std::begin(letterState), std::end(letterState), -1);
    for (int r = 0; r < wordleCurRow_; ++r) {
        auto st = evaluateRow(r);
        for (int c = 0; c < 4; ++c) {
            int li = wordleRows_[r][c] - 'A';
            if (li >= 0 && li < 26) {
                letterState[li] = std::max(letterState[li], st[c]);
            }
        }
    }

    // Draw 6x4 grid centered
    float cell = 34.0f * dpiScale;
    float gap = 5.0f * dpiScale;
    float gridW = 4 * cell + 3 * gap;
    float startX = ImGui::GetCursorScreenPos().x + std::max(0.0f, (panelW - 44.0f * dpiScale - gridW) * 0.5f);
    ImVec2 p0(startX, ImGui::GetCursorScreenPos().y);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    for (int r = 0; r < 6; ++r) {
        std::array<int, 4> st{};
        bool evaluated = (r < wordleCurRow_);
        if (evaluated) st = evaluateRow(r);

        for (int c = 0; c < 4; ++c) {
            ImVec2 a(p0.x + c * (cell + gap), p0.y + r * (cell + gap));
            ImVec2 b(a.x + cell, a.y + cell);

            ImU32 fill = ui::kFeltDeep;
            ImU32 border = IM_COL32(239, 230, 207, 60);
            if (evaluated) {
                if (st[c] == 2)      { fill = IM_COL32(34, 155, 76, 255);  border = fill; }
                else if (st[c] == 1) { fill = IM_COL32(195, 155, 36, 255); border = fill; }
                else                 { fill = ui::kControl;   border = fill; }
            } else if (r == wordleCurRow_ && c < static_cast<int>(wordleRows_[r].size())) {
                border = ui::kIvory;
            }

            dl->AddRectFilled(a, b, fill, 5.0f);
            dl->AddRect(a, b, border, 5.0f, 0, 1.5f);

            if (c < static_cast<int>(wordleRows_[r].size())) {
                char buf[2] = {wordleRows_[r][c], 0};
                float fs = cell * 0.56f;
                ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(fs, 100.0f, 0.0f, buf);
                dl->AddText(ImGui::GetFont(), fs,
                    ImVec2(a.x + (cell - ts.x) * 0.5f, a.y + (cell - ts.y) * 0.5f),
                    IM_COL32(248, 250, 255, 255), buf);
            }
        }
    }
    ImGui::Dummy(ImVec2(panelW - 44.0f * dpiScale, 6 * cell + 5 * gap + 4.0f));

    // On-screen QWERTY clickable keyboard
    const char* kbRows[3] = {"QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
    const float keyW = 42.0f * dpiScale;
    const float actW = 58.0f * dpiScale;
    const float keyGap = ImGui::GetStyle().ItemSpacing.x;
    const float left = ImGui::GetCursorPosX();
    for (int ri = 0; ri < 3; ++ri) {
        int n = static_cast<int>(std::strlen(kbRows[ri]));
        float rowW = n * keyW + (n - 1) * keyGap + (ri == 2 ? 2 * (actW + keyGap) : 0.0f);
        ImGui::SetCursorPosX(left + std::max(0.0f, (panelW - 44.0f * dpiScale - rowW) * 0.5f));
        if (ri == 2) {
            if (ImGui::Button("GİR", ImVec2(actW, 0.0f))) submitWordleGuess();
            ImGui::SameLine();
        }
        const char* keys = kbRows[ri];
        for (int ki = 0; keys[ki] != '\0'; ++ki) {
            if (ki > 0) ImGui::SameLine();
            char ch = keys[ki];
            int st = letterState[ch - 'A'];
            ImVec4 col = (st == 2) ? ImVec4(0.133f, 0.608f, 0.298f, 1.0f)
                       : (st == 1) ? ImVec4(0.76f, 0.60f, 0.14f, 1.0f)
                       : (st == 0) ? ImGui::ColorConvertU32ToFloat4(ui::kFeltDeep)
                                   : ImGui::ColorConvertU32ToFloat4(ui::kControl);
            ImGui::PushStyleColor(ImGuiCol_Button, col);
            char lbl[2] = {ch, 0};
            if (ImGui::Button(lbl, ImVec2(keyW, 0.0f))) {
                if (wordleState_ == 0 && wordleRows_[wordleCurRow_].size() < 4) {
                    wordleRows_[wordleCurRow_] += ch;
                }
            }
            ImGui::PopStyleColor();
        }
        if (ri == 2) {
            ImGui::SameLine();
            if (ImGui::Button("SİL", ImVec2(actW, 0.0f))) {
                if (wordleState_ == 0 && !wordleRows_[wordleCurRow_].empty()) {
                    wordleRows_[wordleCurRow_].pop_back();
                }
            }
        }
    }
}

// ============================================================
// 3. ENDLESS RUNNER (MARIO / SUBWAY SURFERS STYLE)
// ============================================================

void FunGamesPanel::resetRunner() {
    runnerY_ = 0.0f;
    runnerVy_ = 0.0f;
    runnerJumpsLeft_ = 2;
    runnerDucking_ = false;
    runnerSpeed_ = 300.0f;
    runnerDist_ = 0.0f;
    runnerCoins_ = 0;
    runnerScore_ = 0;
    runnerGameOver_ = false;
    runnerSpawnTimer_ = 0.7f;
    runnerObs_.clear();
    runnerCoinsList_.clear();
}

void FunGamesPanel::renderRunner(float dt, float dpiScale, float panelW) {
    ui::alignSmall();
    ImGui::Text("Skor %d     Mesafe %d m     Altın %d     Rekor %d",
        runnerScore_, static_cast<int>(runnerDist_ / 18.0f), runnerCoins_, runnerBest_);
    ImGui::SameLine();
    if (ui::smallButton("Yeniden Başlat")) {
        resetRunner();
    }

    float viewW = panelW - 44.0f * dpiScale;
    float viewH = 230.0f * dpiScale;
    float groundY = viewH - 40.0f * dpiScale;

    auto triggerJump = [&]() {
        if (runnerGameOver_) {
            resetRunner();
            return;
        }
        if (runnerJumpsLeft_ > 0) {
            runnerVy_ = (runnerJumpsLeft_ == 2) ? 470.0f : 420.0f;
            --runnerJumpsLeft_;
            runnerDucking_ = false;
        }
    };

    if (!ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space) || ImGui::IsKeyPressed(ImGuiKey_W) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
            triggerJump();
        }
        runnerDucking_ = (ImGui::IsKeyDown(ImGuiKey_S) || ImGui::IsKeyDown(ImGuiKey_DownArrow)) && runnerY_ < 6.0f;
    }

    runnerClock_ += dt;
    if (!runnerGameOver_) {
        runnerSpeed_ = std::min(680.0f, runnerSpeed_ + dt * 9.0f);
        float dx = runnerSpeed_ * dt * dpiScale;
        runnerDist_ += runnerSpeed_ * dt;
        runnerScore_ = static_cast<int>(runnerDist_ / 12.0f) + runnerCoins_ * 25;
        runnerBest_ = std::max(runnerBest_, runnerScore_);

        runnerVy_ -= 1420.0f * dt;
        runnerY_ += runnerVy_ * dt;
        if (runnerY_ <= 0.0f) {
            runnerY_ = 0.0f;
            runnerVy_ = 0.0f;
            runnerJumpsLeft_ = 2;
        }

        runnerSpawnTimer_ -= dt;
        if (runnerSpawnTimer_ <= 0.0f) {
            int kind = nextRand(10);
            RunnerObs obs;
            obs.x = viewW + 25.0f;
            if (kind < 5) {
                obs.kind = 0;
                obs.w = 24.0f * dpiScale;
                obs.h = 34.0f * dpiScale;
                obs.y = 0.0f;
            } else if (kind < 8) {
                obs.kind = 1;
                obs.w = 28.0f * dpiScale;
                obs.h = 54.0f * dpiScale;
                obs.y = 0.0f;
            } else {
                obs.kind = 2;
                obs.w = 34.0f * dpiScale;
                obs.h = 22.0f * dpiScale;
                obs.y = 32.0f * dpiScale;
            }
            runnerObs_.push_back(obs);

            for (int ci = 0; ci < 3; ++ci) {
                RunnerCoin coin;
                coin.x = obs.x + (ci - 1) * 28.0f * dpiScale;
                coin.y = (obs.kind == 2) ? (8.0f * dpiScale) : ((obs.h + 44.0f * dpiScale) - std::abs(ci - 1) * 14.0f * dpiScale);
                runnerCoinsList_.push_back(coin);
            }

            float minGap = std::max(0.62f, 1.35f - (runnerSpeed_ - 300.0f) / 620.0f);
            runnerSpawnTimer_ = minGap + nextRand(45) * 0.012f;
        }

        float pW = 24.0f * dpiScale;
        float pH = (runnerDucking_ ? 22.0f : 40.0f) * dpiScale;
        float pX = 64.0f * dpiScale;
        float pBottom = groundY - runnerY_ * dpiScale;
        float pTop = pBottom - pH;

        for (auto& o : runnerObs_) {
            o.x -= dx;
            float oTop = groundY - o.y - o.h;
            float oBot = groundY - o.y;
            if (pX + pW - 4 > o.x + 4 && pX + 4 < o.x + o.w - 4 &&
                pBottom - 3 > oTop + 3 && pTop + 3 < oBot - 3) {
                runnerGameOver_ = true;
            }
        }
        runnerObs_.erase(std::remove_if(runnerObs_.begin(), runnerObs_.end(), [](const RunnerObs& o) {
            return o.x + o.w < -20.0f;
        }), runnerObs_.end());

        for (auto& c : runnerCoinsList_) {
            c.x -= dx;
            if (!c.taken) {
                float cy = groundY - c.y;
                float pcx = pX + pW * 0.5f;
                float pcy = (pTop + pBottom) * 0.5f;
                if (std::abs(c.x - pcx) < 22.0f * dpiScale && std::abs(cy - pcy) < 24.0f * dpiScale) {
                    c.taken = true;
                    ++runnerCoins_;
                }
            }
        }
        runnerCoinsList_.erase(std::remove_if(runnerCoinsList_.begin(), runnerCoinsList_.end(), [](const RunnerCoin& c) {
            return c.taken || c.x < -20.0f;
        }), runnerCoinsList_.end());
    }

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilledMultiColor(p0, ImVec2(p0.x + viewW, p0.y + groundY),
        IM_COL32(12, 24, 28, 255), IM_COL32(12, 24, 28, 255),
        IM_COL32(30, 62, 58, 255), IM_COL32(30, 62, 58, 255));

    for (int ci = 0; ci < 5; ++ci) {
        float cx = std::fmod((ci * 170.0f - runnerDist_ * 0.18f) + 20000.0f, viewW + 80.0f) - 40.0f;
        float cy = 28.0f * dpiScale + (ci % 3) * 26.0f * dpiScale;
        dl->AddCircleFilled(ImVec2(p0.x + cx, p0.y + cy), 14.0f * dpiScale, IM_COL32(255, 255, 255, 24));
        dl->AddCircleFilled(ImVec2(p0.x + cx + 12.0f * dpiScale, p0.y + cy + 2.0f), 11.0f * dpiScale, IM_COL32(255, 255, 255, 22));
    }

    dl->AddRectFilled(ImVec2(p0.x, p0.y + groundY), ImVec2(p0.x + viewW, p0.y + viewH), ui::kFeltSquare);
    dl->AddLine(ImVec2(p0.x, p0.y + groundY), ImVec2(p0.x + viewW, p0.y + groundY), IM_COL32(34, 211, 102, 220), 2.5f);
    float tileStep = 40.0f * dpiScale;
    float offset = std::fmod(runnerDist_ * dpiScale, tileStep);
    dl->PushClipRect(p0, ImVec2(p0.x + viewW, p0.y + viewH), true);
    for (float tx = -offset; tx < viewW; tx += tileStep) {
        dl->AddLine(ImVec2(p0.x + tx, p0.y + groundY + 4), ImVec2(p0.x + tx - 14.0f * dpiScale, p0.y + viewH),
            IM_COL32(56, 189, 248, 55), 1.5f);
    }

    for (const auto& c : runnerCoinsList_) {
        ImVec2 cc(p0.x + c.x, p0.y + groundY - c.y);
        dl->AddCircleFilled(cc, 9.0f * dpiScale, IM_COL32(250, 204, 21, 90));
        dl->AddCircleFilled(cc, 6.5f * dpiScale, IM_COL32(250, 204, 21, 255));
        dl->AddCircle(cc, 6.5f * dpiScale, IM_COL32(255, 245, 160, 255), 12, 1.2f);
    }

    for (const auto& o : runnerObs_) {
        ImVec2 a(p0.x + o.x, p0.y + groundY - o.y - o.h);
        ImVec2 b(p0.x + o.x + o.w, p0.y + groundY - o.y);
        ImU32 col = (o.kind == 2) ? IM_COL32(249, 115, 22, 255) : IM_COL32(239, 68, 68, 255);
        dl->AddRectFilled(a, b, col, 4.0f);
        dl->AddRect(a, b, IM_COL32(255, 200, 200, 200), 4.0f, 0, 1.5f);
    }

    {
        float pW = 24.0f * dpiScale;
        float pH = (runnerDucking_ ? 22.0f : 40.0f) * dpiScale;
        float pX = p0.x + 64.0f * dpiScale;
        float pBot = p0.y + groundY - runnerY_ * dpiScale;
        float pTop = pBot - pH;

        float stride = (runnerY_ < 2.0f && !runnerGameOver_) ? std::sin(runnerClock_ * 22.0f) * 5.0f * dpiScale : 0.0f;
        dl->AddTriangleFilled(
            ImVec2(pX + 2, pTop + pH * 0.30f),
            ImVec2(pX - 12.0f * dpiScale, pTop + pH * 0.65f + stride * 0.4f),
            ImVec2(pX + 4, pTop + pH * 0.72f),
            IM_COL32(249, 115, 22, 220));
        dl->AddRectFilled(ImVec2(pX, pTop + 8.0f * dpiScale), ImVec2(pX + pW, pBot - 6.0f * dpiScale), IM_COL32(56, 189, 248, 255), 5.0f);
        dl->AddCircleFilled(ImVec2(pX + pW * 0.52f, pTop + 8.0f * dpiScale), 8.5f * dpiScale, IM_COL32(240, 248, 255, 255));
        dl->AddCircleFilled(ImVec2(pX + pW * 0.68f, pTop + 7.5f * dpiScale), 2.0f * dpiScale, IM_COL32(15, 23, 42, 255));
        dl->AddLine(ImVec2(pX + pW * 0.35f, pBot - 6.0f * dpiScale), ImVec2(pX + pW * 0.35f - stride, pBot), IM_COL32(226, 232, 240, 255), 3.0f);
        dl->AddLine(ImVec2(pX + pW * 0.70f, pBot - 6.0f * dpiScale), ImVec2(pX + pW * 0.70f + stride, pBot), IM_COL32(226, 232, 240, 255), 3.0f);
    }

    if (runnerGameOver_) {
        dl->AddRectFilled(p0, ImVec2(p0.x + viewW, p0.y + viewH), IM_COL32(8, 12, 20, 185), 6.0f);
        char gTxt[96];
        std::snprintf(gTxt, sizeof(gTxt), "ÇARPTIN! Skor: %d (Tıkla veya Boşluk ile yeniden başla)", runnerScore_);
        ImVec2 ts = ImGui::CalcTextSize(gTxt);
        dl->AddText(ImVec2(p0.x + (viewW - ts.x) * 0.5f, p0.y + (viewH - ts.y) * 0.5f),
            IM_COL32(255, 255, 255, 255), gTxt);
    }

    dl->PopClipRect();
    dl->AddRect(p0, ImVec2(p0.x + viewW, p0.y + viewH), ui::kLine, 6.0f, 0, 1.8f);
    ImGui::InvisibleButton("##runner_canvas", ImVec2(viewW, viewH));
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        triggerJump();
    }
    ImGui::TextDisabled("Zıpla + Çift Zıplama: Boşluk / W / Yukarı Ok / Tıkla   •   Eğil: S / Aşağı Ok");
}
