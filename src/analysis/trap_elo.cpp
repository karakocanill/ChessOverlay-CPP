#include "analysis/trap_elo.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace trap {
namespace {

constexpr int kFirstElo = 400;
constexpr int kEloStep = 200;

struct Fit {
    const char* id;
    std::array<int, 9> score; // 400, 600, ... 2000
    const char* good; // Around its best rating
    const char* low;  // Why less below it
    const char* high; // Why less above it
};

const Fit kFits[] = {
    {"coban_mati", {95, 84, 59, 33, 15, 7, 4, 2, 1},
     "Rakip dikkatsiz oynar, birkaç hamlede kolayca mat ya da kale alırsın.",
     "Çok yeni oyuncular rastgele hamle yapar, vezirini koruman gerekir.",
     "Yüksek puanlarda rakip tuzağı bilir, vezirin erkenden hedef olur."},
    {"kizarmis_ciger", {69, 89, 94, 88, 78, 67, 55, 44, 36},
     "Bu konum çok sık gelir, rakip tuzağa düşer ve sağlam bir oyun kalır.",
     "Düşük puanlarda rakip farklı oynar, devam hamlelerini tutmak zor gelir.",
     "Yüksek puanlarda rakip doğru savunur, tuzak eskisi kadar sık tutmaz."},
    {"legal_mati", {38, 63, 78, 75, 61, 45, 31, 21, 14},
     "Rakip açgözlü davranıp vezirini alır, sen de şık bir mat yaparsın.",
     "Düşük puanlarda rakip filini g4 karesine az getirir, kurmak zor olur.",
     "Yüksek puanlarda rakip tuzağı hemen görür, vezirini alıp mat olmaz."},
    {"danimarka_gambiti", {54, 75, 82, 74, 59, 44, 32, 20, 15},
     "Rakip tüm piyonları alır, sen de hızlı saldırıyla oyunu bitirirsin.",
     "Düşük puanlarda iki piyon verip saldırıyı sürdürmek zor gelebilir.",
     "Yüksek puanlarda rakip piyonu geri verir, saldırın çabuk durur."},
    {"viyana_gambiti", {44, 66, 84, 92, 89, 84, 76, 68, 60},
     "Rakip piyonu alıp atını sıkıştırır, tuzak tutmasa da iyi konum kalır.",
     "Düşük puanlarda rakip atını f6 karesine az çıkar, konum daha az gelir.",
     "Yüksek puanlarda rakip merkezden karşılık verir, kolay kazanç çıkmaz."},
    {"tennison_gambiti", {30, 51, 67, 62, 41, 23, 13, 7, 4},
     "Rakip atını kovmak isterken bir anda vezirini bedavaya kaybeder.",
     "Düşük puanlarda rakip bu sıraya az girer, kurulumu hatırlamak zor olur.",
     "Yüksek puanlarda rakip yemi yutmaz, sebepsiz bir piyon geri kalırsın."},
    {"stafford_gambiti", {36, 65, 85, 92, 86, 68, 47, 28, 15},
     "Bu konum çok sık gelir, rakip en doğal hamlelerle çabuk mat olur.",
     "Düşük puanlarda rakip atını değişmeyebilir, devamı ezberlemek zor olur.",
     "Yüksek puanlarda rakip savunmayı bilir, bir piyon geri kötü kalırsın."},
    {"blackburne_tuzagi", {87, 93, 79, 55, 31, 16, 8, 4, 2},
     "Rakip bedava piyon sanıp atla alır, sen de çok hızlı kazanırsın.",
     "Çok yeni oyuncular farklı oynar, vezirle saldırıyı sürdürmek zorlaşır.",
     "Yüksek puanlarda rakip atını alır, ilk hamlelerden kötü kalırsın."},
    {"olta_tuzagi", {15, 36, 62, 81, 80, 66, 48, 32, 19},
     "Rakip atını alınca hat açılır, şaha çok sert bir mat saldırısı gelir.",
     "Düşük puanlarda bu açılış az gelir, mat fikrini uygulamak da zor olur.",
     "Yüksek puanlarda rakip atını almaz, şah kanadın zayıf kalır."},
    {"englund_gambiti", {77, 87, 88, 72, 47, 24, 12, 6, 3},
     "Vezir şahıyla rakip şaşırır, bedava kale ya da mat çok sık gelir.",
     "Düşük puanlarda rakip piyonu almayabilir, veziri erken çıkarmak risklidir.",
     "Yüksek puanlarda rakip doğru yanıtı bilir, açılışta kötü kalırsın."},
    {"budapeste_gambiti", {12, 25, 46, 65, 76, 73, 59, 43, 30},
     "Rakip filini kazanmak isterken şık bir boğmaca matıyla yakalanır.",
     "Düşük puanlarda bu açılış az gelir, uzun hamle sırasını tutmak zordur.",
     "Yüksek puanlarda rakip tuzağa düşmez, piyonu geri almak zorlaşır."},
    {"lasker_tuzagi", {7, 15, 29, 44, 53, 47, 35, 23, 14},
     "Rakip piyonu önemsemez, şaşırtıcı at terfisiyle taş ya da vezir alırsın.",
     "Düşük puanlarda bu konuma pek gelinmez, uzun sırayı hatırlamak zordur.",
     "Yüksek puanlarda rakip e3 oynamaz, piyon geri kalıp baskı yersin."},
    {"smith_morra", {9, 21, 41, 63, 79, 82, 79, 66, 53},
     "Sicilya sık gelir, rakip doğal hamlelerle tehlikeli tuzağa düşer.",
     "Düşük puanlarda rakip Sicilya pek oynamaz, devamını tutmak zorlaşır.",
     "Yüksek puanlarda rakip sakin savunur, verdiğin piyonu geri alamazsın."},
    {"caro_kann_mati", {5, 14, 33, 58, 72, 69, 56, 42, 31},
     "Rakip ezberden atını çıkar, sen de tek hamlede boğmaca mat yaparsın.",
     "Düşük puanlarda rakip bu açılışı az oynar, fırsat çok nadir gelir.",
     "Yüksek puanlarda rakip e6 ile önlem alır, mat tuzağına hiç düşmez."},
    {"fransiz_tuzagi", {3, 8, 19, 38, 57, 68, 67, 54, 41},
     "Rakip d4 piyonunu bedava sanır, sen de şah çekip vezirini kaparsın.",
     "Düşük puanlarda bu uzun açılış sırasına neredeyse hiç ulaşılmaz.",
     "Yüksek puanlarda rakip önce filini çıkar, d4 tuzağına hiç düşmez."},
    {"vezir_gambiti", {35, 57, 74, 83, 81, 74, 65, 57, 49},
     "Rakip piyonu korumaya çalışırken köşedeki kalesini kolayca kaybeder.",
     "Düşük puanlarda rakip farklı yanıtlar verir, devamı bulmak zor olur.",
     "Yüksek puanlarda rakip piyonu tutmaya çalışmaz, tuzak fırsatı doğmaz."},
    {"petrov_tuzagi", {33, 52, 58, 54, 45, 37, 29, 22, 17},
     "Rakip hamlelerini taklit eder, sen de açarak şahla vezirini kaparsın.",
     "Düşük puanlarda rakip atını f6 karesine az çıkar, fırsat seyrek gelir.",
     "Yüksek puanlarda rakip önce d6 oynar, taklit tuzağına hiç düşmez."},
    {"philidor_tuzagi", {23, 39, 53, 65, 67, 58, 46, 35, 26},
     "Rakip dikkatsiz gelişir, sen de f7 karesinden hızla taş kazanırsın.",
     "Düşük puanlarda rakip bu dizilime az girer, sırayı tutmak zor gelir.",
     "Yüksek puanlarda rakip c6 oynayıp savunur, hızlı kazanç şansı kalmaz."},
    {"fil_tuzagi", {5, 14, 32, 56, 75, 86, 85, 76, 66},
     "Açılış çok sağlamdır, rakip açmazı unutup bedava bir taş verir.",
     "Düşük puanlarda rakip bu dizilime girmez, tuzak fırsatı doğmaz.",
     "Yüksek puanlarda rakip d5 piyonunu almaz, tuzak çok nadir tutar."},
    {"sibirya_tuzagi", {3, 7, 17, 34, 54, 69, 71, 61, 49},
     "Bu gambite karşı sağlam kalırsın, rakip h3 oynarsa mat ya da vezir gelir.",
     "Düşük puanlarda rakip bu gambiti oynamaz, uzun sırayı tutmak zordur.",
     "Yüksek puanlarda rakip h3 hatasını yapmaz, tuzak fırsatı zor doğar."},
    {"nuhun_gemisi", {8, 18, 35, 53, 70, 79, 77, 65, 52},
     "Sağlam bir açılış oynarsın, rakip acele edince filini hapsedersin.",
     "Düşük puanlarda bu uzun sıraya ulaşılmaz, konumu yönetmek zor gelir.",
     "Yüksek puanlarda rakip filini önceden kurtarır, tuzağa hiç düşmez."},
    {"mortimer", {11, 23, 43, 62, 72, 70, 56, 40, 27},
     "Rakip e5 piyonunu bedava sanıp alır, sen de çatal atıp taş kaparsın.",
     "Düşük puanlarda rakip bu açılışı az oynar, deneme şansın düşük olur.",
     "Yüksek puanlarda rakip piyonu almaz, taşların biraz sıkışık kalır."},
    {"from_gambiti", {10, 16, 23, 28, 30, 26, 20, 15, 11},
     "Rakip f4 ile açarsa şah kanadı dağılır, çok sert mat saldırısı gelir.",
     "Rakip ilk hamlede f4 oynarsa çok sert, ama bu açılış nadiren gelir.",
     "Rakip ilk hamlede f4 oynarsa çok sert, ama bu açılış nadiren gelir."},
    {"sah_gambiti_tuzagi", {18, 28, 36, 35, 29, 22, 17, 13, 9},
     "Rakip f4 oynayıp piyonu alınca şahı açılır, kale ya da mat gelir.",
     "Rakip e4'ten sonra f4 oynarsa sert, ama bu açılış nadiren gelir.",
     "Rakip e4'ten sonra f4 oynarsa sert, ama bu açılış nadiren gelir."},
};

const Fit* fitOf(const Trap& t) {
    for (const Fit& f : kFits) if (std::strcmp(f.id, t.id) == 0) return &f;
    return nullptr;
}

} // namespace

