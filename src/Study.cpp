// Study mode: records the loaded level (every object) and every attempt (per physics tick player state, inputs,
// deaths) to files, so real GD levels and physics can be analysed and used to improve the generator.
#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/LevelSettingsObject.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/binding/GJEffectManager.hpp>
#include <asp/fs/std.hpp>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>

#include "Study.hpp"
#include "RandomLevel.hpp"

using namespace geode::prelude;

namespace study {

std::filesystem::path folder() {
    std::filesystem::path dir = (Mod::get()->getSaveDir() / "study").toStdPath().unwrapOr(std::filesystem::path("study"));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

bool enabled() { return Mod::get()->getSettingValue<bool>("study-mode"); }

namespace {
struct Recorder {
    std::filesystem::path dir;
    std::string ticks, events, colors;
    std::ofstream ticksFile, eventsFile, colorsFile;
    std::vector<int> channels;   // colour channels sampled into colors_*.csv
    int attempt = 0;
    long tick = 0;
    bool active = false, holding = false, deadLogged = false;

    void flush() {
        if (!active) return;
        if (ticksFile) { ticksFile << ticks; ticksFile.flush(); }
        if (eventsFile) { eventsFile << events; eventsFile.flush(); }
        if (colorsFile) { colorsFile << colors; colorsFile.flush(); }
        ticks.clear();
        events.clear();
        colors.clear();
    }
    void stop() {
        flush();
        ticksFile.close();
        eventsFile.close();
        colorsFile.close();
        active = false;
    }
};
Recorder R;

std::string sanitize(std::string s) {
    for (auto& c : s) if (!std::isalnum((unsigned char)c) && c != '-' && c != '_') c = '_';
    if (s.empty()) s = "level";
    return s;
}

std::string timestamp() {
    auto t = std::time(nullptr);
    std::tm tm{};
#ifdef GEODE_IS_WINDOWS
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
    return buf;
}

const char* modeOf(PlayerObject* p) {
    if (p->m_isShip) return "ship";
    if (p->m_isBall) return "ball";
    if (p->m_isBird) return "ufo";
    if (p->m_isDart) return "wave";
    if (p->m_isRobot) return "robot";
    if (p->m_isSpider) return "spider";
    if (p->m_isSwing) return "swing";
    return "cube";
}

void event(GJBaseGameLayer* gl, PlayerObject* p, std::string_view type, std::string const& info = "") {
    R.events += fmt::format("{},{},{:.5f},{:.3f},{:.3f},{},{}\n", R.attempt, R.tick, gl->m_gameState.m_levelTime,
        p ? p->m_position.x : 0.f, p ? p->m_position.y : 0.f, type, info);
}

void sample(GJBaseGameLayer* gl, PlayerObject* p) {
    auto const& pr = p->getObjectRect();
    R.ticks += fmt::format("{},{},{:.5f},{:.3f},{:.3f},{:.4f},{},{},{},{:.2f},{},{},{},{:.2f},{:.2f}\n", R.attempt, R.tick,
        gl->m_gameState.m_levelTime, p->m_position.x, p->m_position.y, p->m_yVelocity, modeOf(p),
        p->m_vehicleSize < 1.f ? 1 : 0, p->m_isUpsideDown ? 1 : 0, p->m_playerSpeed, p->m_isOnGround ? 1 : 0,
        R.holding ? 1 : 0, p->m_isDead ? 1 : 0, pr.size.width, pr.size.height);
    // the colour every used channel really has right now (every 15 ticks = 1/16 s), fades and derived colours included
    if (R.tick % 15 == 0 && gl->m_effectManager) {
        for (int cid : R.channels) {
            auto c = gl->m_effectManager->activeColorForIndex(cid);
            R.colors += fmt::format("{},{},{:.5f},{:.2f},{},{},{},{},{:.3f}\n", R.attempt, R.tick, gl->m_gameState.m_levelTime,
                p->m_position.x, cid, c.r, c.g, c.b, gl->m_effectManager->activeOpacityForIndex(cid));
        }
    }
    if (R.ticks.size() > (1 << 20) || R.colors.size() > (1 << 20)) R.flush();
}

void start(PlayLayer* pl) {
    R.stop();
    auto level = pl->m_level;
    std::string name = level ? std::string(level->m_levelName) : "level";
    if (level && rlg::isRandomLevel(level)) name += "_" + rlg::seedOf(level); // one folder per generated seed
    int id = level ? (int)level->m_levelID : 0;
    R.dir = folder() / fmt::format("{}_{}", sanitize(name), id);
    std::error_code ec;
    std::filesystem::create_directories(R.dir, ec);

    // the level as the game loaded it: header + one save string per object
    {
        std::ofstream f(R.dir / "level.txt", std::ios::binary | std::ios::trunc);
        f << "name=" << name << "\n";
        f << "id=" << id << "\n";
        if (level) {
            f << "type=" << (int)level->m_levelType << "\n";
            f << "audioTrack=" << level->m_audioTrack << "\n";
            f << "songID=" << level->m_songID << "\n";
        }
        f << "platformer=" << (pl->m_isPlatformer ? 1 : 0) << "\n";
        if (pl->m_levelSettings) f << "settings=" << pl->m_levelSettings->getSaveString() << "\n";
        int n = pl->m_objects ? (int)pl->m_objects->count() : 0;
        f << "objects=" << n << "\n";
        if (pl->m_objects) {
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                if (obj) f << obj->getSaveString(pl) << "\n";
            }
        }
    }

    // the hitbox GD actually uses for each object (same order as level.txt), in level units
    {
        std::ofstream f(R.dir / "hitboxes.csv", std::ios::binary | std::ios::trunc);
        f << "index,id,type,x,y,rect_x,rect_y,rect_w,rect_h,radius,rotation,scale_x,scale_y\n";
        if (pl->m_objects) {
            int i = 0;
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                if (!obj) { i++; continue; }
                auto pos = obj->getRealPosition();
                auto const& r = obj->getObjectRect();
                f << fmt::format("{},{},{},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.2f},{:.3f},{:.3f}\n", i++, obj->m_objectID,
                    (int)obj->m_objectType, pos.x, pos.y, r.origin.x, r.origin.y, r.size.width, r.size.height,
                    obj->m_objectRadius, obj->getObjectRotation(), obj->m_scaleX, obj->m_scaleY);
            }
        }
    }

    // how the game itself set each object up when it loaded the level (same order as level.txt): the colour
    // channels it really uses (a 0 id means "default"), draw layers and visibility. The level file leaves all
    // defaults out, so this is the only reliable source for them.
    {
        std::ofstream f(R.dir / "objects.csv", std::ios::binary | std::ios::trunc);
        f << "index,id,base_id,base_default,detail_id,detail_default,has_detail,custom_color_type,blend_base,blend_detail,"
             "z_layer,default_z_layer,z_order,default_z_order,visible,hide,invisible,opacity,group_count,"
             "draw_x,draw_y,offset_x,offset_y,object_black,detail_black,active_main,active_detail\n";
        std::set<int> used;
        for (int c = 1000; c <= 1013; c++) used.insert(c);
        if (pl->m_objects) {
            int i = 0;
            for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
                if (!obj) { i++; continue; }
                auto bc = obj->m_baseColor;
                for (auto sc : { obj->m_baseColor, obj->m_detailColor }) {
                    if (!sc) continue;
                    int id = sc->m_colorID ? sc->m_colorID : sc->m_defaultColorID;
                    if (id > 0 && id < 1100) used.insert(id);
                }
                auto dc = obj->m_detailColor;
                // draw_x / draw_y: where the sprite really sits; some objects are drawn offset from their level position
                auto dp = obj->CCNode::getPosition();
                f << fmt::format("{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{:.3f},{:.3f},{:.3f},{:.3f},{},{},{},{}\n", i++, obj->m_objectID,
                    bc ? bc->m_colorID : -1, bc ? bc->m_defaultColorID : -1, dc ? dc->m_colorID : -1, dc ? dc->m_defaultColorID : -1,
                    obj->m_colorSprite ? 1 : 0, obj->m_customColorType, obj->m_shouldBlendBase ? 1 : 0, obj->m_shouldBlendDetail ? 1 : 0,
                    (int)obj->m_zLayer, (int)obj->m_defaultZLayer, obj->m_zOrder, obj->m_defaultZOrder,
                    obj->isVisible() ? 1 : 0, obj->m_isHide ? 1 : 0, obj->m_isInvisible ? 1 : 0, (int)obj->getOpacity(), obj->m_groupCount,
                    dp.x, dp.y, obj->m_positionXOffset, obj->m_positionYOffset,
                    obj->m_isObjectBlack ? 1 : 0, obj->m_isColorSpriteBlack ? 1 : 0, obj->m_activeMainColorID, obj->m_activeDetailColorID);
            }
        }
        R.channels.assign(used.begin(), used.end());
    }

