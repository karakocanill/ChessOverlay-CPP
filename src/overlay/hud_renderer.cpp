#include "overlay/hud_renderer.h"
#include "overlay/hud_shared.h"
#include "overlay/ui_kit.h"

#include <windows.h>

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace hud;

void HudRenderer::render(
    OverlayConfig& cfg,
    const OverlayStatus& status,
    OverlayActions& actions,
    InteractiveRect& outPanelRect,
    float dpiScale,
    const std::array<void*, 12>& pieceTextures,
    MistakeBook* mistakeBook
) {
    float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.001f, 0.1f);
    pulseClock_ += dt;

    if (status.currentFen != lastCoachFen_) {
        lastCoachFen_ = status.currentFen;
        coachRevealHidden_ = false;
    }

    ImGui::PushFont(nullptr, ui::px(18.0f));
    drawBoardOverlay(cfg, status, dt, dpiScale);

    if (cfg.selectingRegion) {
        drawRegionSelector(cfg, actions, dpiScale);
    }
    ImGui::PopFont();

    float targetPanel = cfg.showPanel ? 1.0f : 0.0f;
    panelAnim_ += (targetPanel - panelAnim_) * std::min(1.0f, dt * 16.0f);
    if (std::abs(targetPanel - panelAnim_) < 0.004f) panelAnim_ = targetPanel; // Let the picture settle: still frames are not redrawn
    if (panelAnim_ > 0.02f) {
        drawControlPanel(cfg, status, actions, outPanelRect, dt, pieceTextures, mistakeBook);
    } else {
        outPanelRect.active = false;
    }
}

