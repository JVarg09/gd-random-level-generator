// writes a generated level in the study "level.txt" layout so tools/render_level.py can draw it
#include "../src/gen/Generator.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
int main(int argc, char** v) {
    gdgen::Config c; c.seed = v[1]; c.difficulty = atoi(v[2]); c.length = atoi(v[3]);
    if (argc > 5) c.randomScenery = atoi(v[5]);
    if (argc > 6) { for (auto& m : c.modes) m.on = false; for (const char* p = v[6]; *p; p++) if (*p >= '0' && *p <= '7') c.modes[*p - '0'].on = true; c.mainPacing = false; c.secMin = 8; c.secMax = 14; c.startMode = v[6][0] - '0'; }
    auto r = gdgen::generate(c);
    std::filesystem::create_directories(v[4]);
    std::ofstream f(std::string(v[4]) + "/level.txt");
    auto& s = r.levelString; size_t p = s.find(';');
    f << "name=" << v[1] << "\nsettings=" << s.substr(0, p) << "\nobjects=0\n";
    for (size_t q = p + 1; q < s.size();) { size_t e = s.find(';', q); if (e == std::string::npos) e = s.size(); if (e > q) f << s.substr(q, e - q) << "\n"; q = e + 1; }
    printf("seed=%s d=%d ok=%d %.1fs obj=%d clicks=%d\n", v[1], c.difficulty, r.verified, r.seconds, r.objects, r.clicks);
    for (auto& [k, n] : r.patternUse) printf("  %s=%d", k.c_str(), n); printf("\n");
    for (auto& sc : r.sections) printf("  %s%s %s %.0fs", gdgen::MODE_NAMES[sc.mode], sc.mini ? "(mini)" : "", gdgen::SPEED_NAMES[sc.speed], (sc.t1 - sc.t0) / 240.0); printf("\n");
}
