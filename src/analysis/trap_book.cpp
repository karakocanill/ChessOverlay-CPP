#include "analysis/trap_book.h"
#include "chess/board_state.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_map>

namespace trap {
namespace {

struct TrapNode {
    std::string userMove;
    std::vector<std::string> oppReplies;
    bool hasMoveOut = false;
    bool isLineEnd = false;
    int minPly = 0;
    int maxTotalPlies = 0;
    bool hasConflict = false;
};

struct TrapIndex {
    std::unordered_map<std::string, TrapNode> nodes;
    std::string buildError;
};

std::string normalizeUci(const std::string& uci) {
    std::string out = uci;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

char sideFromFen(const std::string& fen) {
    const size_t sp = fen.find(' ');
    if (sp == std::string::npos || sp + 1 >= fen.size()) return 'w';
    const char c = fen[sp + 1];
    return (c == 'b') ? 'b' : 'w';
}

const std::string& startKey() {
    static const std::string k = positionKey(BoardState::startingPosition().toFen());
    return k;
}

std::string formatReplies(const std::vector<std::string>& replies) {
    if (replies.empty()) return "";
    std::string out = "Beklenen: ";
    const size_t limit = std::min<size_t>(replies.size(), 3);
    for (size_t i = 0; i < limit; ++i) {
        if (i > 0) out += ", ";
        out += readableMove(replies[i]);
    }
    if (replies.size() > limit) out += "...";
    return out;
}

TrapIndex buildTrapIndex(const Trap& trap) {
    TrapIndex idx;
    for (size_t li = 0; li < trap.lines.size(); ++li) {
        const auto& line = trap.lines[li];
        const int totalPlies = static_cast<int>(line.size());
        BoardState st = BoardState::startingPosition();

        for (int ply = 0; ply <= totalPlies; ++ply) {
            const std::string key = positionKey(st.toFen());
            TrapNode& node = idx.nodes[key];
            if (node.maxTotalPlies == 0) {
                node.minPly = ply;
                node.maxTotalPlies = totalPlies;
            } else {
                node.minPly = std::min(node.minPly, ply);
                node.maxTotalPlies = std::max(node.maxTotalPlies, totalPlies);
            }

            if (ply == totalPlies) {
                node.isLineEnd = true;
                break;
            }

            const std::string uci = normalizeUci(line[ply]);
            const char mover = st.sideToMove;
            BoardState next;
            if (!st.afterMove(uci, next)) {
                if (idx.buildError.empty()) {
                    idx.buildError = std::string(trap.id) + " hat #" + std::to_string(li + 1) +
                                     " hamle " + std::to_string(ply + 1) + " (" + uci + ") gecersiz";
                }
                break;
            }

            node.hasMoveOut = true;
            if (mover == trap.side) {
                if (!node.userMove.empty() && node.userMove != uci) {
                    node.hasConflict = true;
                    if (idx.buildError.empty()) {
                        idx.buildError = std::string(trap.id) + " konum cakismasi: " + key +
                                         " (" + node.userMove + " vs " + uci + ")";
                    }
                } else {
                    node.userMove = uci;
                }
            } else {
                if (std::find(node.oppReplies.begin(), node.oppReplies.end(), uci) == node.oppReplies.end()) {
                    node.oppReplies.push_back(uci);
                }
            }

            st = next;
        }
    }
    return idx;
}

const std::vector<TrapIndex>& allIndices() {
    static const std::vector<TrapIndex> indices = []() {
        const auto& traps = allTraps();
        std::vector<TrapIndex> out;
        out.reserve(traps.size());
        for (const auto& t : traps) {
            out.push_back(buildTrapIndex(t));
        }
        return out;
    }();
    return indices;
}

const TrapIndex* indexFor(const Trap& trap) {
    const auto& traps = allTraps();
    const auto& indices = allIndices();
    const ptrdiff_t diff = &trap - traps.data();
    if (diff >= 0 && static_cast<size_t>(diff) < traps.size()) {
        return &indices[static_cast<size_t>(diff)];
    }
    for (size_t i = 0; i < traps.size(); ++i) {
        if (std::string(traps[i].id) == trap.id) return &indices[i];
    }
    return nullptr;
}

} // namespace

// "e2e4" -> "e2-e4"
std::string readableMove(const std::string& uci) {
    return uci.size() < 4 ? uci : uci.substr(0, 2) + "-" + uci.substr(2);
}

std::string positionKey(const std::string& fen) {
    const size_t sp1 = fen.find(' ');
    if (sp1 == std::string::npos) return fen;
    size_t sp2 = fen.find(' ', sp1 + 1);
    if (sp2 == std::string::npos) sp2 = fen.size();
    return fen.substr(0, sp2);
}

const std::vector<Trap>& allTraps() {
    static const std::vector<Trap> traps = {
        // ---- WHITE TRAPS (6) ----
        {
            "coban_mati",
            "Çoban Matı",
            "f7'ye erken mat",
            "Vezir ve fille f7 karesine hızlı mat kurar.",
            'w', 'Q',
            {
                {"e2e4", "e7e5", "d1h5", "b8c6", "f1c4", "g8f6", "h5f7"},
                {"e2e4", "e7e5", "d1h5", "b8c6", "f1c4", "d7d6", "h5f7"},
                {"e2e4", "e7e5", "d1h5", "d7d6", "f1c4", "g8f6", "h5f7"},
                {"e2e4", "e7e5", "d1h5", "f8c5", "f1c4", "g8f6", "h5f7"},
                {"e2e4", "e7e5", "d1h5", "g7g6", "h5e5", "d8e7", "e5h8"},
                {"e2e4", "e7e5", "d1h5", "g7g6", "h5e5", "f8e7", "e5h8"},
                {"e2e4", "e7e5", "d1h5", "g7g6", "h5e5", "g8e7", "e5h8"},
            }
        },
        {
            "kizarmis_ciger",
            "Kızarmış Ciğer",
            "f7'de at fedası",
            "Ng5 ve Nxf7 ile şahı merkeze çekip mat ağı kurar.",
            'w', 'N',
            {
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "f3g5", "d7d5", "e4d5", "f6d5", "g5f7", "e8f7", "d1f3", "f7g8", "c4d5", "d8d5", "f3d5", "c8e6", "d5e6"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "f3g5", "d7d5", "e4d5", "f6d5", "g5f7", "e8f7", "d1f3", "f7g8", "c4d5", "c8e6", "d5e6"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "f3g5", "d7d5", "e4d5", "f6d5", "g5f7", "e8f7", "d1f3", "f7e8", "c4d5", "c6d4", "f3f7"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "f3g5", "f8c5", "g5f7", "d8e7", "f7h8"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "f3g5", "d7d6", "g5f7", "d8e7", "f7h8"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "g8f6", "f3g5", "h7h6", "g5f7", "d8e7", "f7h8"},
            }
        },
        {
            "legal_mati",
            "Légal Matı",
            "Vezir fedalı mat",
            "Açmazdaki atı oynayıp vezir fedasıyla şahı mat eder.",
            'w', 'N',
            {
                {"e2e4", "e7e5", "g1f3", "d7d6", "f1c4", "c8g4", "b1c3", "b8c6", "h2h3", "g4h5", "f3e5", "h5d1", "c4f7", "e8e7", "c3d5"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "d7d6", "b1c3", "c8g4", "h2h3", "g4h5", "f3e5", "h5d1", "c4f7", "e8e7", "c3d5"},
                {"e2e4", "e7e5", "g1f3", "d7d6", "f1c4", "c8g4", "b1c3", "g7g6", "f3e5", "g4d1", "c4f7", "e8e7", "c3d5"},
                {"e2e4", "e7e5", "g1f3", "d7d6", "f1c4", "c8g4", "b1c3", "a7a6", "f3e5", "g4d1", "c4f7", "e8e7", "c3d5"},
                {"e2e4", "e7e5", "g1f3", "d7d6", "f1c4", "c8g4", "b1c3", "h7h6", "f3e5", "g4d1", "c4f7", "e8e7", "c3d5"},
            }
        },
        {
            "danimarka_gambiti",
            "Danimarka Gambiti",
            "İki piyonla hücum",
            "İki piyon verip iki fili şah kanadına yöneltir.",
            'w', 'B',
            {
                {"e2e4", "e7e5", "d2d4", "e5d4", "c2c3", "d4c3", "f1c4", "c3b2", "c1b2", "d8g5", "g1f3", "g5g2", "h1g1", "g2h3", "c4f7", "e8f7", "f3g5"},
                {"e2e4", "e7e5", "d2d4", "e5d4", "c2c3", "d4c3", "f1c4", "c3b2", "c1b2", "f8c5", "b2g7", "g8e7", "g7h8"},
                {"e2e4", "e7e5", "d2d4", "e5d4", "c2c3", "d4c3", "f1c4", "c3b2", "c1b2", "f8c5", "b2g7", "g8f6", "g7h8"},
                {"e2e4", "e7e5", "d2d4", "e5d4", "c2c3", "d4c3", "f1c4", "c3b2", "c1b2", "g8f6", "e4e5", "f8b4", "b1c3", "f6e4", "d1d5", "e4c3", "d5f7"},
                {"e2e4", "e7e5", "d2d4", "e5d4", "c2c3", "d4c3", "f1c4", "c3b2", "c1b2", "g8f6", "e4e5", "f8b4", "b1c3", "f6e4", "d1d5", "b4c3", "b2c3", "e4c3", "d5f7"},
            }
        },
        {
            "viyana_gambiti",
            "Viyana Gambiti",
            "f4 ile merkez baskısı",
            "f4 ve e5 ile siyahın f6 atını sıkıştırıp taş kazanır.",
            'w', 'P',
            {
                {"e2e4", "e7e5", "b1c3", "g8f6", "f2f4", "e5f4", "e4e5", "f6h5", "d1h5"},
                {"e2e4", "e7e5", "b1c3", "g8f6", "f2f4", "e5f4", "e4e5", "f6e4", "c3e4"},
                {"e2e4", "e7e5", "b1c3", "g8f6", "f2f4", "e5f4", "e4e5", "f6d5", "c3d5"},
                {"e2e4", "e7e5", "b1c3", "g8f6", "f2f4", "e5f4", "e4e5", "f6g4", "d1g4"},
                {"e2e4", "e7e5", "b1c3", "g8f6", "f2f4", "e5f4", "e4e5", "d8e7", "d1e2", "b8c6", "e5f6"},
                {"e2e4", "e7e5", "b1c3", "g8f6", "f2f4", "e5f4", "e4e5", "d8e7", "d1e2", "d7d6", "e5f6"},
            }
        },
        {
            "tennison_gambiti",
            "Tennison Gambiti",
            "Vezir tuzağı gambiti",
            "d5'i yemleyip Nxf7 ve Bg6+ ile siyah veziri düşürür.",
            'w', 'B',
            {
                {"g1f3", "d7d5", "e2e4", "d5e4", "f3g5", "g8f6", "d2d3", "e4d3", "f1d3", "h7h6", "g5f7", "e8f7", "d3g6", "f7g6", "d1d8"},
                {"g1f3", "d7d5", "e2e4", "d5e4", "f3g5", "g8f6", "d2d3", "e4d3", "f1d3", "h7h6", "g5f7", "e8f7", "d3g6", "f7g8", "d1d8"},
                {"g1f3", "d7d5", "e2e4", "d5e4", "f3g5", "g8f6", "d2d3", "e4d3", "f1d3", "g7g6", "g5f7", "e8f7", "d3g6", "h7g6", "d1d8"},
                {"g1f3", "d7d5", "e2e4", "d5e4", "f3g5", "g8f6", "d2d3", "e4d3", "f1d3", "g7g6", "g5f7", "e8f7", "d3g6", "f7g6", "d1d8"},
                {"g1f3", "d7d5", "e2e4", "d5e4", "f3g5", "g8f6", "d2d3", "e4d3", "f1d3", "g7g6", "g5f7", "e8f7", "d3g6", "f7g7", "d1d8"},
            }
        },

        // ---- BLACK TRAPS (6: 3 vs 1.e4, 3 vs 1.d4) ----
        {
            "stafford_gambiti",
            "Stafford Gambiti",
            "1.e4'e at fedası",
            "Nc6 ile piyon verip f2 ve d1 üzerinden mat veya vezir kazanır.",
            'b', 'n',
            {
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "b8c6", "e5c6", "d7c6", "d2d3", "f8c5", "c1g5", "f6e4", "g5d8", "c5f2", "e1e2", "c8g4"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "b8c6", "e5c6", "d7c6", "d2d3", "f8c5", "c1g5", "f6e4", "d3e4", "c5f2", "e1f2", "d8d1"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "b8c6", "e5c6", "d7c6", "d2d3", "f8c5", "c1g5", "f6e4", "d3e4", "c5f2", "e1e2", "c8g4", "e2f2", "d8d1"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "b8c6", "e5c6", "d7c6", "e4e5", "f6e4", "d2d3", "f8c5", "d3e4", "c5f2", "e1f2", "d8d1"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "b8c6", "e5c6", "d7c6", "e4e5", "f6e4", "d2d3", "f8c5", "d3e4", "c5f2", "e1e2", "c8g4", "e2f2", "d8d1"},
            }
        },
        {
            "blackburne_tuzagi",
            "Blackburne Tuzağı",
            "1.e4'e e5 yemi",
            "Nd4 ile e5'i yemleyip g2 ve f3 üzerinden boğmaca mat kurar.",
            'b', 'q',
            {
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "c6d4", "f3e5", "d8g5", "e5f7", "g5g2", "h1f1", "g2e4", "c4e2", "d4f3"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "c6d4", "f3e5", "d8g5", "e5f7", "g5g2", "h1f1", "g2e4", "d1e2", "d4e2"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "c6d4", "f3e5", "d8g5", "e5f7", "g5g2", "f7h8", "g2h1", "c4f1", "h1e4", "d1e2", "d4e2"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1c4", "c6d4", "f3e5", "d8g5", "c4f7", "e8e7", "e5f3", "g5g2", "f3d4", "g2h1"},
            }
        },
        {
            "olta_tuzagi",
            "Olta Tuzağı",
            "İspanyol'a at yemi",
            "Ng4 ile atı yemleyip h dikeyini açarak şaha mat kurar.",
            'b', 'n',
            {
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "g8f6", "e1g1", "f6g4", "h2h3", "h7h5", "h3g4", "h5g4", "f3e1", "d8h4", "f2f3", "g4g3", "f1f2", "h4h1"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "g8f6", "e1g1", "f6g4", "h2h3", "h7h5", "h3g4", "h5g4", "f3h2", "d8h4", "f2f3", "g4g3", "h2g4", "h4h1"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "g8f6", "e1g1", "f6g4", "h2h3", "h7h5", "h3g4", "h5g4", "f3e5", "d8h4", "f2f3", "g4g3", "f1f2", "h4h1"},
            }
        },
        {
            "englund_gambiti",
            "Englund Gambiti",
            "1.d4'e c1 matı",
            "1.d4 e5 ile Qb4+ çatalı kurup taş veya c1 matı arar.",
            'b', 'q',
            {
                {"d2d4", "e7e5", "d4e5", "b8c6", "g1f3", "d8e7", "c1f4", "e7b4", "f4d2", "b4b2", "d2c3", "f8b4", "d1d2", "b4c3", "d2c3", "b2c1"},
                {"d2d4", "e7e5", "d4e5", "b8c6", "g1f3", "d8e7", "c1f4", "e7b4", "f4d2", "b4b2", "d2c3", "f8b4", "d1d2", "b4c3", "b1c3", "b2a1"},
                {"d2d4", "e7e5", "d4e5", "b8c6", "g1f3", "d8e7", "c1f4", "e7b4", "d1d2", "b4b2", "d2c3", "f8b4"},
                {"d2d4", "e7e5", "d4e5", "b8c6", "g1f3", "d8e7", "c1f4", "e7b4", "b1d2", "b4f4"},
                {"d2d4", "e7e5", "d4e5", "b8c6", "g1f3", "d8e7", "c1f4", "e7b4", "c2c3", "b4f4"},
            }
        },
        {
            "budapeste_gambiti",
            "Budapeşte Gambiti",
            "1.d4'e boğmaca mat",
            "e5 piyonunu feda edip e2 açmazından Nd3# boğmaca matı kurar.",
            'b', 'n',
            {
                {"d2d4", "g8f6", "c2c4", "e7e5", "d4e5", "f6g4", "c1f4", "b8c6", "g1f3", "f8b4", "b1d2", "d8e7", "a2a3", "g4e5", "a3b4", "e5d3"},
                {"d2d4", "g8f6", "c2c4", "e7e5", "d4e5", "f6g4", "c1f4", "b8c6", "g1f3", "f8b4", "b1d2", "d8e7", "a2a3", "g4e5", "f3e5", "c6e5", "a3b4", "e5d3"},
                {"d2d4", "g8f6", "c2c4", "e7e5", "d4e5", "f6g4", "c1f4", "b8c6", "g1f3", "f8b4", "b1d2", "d8e7", "a2a3", "g4e5", "f4e5", "c6e5", "a3b4", "e5d3"},
                {"d2d4", "g8f6", "c2c4", "e7e5", "d4e5", "f6g4", "g1f3", "b8c6", "c1f4", "f8b4", "b1d2", "d8e7", "a2a3", "g4e5", "a3b4", "e5d3"},
            }
        },
        {
            "lasker_tuzagi",
            "Lasker Tuzağı",
            "Albin at terfisi",
            "Bb4+ ve fxg1=N+ terfisiyle beyaz veziri veya kaleyi kazanır.",
            'b', 'p',
            {
                {"d2d4", "d7d5", "c2c4", "e7e5", "d4e5", "d5d4", "e2e3", "f8b4", "c1d2", "d4e3", "d2b4", "e3f2", "e1f2", "d8d1"},
                {"d2d4", "d7d5", "c2c4", "e7e5", "d4e5", "d5d4", "e2e3", "f8b4", "c1d2", "d4e3", "d2b4", "e3f2", "e1e2", "f2g1n", "h1g1", "c8g4"},
                {"d2d4", "d7d5", "c2c4", "e7e5", "d4e5", "d5d4", "e2e3", "f8b4", "c1d2", "d4e3", "d2b4", "e3f2", "e1e2", "f2g1n", "e2e1", "d8h4", "g2g3", "h4e4", "e1f2", "e4h1"},
                {"d2d4", "d7d5", "c2c4", "e7e5", "d4e5", "d5d4", "e2e3", "f8b4", "c1d2", "d4e3", "d2b4", "e3f2", "e1e2", "f2g1n", "e2e1", "d8h4", "g2g3", "h4e4", "f1e2", "e4h1"},
            }
        },

