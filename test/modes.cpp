#include "../src/gen/Generator.hpp"
#include <cstdio>
using namespace gdgen;
int main() {
    std::array<double, MODE_COUNT> sec{}, clk{}; int fails = 0;
    for (int i = 0; i < 40; i++) {
        Config c; c.seed = "m" + std::to_string(i); c.difficulty = 1 + i % 10; c.length = 60;
        auto r = generate(c); fails += !r.verified;
        for (int m = 0; m < MODE_COUNT; m++) { sec[m] += r.modeSeconds[m]; clk[m] += r.modeClicks[m]; }
    }
    double S = 0, K = 0;
    for (int m = 0; m < MODE_COUNT; m++) { S += sec[m]; K += clk[m]; if (sec[m] > 0) printf("%-7s clicks/s=%.2f (%.0fs)\n", MODE_NAMES[m], clk[m] / sec[m], sec[m]); }
    printf("overall %.2f clicks/s, fails=%d\n", K / S, fails);
}
