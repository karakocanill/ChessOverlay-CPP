cmake_minimum_required(VERSION 3.20)
project(ChessOverlay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/bin")

set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/third_party/imgui")

set(IMGUI_SOURCES
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_dx11.cpp"
)

set(APP_SOURCES
    "src/main.cpp"
    "src/engine/stockfish_uci.cpp"
    "src/capture/screen_capture.cpp"
    "src/chess/board_state.cpp"
    "src/chess/pgn_parser.cpp"
    "src/config/config_manager.cpp"
    "src/analysis/chesscom_fetcher.cpp"
    "src/analysis/coach_engine.cpp"
    "src/analysis/game_analyzer.cpp"
    "src/analysis/hint_ladder.cpp"
    "src/analysis/live_review.cpp"
    "src/analysis/mistake_book.cpp"
    "src/analysis/mistake_reason.cpp"
    "src/analysis/move_story.cpp"
    "src/analysis/trap_elo.cpp"
    "src/analysis/move_stabilizer.cpp"
    "src/analysis/player_analyzer.cpp"
    "src/analysis/trap_book.cpp"
    "src/input/hold_trigger.cpp"
    "src/vision/board_detector.cpp"
    "src/vision/piece_recognizer.cpp"
    "src/overlay/dx11_overlay.cpp"
    "src/overlay/fun_games.cpp"
    "src/overlay/hud_renderer.cpp"
    "src/overlay/hud_shared.cpp"
    "src/overlay/menu_panel.cpp"
    "src/overlay/trap_wheel.cpp"
    "src/overlay/ui_kit.cpp"
)

add_executable(ChessOverlay ${APP_SOURCES} ${IMGUI_SOURCES})

target_include_directories(ChessOverlay PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/third_party"
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends"
)

target_compile_definitions(ChessOverlay PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if (MINGW)
    target_compile_options(ChessOverlay PRIVATE
        -O2
        -Wall
        -Wextra
        -Wno-unused-parameter
    )
    target_link_options(ChessOverlay PRIVATE
        -static
        -static-libgcc
        -static-libstdc++
    )
endif()

target_link_libraries(ChessOverlay PRIVATE
    d3d11
    dxgi
    d3dcompiler
    dwmapi
    gdi32
    user32
    comdlg32
    ole32
    winhttp
)