        // ---- MORE TRAPS TO PUT ON THE WHEEL (the first six of each side are the default) ----
        {
            "smith_morra",
            "Smith-Morra Gambiti",
            "Sicilya'ya karşı",
            "Piyon verip e5 ve f7 vuruşlarıyla siyahın vezirini düşürür.",
            'w', 'P',
            {
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "d7d6", "f1c4", "g8f6", "e4e5", "d6e5", "c4f7", "e8f7", "d1d8"},
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "b8c6", "g1f3", "d7d6", "f1c4", "g8f6", "e4e5", "c6e5", "f3e5", "d6e5", "c4f7", "e8f7", "d1d8"},
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "b8c6", "g1f3", "e7e5", "f1c4", "g8f6", "f3g5", "d7d6", "g5f7"},
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "b8c6", "g1f3", "e7e5", "f1c4", "d7d6", "e1g1", "g8f6", "f3g5", "h7h6", "g5f7"},
            }
        },
        {
            "caro_kann_mati",
            "Caro-Kann Matı",
            "Atla boğmaca mat",
            "Vezir e2'den e7 piyonunu çiviler, at d6'da mat eder.",
            'w', 'N',
            {
                {"e2e4", "c7c6", "d2d4", "d7d5", "b1c3", "d5e4", "c3e4", "b8d7", "d1e2", "g8f6", "e4d6"},
            }
        },
        {
            "fransiz_tuzagi",
            "Fransız Tuzağı",
            "d4'te vezir avı",
            "d4 piyonunu yedirip fil şahıyla siyahın vezirini alır.",
            'w', 'B',
            {
                {"e2e4", "e7e6", "d2d4", "d7d5", "e4e5", "c7c5", "c2c3", "b8c6", "g1f3", "d8b6", "f1d3", "c5d4", "c3d4", "c6d4", "f3d4", "b6d4", "d3b5", "c8d7", "d1d4"},
                {"e2e4", "e7e6", "d2d4", "d7d5", "e4e5", "c7c5", "c2c3", "b8c6", "g1f3", "d8b6", "f1d3", "c5d4", "c3d4", "c6d4", "f3d4", "b6d4", "d3b5", "e8d8", "d1d4"},
                {"e2e4", "e7e6", "d2d4", "d7d5", "e4e5", "c7c5", "c2c3", "b8c6", "g1f3", "d8b6", "f1d3", "c5d4", "c3d4", "c6d4", "f3d4", "b6d4", "d3b5", "e8e7", "d1d4"},
            }
        },
        {
            "vezir_gambiti",
            "Vezir Gambiti",
            "Köşedeki kaleye göz",
            "c4 piyonunu korumaya çalışan siyahın kale köşesini vurur.",
            'w', 'Q',
            {
                {"d2d4", "d7d5", "c2c4", "d5c4", "e2e3", "b7b5", "a2a4", "c7c6", "a4b5", "c6b5", "d1f3"},
                {"d2d4", "d7d5", "c2c4", "d5c4", "e2e3", "b7b5", "a2a4", "a7a6", "a4b5", "a6b5", "a1a8"},
            }
        },
        {
            "petrov_tuzagi",
            "Petrov Tuzağı",
            "Açarak vezir kazan",
            "Vezir e2'ye gelir, at c6'ya sıçrarken açarak şah çeker.",
            'w', 'Q',
            {
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "f6e4", "d1e2", "e4f6", "e5c6"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "f6e4", "d1e2", "d7d5", "d2d3", "e4f6", "e5c6"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "f6e4", "d1e2", "e4c5", "e5c6"},
                {"e2e4", "e7e5", "g1f3", "g8f6", "f3e5", "f6e4", "d1e2", "e4g5", "e5c6"},
            }
        },
        {
            "philidor_tuzagi",
            "Philidor Tuzağı",
            "f7'ye çifte baskı",
            "Merkezi açıp fil ve vezirle f7 karesine yüklenir.",
            'w', 'B',
            {
                {"e2e4", "e7e5", "g1f3", "d7d6", "d2d4", "b8d7", "f1c4", "f8e7", "d4e5", "d6e5", "d1d5"},
                {"e2e4", "e7e5", "g1f3", "d7d6", "d2d4", "b8d7", "f1c4", "h7h6", "d4e5", "d6e5", "c4f7", "e8f7", "f3e5"},
            }
        },
        {
            "fil_tuzagi",
            "Elephant Tuzağı",
            "Vezir Gambiti'ne karşı",
            "d5 piyonunu yedirir, fil şahıyla veziri geri alıp taş kazanır.",
            'b', 'b',
            {
                {"d2d4", "d7d5", "c2c4", "e7e6", "b1c3", "g8f6", "c1g5", "b8d7", "c4d5", "e6d5", "c3d5", "f6d5", "g5d8", "f8b4", "d1d2", "b4d2", "e1d2", "e8d8"},
            }
        },
        {
            "sibirya_tuzagi",
            "Sibirya Tuzağı",
            "Morra'ya h2 matı",
            "At g4 ve d4'e gelir, vezir h2'de mat tehdit eder.",
            'b', 'q',
            {
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "b8c6", "g1f3", "e7e6", "f1c4", "d8c7", "e1g1", "g8f6", "d1e2", "f6g4", "h2h3", "c6d4", "f3d4", "c7h2"},
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "b8c6", "g1f3", "e7e6", "f1c4", "d8c7", "e1g1", "g8f6", "d1e2", "f6g4", "h2h3", "c6d4", "h3g4", "d4e2"},
                {"e2e4", "c7c5", "d2d4", "c5d4", "c2c3", "d4c3", "b1c3", "b8c6", "g1f3", "e7e6", "f1c4", "d8c7", "e1g1", "g8f6", "d1e2", "f6g4", "h2h3", "c6d4", "e2d1", "d4f3"},
            }
        },
        {
            "nuhun_gemisi",
            "Nuh'un Gemisi",
            "İspanyol filini hapset",
            "Piyonları sürüp beyazın b3 filini kapana kıstırır.",
            'b', 'p',
            {
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6", "b5a4", "d7d6", "d2d4", "b7b5", "a4b3", "c6d4", "f3d4", "e5d4", "d1d4", "c7c5", "d4d5", "c8e6", "d5c6", "e6d7", "c6d5", "c5c4"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6", "b5a4", "d7d6", "d2d4", "b7b5", "a4b3", "c6d4", "f3d4", "e5d4", "d1d4", "c7c5", "d4d1", "c5c4"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6", "b5a4", "d7d6", "d2d4", "b7b5", "a4b3", "c6d4", "f3d4", "e5d4", "d1d4", "c7c5", "d4d3", "c5c4"},
            }
        },
        {
            "mortimer",
            "Mortimer Tuzağı",
            "İspanyol'da çatal",
            "e5 piyonunu yedirip a5'ten vezir çatalıyla taş kazanır.",
            'b', 'n',
            {
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "g8f6", "d2d3", "c6e7", "f3e5", "c7c6", "b5c4", "d8a5", "b1c3", "a5e5"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "g8f6", "d2d3", "c6e7", "f3e5", "c7c6", "b5a4", "d8a5", "b1c3", "a5e5"},
                {"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "g8f6", "d2d3", "c6e7", "f3e5", "c7c6", "e5c4", "d7d6", "b5a4", "b7b5"},
            }
        },
        {
            "from_gambiti",
            "From Gambiti",
            "1.f4'e hızlı mat",
            "Şah kanadındaki açığa vezir ve fille mat kurar.",
            'b', 'b',
            {
                {"f2f4", "e7e5", "f4e5", "d7d6", "e5d6", "f8d6", "b1c3", "d8h4", "g2g3", "h4g3", "h2g3", "d6g3"},
                {"f2f4", "e7e5", "f4e5", "d7d6", "e5d6", "f8d6", "g1f3", "g7g5", "h2h3", "d6g3"},
                {"f2f4", "e7e5", "g2g4", "d8h4"},
                {"f2f4", "e7e5", "f4e5", "d7d6", "e5d6", "f8d6", "e2e4", "d8h4", "g2g3", "d6g3", "h2g3", "h4h1"},
                {"f2f4", "e7e5", "f4e5", "d7d6", "e5d6", "f8d6", "d2d4", "d8h4", "g2g3", "d6g3", "h2g3", "h4h1"},
            }
        },
        {
            "sah_gambiti_tuzagi",
            "Şah Gambiti Tuzağı",
            "e5'i yiyene h4",
            "Vezir h4 şahıyla kaleyi alır ya da e4'te mat eder.",
            'b', 'q',
            {
                {"e2e4", "e7e5", "f2f4", "f8c5", "f4e5", "d8h4", "g2g3", "h4e4", "d1e2", "e4h1"},
                {"e2e4", "e7e5", "f2f4", "f8c5", "f4e5", "d8h4", "e1e2", "h4e4"},
                {"e2e4", "e7e5", "f2f4", "f8c5", "f4e5", "d8h4", "g2g3", "h4e4", "g1e2", "e4h1"},
                {"e2e4", "e7e5", "f2f4", "f8c5", "f4e5", "d8h4", "g2g3", "h4e4", "f1e2", "e4h1"},
            }
        },
    };
    return traps;
}

