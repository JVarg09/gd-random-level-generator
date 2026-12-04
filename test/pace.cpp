#include "../src/gen/Generator.hpp"
#include <cstdio>
using namespace gdgen;
int main() {
    for (int d = 1; d <= 10; d++) {
        Config c; c.seed = "p" + std::to_string(d); c.difficulty = d; c.length = 90;
        auto r = generate(c);
        printf("d%-2d ok=%d %.0fs clicks/s=%.2f sections:", d, r.verified, r.seconds, r.clicks / r.seconds);
        for (auto& s : r.sections) printf(" %s%s%s@%s %.0fs", MODE_NAMES[s.mode], s.mini ? "(mini)" : "", s.flip ? "(up)" : "", SPEED_NAMES[s.speed], (s.t1 - s.t0) / 240.0);
        printf("\n    patterns:"); for (auto& [k, v] : r.patternUse) printf(" %s=%d", k.c_str(), v); printf("\n");
    }
}