int eloFit(const Trap& t, int elo) {
    const Fit* f = fitOf(t);
    if (!f) return 0;
    const int last = static_cast<int>(f->score.size()) - 1;
    const int x = std::clamp(elo - kFirstElo, 0, last * kEloStep);
    const int i = std::min(x / kEloStep, last - 1);
    const int a = f->score[static_cast<size_t>(i)], b = f->score[static_cast<size_t>(i + 1)];
    return a + (b - a) * (x - i * kEloStep) / kEloStep;
}

std::vector<const Trap*> rankedTraps(char side, int elo) {
    auto out = trapsFor(side);
    std::stable_sort(out.begin(), out.end(), [elo](const Trap* a, const Trap* b) { return eloFit(*a, elo) > eloFit(*b, elo); });
    return out;
}

const char* eloVerdict(int fit) {
    if (fit >= 70) return "Tam bu elonun tuzağı";
    if (fit >= 50) return "Bu eloda işe yarar";
    if (fit >= 30) return "Bu eloda zor tutar";
    return "Bu eloda işe yaramaz";
}

const char* eloReason(const Trap& t, int elo) {
    const Fit* f = fitOf(t);
    if (!f) return "";
    if (eloFit(t, elo) >= 50) return f->good;
    const int peak = kFirstElo + kEloStep * static_cast<int>(std::max_element(f->score.begin(), f->score.end()) - f->score.begin());
    return elo < peak ? f->low : f->high;
}

std::vector<const Trap*> activeWheel(const std::string& ids, int autoCount, int elo, char side) {
    if (autoCount <= 0) return wheelTraps(ids, side);
    auto out = rankedTraps(side, elo);
    out.resize(static_cast<size_t>(std::clamp(autoCount, kMinWheelSlices, kMaxWheelSlices)));
    return out;
}

} // namespace trap