void HudRenderer::drawBoardOverlay(const OverlayConfig& cfg, const OverlayStatus& status, float dt, float dpiScale) {
    if (!status.boardLocked || !status.boardRect.valid || !status.boardVisible) return;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const BoardRect& r = status.boardRect;
    float sq = static_cast<float>(r.size) / 8.0f;
    // Last line of defence: never draw an arrow whose move is impossible for the piece on its start square
    // (checking both the tracked board and the pieces most recently recognized from the board pixels).
    auto arrowMatchesBoard = [&](const std::string& uci, char expectedSide) -> bool {
        if (uci.size() < 4) return false;
        if (status.fenValid && !BoardState::canMovePiece(status.detectedBoard, uci, expectedSide)) {
            return false;
        }
        if (status.hasSeenBoard && !BoardState::canMovePiece(status.seenBoard, uci, expectedSide)) {
            return false;
        }
        return true;
    };

    bool showForSide = true;
    if (cfg.myColor == 0) {
        char mySide = cfg.flipped ? 'b' : 'w';
        if (status.sideToMove != mySide) showForSide = false;
    } else if (cfg.myColor == 1 && status.sideToMove != 'w') {
        showForSide = false;
    } else if (cfg.myColor == 2 && status.sideToMove != 'b') {
        showForSide = false;
    }

    bool drawTrapArrow = false;
    int trapFr = 0, trapFc = 0, trapTr = 0, trapTc = 0;
    if (cfg.showArrows && showForSide && status.trap.active &&
        (status.trap.status == trap::TrapStatus::Following || status.trap.status == trap::TrapStatus::Armed) &&
        !status.trap.moveUci.empty() &&
        arrowMatchesBoard(status.trap.moveUci, status.sideToMove) &&
        uciToBoardRC(status.trap.moveUci.substr(0, 2), trapFr, trapFc) &&
        uciToBoardRC(status.trap.moveUci.substr(2, 2), trapTr, trapTc)) {
        drawTrapArrow = true;
    }

    // Arrows fade in once per position and then stand still. A steady picture is easier to read,
    // and the full-screen window only has to be redrawn when something really changed.
    const bool haveArrows = drawTrapArrow ||
                            (cfg.coachMode ? status.coachDecision.active : !status.displayLines.empty()) ||
                            (status.hint.enabled && status.hint.ready);
    if (!haveArrows) {
        shownArrows_.clear();
    } else if (shownArrows_ != status.currentFen) {
        shownArrows_ = status.currentFen;
        arrowFade_ = 0.0f;
    }
    arrowFade_ = std::min(1.0f, arrowFade_ + dt / 0.14f);
    const float opacity = cfg.arrowOpacity * arrowFade_;

    if (cfg.showBoardBounds) {
        ImU32 bracketCol = status.calibrated
            ? IM_COL32(34, 211, 102, 200)
            : (cfg.autoDetectBoard ? IM_COL32(251, 191, 36, 200) : IM_COL32(56, 189, 248, 200));
        ImU32 glowCol = status.calibrated
            ? IM_COL32(34, 211, 102, 48)
            : IM_COL32(56, 189, 248, 48);
        float arm = std::max(16.0f * dpiScale, sq * 0.34f);
        float x0 = static_cast<float>(r.x);
        float y0 = static_cast<float>(r.y);
        float x1 = x0 + r.size;
        float y1 = y0 + r.size;
        float t = 2.8f * dpiScale;

        auto drawCorner = [&](ImVec2 c, ImVec2 dx, ImVec2 dy) {
            dl->AddLine(c, ImVec2(c.x + dx.x, c.y + dx.y), glowCol, t * 2.4f);
            dl->AddLine(c, ImVec2(c.x + dy.x, c.y + dy.y), glowCol, t * 2.4f);
            dl->AddLine(c, ImVec2(c.x + dx.x, c.y + dx.y), bracketCol, t);
            dl->AddLine(c, ImVec2(c.x + dy.x, c.y + dy.y), bracketCol, t);
        };
        drawCorner(ImVec2(x0, y0), ImVec2(arm, 0), ImVec2(0, arm));
        drawCorner(ImVec2(x1, y0), ImVec2(-arm, 0), ImVec2(0, arm));
        drawCorner(ImVec2(x0, y1), ImVec2(arm, 0), ImVec2(0, -arm));
        drawCorner(ImVec2(x1, y1), ImVec2(-arm, 0), ImVec2(0, -arm));
    }

    if (cfg.showEvalBar && !status.analysis.lines.empty() && status.analysis.fen == status.currentFen) {
        const PvLine& best = status.analysis.lines.front();
        double targetFrac = 0.5;
        if (best.isMate) {
            int wm = (status.analysis.sideToMove == 'w') ? best.mateIn : -best.mateIn;
            targetFrac = (wm > 0) ? 0.98 : 0.02;
        } else {
            int whiteCp = (status.analysis.sideToMove == 'w') ? best.scoreCp : -best.scoreCp;
            targetFrac = 0.5 + 0.5 * std::tanh(static_cast<double>(whiteCp) / 420.0);
            targetFrac = std::clamp(targetFrac, 0.04, 0.96);
        }

        displayedWhiteFrac_ += (static_cast<float>(targetFrac) - displayedWhiteFrac_) * std::min(1.0f, dt * 8.5f);
        if (std::abs(static_cast<float>(targetFrac) - displayedWhiteFrac_) < 0.002f) displayedWhiteFrac_ = static_cast<float>(targetFrac);

        float barW = 20.0f * dpiScale;
        float barX0 = std::max(6.0f, static_cast<float>(r.x) - barW - 8.0f * dpiScale);
        float barY0 = static_cast<float>(r.y);
        float barY1 = barY0 + r.size;

        dl->AddRectFilled(ImVec2(barX0 - 2, barY0 - 2), ImVec2(barX0 + barW + 2, barY1 + 2), IM_COL32(10, 14, 22, 235), 5.0f);
        dl->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX0 + barW, barY1), IM_COL32(34, 38, 48, 240), 4.0f);

        float whiteH = r.size * displayedWhiteFrac_;
        if (!cfg.flipped) {
            dl->AddRectFilled(ImVec2(barX0, barY1 - whiteH), ImVec2(barX0 + barW, barY1), IM_COL32(240, 243, 248, 245), 4.0f);
        } else {
            dl->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX0 + barW, barY0 + whiteH), IM_COL32(240, 243, 248, 245), 4.0f);
        }
        dl->AddRect(ImVec2(barX0, barY0), ImVec2(barX0 + barW, barY1), IM_COL32(255, 255, 255, 45), 4.0f);

        std::string evalStr = formatScore(best, status.analysis.sideToMove);
        ImVec2 txtSize = ImGui::CalcTextSize(evalStr.c_str());
        float labelY = (displayedWhiteFrac_ >= 0.5f) ? (barY1 - txtSize.y - 6.0f) : (barY0 + 6.0f);
        if (cfg.flipped) {
            labelY = (displayedWhiteFrac_ >= 0.5f) ? (barY0 + 6.0f) : (barY1 - txtSize.y - 6.0f);
        }
        dl->AddRectFilled(
            ImVec2(barX0 - 6, labelY - 3),
            ImVec2(barX0 + std::max(barW + 6, txtSize.x + 10), labelY + txtSize.y + 3),
            IM_COL32(19, 38, 31, 240),
            4.0f
        );
        dl->AddText(ImVec2(barX0 + 2, labelY), IM_COL32(242, 246, 252, 255), evalStr.c_str());
    }

    // Opponent's threat, drawn below the suggestions (omitted while a trap arrow is shown)
    const char oppSide = (status.sideToMove == 'w') ? 'b' : 'w';
    if (!drawTrapArrow && cfg.showThreat && cfg.showArrows && showForSide && haveArrows && arrowMatchesBoard(status.threatUci, oppSide)) {
        int fr = 0, fc = 0, tr = 0, tc = 0;
        if (uciToBoardRC(status.threatUci.substr(0, 2), fr, fc) && uciToBoardRC(status.threatUci.substr(2, 2), tr, tc)) {
            ImVec2 to = squareCenter(r, tr, tc, cfg.flipped);
            drawArrow(dl, squareCenter(r, fr, fc, cfg.flipped), to,
                toCol32(ImVec4(0.94f, 0.27f, 0.27f, 1.0f), opacity * 0.85f),
                std::clamp(sq * 0.09f, 4.0f, 9.0f), std::clamp(sq * 0.24f, 10.0f, 22.0f), 0, 0);
            dl->AddCircle(to, sq * 0.44f, IM_COL32(240, 70, 70, static_cast<int>(210 * arrowFade_)), 40, 2.6f * dpiScale);
        }
    }

    // Hint ladder stage 2: soft pulse-free glow on the START square of the best suggestion (no destination)
    if (!drawTrapArrow && status.hint.enabled && status.hint.ready && status.hint.stage == 2 &&
        cfg.showArrows && showForSide && status.hint.fromSquare.size() == 2) {
        int fr = 0, fc = 0;
        if (uciToBoardRC(status.hint.fromSquare, fr, fc)) {
            bool okPiece = true;
            if (status.fenValid) {
                const char p = status.detectedBoard[fr][fc];
                okPiece = (status.sideToMove == 'w') ? (p >= 'A' && p <= 'Z') : (p >= 'a' && p <= 'z');
            }
            if (okPiece) {
                int sr = cfg.flipped ? (7 - fr) : fr;
                int sc = cfg.flipped ? (7 - fc) : fc;
                ImVec2 p0(r.x + sc * sq, r.y + sr * sq);
                ImVec2 p1(p0.x + sq, p0.y + sq);
                float inset = 2.0f * dpiScale;
                dl->AddRectFilled(p0, p1, IM_COL32(222, 172, 95, static_cast<int>(54 * arrowFade_)), 4.0f);
                dl->AddRect(ImVec2(p0.x + inset, p0.y + inset), ImVec2(p1.x - inset, p1.y - inset),
                            IM_COL32(222, 172, 95, static_cast<int>(115 * arrowFade_)), 4.0f, 0, 5.0f * dpiScale);
                dl->AddRect(p0, p1, IM_COL32(239, 230, 207, static_cast<int>(215 * arrowFade_)), 4.0f, 0, 2.2f * dpiScale);
            }
        }
    }

    // Trap box, Hint ladder HUD box, Coach box, and "Neden hata?" box share one stacked layout below the board
    // (or above the board when there is no room below) so they never overlap.
    bool drawTrapBox = false;
    std::string trapHdr;
    std::string trapBody;
    ImU32 trapBorderCol = ui::kBoxwood;
    ImU32 trapHdrCol = ui::kBoxwood;
    if (cfg.showArrows && status.trap.active) {
        const auto st = status.trap.status;
        if (st == trap::TrapStatus::Armed || st == trap::TrapStatus::Following) {
            drawTrapBox = true;
            if (status.trap.total > 0) {
                trapHdr = "Tuzak: " + status.trap.name + " · " +
                          std::to_string(status.trap.step) + "/" + std::to_string(status.trap.total);
            } else {
                trapHdr = "Tuzak: " + status.trap.name;
            }
            trapBody = status.trap.message;
            trapBorderCol = ui::kBoxwood;
            trapHdrCol = ui::kBoxwood;
        } else if (st == trap::TrapStatus::Broken || st == trap::TrapStatus::Completed) {
            const auto now = std::chrono::steady_clock::now();
            if (status.trap.eventId != shownTrapEventId_) {
                shownTrapEventId_ = status.trap.eventId;
                trapEventShownAt_ = now;
            }
            const float elapsed = std::chrono::duration<float>(now - trapEventShownAt_).count();
            if (elapsed < 6.0f) {
                drawTrapBox = true;
                trapHdr = "Tuzak: " + status.trap.name;
                trapBody = status.trap.message;
                trapBorderCol = (st == trap::TrapStatus::Completed) ? ui::kGood : ui::kBad;
                trapHdrCol = (st == trap::TrapStatus::Completed) ? ui::kGood : ui::kBad;
            }
        }
    }

    const bool drawHintBox =
        !drawTrapArrow && status.hint.enabled && status.hint.ready && status.hint.stage < 3 && cfg.showArrows && showForSide;
    const bool drawCoachBox =
        !drawTrapArrow && !drawHintBox && cfg.coachMode && cfg.showArrows && showForSide && status.coachDecision.active && cfg.coachShowBoardBox;

    bool drawMistakeBox = false;
    {
        const LiveMistakeNotice& mn = status.lastMistake;
        const std::string curKey = status.currentFen.empty() ? std::string() : StockfishUCI::positionKey(status.currentFen);
        const bool matchesPos = mn.valid && !mn.reason.text.empty() && !status.currentFen.empty() &&
            (status.currentFen == mn.afterFen ||
             curKey == StockfishUCI::positionKey(mn.afterFen) ||
             (!mn.oppReplyAfterFen.empty() &&
              (status.currentFen == mn.oppReplyAfterFen ||
               curKey == StockfishUCI::positionKey(mn.oppReplyAfterFen))));
        if (matchesPos) {
            const auto now = std::chrono::steady_clock::now();
            if (mn.id != shownMistakeId_) {
                shownMistakeId_ = mn.id;
                mistakeShownAt_ = now;
            }
            const float elapsed = std::chrono::duration<float>(now - mistakeShownAt_).count();
            if (elapsed < 12.0f && cfg.showMistakeReason && cfg.showArrows) {
                drawMistakeBox = true;
            }
        }
    }

    const float padX = 10.0f * dpiScale;
    const float padY = 8.0f * dpiScale;
    const float fontSz = ImGui::GetFontSize();
    const float lineH = ImGui::GetTextLineHeight();
    const float maxBoxW = std::clamp(static_cast<float>(r.size), 280.0f * dpiScale, 520.0f * dpiScale);
    const float boxGap = 6.0f * dpiScale;

    // Measure Trap box
    float trapBoxW = 0.0f, trapBoxH = 0.0f, trapWrapW = 0.0f;
    ImVec2 trapBodySz(0.0f, 0.0f);
    if (drawTrapBox) {
        trapBoxW = maxBoxW;
        trapWrapW = std::max(40.0f * dpiScale, trapBoxW - padX * 2.0f);
        if (!trapBody.empty()) {
            trapBodySz = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, trapWrapW, trapBody.c_str());
        }
        trapBoxH = padY * 2.0f + lineH + (trapBodySz.y > 0.0f ? (3.0f * dpiScale + trapBodySz.y) : 0.0f);
    }

    // Measure Hint box
    const char* hintKeyPrompt = (status.hint.stage == 0) ? "F4: ipucu"
                              : (status.hint.stage == 1) ? "F4: taşı göster"
                                                         : "F4: hamleyi göster";
    const std::string hintThreat = cfg.coachMode ? status.coachDecision.threatWarning : std::string();
    float hintBoxW = 0.0f, hintBoxH = 0.0f, hintWrapW = 0.0f;
    ImVec2 hintIdeaSz(0.0f, 0.0f), hintThreatSz(0.0f, 0.0f);
    if (drawHintBox) {
        ImVec2 promptSz = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, 0.0f, hintKeyPrompt);
        hintBoxW = maxBoxW;
        if (status.hint.stage == 0 && hintThreat.empty()) {
            hintBoxW = std::min(maxBoxW, std::max(promptSz.x + padX * 2.0f, 120.0f * dpiScale));
        }
        hintWrapW = std::max(40.0f * dpiScale, hintBoxW - padX * 2.0f);
        if (status.hint.stage >= 1 && !status.hint.idea.empty()) {
            hintIdeaSz = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, hintWrapW, status.hint.idea.c_str());
        }
        if (!hintThreat.empty()) {
            hintThreatSz = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, hintWrapW, hintThreat.c_str());
        }
        hintBoxH = padY * 2.0f + lineH;
        if (hintIdeaSz.y > 0.0f) hintBoxH += hintIdeaSz.y + 4.0f * dpiScale;
        if (hintThreatSz.y > 0.0f) hintBoxH += hintThreatSz.y + 4.0f * dpiScale;
    }

    // Measure Coach box
    char coachHdrBuf[120]{};
    float coachBoxW = 0.0f, coachBoxH = 0.0f;
    ImVec2 coachNoteSz(0.0f, 0.0f);
    if (drawCoachBox) {
        const CoachDecision& cd = status.coachDecision;
        coachBoxW = maxBoxW;
        std::snprintf(coachHdrBuf, sizeof(coachHdrBuf), "Koç · %d Elo · %%%.0f · %s",
            cfg.coachTargetElo, cfg.coachPlayerAccuracy, cd.headline.c_str());
        coachNoteSz = ImGui::GetFont()->CalcTextSizeA(fontSz, coachBoxW - padX * 2.0f, coachBoxW - padX * 2.0f, cd.coachNote.c_str());
        const float threatH = cd.threatWarning.empty() ? 0.0f : (lineH + 6.0f * dpiScale);
        coachBoxH = padY * 2.0f + lineH + 4.0f * dpiScale + coachNoteSz.y + threatH;
    }

    // Measure "Neden hata?" box
    const char* mistakePrefix = "Neden hata? ";
    float mistakeBoxW = 0.0f, mistakeBoxH = 0.0f, mistakeWrapW = 0.0f, mistakePrefixW = 0.0f;
    bool mistakeSingleLine = false;
    ImVec2 mistakeTextSz(0.0f, 0.0f);
    if (drawMistakeBox) {
        mistakeBoxW = maxBoxW;
        mistakeWrapW = std::max(40.0f * dpiScale, mistakeBoxW - padX * 2.0f);
        mistakePrefixW = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, 0.0f, mistakePrefix).x;
        const ImVec2 singleSz = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, 0.0f, status.lastMistake.reason.text.c_str());
        if (mistakePrefixW + singleSz.x <= mistakeWrapW) {
            mistakeSingleLine = true;
            mistakeBoxH = padY * 2.0f + lineH;
        } else {
            mistakeSingleLine = false;
            mistakeTextSz = ImGui::GetFont()->CalcTextSizeA(fontSz, FLT_MAX, mistakeWrapW, status.lastMistake.reason.text.c_str());
            mistakeBoxH = padY * 2.0f + lineH + 3.0f * dpiScale + mistakeTextSz.y;
        }
    }

    // Compute stacked Y anchor (below board if all active boxes fit, otherwise above board)
    float totalBoxesH = 0.0f;
    int activeBoxCount = 0;
    auto addBoxHeight = [&](float h) {
        if (h <= 0.0f) return;
        if (activeBoxCount > 0) totalBoxesH += boxGap;
        totalBoxesH += h;
        ++activeBoxCount;
    };
    addBoxHeight(trapBoxH);
    addBoxHeight(hintBoxH);
    addBoxHeight(coachBoxH);
    addBoxHeight(mistakeBoxH);

    const float dispH = ImGui::GetIO().DisplaySize.y;
    const float boxX = static_cast<float>(r.x);
    float stackY = (r.y + r.size + totalBoxesH + 10.0f < dispH)
        ? (r.y + r.size + 8.0f)
        : std::max(8.0f, static_cast<float>(r.y) - totalBoxesH - 8.0f);

    // Draw Trap box
    if (drawTrapBox) {
        const ImVec2 b0(boxX, stackY);
        const ImVec2 b1(boxX + trapBoxW, stackY + trapBoxH);
        dl->AddRectFilled(b0, b1, IM_COL32(19, 38, 31, 240), 8.0f);
        dl->AddRect(b0, b1, trapBorderCol, 8.0f, 0, 1.8f);
        float curY = stackY + padY;
        dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY), trapHdrCol, trapHdr.c_str());
        if (trapBodySz.y > 0.0f) {
            curY += lineH + 3.0f * dpiScale;
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY),
                IM_COL32(236, 242, 248, 255), trapBody.c_str(), nullptr, trapWrapW);
        }
        stackY += trapBoxH + boxGap;
    }

    // Draw Hint box
    if (drawHintBox) {
        const ImVec2 b0(boxX, stackY);
        const ImVec2 b1(boxX + hintBoxW, stackY + hintBoxH);
        const ImU32 borderCol = !hintThreat.empty() ? IM_COL32(239, 68, 68, 220)
                              : (status.hint.stage == 2 ? IM_COL32(222, 172, 95, 210)
                                                        : IM_COL32(34, 211, 102, 180));
        dl->AddRectFilled(b0, b1, IM_COL32(19, 38, 31, 240), 8.0f);
        dl->AddRect(b0, b1, borderCol, 8.0f, 0, 1.8f);

        float curY = stackY + padY;
        if (hintIdeaSz.y > 0.0f) {
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY), IM_COL32(236, 242, 248, 255),
                status.hint.idea.c_str(), nullptr, hintWrapW);
            curY += hintIdeaSz.y + 4.0f * dpiScale;
        }
        dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY),
            status.hint.stage == 0 ? ui::kIvory : ui::kBoxwood, hintKeyPrompt);
        curY += lineH + 4.0f * dpiScale;
        if (hintThreatSz.y > 0.0f) {
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY), IM_COL32(252, 105, 110, 255),
                hintThreat.c_str(), nullptr, hintWrapW);
        }
        stackY += hintBoxH + boxGap;
    }

    if (drawTrapArrow) {
        auto drawSqHighlight = [&](int rr, int cc, ImU32 fillCol, ImU32 borderCol) {
            int sr = cfg.flipped ? (7 - rr) : rr;
            int sc = cfg.flipped ? (7 - cc) : cc;
            ImVec2 p0(r.x + sc * sq, r.y + sr * sq);
            ImVec2 p1(p0.x + sq, p0.y + sq);
            dl->AddRectFilled(p0, p1, fillCol);
            dl->AddRect(p0, p1, borderCol, 2.0f, 0, 2.4f * dpiScale);
        };
        const int ringAlpha = static_cast<int>(215 * arrowFade_);
        drawSqHighlight(trapFr, trapFc, IM_COL32(222, 172, 95, 38), IM_COL32(222, 172, 95, ringAlpha));
        drawSqHighlight(trapTr, trapTc, IM_COL32(222, 172, 95, 62), IM_COL32(222, 172, 95, std::min(255, ringAlpha + 30)));

        ImVec2 fromPt = squareCenter(r, trapFr, trapFc, cfg.flipped);
        ImVec2 toPt = squareCenter(r, trapTr, trapTc, cfg.flipped);
        char promo = (status.trap.moveUci.size() >= 5) ? status.trap.moveUci[4] : 0;
        float baseW = std::clamp(sq * 0.16f, 6.0f, 15.0f);
        float headLen = std::clamp(sq * 0.34f, 14.0f, 30.0f);
        ImU32 trapArrowCol = IM_COL32(222, 172, 95, static_cast<int>(std::clamp(opacity, 0.0f, 1.0f) * 255.0f));
        drawArrow(dl, fromPt, toPt, trapArrowCol, baseW, headLen, promo, 0);
    } else if (cfg.coachMode && cfg.showArrows && showForSide && status.coachDecision.active) {
        const CoachDecision& cd = status.coachDecision;
        auto drawCoachMove = [&](const std::string& uci, ImU32 arrowCol, ImU32 sqFill, ImU32 sqBorder, float thicknessScale, int badge) {
            if (!arrowMatchesBoard(uci, status.sideToMove)) return;
            int fr, fc, tr, tc;
            if (!uciToBoardRC(uci.substr(0, 2), fr, fc)) return;
            if (!uciToBoardRC(uci.substr(2, 2), tr, tc)) return;

            auto drawSqHighlight = [&](int rr, int cc) {
                int sr = cfg.flipped ? (7 - rr) : rr;
                int sc = cfg.flipped ? (7 - cc) : cc;
                ImVec2 p0(r.x + sc * sq, r.y + sr * sq);
                ImVec2 p1(p0.x + sq, p0.y + sq);
                dl->AddRectFilled(p0, p1, sqFill);
                dl->AddRect(p0, p1, sqBorder, 2.0f, 0, 2.4f * dpiScale);
            };
            drawSqHighlight(fr, fc);
            drawSqHighlight(tr, tc);

            ImVec2 fromPt = squareCenter(r, fr, fc, cfg.flipped);
            ImVec2 toPt = squareCenter(r, tr, tc, cfg.flipped);
            char promo = (uci.size() >= 5) ? uci[4] : 0;
            float baseW = std::clamp(sq * 0.16f, 6.0f, 15.0f) * thicknessScale;
            float headLen = std::clamp(sq * 0.34f, 14.0f, 30.0f) * thicknessScale;
            drawArrow(dl, fromPt, toPt, arrowCol, baseW, headLen, promo, badge);
        };

        if (coachRevealHidden_ && !cd.hiddenBestUci.empty() && cd.hiddenBestUci != cd.recommendedUci) {
            drawCoachMove(cd.hiddenBestUci,
                toCol32(ImVec4(0.655f, 0.545f, 0.980f, 1.0f), opacity),
                IM_COL32(167, 139, 250, 38),
                IM_COL32(167, 139, 250, 190),
                0.85f, 0);
        }

        if (cfg.coachArrowCount >= 3 && !cd.thirdUci.empty() && !cd.isTrapTest) {
            ImVec4 tint = rankBaseColor(2);
            tint.w = 0.12f;
            ImVec4 edge = tint;
            edge.w = 0.68f;
            drawCoachMove(cd.thirdUci, toCol32(rankBaseColor(2), opacity * 0.88f),
                          ImGui::ColorConvertFloat4ToU32(tint), ImGui::ColorConvertFloat4ToU32(edge), 0.74f, 3);
        }

        if (cfg.coachArrowCount >= 2 && !cd.secondUci.empty() && cd.secondUci != cd.recommendedUci && !cd.isTrapTest) {
            drawCoachMove(cd.secondUci,
                toCol32(rankBaseColor(1), opacity * 0.92f),
                IM_COL32(56, 189, 248, 30),
                IM_COL32(56, 189, 248, 175),
                0.84f, 2);
        }

        if (cd.isTrapTest && !coachRevealHidden_) {
            drawCoachMove(cd.recommendedUci,
                toCol32(ImVec4(0.984f, 0.749f, 0.141f, 1.0f), opacity),
                IM_COL32(251, 191, 36, 45),
                IM_COL32(251, 191, 36, 210),
                1.0f, 0);
        } else {
            drawCoachMove(cd.recommendedUci,
                toCol32(rankBaseColor(0), opacity),
                IM_COL32(34, 211, 102, 42),
                IM_COL32(34, 211, 102, static_cast<int>(210 * arrowFade_)),
                1.0f, (cfg.coachArrowCount >= 2 && !cd.secondUci.empty()) ? 1 : 0);
        }

        if (drawCoachBox) {
            const ImVec2 b0(boxX, stackY);
            const ImVec2 b1(boxX + coachBoxW, stackY + coachBoxH);
            const ImU32 borderCol = !cd.threatWarning.empty() ? IM_COL32(239, 68, 68, 220)
                                  : cd.isTrapTest ? IM_COL32(251, 191, 36, 200)
                                                  : IM_COL32(34, 211, 102, 180);
            dl->AddRectFilled(b0, b1, IM_COL32(19, 38, 31, 240), 8.0f);
            dl->AddRect(b0, b1, borderCol, 8.0f, 0, 1.8f);

            float curY = stackY + padY;
            const ImU32 hdrCol = cd.isTrapTest ? ui::kBoxwood : ui::kIvory;
            dl->AddText(ImVec2(boxX + padX, curY), hdrCol, coachHdrBuf);
            curY += lineH + 4.0f * dpiScale;
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY), IM_COL32(236, 242, 248, 255),
                cd.coachNote.c_str(), nullptr, coachBoxW - padX * 2.0f);
            curY += coachNoteSz.y + 4.0f * dpiScale;
            if (!cd.threatWarning.empty()) {
                dl->AddText(ImVec2(boxX + padX, curY), IM_COL32(252, 105, 110, 255), cd.threatWarning.c_str());
            }
            stackY += coachBoxH + boxGap;
        }
    } else if (cfg.showArrows && showForSide && !status.displayLines.empty() &&
               status.analysis.fen == status.currentFen &&
               status.analysis.sideToMove == status.sideToMove) {
        int maxAllowed = std::clamp(cfg.arrowCount, 1, 10);
        std::vector<const PvLine*> linesToDraw;
        linesToDraw.reserve(maxAllowed);
        for (const PvLine& line : status.displayLines) {
            if (static_cast<int>(linesToDraw.size()) >= maxAllowed) break;
            if (!arrowMatchesBoard(line.uciMove, status.sideToMove)) continue;
            int fr = 0, fc = 0, tr = 0, tc = 0;
            if (!uciToBoardRC(line.uciMove.substr(0, 2), fr, fc)) continue;
            if (!uciToBoardRC(line.uciMove.substr(2, 2), tr, tc)) continue;
            bool dup = false;
            for (const PvLine* existing : linesToDraw) {
                if (existing->uciMove == line.uciMove) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                linesToDraw.push_back(&line);
            }
        }

        int count = static_cast<int>(linesToDraw.size());
        bool showBadges = (count > 3);

        for (int i = count - 1; i >= 0; --i) {
            const PvLine& line = *linesToDraw[i];
            int fr = 0, fc = 0, tr = 0, tc = 0;
            uciToBoardRC(line.uciMove.substr(0, 2), fr, fc);
            uciToBoardRC(line.uciMove.substr(2, 2), tr, tc);

            if (i == 0) {
                int ringAlpha = static_cast<int>(200 * arrowFade_);
                auto drawSqHighlight = [&](int rr, int cc, ImU32 fillCol, ImU32 borderCol) {
                    int sr = cfg.flipped ? (7 - rr) : rr;
                    int sc = cfg.flipped ? (7 - cc) : cc;
                    ImVec2 p0(r.x + sc * sq, r.y + sr * sq);
                    ImVec2 p1(p0.x + sq, p0.y + sq);
                    dl->AddRectFilled(p0, p1, fillCol);
                    dl->AddRect(p0, p1, borderCol, 2.0f, 0, 2.4f * dpiScale);
                };
                drawSqHighlight(fr, fc, IM_COL32(34, 211, 102, 34), IM_COL32(34, 211, 102, ringAlpha));
                drawSqHighlight(tr, tc, IM_COL32(34, 211, 102, 58), IM_COL32(34, 211, 102, std::min(255, ringAlpha + 35)));
            }

            ImVec2 fromPt = squareCenter(r, fr, fc, cfg.flipped);
            ImVec2 toPt = squareCenter(r, tr, tc, cfg.flipped);
            char promo = (line.uciMove.size() >= 5) ? line.uciMove[4] : 0;

            float rankScale = std::max(0.45f, 1.0f - i * 0.08f);
            float baseW = std::clamp(sq * 0.16f, 6.0f, 15.0f) * rankScale;
            float headLen = std::clamp(sq * 0.34f, 14.0f, 30.0f) * std::max(0.65f, rankScale);
            float alphaFactor = opacity * std::max(0.55f, 1.0f - i * 0.05f);
            ImU32 arrowCol = toCol32(rankBaseColor(i), alphaFactor);

            drawArrow(dl, fromPt, toPt, arrowCol, baseW, headLen, promo, showBadges ? (i + 1) : 0);
        }
    }

    // Draw "Neden hata?" box in the shared stack
    if (drawMistakeBox) {
        const bool isBlunder = (status.lastMistake.cls == MoveClass::Blunder);
        const ImVec2 b0(boxX, stackY);
        const ImVec2 b1(boxX + mistakeBoxW, stackY + mistakeBoxH);
        const ImU32 borderCol = isBlunder ? IM_COL32(239, 68, 68, 220) : IM_COL32(230, 145, 44, 215);
        const ImU32 titleCol = isBlunder ? IM_COL32(252, 120, 120, 255) : ui::kBoxwood;
        dl->AddRectFilled(b0, b1, IM_COL32(19, 38, 31, 240), 8.0f);
        dl->AddRect(b0, b1, borderCol, 8.0f, 0, 1.8f);

        float curY = stackY + padY;
        if (mistakeSingleLine) {
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY), titleCol, mistakePrefix);
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX + mistakePrefixW, curY),
                IM_COL32(236, 242, 248, 255), status.lastMistake.reason.text.c_str());
        } else {
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY), titleCol, "Neden hata?");
            curY += lineH + 3.0f * dpiScale;
            dl->AddText(ImGui::GetFont(), fontSz, ImVec2(boxX + padX, curY),
                IM_COL32(236, 242, 248, 255), status.lastMistake.reason.text.c_str(), nullptr, mistakeWrapW);
        }
        stackY += mistakeBoxH + boxGap;
    }

    // How good the last move was, on the square it went to
    const MoveVerdict& mv = status.lastVerdict;
    if (cfg.showMoveBadge && mv.valid && mv.afterFen == status.currentFen) {
        ImVec2 c = squareCenter(r, mv.toR, mv.toC, cfg.flipped);
        // Kept inside the board so that it never covers the browser around it
        ImVec2 at(std::min(c.x + sq * 0.42f, r.x + r.size - sq * 0.17f), std::max(c.y - sq * 0.42f, r.y + sq * 0.17f));
        drawClassBadge(dl, at, sq * 0.17f, mv.cls);
    }
}

