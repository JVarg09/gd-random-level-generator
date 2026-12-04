#include "RandomLevel.hpp"
#include "gen/LevelCodec.hpp"

#include <Geode/binding/EditLevelLayer.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/LocalLevelManager.hpp>
#include <Geode/utils/base64.hpp>

#include <chrono>
#include <random>

using namespace geode::prelude;

namespace rlg {

namespace {
constexpr std::string_view SLOT_PREFIX = "Random level | seed: ";
constexpr std::string_view KEPT_PREFIX = "Random level (kept) | seed: ";

int64_t intSetting(std::string_view k) { return Mod::get()->getSettingValue<int64_t>(k); }
double floatSetting(std::string_view k) { return Mod::get()->getSettingValue<double>(k); }
bool boolSetting(std::string_view k) { return Mod::get()->getSettingValue<bool>(k); }
std::string strSetting(std::string_view k) { return Mod::get()->getSettingValue<std::string>(k); }

int indexOf(std::string const& v, std::initializer_list<const char*> opts, int fallback) {
    int i = 0;
    for (auto o : opts) { if (v == o) return i; i++; }
    return fallback;
}

const char* const SONGS[] = {
    "Stereo Madness", "Back on Track", "Polargeist", "Dry Out", "Base After Base", "Cant Let Go", "Jumper",
    "Time Machine", "Cycles", "xStep", "Clutterfunk", "Theory of Everything", "Electroman Adventures", "Clubstep",
    "Electrodynamix", "Hexagon Force", "Blast Processing", "Theory of Everything 2", "Geometrical Dominator",
    "Deadlocked", "Fingerdash", "Dash",
};
constexpr int SONG_COUNT = sizeof(SONGS) / sizeof(SONGS[0]);

const char* const DIFF_NAMES[] = { "", "Easy", "Easy+", "Normal", "Normal+", "Hard", "Hard+", "Harder", "Insane", "Insane+", "Demon" };

std::string description(GJGameLevel* level) {
    if (!level) return "";
    return level->getUnpackedLevelDescription();
}

GJGameLevel* findSlot() {
    auto llm = LocalLevelManager::get();
    if (!llm || !llm->m_localLevels) return nullptr;
    for (auto level : CCArrayExt<GJGameLevel*>(llm->m_localLevels)) {
        if (description(level).starts_with(SLOT_PREFIX)) return level;
    }
    return nullptr;
}

int lengthClass(double seconds) {
    if (seconds < 10) return 0;
    if (seconds < 30) return 1;
    if (seconds < 60) return 2;
    if (seconds < 120) return 3;
    return 4;
}

// pending actions for the next EditLevelLayer that opens for a level
GJGameLevel* s_rerollLevel = nullptr;
GJGameLevel* s_autoplayLevel = nullptr;
std::chrono::steady_clock::time_point s_rerollAt;
} // namespace

std::string randomSeed() {
    static std::mt19937 rng(std::random_device{}());
    static const char* A = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::string s;
    for (int i = 0; i < 6; i++) s += A[rng() % 36];
    return s;
}

gdgen::Config configFromSettings(std::string const& seed) {
    gdgen::Config c;
    c.seed = seed;
    c.name = strSetting("level-name");
    c.classic = strSetting("style") != "Modern";
    c.length = (int)intSetting("length");
    c.difficulty = (int)intSetting("difficulty");
    c.density = floatSetting("density");
    c.margin = boolSetting("forgiveness-auto") ? -1 : (double)intSetting("forgiveness");
    c.mainPacing = boolSetting("main-level-pacing");
    c.mainLevelUnits = boolSetting("main-level-jumps");

    const char* modeKeys[] = { "mode-cube", "mode-ship", "mode-ball", "mode-ufo", "mode-wave", "mode-robot", "mode-spider", "mode-swing" };
    for (int m = 0; m < gdgen::MODE_COUNT; m++) c.modes[m].on = boolSetting(modeKeys[m]);
    c.startMode = indexOf(strSetting("start-mode"), { "Random", "Cube", "Ship", "Ball", "UFO", "Wave", "Robot", "Spider", "Swing" }, 1) - 1;

    const char* speedKeys[] = { "speed-05", "speed-1", "speed-2", "speed-3", "speed-4" };
    for (int s = 0; s < 5; s++) c.speeds[s] = boolSetting(speedKeys[s]);
    c.startSpeed = indexOf(strSetting("start-speed"), { "0.5x", "1x", "2x", "3x", "4x" }, 1);
    c.speedChange = floatSetting("speed-change");
    c.secMin = (double)intSetting("section-min");
    c.secMax = std::max(c.secMin + 1, (double)intSetting("section-max"));
    c.mini = floatSetting("mini-chance");
    c.flip = floatSetting("flip-chance");
    c.mirror = floatSetting("mirror-chance");

    auto& F = c.features;
    F.spikes = boolSetting("spikes");
    F.towers = boolSetting("towers");
    F.platforms = boolSetting("platforms");
    F.pits = boolSetting("pits");
    F.ceilSpikes = boolSetting("ceiling-spikes");
    F.gravity = boolSetting("gravity");
    F.saws = boolSetting("saws");
    F.orbYellow = boolSetting("orb-yellow");
    F.orbPink = boolSetting("orb-pink");
    F.orbRed = boolSetting("orb-red");
    F.padYellow = boolSetting("pad-yellow");
    F.padPink = boolSetting("pad-pink");
    c.slopes = boolSetting("slopes");
    c.maxHeight = (int)intSetting("max-height");

    c.sync = boolSetting("sync");
    c.sub = std::max(1, std::atoi(strSetting("inputs-per-beat").c_str()));
    c.bpm = floatSetting("bpm");
    c.offset = floatSetting("offset");

    auto customId = intSetting("custom-song-id");
    if (customId > 0) {
        c.customSong = true;
        c.songId = (int)customId;
    } else {
        auto song = strSetting("song");
        int idx = -1;
        for (int i = 0; i < SONG_COUNT; i++) if (song == SONGS[i]) idx = i;
        if (idx < 0) idx = (int)(std::hash<std::string>{}(seed + ":song") % SONG_COUNT); // "Random": picked from the seed
        c.customSong = false;
        c.songId = idx;
    }

    c.theme = indexOf(strSetting("theme"), { "Vivid", "Neon", "Pastel", "Dark", "Mono", "Classic blue" }, 0);
    c.colorTriggers = boolSetting("color-triggers");
    c.plainBlocks = strSetting("block-style") == "Plain";
    c.decoration = boolSetting("decoration");
    c.solidFill = strSetting("corridor-walls") == "Solid";
    c.bgId = (int)intSetting("background");
    c.groundId = (int)intSetting("ground");
    return c;
}

bool isRandomLevel(GJGameLevel* level) {
    auto d = description(level);
    return d.starts_with(SLOT_PREFIX) || d.starts_with(KEPT_PREFIX);
}

std::string seedOf(GJGameLevel* level) {
    auto d = description(level);
    std::string_view rest;
    if (d.starts_with(SLOT_PREFIX)) rest = std::string_view(d).substr(SLOT_PREFIX.size());
    else if (d.starts_with(KEPT_PREFIX)) rest = std::string_view(d).substr(KEPT_PREFIX.size());
    else return "";
    auto end = rest.find(' ');
    return std::string(rest.substr(0, end));
}

GJGameLevel* generateInto(GJGameLevel* target, std::string const& seedIn) {
    std::string seed = seedIn.empty() ? randomSeed() : seedIn;
    auto cfg = configFromSettings(seed);

    gdgen::Result res;
    try {
        res = gdgen::generate(cfg);
    } catch (std::exception const& e) {
        log::error("Level generation failed: {}", e.what());
        Notification::create("Level generation failed", NotificationIcon::Error)->show();
        return nullptr;
    }
    log::info("Generated seed '{}': {:.1f}s, {} objects, {} clicks, verified={}, repairs={}",
        seed, res.seconds, res.objects, res.clicks, res.verified, res.repairs);

    GJGameLevel* level = target;
    if (!level && boolSetting("reuse-slot")) level = findSlot();
    if (!level) level = GameLevelManager::get()->createNewLevel();
    if (!level) return nullptr;

    int d = std::clamp(cfg.difficulty, 1, 10);
    auto desc = fmt::format("{}{} | {} | {}s{}", SLOT_PREFIX, seed, DIFF_NAMES[d], (int)std::round(res.seconds),
        res.verified ? "" : " | unverified");
    // keep a kept copy's marker if we are rerolling a kept level in place
    if (target && description(target).starts_with(KEPT_PREFIX))
        desc = fmt::format("{}{} | {} | {}s", KEPT_PREFIX, seed, DIFF_NAMES[d], (int)std::round(res.seconds));

    level->m_levelName = cfg.name.empty() ? "Random Level" : cfg.name;
    level->m_levelDesc = utils::base64::encode(desc);
    level->m_levelString = gdgen::encodeLevelString(res.levelString);
    if (cfg.customSong) {
        level->m_songID = cfg.songId;
        level->m_audioTrack = 0;
    } else {
        level->m_songID = 0;
        level->m_audioTrack = cfg.songId;
    }
    level->m_levelLength = lengthClass(res.seconds);
    level->m_normalPercent = 0;
    level->m_practicePercent = 0;
    level->m_attempts = 0;
    return level;
}

GJGameLevel* keepCopy(GJGameLevel* src) {
    if (!src) return nullptr;
    auto copy = GameLevelManager::get()->createNewLevel();
    if (!copy) return nullptr;
    auto seed = seedOf(src);
    auto rest = description(src);
    auto bar = rest.find(" | ", SLOT_PREFIX.size());
    auto tail = bar == std::string::npos ? std::string() : rest.substr(bar);
    copy->m_levelName = fmt::format("{} {}", src->m_levelName, seed);
    copy->m_levelDesc = utils::base64::encode(fmt::format("{}{}{}", KEPT_PREFIX, seed, tail));
    copy->m_levelString = src->m_levelString;
    copy->m_songID = src->m_songID;
    copy->m_audioTrack = src->m_audioTrack;
    copy->m_levelLength = src->m_levelLength;
    return copy;
}

void launch(GJGameLevel* level, bool autoplay) {
    if (!level) return;
    s_autoplayLevel = autoplay ? level : nullptr;
    CCDirector::get()->replaceScene(CCTransitionFade::create(0.5f, EditLevelLayer::scene(level)));
}

void requestReroll(GJGameLevel* level) {
    s_rerollLevel = level;
    s_rerollAt = std::chrono::steady_clock::now();
}

bool consumeReroll(GJGameLevel* level) {
    if (!level || s_rerollLevel != level) return false;
    s_rerollLevel = nullptr;
    // ignore stale requests (e.g. the player cancelled the quit confirmation and left much later)
    return std::chrono::steady_clock::now() - s_rerollAt < std::chrono::seconds(20);
}

bool consumeAutoplay(GJGameLevel* level) {
    if (!level || s_autoplayLevel != level) return false;
    s_autoplayLevel = nullptr;
    return true;
}

} // namespace rlg