std::vector<const Trap*> trapsFor(char side) {
    std::vector<const Trap*> out;
    for (const auto& t : allTraps()) {
        if (t.side == side) out.push_back(&t);
    }
    return out;
}

std::vector<const Trap*> wheelTraps(const std::string& ids, char side) {
    std::vector<const Trap*> out;
    std::stringstream ss(ids);
    std::string id;
    while (std::getline(ss, id, ',') && static_cast<int>(out.size()) < kMaxWheelSlices) {
        const Trap* t = find(id);
        if (t && t->side == side && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
    }
    if (static_cast<int>(out.size()) < kMinWheelSlices) {
        out = trapsFor(side);
        out.resize(kDefaultWheelSlices);
    }
    return out;
}

std::string wheelIds(const std::vector<const Trap*>& traps) {
    std::string out;
    for (const Trap* t : traps) {
        if (!out.empty()) out += ',';
        out += t->id;
    }
    return out;
}

const Trap* find(const std::string& id) {
    for (const auto& t : allTraps()) {
        if (id == t.id) return &t;
    }
    return nullptr;
}

int indexOf(const std::string& id) {
    const auto& traps = allTraps();
    for (size_t i = 0; i < traps.size(); ++i) {
        if (id == traps[i].id) return static_cast<int>(i);
    }
    return -1;
}

const Trap* byIndex(int idx) {
    const auto& traps = allTraps();
    if (idx < 0 || static_cast<size_t>(idx) >= traps.size()) return nullptr;
    return &traps[static_cast<size_t>(idx)];
}

std::string nextMove(const Trap& trap, const std::string& fen) {
    const TrapIndex* idx = indexFor(trap);
    if (!idx) return "";
    const auto it = idx->nodes.find(positionKey(fen));
    if (it == idx->nodes.end()) return "";
    return it->second.userMove;
}

std::vector<std::string> expectedReplies(const Trap& trap, const std::string& fen) {
    const TrapIndex* idx = indexFor(trap);
    if (!idx) return {};
    const auto it = idx->nodes.find(positionKey(fen));
    if (it == idx->nodes.end()) return {};
    return it->second.oppReplies;
}

bool contains(const Trap& trap, const std::string& fen) {
    const TrapIndex* idx = indexFor(trap);
    if (!idx) return false;
    return idx->nodes.find(positionKey(fen)) != idx->nodes.end();
}

bool isOwnTrapPosition(const Trap& trap, const std::string& afterFen) {
    return contains(trap, afterFen) && sideFromFen(afterFen) != trap.side;
}

bool isTerminal(const Trap& trap, const std::string& fen) {
    const TrapIndex* idx = indexFor(trap);
    if (!idx) return false;
    const auto it = idx->nodes.find(positionKey(fen));
    if (it == idx->nodes.end()) return false;
    return it->second.isLineEnd && !it->second.hasMoveOut;
}

bool isTrapMove(const Trap& trap, const std::string& beforeFen, const std::string& uci) {
    const std::string expected = nextMove(trap, beforeFen);
    return !expected.empty() && normalizeUci(uci) == expected;
}

std::pair<int, int> progress(const Trap& trap, const std::string& fen) {
    const TrapIndex* idx = indexFor(trap);
    if (!idx) return {0, 0};
    const auto it = idx->nodes.find(positionKey(fen));
    if (it == idx->nodes.end()) return {0, 0};
    return {it->second.minPly, it->second.maxTotalPlies};
}

bool validateBook(std::string& errorOut) {
    const auto& traps = allTraps();
    const auto& indices = allIndices();
    int whiteCount = 0;
    int blackCount = 0;
    for (size_t i = 0; i < traps.size(); ++i) {
        const auto& t = traps[i];
        if (t.side == 'w') ++whiteCount;
        else if (t.side == 'b') ++blackCount;
        else {
            errorOut = std::string(t.id) + " gecersiz taraf";
            return false;
        }
        if (t.lines.empty()) {
            errorOut = std::string(t.id) + " hic hat icermiyor";
            return false;
        }
        if (!indices[i].buildError.empty()) {
            errorOut = indices[i].buildError;
            return false;
        }
    }
    if (whiteCount < kMaxWheelSlices || blackCount < kMaxWheelSlices) {
        errorOut = "Her taraf icin en az " + std::to_string(kMaxWheelSlices) + " tuzak olmali";
        return false;
    }
    return true;
}

// ================================================================ TrapSession

bool TrapSession::isReachable(const std::string& id, std::string* reasonOut) const {
    const Trap* t = find(id);
    if (!t) {
        if (reasonOut) *reasonOut = "Tuzak bulunamadı.";
        return false;
    }
    if ((lastUserSide_ == 'w' || lastUserSide_ == 'b') && t->side != lastUserSide_) {
        if (reasonOut) *reasonOut = "Bu tuzak karşı taraf için.";
        return false;
    }
    if (lastValidFen_.empty()) {
        return true;
    }
    if (!contains(*t, lastValidFen_)) {
        if (reasonOut) *reasonOut = "Mevcut konum bu tuzağın hattında değil.";
        return false;
    }
    if (isTerminal(*t, lastValidFen_)) {
        if (reasonOut) *reasonOut = "Bu tuzak zaten tamamlanmış konumda.";
        return false;
    }
    return true;
}

bool TrapSession::select(const std::string& id, std::string* refuseMsgOut) {
    if (activeTrap_ && activeId_ == id) {
        clear();
        return true;
    }
    std::string reason;
    if (!isReachable(id, &reason)) {
        if (refuseMsgOut) *refuseMsgOut = reason;
        return false;
    }
    const int idx = indexOf(id);
    const Trap* t = byIndex(idx);
    if (!t) {
        if (refuseMsgOut) *refuseMsgOut = "Tuzak bulunamadı.";
        return false;
    }

    activeId_ = id;
    activeIndex_ = idx;
    activeTrap_ = t;
    hadMovedOn_ = !lastValidKey_.empty() && lastValidKey_ != startKey();
    evaluateCurrent(lastValidFen_);
    return true;
}

void TrapSession::clear() {
    activeId_.clear();
    activeIndex_ = -1;
    activeTrap_ = nullptr;
    hadMovedOn_ = false;
    view_ = TrapView{};
}

void TrapSession::evaluateCurrent(const std::string& fen) {
    if (!activeTrap_) {
        view_ = TrapView{};
        return;
    }

    const TrapStatus prevStatus = view_.status;
    TrapView next;
    next.active = true;
    next.trapIndex = activeIndex_;
    next.id = activeTrap_->id;
    next.name = activeTrap_->name;
    next.eventId = view_.eventId;

    if (fen.empty()) {
        next.status = TrapStatus::Armed;
        const auto prog = progress(*activeTrap_, BoardState::startingPosition().toFen());
        next.step = 0;
        next.total = prog.second;
        next.message = "Tahta okununca tuzak başlayacak.";
        view_ = std::move(next);
        return;
    }

    const std::string key = positionKey(fen);
    if (contains(*activeTrap_, fen)) {
        const auto prog = progress(*activeTrap_, fen);
        next.step = prog.first;
        next.total = prog.second;

        if (isTerminal(*activeTrap_, fen)) {
            next.status = TrapStatus::Completed;
            next.message = "Tuzak tamamlandı! Motor devam ediyor.";
            if (prevStatus != TrapStatus::Completed) {
                next.eventId = nextEventId_++;
            }
        } else {
            const bool isStart = (key == startKey());
            next.status = (isStart && !hadMovedOn_) ? TrapStatus::Armed : TrapStatus::Following;
            const char stm = sideFromFen(fen);
            if (stm == activeTrap_->side) {
                next.moveUci = nextMove(*activeTrap_, fen);
                if (!next.moveUci.empty()) {
                    next.message = "Oyna: " + readableMove(next.moveUci);
                }
            } else {
                const auto replies = expectedReplies(*activeTrap_, fen);
                next.expectedReplies = formatReplies(replies);
                next.message = next.expectedReplies.empty() ? "Rakibin hamlesi bekleniyor." : next.expectedReplies;
            }
        }
    } else if (prevStatus == TrapStatus::Broken) {
        return; // Later moves do not change who left the line
    } else {
        next.status = TrapStatus::Broken;
        const char stm = sideFromFen(fen);
        if (stm == activeTrap_->side) {
            next.brokenBy = BrokenBy::Opponent;
            next.message = "Tuzak bozuldu: rakip hattan çıktı. Motor devam ediyor.";
        } else {
            next.brokenBy = BrokenBy::User;
            next.message = "Tuzak bozuldu: hattan çıktın. Motor devam ediyor.";
        }
        if (prevStatus != TrapStatus::Broken) {
            next.eventId = nextEventId_++;
        }
    }

    view_ = std::move(next);
}

TrapView TrapSession::update(const std::string& fen, bool fenValid, char userSide) {
    if (userSide == 'w' || userSide == 'b') {
        if ((lastUserSide_ == 'w' || lastUserSide_ == 'b') && userSide != lastUserSide_) {
            clear();
        }
        lastUserSide_ = userSide;
        if (activeTrap_ && activeTrap_->side != userSide) {
            clear();
        }
    }

    // Invalid or empty reading keeps the last state (no flicker, not a deviation).
    if (!fenValid || fen.empty()) {
        return view_;
    }

    const std::string key = positionKey(fen);
    const bool isStart = (key == startKey());

    if (activeTrap_) {
        if (isStart && hadMovedOn_) {
            // New game started after the game had already moved on.
            clear();
            lastValidFen_ = fen;
            lastValidKey_ = key;
            return view_;
        }
        if (!isStart) {
            hadMovedOn_ = true;
        }
    }

    const bool changed = (key != lastValidKey_);
    lastValidFen_ = fen;
    lastValidKey_ = key;

    if (activeTrap_ && (changed || view_.status == TrapStatus::None)) {
        evaluateCurrent(fen);
    }

    return view_;
}

} // namespace trap
