<div align="center">

# ♟️ ChessOverlay-CPP

**A zero-Python, pure C++20 external chess study overlay, adaptive "Legitimate" coach, post-game reviewer, and career analyzer — built from scratch on Windows with DirectX 11, DXGI Desktop Duplication, Dear ImGui, and Stockfish.**

![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=cplusplus)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11-0078D6?style=flat-square&logo=windows)
![Renderer](https://img.shields.io/badge/Renderer-DirectX%2011%20%2B%20DXGI-107C10?style=flat-square)
![UI](https://img.shields.io/badge/UI-Dear%20ImGui-2B2B2B?style=flat-square)
![Engine](https://img.shields.io/badge/Engine-Stockfish%20(UCI)-4B8BBE?style=flat-square)
![License](https://img.shields.io/badge/License-MIT-success?style=flat-square)
![Dependencies](https://img.shields.io/badge/Runtime%20DLLs-Windows%20System%20Only-brightgreen?style=flat-square)

</div>

---

> [!IMPORTANT]
> **Educational & Fair-Play Disclaimer**
>
> This project was built strictly as a **systems programming, computer vision, and chess education experiment** — designed for studying positions offline, analyzing your own past games, and training against **bots**.
>
> Please **do not** use engine overlays, real-time move hints, or any form of external assistance in online rated games against human opponents. Respect fair play on every chess platform. Stockfish is **not** bundled in this repository (see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).

---

## 📸 Screenshots

| **Legitimate Coach Mode** | **Post-Game Review (`!!` Brilliant Badges)** | **Career & Accuracy Profile Analyzer** |
| :---: | :---: | :---: |
| ![Legitimate Coach Mode](docs/screenshots/coach_mode.png) | ![Post-Game Review](docs/screenshots/game_review.png) | ![Career Analyzer](docs/screenshots/career_analyzer.png) |
| *Elo + Accuracy envelope (`550 Elo • %52`), max 2 arrows, smooth eval bar, and plain-Turkish reasoning box.* | *Click any classification (`Muhteşem`, `Harika`, `En İyi`, `Hata`, `Büyük Hata`) to step through moves on an interactive mini-board.* | *Fetches public Chess.com profiles & avatars via WinHTTP, analyzes up to full career history, and scores consistency & risk.* |

*(Yes, the in-app UI is in Turkish — because I built it for myself first while learning C++20, DirectX 11, and Win32! All source code, comments, architecture, and this devlog are clean English.)*

---

## 📖 The Devlog: How This Thing Actually Got Built

This didn't start as a neat repository with clean folders and a Mermaid diagram. It started with frustration.

### 1. Why I Ditched Python and Went Full C++20

Like everyone else, my first instinct was Python. `mss` for screenshots, `opencv-python` for board detection, `python-chess`, `stockfish` wrapper, maybe a translucent Tkinter or PyQt window on top.

It was miserable.
- Screen capture lagged the moment a browser window scrolled or hardware acceleration kicked in.
- Dragging pieces triggered bogus half-frame reads and crashed the FEN parser.
- Translucent click-through overlays fought with Windows DPI scaling and focus stealing.
- Distributing it meant shipping a bloated Python runtime + half a gigabyte of DLLs.

Eventually I snapped and said: *"Screw it, we're doing this in C++20."*

No OpenCV. No Python. No Electron. No Qt. Just:
- **Win32 + DirectX 11** for the hardware-accelerated click-through overlay
- **DXGI Desktop Duplication** (with automatic GDI fallback) for zero-copy-style frame capture
- **Hand-rolled computer vision** using `stb_image.h` and a 60-PNG template bank
- **Raw Win32 anonymous pipes** talking straight to `stockfish.exe` over UCI
- **WinHTTP** for fetching public Chess.com archives & avatars
- **Dear ImGui** for the modern animated HUD — *plus* a couple of mini-games when I got tired of staring at blunder graphs

And linked with `-static -static-libgcc -static-libstdc++`, the compiled binary depends on **zero** MinGW or third-party runtime DLLs. Just Windows system DLLs.

---

### 2. Building a Transparent, Click-Through Overlay That Plays Nice With OBS

Making a window float transparently over a game on Windows is easy. Making it **not steal mouse clicks**, **scale cleanly on 150% DPI displays**, **survive full-screen / Snipping Tool interruptions**, and **hide itself from OBS on demand** took way more trial and error than expected.

- **A menu that looks like it belongs to a chess player:** The F9 panel uses its own component kit (`ui_kit`) instead of stock ImGui widgets. The navigation is a chess file: eight squares, one piece per page in back-rank order, and the active page is the ivory square. A compact mode shrinks the panel to just the current move.
- **Click-through hit testing:** The overlay uses `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE` with DWM frame extension (`DwmExtendFrameIntoClientArea`). Every frame, we dynamically toggle hit-testing only when the cursor enters the active ImGui control panel rectangle — the moment your mouse leaves the panel, clicks pass straight through to the chess board.
- **Anti-OBS toggle (`F11`):** Calls `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)` dynamically. When enabled, capture software (OBS, Discord screen share, etc.) simply doesn't see the overlay.
- **The DXGI / Layered-Window feedback trap:** When Anti-OBS is *turned off*, DXGI Desktop Duplication can end up capturing your own overlay arrows on top of the board and feeding them back into the piece recognizer! A plain GDI `BitBlt` without `CAPTUREBLT` does not help: measured on Windows 10, it contains the arrows too. So whenever `antiObs` is disabled, the program reads the window that shows the board directly (`PrintWindow` with `PW_RENDERFULLCONTENT`), which never contains the overlay.
- **Clean console startup:** Launches with a brief status banner in the console, initializes DX11 + Stockfish, and then hides the taskbar clutter so it runs quietly in the background until you hit `F10`.

---

### 3. Computer Vision Without Deep Learning

I wanted the board recognizer to run in **milliseconds on CPU** without hauling around PyTorch, ONNX, or a 100 MB CNN weights file.

Here's the pipeline in `src/vision/`:

1. **Autocorrelation Grid Detection (`board_detector.cpp`):**
   Instead of assuming Chess.com's exact colors or screen position, `BoardDetector::detect()` computes edge gradients and finds repeating 8×8 checkerboard periodicity via autocorrelation. It handles dark mode, green/brown/blue themes, and window resizing — and even runs a `snapToGrid()` pass when you manually drag a rectangle with `F3`. On a 1024×637 test frame, detection runs in **~31 ms**.
2. **60-PNG Multi-Theme Piece Bank (`bin/pieces/`):**
   We store 12 pieces × 5 popular board themes (`classic`, `glass`, `neo`, `wikipedia`, `wood` = **60 templates**). Even completely **uncalibrated** on a midgame position, the recognizer matches square crops using normalized template similarity against the bank.
3. **Live Theme Calibration:**
   Once a board is detected in its starting position (or calibrated on demand), `PieceRecognizer` extracts live templates directly from the screen, making recognition dramatically sharper against custom themes, scaling artifacts, or anti-aliasing.
4. **Hybrid Move-Diff + Highlight Turn Tracking:**
   Running full 64-square classification on every frame is wasteful and fragile during animations. Instead, we:
   - Wait until the left mouse button is released and squares settle (`stableCount >= 3`).
   - Compute occupied squares and the **changed-square delta** (2 squares for normal moves/captures, 3 for en passant, 4 for castling).
   - Run `BoardState::inferMoveFromChangedSquares()` and **strictly verify all 64 squares against live occupancy** so ghost pieces can never accumulate.
   - Read the subtle yellow/green last-move highlight square (`detectSideToMoveFromHighlight()`) to stay synced on whose turn it is — even when a bot or opponent responds instantaneously (**2-ply simultaneous reply preservation**!).
5. **Auto-Flip & Orientation Self-Correction:**
   Detects whether White or Black is at the bottom automatically, and guards against inverted-board misreads.

---

### 4. Taming Stockfish Over Raw Win32 Pipes

`src/engine/stockfish_uci.cpp` spawns `stockfish.exe` as a hidden subprocess with `CreateProcessA` and reads/writes UCI commands over anonymous Win32 pipes on a dedicated reader thread.

What went into making it feel rock-solid:
- **MultiPV (1–10 lines) + WDL:** Shows real win/draw/loss probabilities alongside centipawn/mate scores.
- **Auto-Recovery:** If the engine process ever exits unexpectedly, `ensureRunningLocked()` restarts it seamlessly and re-applies `Threads`, `Hash`, `MultiPV`, `UCI_LimitStrength`/`UCI_Elo`, and `Skill Level`.
- **Single Elo Knob:** Stockfish always searches at full strength. Its own `Skill Level` / `UCI_Elo` options pick a *random* weaker move on every search, so `MoveStabilizer` picks a level-appropriate move by a fixed rule instead: same position, same suggestion. It also stops near-equal moves from swapping places.
- **Atomic Depth-Snapshot Commits** *(see the "Dancing Arrows" war story below!)*.

---

### 5. "Legitimate" Coach Mode (My Favorite Feature)

After playing against bots with a raw 3000-Elo engine arrow pointing at insane queen sacrifices, I realized something obvious: **you don't actually learn anything from a move you'd never understand.**

So I built **`CoachEngine`** (`src/analysis/coach_engine.cpp`):
- You set your **exact Target Elo (`300–2600`)** and your **Target Accuracy % (`35%–98%`)** — manually with presets (`%50 / %65 / %75 / %85 / %92`) or automatically calibrated from your public Chess.com profile.
- Coach mode runs Stockfish at **MultiPV = 8** under the hood and computes each candidate move's **CAPS2 move accuracy %** relative to the engine's #1 line.
- It defines an accuracy envelope **`[targetBandMinAcc .. targetBandMaxAcc]`** around your selected level:
  - Moves *above* your band (especially robotic sacrifices) are **withheld** — and it tells you *"there's a sharper tactical move here, hidden so it matches your level"* (with an optional reveal toggle if you get curious).
  - Moves *below* your band (blunders) are **filtered out**.
- You pick **1 or max 2 arrows** (`#1` primary safe move + `#2` natural alternative).
- It scans for **hanging pieces and checks** and pops up a red-bordered threat warning right under the board (e.g. `TEHDİT: e4 karesindeki At boşta (korumasız)!`).
- Optional **Trap / Test moves** let you practice spotting simple mistakes instead of being handed every move passively.

---

### 6. Post-Game Review, Live Bot Match Recorder & Career Analyzer

Because studying your games shouldn't require paying for a monthly review counter:
- **Post-Game Review (`GameAnalyzer`):** Supports Chess.com game URLs, fetching your recent games by username, and raw PGNs. Classifies every move into Chess.com-style tiers (`Muhteşem !!`, `Harika !`, `En İyi`, `Mükemmel`, `İyi`, `Kitap`, `Şüpheli ?!`, `Hata ?`, `Büyük Hata ??`), computes White/Black accuracy %, plots an interactive eval graph, and lets you **click any classification badge to jump through those exact moves on a mini-board**.
- **Bot Match Mode (`Bot Maçı`):** Chess.com's unauthenticated public API returns `404`/`401` on `/game/computer/...` links, so instead of hitting a dead end, `ChessOverlay-CPP` gives you **two ways** to review bot games:
  1. **Automatic Live Bot Match Recorder:** While the board is locked during a bot match, every ply you play is recorded in memory (`liveRecordedPlies`). Hit one button when the game ends to run full Stockfish review.
  2. **One-Click Clipboard PGN:** Click *Share → Copy PGN* on Chess.com, then click *Analyze Clipboard*.
- **Mistake Practice (`Hatalarım`) & "Neden hata?":** Mistakes and blunders you make during live games are automatically collected into `configs/hata_tekrari.txt` (up to 200 positions) and scheduled with spaced repetition. Right after a Mistake or Blunder during a game, a short Turkish **"Neden hata?"** box explains how the opponent punishes it (without revealing the best move), and solved/revealed positions under *Analiz → Hatalarım* show the same explanation with a **"Cezasını göster"** replay of the refutation line. Solve them on an interactive practice board with click/drag moves, hints, and on-demand Stockfish checks for alternative replies.
- **Opening Trap Wheel (*Tuzak Çarkı*):** Hold the middle mouse button (or a custom side mouse button / key) while a board is visible to open a radial menu of opening traps around the mouse cursor. Pick 2 to 8 of the 12 traps per side, order them and watch every line on a board in the menu (*Çark* page), or type your Chess.com rating and let the wheel fill itself with the traps that suit it best (an estimate made with Gemini, not measured from games), where each move is explained in a sentence; the hold time, size and background dimming are adjustable too. Follow the golden trap arrow step by step; if either side leaves the line or the trap completes, normal engine suggestions take over immediately and deliberate trap moves are excluded from mistake recording.
- **Career & Consistency Analyzer (`PlayerAnalyzer`):** Queries your last `10 / 20 / 50 / 100 / Full Career` games on Chess.com, downloads your profile avatar, summarizes opening repertoire, average accuracy, #1 engine match rate, error rate, and statistical consistency variance. *(Explicitly labeled as a statistical estimate — never an official Chess.com verdict.)*

---

### 7. The Bugs That Almost Broke Me (Hall of Shame)

Every real project has a graveyard of bugs that cost hours at 3 AM. Here are the best ones:

1. **The `Win + Shift + S` Miracle Bug:**
   Early on, the overlay would randomly stop detecting new moves after a couple of turns — *until* the user hit `Win + Shift + S` (Snipping Tool) and closed it, which magically revived it. Turned out DXGI Desktop Duplication was holding onto stale frame state or missing transition deltas on subtle animations. Adding the `lastSettledFrame` fallback diff check (`maxSquareDiff > 8.5`) and always resetting `lastSettledFrame = frame` after recognition killed it for good.
2. **Ghost Pieces & "Black Pawn on Rank 1":**
   Before adding strict 64-square occupancy verification in the hybrid move-diff path, a single dropped animation frame could leave a phantom piece behind, eventually tripping legality checks with *"invalid promotion / too many pieces"*. Now every hybrid move must pass a full 64-square occupancy match AND legality validation (`validateForStockfish()`) before updating state.
3. **Diagonal Pawn Moves & Stale Turns:**
   Right-clicking to draw a personal planning arrow on Chess.com briefly flashed green/red pixels inside a square, tricking the recognizer into flipping turns and running Stockfish for the wrong side! Combined with fast replies, the arrows briefly suggested moves *for the opponent*. Highlight-based turn sync + strict `from`-square piece-color checks + `F5` manual turn toggle fixed it completely.
4. **The ImGui Duplicate ID Crash:**
   Putting two buttons both labeled `"Son Maçları Getir"` in the same tab (one as a mode switcher, one as the action button) triggered Dear ImGui's bright red `"Programmer error: 2 visible items with conflicting ID!"` popup right on screen. Adding unique `##` ID suffixes (`##mode_recent`, `##btn_fetch_games`, etc.) and setting `io.ConfigDebugHighlightIdConflicts = false;` fixed both the bug and non-developer safety.
5. **The Format-String `%b` Warning Waiting to Explode:**
   A Turkish sentence containing `"Doğruluk % bandına"` passed directly into `ImGui::TextDisabled(...)` got parsed by GCC/ImGui as the `% b` printf specifier! Passing `"%s"` as the format string saved us from a sneaky undefined-behavior crash.
6. **The "Dancing Arrows" (*Halay Çeken Oklar*) Bug in Normal Mode:**
   While Coach Mode felt super calm and crisp, Normal Mode arrows occasionally went full disco mode — flickering, swapping `#1`/`#2`/`#3` ranks every frame, or briefly pointing from empty squares right after a move.
   - **Root cause #1:** `StockfishUCI::parseLine()` was updating `current_.lines` mid-depth as individual `multipv` lines streamed in, *and* wasn't ignoring Stockfish's partial aspiration-window `upperbound` / `lowerbound` lines.
   - **Root cause #2:** `analyzeFen()` kept old `current_.lines` alive even when `fen` changed, so the previous turn's arrows briefly flashed over the new board!
   - **Root cause #3:** Normal Mode rendered lines while Stockfish was still at shallow depth and shuffling rankings.
   - **The fix:** Atomic **depth-snapshot commits** (`stagedDepth_` + `stagedLines_`), discarding `upperbound`/`lowerbound` info lines, clearing `current_.lines` immediately when `fen` changes, rotating Stockfish's actual Elo-limited `bestmove` to `#1` when `limitStrength` or `skillLevel < 20`, guarding the Eval Bar and arrows against mismatched `fen`/`sideToMove`, deduplicating moves, and verifying the `from` square actually holds a piece of the active color — all without touching a single line of Coach Mode!

---

### 8. Side Quests (Because Why Not?)

Inside the `Mola` (Break) page of the overlay sit three tiny zero-asset ImGui mini-games I built to take breaks between debugging sessions:
- **Snake** (with keyboard-focus capture so arrow keys don't hijack the overlay menu!)
- **4-Letter Wordle**
- **Endless Runner**

---

## 🏗️ Architecture

```mermaid
flowchart LR
    Screen["Windows Desktop / Browser"] --> Cap["ScreenCapture\n(DXGI + GDI Fallback)"]
    Cap --> Det["BoardDetector\n(Autocorrelation Grid)"]
    Det --> Rec["PieceRecognizer\n(60 PNGs + Live Calibration)"]
    Rec --> State["BoardState\n(Hybrid Move-Diff + Legality)"]
    State --> SF["StockfishUCI\n(Win32 Pipes, Atomic MultiPV)"]
    SF --> Coach["CoachEngine\n(Elo + Accuracy Envelope)"]
    SF --> HUD["HudRenderer\n(DX11 + Dear ImGui)"]
    Coach --> HUD
    Net["ChessComFetcher\n(WinHTTP Public API)"] --> GA["GameAnalyzer &\nPlayerAnalyzer"]
    GA --> SF
    GA --> HUD
    Cfg["ConfigManager\n(.ini Profiles)"] --> HUD
```

### Repository Structure

```text
ChessOverlay-CPP/
├── CMakeLists.txt                  # C++20 static MinGW build config
├── LICENSE                         # MIT License (project source)
├── THIRD_PARTY_NOTICES.md          # ImGui (MIT), stb_image, Stockfish (GPLv3) notes
├── scripts/
│   └── download_stockfish.ps1      # Helper to fetch official Stockfish Windows binary
├── docs/
│   └── screenshots/                # Curated cropped showcase screenshots
├── bin/
│   └── pieces/                     # 60 PNG templates (classic, glass, neo, wikipedia, wood)
├── third_party/
│   ├── stb_image.h
│   └── imgui/                      # Minimal Dear ImGui + Win32/DX11 backends
└── src/
    ├── main.cpp                    # Threads, hotkeys, Win32 lifecycle, --self-test & --test-image
    ├── capture/                    # DXGI Desktop Duplication + GDI fallback
    ├── vision/                     # BoardDetector & PieceRecognizer
    ├── chess/                      # BoardState legality/FEN & PgnParser
    ├── engine/                     # StockfishUCI pipe wrapper & atomic depth commits
    ├── analysis/                   # CoachEngine, GameAnalyzer, PlayerAnalyzer, ChessComFetcher
    ├── config/                     # Persistent .ini profile ConfigManager
    └── overlay/                    # DX11Overlay, HudRenderer, FunGames
```

---

## ⌨️ Hotkeys

| Hotkey | Action |
| :--- | :--- |
| **`Insert`** / **`F9`** | Show / hide the control panel |
| **`Enter`** | Auto-detect & rescan the chess board *(only while the menu is open or no board has been found)* |
| **`F3`** | Manually drag-select the board region *(with automatic grid snapping)* |
| **`F4`** | Reveal the next step of the **Hint Ladder** *(idea → piece → move)* |
| **`F5`** | Manually toggle side to move (`White ↔ Black`) |
| **`F6`** | Flip board orientation *(disables auto-flip)* |
| **`F7`** | Toggle board arrows on / off |
| **`F8`** | Restart Stockfish engine and re-analyze current position |
| **`F11`** | Toggle **Anti-OBS** capture exclusion (`WDA_EXCLUDEFROMCAPTURE`) |
| **`Middle Mouse` (hold)** | Open the **Opening Trap Wheel** *(configurable in Çark)* |
| **`F10`** | Quit application completely |

---

## 🧠 What I Learned

Building this taught me more about practical Windows systems engineering than any textbook:

1. **Multithreaded UI ↔ Vision ↔ Engine separation:** Locking rules matter. Keeping `cmdMutex_` strictly ordered before `mutex_` inside `StockfishUCI` and publishing snapshots to the DX11 render loop prevented deadlocks and UI stalls.
2. **Never trust streaming engine output for visuals:** Raw UCI streams are noisy — partial depths, aspiration-window fail-highs/fail-lows, and stale lines after a `stop` will make any UI jitter unless you commit complete depth snapshots atomically.
3. **Computer vision without neural nets goes surprisingly far:** Periodicity-based grid detection + normalized template matching + live calibration + strict chess-rule invariants (occupancy + legality) beats brittle color thresholds every single time.
4. **Windows capture APIs have subtle interactions:** `WDA_EXCLUDEFROMCAPTURE` interacts with DXGI Desktop Duplication; reading the browser window itself when Anti-OBS is off prevents self-capture feedback loops.
5. **Dear ImGui IDs and printf formats bite quietly:** Duplicate labels collide across sibling scopes unless you append `##id`, and passing user-facing `%` characters directly to `TextDisabled()` triggers printf parsing.
6. **Build-in self-tests pay for themselves immediately:** Having a headless `--self-test` flag covering 18 subsystems (Stockfish UCI, mate-in-1, auto-recovery, PNG bank recognition, hybrid 4-ply tracking, 2-ply simultaneous reply, DXGI capture, config round-trip, PGN parsing, game review, Chess.com API, player analysis, and Coach envelope logic) made every refactor fearless.

---

## 🚀 Quick Start & Build (Windows)

### Prerequisites
- **Windows 10 / 11** (64-bit)
- **CMake 3.20+**
- **Ninja**
- **MinGW-w64 (GCC with C++20 support)**

### 1. Clone & Download Stockfish
Stockfish is **not** bundled in this repo. Fetch the official Windows binary with the included PowerShell script:

```powershell
git clone https://github.com/<your-username>/ChessOverlay-CPP.git
cd ChessOverlay-CPP
powershell -ExecutionPolicy Bypass -File .\scripts\download_stockfish.ps1
```

*(Alternatively, download Stockfish manually from [official-stockfish/Stockfish](https://github.com/official-stockfish/Stockfish/releases) and place it at `bin\stockfish.exe`.)*

### 2. Configure & Build

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

This produces a standalone `bin\ChessOverlay.exe` with static `libgcc`/`libstdc++` linking (no external MinGW DLLs required).

### 3. Verify With Built-In Self-Tests

```powershell
.\bin\ChessOverlay.exe --self-test
```

You can also test board detection and piece recognition on any screenshot file:

```powershell
.\bin\ChessOverlay.exe --test-image "path\to\chess_screenshot.png"
```

### 4. Run

```powershell
.\bin\ChessOverlay.exe
```

Open a local board or bot match, press **`Enter`** (or **`F3`** to drag-select manually), and press **`Insert`** / **`F9`** to open the control panel.

---

## ⚖️ License & Credits

- Original code in this repository is released under the **[MIT License](LICENSE)**.
- **[Dear ImGui](https://github.com/ocornut/imgui)** by Omar Cornut (MIT).
- **[stb_image.h](https://github.com/nothings/stb)** by Sean Barrett (MIT / Public Domain).
- **[Stockfish](https://github.com/official-stockfish/Stockfish)** (GPLv3 — downloaded separately as an external CLI engine).
- See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for complete details.