void HudRenderer::drawRegionSelector(OverlayConfig& cfg, OverlayActions& actions, float dpiScale) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImGuiIO& io = ImGui::GetIO();

    dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(5, 8, 14, 90));

    const char* msg = "Tahtanın bir köşesinden çaprazına sürükle. Vazgeçmek için Esc.";
    ImVec2 ts = ImGui::CalcTextSize(msg);
    ImVec2 bannerPos((io.DisplaySize.x - ts.x) * 0.5f, 40.0f * dpiScale);
    dl->AddRectFilled(
        ImVec2(bannerPos.x - 20, bannerPos.y - 12),
        ImVec2(bannerPos.x + ts.x + 20, bannerPos.y + ts.y + 12),
        ui::kFelt,
        10.0f
    );
    dl->AddRect(
        ImVec2(bannerPos.x - 20, bannerPos.y - 12),
        ImVec2(bannerPos.x + ts.x + 20, bannerPos.y + ts.y + 12),
        ui::kBoxwood,
        10.0f
    );
    dl->AddText(bannerPos, IM_COL32(240, 248, 255, 255), msg);

    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        dragging_ = false;
        cfg.selectingRegion = false;
        return;
    }

    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging_ = true;
        dragStartX_ = io.MousePos.x;
        dragStartY_ = io.MousePos.y;
        dragEndX_ = dragStartX_;
        dragEndY_ = dragStartY_;
    }

    if (dragging_) {
        dragEndX_ = io.MousePos.x;
        dragEndY_ = io.MousePos.y;

        float dx = dragEndX_ - dragStartX_;
        float dy = dragEndY_ - dragStartY_;
        float side = std::max(std::abs(dx), std::abs(dy));
        float x0 = (dx >= 0) ? dragStartX_ : (dragStartX_ - side);
        float y0 = (dy >= 0) ? dragStartY_ : (dragStartY_ - side);

        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + side, y0 + side), IM_COL32(222, 172, 95, 38));
        dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + side, y0 + side), ui::kBoxwood, 0.0f, 0, 2.5f * dpiScale);

        if (side >= 64.0f) {
            float sq = side / 8.0f;
            for (int k = 1; k <= 7; ++k) {
                dl->AddLine(ImVec2(x0 + k * sq, y0), ImVec2(x0 + k * sq, y0 + side), IM_COL32(255, 255, 255, 95), 1.0f);
                dl->AddLine(ImVec2(x0, y0 + k * sq), ImVec2(x0 + side, y0 + k * sq), IM_COL32(255, 255, 255, 95), 1.0f);
            }
        }

        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            dragging_ = false;
            cfg.selectingRegion = false;
            if (side >= 160.0f) {
                actions.manualRect.x = static_cast<int>(std::round(x0));
                actions.manualRect.y = static_cast<int>(std::round(y0));
                actions.manualRect.size = static_cast<int>(std::round(side));
                actions.manualRect.valid = true;
                actions.manualRectCommitted = true;
                cfg.autoDetectBoard = false;
                actions.configChanged = true;
            }
        }
    }
}
