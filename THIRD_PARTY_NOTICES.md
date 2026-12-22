# Third-Party Notices & Licensing

The original C++20 source code in this repository is licensed under the **MIT License** (see [`LICENSE`](LICENSE)).

This project depends on or interacts with the following third-party software:

---

## 1. Dear ImGui (bundled in `third_party/imgui/`)
- **Author:** Omar Cornut
- **License:** MIT License
- **Source:** https://github.com/ocornut/imgui
- Full license text is preserved at [`third_party/imgui/LICENSE.txt`](third_party/imgui/LICENSE.txt).

## 2. stb_image.h (bundled in `third_party/stb_image.h`)
- **Author:** Sean Barrett
- **License:** Dual-licensed under MIT License / Public Domain (Unlicense)
- **Source:** https://github.com/nothings/stb

## 3. Stockfish (NOT bundled — downloaded separately)
- **Authors:** The Stockfish developers (Tord Romstad, Marco Costalba, Joona Kiiski, Gary Linscott, et al.)
- **License:** GNU General Public License v3.0 (**GPLv3**)
- **Source:** https://github.com/official-stockfish/Stockfish
- **Why it is not included:** Stockfish is intentionally **not** committed to this repository (both to keep the repo small and to keep license boundaries clean). It is executed strictly as an external subprocess over standard input/output pipes using the UCI protocol.
- Use [`scripts/download_stockfish.ps1`](scripts/download_stockfish.ps1) to fetch an official Stockfish Windows binary into `bin/stockfish.exe`, or place your own build there manually.

## 4. Chess Piece PNG Templates (`bin/pieces/`)
- Piece template images (`classic`, `glass`, `neo`, `wikipedia`, `wood` — 60 PNGs total) are included solely as reference templates for offline board-state template matching and UI rendering.
- If you redistribute or modify this repository, please verify that any piece sets you keep comply with their respective upstream artwork licenses.

## 5. Chess.com Public API
- Optional post-game review and player profile features query publicly accessible read-only Chess.com endpoints (`api.chess.com/pub/...`) via WinHTTP with no login credentials or session cookies. This project is **not** affiliated with, endorsed by, or sponsored by Chess.com.