    auto stamp = timestamp();
    R.ticksFile.open(R.dir / fmt::format("ticks_{}.csv", stamp), std::ios::binary | std::ios::trunc);
    R.eventsFile.open(R.dir / fmt::format("events_{}.csv", stamp), std::ios::binary | std::ios::trunc);
    R.ticksFile << "attempt,tick,time,x,y,vy,mode,mini,upside,speed,ground,hold,dead,player_w,player_h\n";
    R.eventsFile << "attempt,tick,time,x,y,event,info\n";
    R.colorsFile.open(R.dir / fmt::format("colors_{}.csv", stamp), std::ios::binary | std::ios::trunc);
    R.colorsFile << "attempt,tick,time,x,channel,r,g,b,opacity\n";
    R.attempt = 0;
    R.tick = 0;
    R.holding = false;
    R.deadLogged = false;
    R.active = true;
    log::info("Study mode: recording to {}", R.dir.string());
    captureLevelSprites(pl);
}

bool recording(GJBaseGameLayer* gl) {
    return R.active && gl && gl == PlayLayer::get();
}
} // namespace

std::filesystem::path currentDir() { return R.active ? R.dir : std::filesystem::path(); }

} // namespace study

using namespace study;

class $modify(StudyPlayLayer, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        if (study::enabled()) {
            study::start(this);
            study::event(this, m_player1, "attempt", fmt::format("practice={}", m_isPracticeMode ? 1 : 0));
        }
    }

    void resetLevel() {
        bool rec = study::recording(this);
        if (rec) study::R.flush();
        PlayLayer::resetLevel();
        if (rec) {
            study::R.attempt++;
            study::R.tick = 0;
            study::R.holding = false;
            study::R.deadLogged = false;
            study::event(this, m_player1, "attempt", fmt::format("practice={}", m_isPracticeMode ? 1 : 0));
        }
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        if (!study::recording(this) || player != m_player1 || !player->m_isDead || study::R.deadLogged) return;
        study::R.deadLogged = true;
        std::string info;
        if (object) info = fmt::format("obj={} ox={:.2f} oy={:.2f}", object->m_objectID, object->getRealPosition().x, object->getRealPosition().y);
        study::event(this, player, "death", info);
        study::R.flush();
    }

    void levelComplete() {
        if (study::recording(this)) {
            study::event(this, m_player1, "complete");
            study::R.flush();
        }
        PlayLayer::levelComplete();
    }

    void onQuit() {
        if (study::recording(this)) {
            study::event(this, m_player1, "quit");
            study::R.stop();
        }
        PlayLayer::onQuit();
    }
};

class $modify(StudyBaseGameLayer, GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        if (study::recording(this) && m_player1 && !study::R.deadLogged) {
            study::sample(this, m_player1);
            study::R.tick++;
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        if (study::recording(this) && isPlayer1 && button == 1 && down != study::R.holding) {
            study::R.holding = down;
            study::event(this, m_player1, down ? "press" : "release");
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};
