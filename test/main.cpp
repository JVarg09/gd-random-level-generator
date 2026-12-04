#include "../src/gen/Generator.hpp"
#include <cstdio>
#include <chrono>
#include <fstream>
int main(int argc, char** argv) {
    int fails = 0; double tot = 0;
    for (int i = 0; i < (argc > 1 ? atoi(argv[1]) : 30); i++) {
        gdgen::Config c; c.seed = "t" + std::to_string(i);
        c.difficulty = 1 + i % 10; c.classic = i % 3 != 2; c.sync = i % 4 != 3; c.songId = i % 22;
        auto t0 = std::chrono::steady_clock::now();
        auto r = gdgen::generate(c);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); tot += ms;
        if (!r.verified) fails++;
        printf("%-4s d%-2d %s ok=%d rep=%d %.1fs obj=%d clicks=%d secs=%zu %.0fms len=%zu\n", c.seed.c_str(), c.difficulty, c.classic ? "cls" : "mod", r.verified, r.repairs, r.seconds, r.objects, r.clicks, r.sections.size(), ms, r.levelString.size());
        if (i == 0) { std::ofstream("/tmp/claude-0/s/831488409474/scratchpad/lvl0.txt") << r.levelString; }
    }
    printf("fails=%d avg %.0fms\n", fails, tot / 30);
}
