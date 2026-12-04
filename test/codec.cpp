#include <algorithm>
#include "../src/gen/LevelCodec.hpp"
#include <fstream>
#include <sstream>
#include <iostream>
int main(int, char** v) { std::ifstream f(v[1]); std::stringstream ss; ss << f.rdbuf(); std::string s = ss.str(); s += s; s += s; s += s; std::cout << gdgen::encodeLevelString(s); std::ofstream(v[2]) << s; }
