#include "../src/gen/Generator.hpp"
#include <cstdio>
#include <cstdlib>
int main(int, char** v) {
    gdgen::Config c; c.seed = v[1]; c.difficulty = atoi(v[2]); c.length = atoi(v[3]); c.debugDump = true;
    auto r = gdgen::generate(c);
    FILE* f = fopen(v[4], "w");
    fprintf(f, "# seed=%s d=%d ok=%d secs=%.1f clicks=%d\n", v[1], c.difficulty, r.verified, r.seconds, r.clicks);
    for (auto& o : r.debugObjects) fprintf(f, "O,%d,%c,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f\n", o.id, o.cat, o.x0, o.y0, o.x1, o.y1, o.r, o.x, o.y);
    for (auto& p : r.debugPath) fprintf(f, "P,%.1f,%.1f,%d,%d,%d\n", p.x, p.y, p.mode, p.mini, p.held);
    fclose(f);
}
