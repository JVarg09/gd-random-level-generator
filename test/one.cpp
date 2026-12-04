#include "../src/gen/Generator.hpp"
#include <cstdio>
#include <cstdlib>
int main(int, char** v) { gdgen::Config c; c.seed = v[1]; c.difficulty = atoi(v[2]); c.length = 90; auto r = gdgen::generate(c); printf("ok=%d\n", r.verified); }
