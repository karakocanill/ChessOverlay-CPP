#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace trap {

struct Trap {
    const char* id = "";
    const char* name = "";
    const char* tagline = "";
    const char* goal = "";
    char side = 'w'; // 'w' or 'b'
    char icon = 'P'; // piece char for hud::drawPieceSprite (uppercase=white, lowercase=black)
    std::vector<std::vector<std::string>> lines;
};

enum class TrapStatus {
    None,
    Armed,
    Following,
    Completed,
    Broken
};

enum class BrokenBy {
    None,
    Opponent,
    User
};

struct TrapView {
    bool active = false;
    TrapStatus status = TrapStatus::None;
    BrokenBy brokenBy = BrokenBy::None;
    int trapIndex = -1;
    std::string id;
    std::string name;
    std::string moveUci;          // Non-empty only when Armed/Following and user is to move
    std::string expectedReplies;  // Formatted opponent replies when waiting for opponent
    int step = 0;
    int total = 0;
    std::string message;
    uint64_t eventId = 0;         // Increments on status transitions to Broken/Completed for HUD timers
};

// Position key = piece placement + ' ' + side to move (ignores castling, ep, move counters).
std::string positionKey(const std::string& fen);

const std::vector<Trap>& allTraps();
std::vector<const Trap*> trapsFor(char side);
// Traps on the wheel in slice order, from a comma separated id list. Unknown, doubled and other-side ids
// are skipped; fewer than kMinWheelSlices left means the default set.
constexpr int kMinWheelSlices = 2;
constexpr int kMaxWheelSlices = 8;
constexpr int kDefaultWheelSlices = 6;
std::vector<const Trap*> wheelTraps(const std::string& ids, char side);
std::string wheelIds(const std::vector<const Trap*>& traps);
std::string readableMove(const std::string& uci); // "e2e4" -> "e2-e4"
const Trap* find(const std::string& id);
int indexOf(const std::string& id);
const Trap* byIndex(int idx);

// Lookup helpers (all position-based via positionKey)
std::string nextMove(const Trap& trap, const std::string& fen);
std::vector<std::string> expectedReplies(const Trap& trap, const std::string& fen);
bool contains(const Trap& trap, const std::string& fen);
// The position right after one of the trap side's own book moves.
bool isOwnTrapPosition(const Trap& trap, const std::string& afterFen);
bool isTerminal(const Trap& trap, const std::string& fen);
bool isTrapMove(const Trap& trap, const std::string& beforeFen, const std::string& uci);
// Returns {currentPly, totalPlies} along the trap line; {0, 0} if not in trap.
std::pair<int, int> progress(const Trap& trap, const std::string& fen);

// Validates all traps in the book (enough per side to fill the wheel, all moves legal, no conflicting user moves).
bool validateBook(std::string& errorOut);

class TrapSession {
public:
    // Selects a trap by id. Re-selecting the active trap clears it and returns true.
    // Returns false and populates refuseMsgOut if the trap cannot be reached from the current position.
    bool select(const std::string& id, std::string* refuseMsgOut = nullptr);
    void clear();

    TrapView update(const std::string& fen, bool fenValid, char userSide);

    const TrapView& view() const { return view_; }
    const std::string& activeId() const { return activeId_; }
    int activeIndex() const { return activeIndex_; }
    bool isReachable(const std::string& id, std::string* reasonOut = nullptr) const;

private:
    void evaluateCurrent(const std::string& fen);

    std::string activeId_;
    int activeIndex_ = -1;
    const Trap* activeTrap_ = nullptr;
    bool hadMovedOn_ = false;
    char lastUserSide_ = 0;
    std::string lastValidFen_;
    std::string lastValidKey_;
    uint64_t nextEventId_ = 1;
    TrapView view_;
};

} // namespace trap
