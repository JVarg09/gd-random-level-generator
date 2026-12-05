// Random level generator core: approximate GD physics, path-first generation, bot verification, level string export.
// C++ port of the "GD Level Generator" web tool. No Geode / cocos dependencies, so it can be unit tested on its own.
#pragma once
#include <array>
#include <map>
#include <cstdint>
#include <string>
#include <vector>

namespace gdgen {

enum Mode : int { CUBE, SHIP, BALL, UFO, WAVE, ROBOT, SPIDER, SWING, MODE_COUNT };
inline const char* const MODE_NAMES[MODE_COUNT] = { "Cube", "Ship", "Ball", "UFO", "Wave", "Robot", "Spider", "Swing" };
// speed index: 0 = 0.5x, 1 = 1x, 2 = 2x, 3 = 3x, 4 = 4x
inline const char* const SPEED_NAMES[5] = { "0.5x", "1x", "2x", "3x", "4x" };

struct ModeCfg { bool on = true; double w = 1; };

struct Config {
    std::string seed;
    std::string name = "Random Level";
    int length = 60;              // seconds
    int difficulty = 5;           // 1..10
    double density = 1.0;         // hazard density multiplier
    double margin = -1;           // forgiveness in units; < 0 = automatic
    std::array<ModeCfg, MODE_COUNT> modes = { { {true, 12}, {true, 3.5}, {true, 1.8}, {true, 1.3}, {true, 1}, {true, 0.8}, {true, 0.6}, {true, 0.5} } };
    int startMode = -1;           // -1 = random
    std::array<bool, 5> speeds = { false, true, true, true, false };
    int startSpeed = 1;
    double speedChange = 0.5;
    double secMin = 5, secMax = 12;
    double mini = 0.15, flip = 0.3, mirror = 0;
    struct Features {
        bool spikes = true, towers = true, platforms = true, pits = true, orbYellow = true, orbPink = true, orbRed = false,
             padYellow = true, padPink = true, ceilSpikes = true, gravity = true, saws = true;
    } features;
    int maxHeight = 4;
    bool solidFill = false;       // corridor walls: solid instead of outlined
    bool classic = true;          // gameplay style: classic (main-level like) or modern (tunnels)
    bool slopes = true;           // wave between 45-degree slope walls
    bool mainPacing = true;       // section lengths, gamemodes, speed / mini / gravity changes follow the main levels for the chosen difficulty
    bool mainLevelUnits = true;   // build cube parts from jumps taken from the main levels
    bool debugDump = false;
    bool plainBlocks = false;
    bool decoration = true;
    int theme = 0;                // 0 vivid, 1 neon, 2 pastel, 3 dark, 4 mono, 5 classic blue
    bool colorTriggers = true;
    int bgId = 1, groundId = 1;
    bool randomScenery = false;   // pick the background and ground from the seed
    bool sync = true;
    double bpm = 130, offset = 0;
    int sub = 2;
    bool customSong = false;
    int songId = 0;               // official track index (0..21) or Newgrounds/custom song ID
};

struct Section { int mode; int speed; bool mini, flip, mirror; double x0, x1; int t0, t1; };

struct Result {
    std::string levelString;      // raw (uncompressed) GD level string
    bool verified = false;        // the bot finished the level in the simulation
    int repairs = 0;
    double seconds = 0;
    int objects = 0;
    int clicks = 0;
    int startMode = 0, startSpeed = 1;
    std::vector<Section> sections;
    std::string seed;
    std::vector<std::pair<std::string, int>> patternUse;
    std::array<double, MODE_COUNT> modeSeconds{}, modeClicks{}; // debug: time and clicks per gamemode
    struct DebugObj { int id; char cat; double x0, y0, x1, y1, r, x, y; };
    struct DebugPt { double x, y; int mode; bool mini, held; };
    std::vector<DebugObj> debugObjects;   // filled when Config::debugDump is set
    std::vector<DebugPt> debugPath; // debug: how often each pattern type was used
};

Result generate(Config cfg);

// GD's official song lengths in beats are embedded; this returns the beat times (seconds) for an official track, or empty.
std::vector<double> officialBeats(int track);

} // namespace gdgen
