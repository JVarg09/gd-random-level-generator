#include "../src/gen/Generator.hpp"
#include <cstdio>
using namespace gdgen;
int main() {
    int fails = 0, n = 0;
    for (int m = 0; m < MODE_COUNT; m++) for (int d : {1, 6, 10}) for (int cls = 0; cls < 2; cls++) {
        Config c; c.seed = "s" + std::to_string(m * 100 + d * 2 + cls); c.difficulty = d; c.classic = cls;
        for (int k = 0; k < MODE_COUNT; k++) c.modes[k].on = k == m; c.startMode = m;
        c.speeds = {true, true, true, true, true}; c.mini = 0.5; c.flip = 0.5; c.mirror = 0.3; c.length = 40;
        auto r = generate(c); n++; if (!r.verified) { fails++; printf("FAIL mode %s d%d cls%d\n", MODE_NAMES[m], d, cls); }
    }
    { Config c; c.seed = "long"; c.length = 240; c.difficulty = 8; auto r = generate(c); printf("long: ok=%d %.0fs obj=%d\n", r.verified, r.seconds, r.objects); }
    { Config c; c.seed = "nothing"; for (auto& mm : c.modes) mm.on = false; c.speeds = {false,false,false,false,false}; c.features = {}; c.features.spikes = false; c.features.platforms=false; c.features.saws=false; c.features.orbYellow=c.features.orbPink=false; c.features.padYellow=c.features.padPink=false; auto r = generate(c); printf("empty cfg: ok=%d %.0fs obj=%d\n", r.verified, r.seconds, r.objects); }
    { Config c; c.seed = "custom"; c.customSong = true; c.songId = 467339; c.bpm = 175; auto r = generate(c); printf("custom: ok=%d\n", r.verified); }
    printf("single-mode runs: %d fails / %d\n", fails, n);
}
