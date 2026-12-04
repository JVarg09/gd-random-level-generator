// C++ port of the GD Level Generator core (physics sim, path-first generator, verification, export).
#include "Generator.hpp"
#include "JumpUnits.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <unordered_map>

namespace gdgen {

namespace {

constexpr int TPS = 240;
constexpr double DT = 1.0 / TPS;
constexpr double U = 30;
constexpr double SPEED_VX[5] = { 251.16, 311.58, 387.42, 468.0, 576.0 };
constexpr int SPEED_HEADER[5] = { 1, 0, 2, 3, 4 };
constexpr int SPEED_PORTAL[5] = { 200, 201, 202, 203, 1334 };
constexpr int MODE_PORTAL[MODE_COUNT] = { 12, 13, 47, 111, 660, 745, 1331, 1933 };
constexpr double JV = 595;
inline bool ceilOK(int m) { return m != CUBE && m != ROBOT; }
inline bool groundMode(int m) { return m == CUBE || m == ROBOT || m == BALL || m == SPIDER; }
inline double bound(int m) {
    switch (m) { case SHIP: case UFO: case WAVE: case SWING: return 300; case BALL: case SPIDER: return 240; default: return 0; }
}
inline double jround(double x) { return std::floor(x + 0.5); }

// saw hitbox radii measured in-game (black / gear / star saws, big-medium-isSmall)
double sawR(int id) {
    switch (id) {
        case 1705: return 32.2; case 1706: return 21.4; case 1707: return 11.5;
        case 1734: return 31.9; case 1735: return 17.3; case 1736: return 12.2;
        case 1708: return 28.8; case 1709: return 17.2; case 1710: return 12.6;
    }
    return 15;
}
const std::vector<std::array<int, 3>> SAW_SETS = { { 1705, 1706, 1707 }, { 1734, 1735, 1736 }, { 1708, 1709, 1710 } };
enum ID { BLOCK = 1, SPIKE = 8, ORB_Y = 36, ORB_P = 141, ORB_R = 1333, PAD_Y = 35, PAD_P = 140, GRAV_N = 10, GRAV_F = 11,
          MINI = 101, BIG = 99, MIRROR_ON = 45, MIRROR_OFF = 46, COLOR = 899, END = 3600 };

// ---------- RNG (xmur3 + mulberry32, same as the web tool) ----------
struct RNG {
    uint32_t a;
    explicit RNG(std::string const& seed) {
        uint32_t h = 1779033703u ^ (uint32_t)seed.size();
        for (unsigned char c : seed) { h = (h ^ c) * 3432918353u; h = (h << 13) | (h >> 19); }
        h = (h ^ (h >> 16)) * 2246822507u; h = (h ^ (h >> 13)) * 3266489909u; h ^= h >> 16;
        a = h;
    }
    double next() {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return (double)(t ^ (t >> 14)) / 4294967296.0;
    }
    double range(double lo, double hi) { return lo + (hi - lo) * next(); }
    int integer(int lo, int hi) { return lo + (int)std::floor(next() * (hi - lo + 1)); }
    bool chance(double p) { return next() < p; }
    template <class T> T const& pick(std::vector<T> const& v) { return v[(size_t)std::floor(next() * v.size())]; }
    template <class T> T weighted(std::vector<std::pair<T, double>> const& pairs) {
        double tot = 0; for (auto& p : pairs) tot += p.second;
        double r = next() * tot;
        for (auto& p : pairs) { if ((r -= p.second) <= 0) return p.first; }
        return pairs.back().first;
    }
};

// ---------- objects & world ----------
enum Cat { SOLID, HAZARD, ORB, PAD, PORTAL, TRIGGER, DECO };
enum Slope { SL_NONE, SL_FR, SL_FF, SL_CR, SL_CF };
struct HB { double x0, x1, y0, y1; };
struct Eff { int speed = -1, mode = -1, gs = 0, mini = -1, mirror = -1; };
struct Obj {
    int id = 0; double x = 0, y = 0; int rot = 0; Cat cat = SOLID;
    bool hasHb = false; HB hb{}; double r = 0; Eff eff;
    int i = -1; bool gone = false; unsigned stamp = 0;
    int vid = 0, fx = 0, fy = 0; Slope sl = SL_NONE; bool hang = false; int col = INT_MIN;
    int trigCh = 0; int rgb[3] = { 0, 0, 0 };
    double sc = 1;
};
HB box(double x, double y, double hw, double hh) { return { x - hw, x + hw, y - hh, y + hh }; }

struct World {
    std::deque<Obj> objs;
    std::unordered_map<int, std::vector<Obj*>> b;
    unsigned stamp = 0;
    Obj* add(Obj const& src) {
        objs.push_back(src);
        Obj* o = &objs.back();
        o->i = (int)objs.size() - 1; o->gone = false; o->stamp = 0;
        if (o->hasHb) for (int c = (int)std::floor(o->hb.x0 / U), e = (int)std::floor(o->hb.x1 / U); c <= e; c++) b[c].push_back(o);
        return o;
    }
    void remove(Obj* o) {
        if (!o || o->gone) return;
        o->gone = true;
        if (o->hasHb) for (int c = (int)std::floor(o->hb.x0 / U), e = (int)std::floor(o->hb.x1 / U); c <= e; c++) {
            auto it = b.find(c); if (it == b.end()) continue;
            auto& v = it->second; auto k = std::find(v.begin(), v.end(), o); if (k != v.end()) v.erase(k);
        }
    }
    std::vector<Obj*>& query(double x0, double x1, std::vector<Obj*>& out) {
        out.clear(); unsigned st = ++stamp;
        for (int c = (int)std::floor(x0 / U), e = (int)std::floor(x1 / U); c <= e; c++) {
            auto it = b.find(c); if (it == b.end()) continue;
            for (Obj* o : it->second) if (o->stamp != st) { o->stamp = st; out.push_back(o); }
        }
        return out;
    }
    Obj* at(int i) { return i >= 0 && i < (int)objs.size() ? &objs[i] : nullptr; }
};

namespace mk {
Obj block(int col, int row) { Obj o; o.id = BLOCK; o.x = col * U + 15; o.y = row * U - 15; o.cat = SOLID; o.hasHb = true; o.hb = box(o.x, o.y, 15, 15); return o; }
// hitboxes measured in-game: spike 6x12.6 from 8 to 20.4 above its base
Obj spike(int col, double baseY, bool down = false) {
    Obj o; o.id = SPIKE; o.x = col * U + 15; o.y = down ? baseY - 15 : baseY + 15; o.rot = down ? 180 : 0; o.cat = HAZARD; o.hasHb = true;
    o.hb = box(o.x, down ? o.y + 0.8 : o.y - 0.8, 3.2, 6.3); return o;
}
// ground spikes (9): sits at base+2, hitbox 9x11 from -4 to +7
Obj gspike(int col, double baseY, bool down = false) {
    Obj o; o.id = 9; o.x = col * U + 15; o.y = down ? baseY - 2 : baseY + 2; o.rot = down ? 180 : 0; o.cat = HAZARD; o.hasHb = true;
    o.hb = box(o.x, down ? baseY - 1.5 : baseY + 1.5, 4.7, 5.6); return o;
}
// isSmall spike (39): sits at base+6, hitbox 6x6 from 2 to 8
Obj sspike(int col, double baseY, bool down = false) {
    Obj o; o.id = 39; o.x = col * U + 15; o.y = down ? baseY - 6 : baseY + 6; o.rot = down ? 180 : 0; o.cat = HAZARD; o.hasHb = true;
    o.hb = box(o.x, down ? baseY - 5 : baseY + 5, 3.2, 3.2); return o;
}
// 45-degree slope (1743): FR floor rising, FF floor falling (flipX), CR ceiling rising (flipX+flipY), CF ceiling falling (flipY)
Obj slope(int col, int row, Slope sl) {
    Obj o; o.id = 1743; o.x = col * U + 15; o.y = row * U - 15; o.cat = SOLID; o.sl = sl;
    o.fx = (sl == SL_FF || sl == SL_CR) ? 1 : 0; o.fy = (sl == SL_CR || sl == SL_CF) ? 1 : 0; o.hasHb = true; o.hb = box(o.x, o.y, 15, 15); return o;
}
Obj saw(int id, double x, double y) { Obj o; o.id = id; o.x = x; o.y = y; o.cat = HAZARD; o.r = sawR(id); o.hasHb = true; o.hb = box(x, y, o.r, o.r); return o; }
Obj orb(int id, double x, double y) { Obj o; o.id = id; o.x = x; o.y = y; o.cat = ORB; o.hasHb = true; o.hb = box(x, y, 18, 18); return o; }
// pad sprite is centred on its point: GD needs y = floor + 2 to sit flush
Obj pad(int id, int col, double floorY) { Obj o; o.id = id; o.x = col * U + 15; o.y = floorY + 2; o.cat = PAD; o.hasHb = true; o.hb = { o.x - 12, o.x + 12, floorY, floorY + 5 }; return o; }
Obj spikeAt(double x, double y, int rot) { Obj o; o.id = SPIKE; o.x = x; o.y = y; o.rot = rot; o.cat = HAZARD; o.hasHb = true; o.hb = (rot == 90 || rot == 270) ? box(x, y, 6, 3) : box(x, y, 3, 6); return o; }
Obj portal(int id, double x, double y, Eff eff) { bool sp = eff.speed >= 0; Obj o; o.id = id; o.x = x; o.y = y; o.cat = PORTAL; o.eff = eff; o.hasHb = true; o.hb = box(x, y, sp ? 17 : 15, sp ? 24 : 45); return o; }
Obj colorTrig(double x, double y, int ch, std::array<int, 3> rgb) { Obj o; o.id = COLOR; o.x = x; o.y = y; o.cat = TRIGGER; o.trigCh = ch; o.rgb[0] = rgb[0]; o.rgb[1] = rgb[1]; o.rgb[2] = rgb[2]; return o; }
Obj trig(int id, double x, double y) { Obj o; o.id = id; o.x = x; o.y = y; o.cat = TRIGGER; return o; }
} // namespace mk

// ---------- jump units mined from the main levels ----------
struct UObj { int id; double dx, dy; bool anc; double hx, hy, hw, hh, rad; int rot, fx, fy; double sc; char cat; };
struct Unit { int band, mini, speed; bool jump; double x0, landX; int dL; double maxDx; std::vector<UObj> objs; bool hasOrb = false, hasPad = false, hasHazard = false; };
std::vector<Unit> const& units() {
    static std::vector<Unit> lib = [] {
        std::vector<Unit> out;
        for (int i = 0; i < JUMP_UNIT_COUNT; i++) {
            std::string line = JUMP_UNITS[i];
            auto semi = line.find(';');
            Unit u{};
            char kind = 'j';
            std::sscanf(line.c_str(), "%d,%d,%d,%c,%lf,%d,%lf", &u.band, &u.mini, &u.speed, &kind, &u.x0, &u.dL, &u.landX);
            u.jump = kind == 'j';
            u.maxDx = u.landX;
            size_t pos = semi + 1;
            while (semi != std::string::npos && pos < line.size()) {
                size_t end = line.find('|', pos);
                std::string tok = line.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                UObj o{}; int anc = 0; char cat = 'S';
                if (std::sscanf(tok.c_str(), "%d,%lf,%lf,%d,%lf,%lf,%lf,%lf,%lf,%d,%d,%d,%lf,%c", &o.id, &o.dx, &o.dy, &anc, &o.hx, &o.hy, &o.hw, &o.hh,
                        &o.rad, &o.rot, &o.fx, &o.fy, &o.sc, &cat) == 14) {
                    o.anc = anc; o.cat = cat;
                    u.objs.push_back(o);
                    u.maxDx = std::max(u.maxDx, o.dx + o.hx + o.hw);
                    if (cat == 'O') u.hasOrb = true;
                    if (cat == 'P') u.hasPad = true;
                    if (cat == 'H') u.hasHazard = true;
                }
                if (end == std::string::npos) break;
                pos = end + 1;
            }
            out.push_back(std::move(u));
        }
        return out;
    }();
    return lib;
}

// ---------- physics ----------
struct State {
    double x = 0, y = 0, vy = 0; int gs = 1; int mode = CUBE; int speed = 1; double vx = SPEED_VX[1];
    bool mini = false, mirror = false, grounded = true, dead = false; int killer = -1;
    bool hp = false, buf = false; double boost = 0;
    int used[8]; int nUsed = 0; int tp = 0;
    bool hasUsed(int i) const { for (int k = 0; k < nUsed; k++) if (used[k] == i) return true; return false; }
    void pushUsed(int i) { if (nUsed == 8) { for (int k = 1; k < 8; k++) used[k - 1] = used[k]; nUsed = 7; } used[nUsed++] = i; }
};
// Physics measured from the study recordings of all 22 main levels (units/s and units/s^2; 1 block = 30 units).
// Ship and UFO accelerate differently above and below 108 u/s in the direction away from gravity ("fast" values).
struct Params {
    double hs, g = 0, gFast = 0, jump = 0, maxFall = 0, up = 0, upFast = 0, down = 0, downFast = 0, maxUp = 0, maxDown = 0, slope = 0, flipV = 0;
};
constexpr double FAST_V = 108;
Params params(State const& s) {
    bool m = s.mini; Params p;
    p.hs = s.mode == WAVE ? (m ? 3 : 5) : s.mode == SPIDER ? (m ? 8.1 : 13.5) : (m ? 9 : 15);
    switch (s.mode) {
        case CUBE: p.g = 2799; p.jump = m ? 477 : 596; p.maxFall = 810; break;
        case ROBOT: p.g = 2514; p.jump = m ? 244 : 305; p.maxFall = 810; break;
        case SHIP:
            if (m) { p.up = 1646; p.upFast = 1309; p.down = 1050; p.downFast = 1581; p.maxUp = 508; p.maxDown = 407; }
            else { p.up = 1400; p.upFast = 1115; p.down = 894; p.downFast = 1335; p.maxUp = 432; p.maxDown = 346; }
            break;
        case UFO: p.g = m ? 1309 : 1115; p.gFast = m ? 1970 : 1672; p.jump = m ? 359 : 371; p.maxFall = m ? 407 : 346; break;
        case BALL: p.g = 1672; p.maxFall = 810; p.flipV = m ? 166 : 188; break;
        case WAVE: p.slope = m ? 2 : 1; break;
        case SPIDER: p.g = 1672; p.maxFall = 810; break;
        case SWING: p.g = m ? 1309 : 1115; p.maxFall = m ? 407 : 432; break;
    }
    return p;
}
struct Spec { int mode = CUBE; int speed = 1; bool mini = false, flip = false, mirror = false; };
State newState(Spec const& sp) {
    State s; s.gs = sp.flip && !groundMode(sp.mode) ? -1 : 1; s.mode = sp.mode; s.speed = sp.speed; s.vx = SPEED_VX[sp.speed];
    s.mini = sp.mini; s.mirror = sp.mirror; s.y = params(s).hs; return s;
}
State& kill(State& s, int i) { s.dead = true; s.killer = i; return s; }
bool ov(State const& s, double hs, HB const& h, double m) { return s.x + hs > h.x0 - m && s.x - hs < h.x1 + m && s.y + hs > h.y0 - m && s.y - hs < h.y1 + m; }
bool slopeHit(State const& s, double hs, Obj const& o, double m) {
    double x0 = o.x - 15, y0 = o.y - 15, H = hs + m;
    if (!(s.x + H > x0 && s.x - H < x0 + 30 && s.y + H > y0 && s.y - H < y0 + 30)) return false;
    switch (o.sl) {
        case SL_FR: return s.y - H < y0 + (s.x + H - x0);
        case SL_FF: return s.y - H < y0 + 30 - (s.x - H - x0);
        case SL_CR: return s.y + H > y0 + (s.x - H - x0);
        default: return s.y + H > y0 + 30 - (s.x + H - x0);
    }
}
bool circHit(State const& s, double hs, Obj const& o, double m) {
    double dx = std::max(std::fabs(s.x - o.x) - hs, 0.0), dy = std::max(std::fabs(s.y - o.y) - hs, 0.0), r = o.r + m;
    return dx * dx + dy * dy < r * r;
}
void grav(State& s, Params const& p) {
    double g = (p.gFast > 0 && s.vy * s.gs >= FAST_V) ? p.gFast : p.g;
    s.vy -= s.gs * g * DT;
    if (s.gs > 0) { if (s.vy < -p.maxFall) s.vy = -p.maxFall; } else if (s.vy > p.maxFall) s.vy = p.maxFall;
}
// Orb and pad launch speeds measured per gamemode (yellow / pink / red orb, yellow / pink pad).
bool applyOrb(State& s, Obj const& o, Params const& p) {
    int kind = o.id == ORB_P ? 1 : o.id == ORB_R ? 2 : 0;
    double v;
    switch (s.mode) {
        case CUBE: { static const double n[3] = { 605, 437, 832 }, mi[3] = { 481, 346, 659 }; v = (s.mini ? mi : n)[kind]; break; }
        case ROBOT: { static const double n[3] = { 545, 432, 761 }; v = n[kind] * (s.mini ? 0.8 : 1); break; }
        case BALL: case SWING: { static const double n[3] = { 421, 324, 577 }; v = n[kind] * (s.mini ? 0.85 : 1); break; }
        case SPIDER: { static const double n[3] = { 421, 308, 577 }; v = n[kind]; break; }
        case UFO: { static const double k[3] = { 1.15, 0.83, 1.58 }; v = p.jump * k[kind]; break; }
        case SHIP: { static const double k[3] = { 0.55, 0.4, 0.75 }; v = JV * k[kind]; break; }
        default: return false;
    }
    s.vy = s.gs * v; s.boost = 0; return true;
}
void applyPad(State& s, Obj const& o) {
    bool pink = o.id == PAD_P;
    double v;
    switch (s.mode) {
        case CUBE: v = s.mini ? (pink ? 448 : 691) : (pink ? 562 : 864); break;
        case ROBOT: v = (pink ? 562 : 864) * (s.mini ? 0.8 : 1); break;
        case SHIP: v = pink ? 330 : 511; break;
        default: v = (pink ? 362 : 518) * (s.mini ? 0.85 : 1); break; // ball, spider, ufo, swing
    }
    s.vy = s.gs * v; s.grounded = false; s.boost = 0;
}
void resize(State& s, double oldHs) { double nh = params(s).hs; if (nh != oldHs) s.y += s.gs * (nh - oldHs); }
void applyPortal(State& s, Eff const& e) {
    double oldHs = params(s).hs;
    if (e.speed >= 0) { s.speed = e.speed; s.vx = SPEED_VX[e.speed]; }
    if (e.mode >= 0 && e.mode != s.mode) { s.mode = e.mode; s.vy *= 0.5; s.grounded = false; s.boost = 0; resize(s, oldHs); }
    if (e.gs != 0 && e.gs != s.gs) { s.gs = e.gs; s.vy *= 0.5; s.grounded = false; }
    if (e.mini >= 0 && (bool)e.mini != s.mini) { double oh = params(s).hs; s.mini = e.mini; resize(s, oh); }
    if (e.mirror >= 0) s.mirror = e.mirror;
}
void spiderTP(State& s, std::vector<Obj*> const& nearby, Params const& p) {
    double hs = p.hs, x0 = s.x - hs + 0.5, x1 = s.x + hs - 0.5;
    if (s.gs > 0) {
        double best = bound(SPIDER);
        for (Obj* o : nearby) if (o->cat == SOLID && !o->gone && o->hb.x1 > x0 && o->hb.x0 < x1 && o->hb.y0 >= s.y + hs - 0.5 && o->hb.y0 < best) best = o->hb.y0;
        s.y = best - hs;
    } else {
        double best = 0;
        for (Obj* o : nearby) if (o->cat == SOLID && !o->gone && o->hb.x1 > x0 && o->hb.x0 < x1 && o->hb.y1 <= s.y - hs + 0.5 && o->hb.y1 > best) best = o->hb.y1;
        s.y = best + hs;
    }
    s.gs = -s.gs; s.vy = 0; s.grounded = true;
}
// One 1/240 s tick. margin inflates hazard hitboxes (the generator's forgiveness).
State& step(State& s, int held, World& W, double margin, std::vector<Obj*>& Q) {
    if (s.dead) return s;
    Params p = params(s);
    bool pressed = held && !s.hp; s.hp = held;
    if (pressed) s.buf = true;
    if (!held) s.buf = false;
    auto& nearby = W.query(s.x - 40, s.x + 40, Q);
    bool orbUsed = false;
    if (s.buf && s.mode != WAVE) {
        for (Obj* o : nearby) if (o->cat == ORB && !o->gone && !s.hasUsed(o->i) && ov(s, p.hs, o->hb, 0)) {
            if (applyOrb(s, *o, p)) { s.pushUsed(o->i); s.buf = false; orbUsed = true; s.grounded = false; }
            break;
        }
    }
    int gs = s.gs;
    switch (s.mode) {
        case CUBE:
            if (held && s.grounded && !orbUsed) { s.vy = gs * p.jump; s.grounded = false; s.buf = false; }
            grav(s, p); break;
        case ROBOT:
            if (held && s.grounded && !orbUsed) { s.vy = gs * p.jump; s.grounded = false; s.buf = false; s.boost = 0.275; } // hold extends the jump up to 0.275 s
            if (held && s.boost > 0 && s.vy * gs > 0) s.boost -= DT; else { s.boost = 0; grav(s, p); }
            break;
        case SHIP:
            { bool fast = s.vy * gs >= FAST_V; s.vy += gs * (held ? (fast ? p.upFast : p.up) : -(fast ? p.downFast : p.down)) * DT; }
            if (gs > 0) s.vy = std::max(-p.maxDown, std::min(p.maxUp, s.vy)); else s.vy = std::max(-p.maxUp, std::min(p.maxDown, s.vy));
            break;
        case UFO:
            if (s.buf && !orbUsed) { s.vy = gs * p.jump; s.buf = false; s.grounded = false; }
            grav(s, p); break;
        case BALL:
            if (s.buf && s.grounded && !orbUsed) { s.gs = -gs; s.vy = -s.gs * p.flipV; s.buf = false; s.grounded = false; }
            grav(s, p); break;
        case WAVE:
            s.vy = (held ? 1 : -1) * gs * s.vx * p.slope; break;
        case SPIDER:
            if (s.buf && s.grounded && !orbUsed) { spiderTP(s, nearby, p); s.buf = false; s.tp++; }
            grav(s, p); break;
        case SWING:
            if (s.buf && !orbUsed) { s.gs = -gs; s.buf = false; }
            grav(s, p); break;
    }
    double py = s.y;
    s.x += s.vx * DT; s.y += s.vy * DT;
    s.grounded = false;
    double hs = p.hs; bool cOK = ceilOK(s.mode);
    if (s.y - hs < 0) {
        s.y = hs;
        if (s.gs > 0) { if (s.vy < 0) s.vy = 0; s.grounded = true; }
        else { if (!cOK) return kill(s, -2); if (s.vy < 0) s.vy = 0; }
    }
    double bt = bound(s.mode);
    if (bt > 0 && s.y + hs > bt) {
        s.y = bt - hs;
        if (s.gs < 0) { if (s.vy > 0) s.vy = 0; s.grounded = true; } else if (s.vy > 0) s.vy = 0;
    }
    for (Obj* o : nearby) {
        if (o->cat != SOLID || o->gone) continue;
        HB const& h = o->hb;
        if (o->sl) { if (slopeHit(s, hs, *o, margin)) return kill(s, o->i); continue; }
        if (s.mode == WAVE) { if (ov(s, hs, h, margin)) return kill(s, o->i); continue; }
        if (!(s.x + hs > h.x0 && s.x - hs < h.x1 && s.y + hs > h.y0 && s.y - hs < h.y1)) continue;
        if (py - hs >= h.y1 - 0.5) {
            s.y = h.y1 + hs;
            if (s.gs > 0) { if (s.vy < 0) s.vy = 0; s.grounded = true; }
            else { if (!cOK) return kill(s, o->i); if (s.vy < 0) s.vy = 0; }
        } else if (py + hs <= h.y0 + 0.5) {
            s.y = h.y0 - hs;
            if (s.gs < 0) { if (s.vy > 0) s.vy = 0; s.grounded = true; }
            else { if (!cOK) return kill(s, o->i); if (s.vy > 0) s.vy = 0; }
        } else return kill(s, o->i);
    }
    for (Obj* o : nearby) {
        if (o->gone) continue;
        if (o->cat == HAZARD) { if (o->r > 0 ? circHit(s, hs, *o, margin) : ov(s, hs, o->hb, margin)) return kill(s, o->i); }
        else if (o->cat == PAD) { if (!s.hasUsed(o->i) && ov(s, hs, o->hb, 0)) { applyPad(s, *o); s.pushUsed(o->i); } }
        else if (o->cat == PORTAL) { if (ov(s, hs, o->hb, 0)) applyPortal(s, o->eff); }
    }
    return s;
}

// ---------- config derived values ----------
struct Derived {
    int d; double t; int minWin, maxSpikes; bool towers; int landMin, runMin, runMax; double gap; int ballGap;
    double dwellMin, dwellMean, density, segMin, segMax; bool classic; int gapCols[2]; double margin;
};
Derived derive(Config const& cfg) {
    Derived D;
    D.d = std::max(1, std::min(10, cfg.difficulty));
    D.t = (D.d - 1) / 9.0;
    auto L = [&](double a, double b) { return a + (b - a) * D.t; };
    D.minWin = (int)jround(L(40, 14)); D.maxSpikes = D.d <= 2 ? 2 : 3; D.towers = cfg.features.towers && D.d >= 4;
    D.landMin = D.d <= 3 ? 3 : D.d <= 6 ? 2 : 1; D.runMin = D.d <= 3 ? 1 : 0; D.runMax = (int)jround(L(4, 1));
    D.gap = L(70, 30); D.ballGap = D.d <= 4 ? 6 : D.d <= 7 ? 5 : 4; D.dwellMin = L(0.35, 0.12); D.dwellMean = L(0.8, 0.3); // flying parts: per-side clearance around the route, measured ~70 at Easy, ~30 at Demon
    D.density = std::max(0.0, std::min(1.0, L(0.35, 0.95) * cfg.density)); D.segMin = L(0.55, 0.16); D.segMax = L(1.3, 0.45);
    D.classic = cfg.classic; D.gapCols[0] = (int)jround(L(6, 2)); D.gapCols[1] = (int)jround(L(10, 4));
    D.margin = std::max(3.5, cfg.margin < 0 ? L(9, 3.5) : cfg.margin); // never below 3.5: covers the sim-vs-GD physics gap
    return D;
}

// ---------- colours ----------
std::array<int, 3> hsl(double h, double s, double l) {
    h = std::fmod(std::fmod(h, 360) + 360, 360); s /= 100; l /= 100;
    auto k = [&](double n) { return std::fmod(n + h / 30, 12); };
    double a = s * std::min(l, 1 - l);
    auto f = [&](double n) { return l - a * std::max(-1.0, std::min({ k(n) - 3, 9 - k(n), 1.0 })); };
    return { (int)jround(255 * f(0)), (int)jround(255 * f(8)), (int)jround(255 * f(4)) };
}
struct Pal { std::array<int, 3> bg, gr; };
Pal palette(RNG& R, int theme) {
    double h = R.range(0, 360);
    switch (theme) {
        case 5: return { { 40, 125, 255 }, { 0, 102, 255 } };
        case 1: return { hsl(h, 90, 16), hsl(h + 30, 95, 32) };
        case 2: return { hsl(h, 55, 72), hsl(h + 20, 45, 52) };
        case 3: return { hsl(h, 30, 9), hsl(h, 35, 17) };
        case 4: { double l = R.range(18, 40); return { hsl(0, 0, l), hsl(0, 0, l * 0.6) }; }
        default: return { hsl(h, 70, 36), hsl(h + 25, 75, 24) };
    }
}

using Seq = std::vector<uint8_t>;
struct PathPt { double x, y, hs; };
using Ctl = std::function<int(State&, int)>;
struct CtlOpts {
    double tgt = 0; bool neutral = false; double lo = 40, hi = 250; int minSeg = 20, minTap = 34;
    std::function<void(struct CtlMem&, int, State&)> retarget;
};
struct CtlMem { int held = 0, last = -9999, lastTap = -9999, lastFlip = -9999; double tgt = 0; int next = 0, dir = 1; };
struct Sim { State s; Seq seq; std::vector<PathPt> path; };
using Span = std::unordered_map<int, std::pair<double, double>>;

struct Pattern {
    std::string type; std::vector<Obj> objs; int hz = 0, ls = 0, le = 0, Hn = 0; int orb = -1;
    bool autoP = false, floatLand = false, fromUnit = false; int narrow = -1; // -1 undefined (modern), 0 false, 1 true
};

constexpr double NIL = std::numeric_limits<double>::quiet_NaN();
inline bool isNil(double v) { return std::isnan(v); }

// ---------- generator ----------
struct Gen {
    Config cfg; RNG R; Derived D; World W; std::vector<Obj*> Q;
    Seq held; int tick = 0; int C = 0; int H = 0; State st; Spec spec0; Pal colors0;
    std::vector<Section> sections; std::vector<int> windows; Span span; bool floating = false, lastNarrow = false;
    bool flip = false; double Yc = 0; int flipStart = 0; double flipEnd = 0; std::vector<std::pair<int, int>> flipCols;
    std::map<std::string, int> use;
    std::vector<int> allowedModes, allowedSpeeds; std::vector<double> grid; double endX = 0;

    Gen(Config c) : cfg(std::move(c)), R(cfg.seed), D(derive(cfg)) {}

    void track(State const& s) {
        double hs = params(s).hs;
        for (int c = (int)std::floor((s.x - hs) / U), e = (int)std::floor((s.x + hs) / U); c <= e; c++) {
            auto it = span.find(c);
            if (it != span.end()) { auto& r = it->second; if (s.y - hs < r.first) r.first = s.y - hs; if (s.y + hs > r.second) r.second = s.y + hs; }
            else span[c] = { s.y - hs, s.y + hs };
        }
    }
    void buildGrid() {
        int sub = std::max(1, cfg.sub);
        std::vector<double> beats;
        if (!cfg.customSong) beats = officialBeats(cfg.songId);
        if (beats.size() < 8) {
            beats.clear(); double P = 60 / std::max(30.0, cfg.bpm > 0 ? cfg.bpm : 120);
            for (double t = std::fmod(cfg.offset, P); t < 400; t += P) beats.push_back(t);
        } else {
            std::vector<double> gaps; for (size_t i = 1; i < beats.size(); i++) gaps.push_back(beats[i] - beats[i - 1]);
            std::sort(gaps.begin(), gaps.end()); double P = gaps[gaps.size() >> 1];
            for (double t = beats.back() + P; t < 400; t += P) beats.push_back(t);
        }
        for (size_t i = 0; i + 1 < beats.size(); i++) for (int k = 0; k < sub; k++) grid.push_back((beats[i] + (beats[i + 1] - beats[i]) * k / sub) * TPS);
    }
    double beatDist(double t) const {
        if (grid.empty()) return 0;
        size_t lo = 0, hi = grid.size() - 1;
        while (lo < hi) { size_t m = (lo + hi) >> 1; if (grid[m] < t) lo = m + 1; else hi = m; }
        double d = std::fabs(grid[lo] - t); if (lo > 0) d = std::min(d, std::fabs(grid[lo - 1] - t));
        return d;
    }
    bool onBeat(double t) const { return !cfg.sync || beatDist(t) < 0.5; }

    bool commit(Seq const& seq) {
        State snap = st; size_t hl = held.size(); int tk = tick;
        for (int attempt = 0; attempt < 12; attempt++) {
            bool ok = true;
            for (uint8_t h : seq) { step(st, h, W, D.margin, Q); track(st); held.push_back(h ? 1 : 0); tick++; if (st.dead) { ok = false; break; } }
            if (ok) return true;
            int k = st.killer;
#ifdef GDGEN_DEBUG
            { Obj* ko = W.at(k); std::fprintf(stderr, "  commit death mode=%d x=%.1f y=%.1f vy=%.1f gs=%d killer=%d id=%d at %.0f,%.0f\n", st.mode, st.x, st.y, st.vy, st.gs, k, ko ? ko->id : -1, ko ? ko->x : 0, ko ? ko->y : 0); }
#endif
            st = snap; held.resize(hl); tick = tk;
            if (k >= 0) W.remove(W.at(k)); else break;
        }
        st = snap; held.resize(hl); tick = tk; return false;
    }
    void floorCol(int col, int h, std::vector<Obj>* out = nullptr) { for (int r = 1; r <= h; r++) { Obj b = mk::block(col, r); if (out) out->push_back(b); else W.add(b); } }
    double SURF(int h) const { return flip ? Yc - h * U : h * U; }
    Obj blockLvl(int c, int lvl) const { return mk::block(c, flip ? (int)(Yc / U) + 1 - lvl : lvl); }
    void surfCol(int col, int h, std::vector<Obj>* out = nullptr) {
        for (int l = flip ? 0 : 1; l <= h; l++) { Obj b = blockLvl(col, l); if (out) out->push_back(b); else W.add(b); }
    }
    Obj spikeLvl(int c, int h) const { return mk::spike(c, SURF(h), flip); }

    Ctl makeCtl(CtlOpts opts) {
        auto m = std::make_shared<CtlMem>(); m->tgt = opts.tgt;
        auto o = std::make_shared<CtlOpts>(std::move(opts));
        return [this, m, o](State& s, int i) -> int {
            int abs = tick + i, up = s.gs > 0 ? 1 : -1;
            if (o->retarget) o->retarget(*m, i, s);
            double tgt = m->tgt;
            switch (s.mode) {
                case SHIP: {
                    // human-like taps: minimum hold / release from the recordings, and a dead zone so it does not jitter
                    if (i - m->last < (m->held ? 14 : 20)) return m->held;
                    double want = std::max(-240.0, std::min(240.0, (tgt - s.y) * 4));
                    double err = (want - s.vy) * up;
                    int h = err > 45 ? 1 : err < -45 ? 0 : m->held;
                    if (h != m->held) { m->held = h; m->last = i; }
                    return m->held;
                }
                case WAVE: {
                    double db = o->neutral ? 14 : 5; int dir = m->dir;
                    if (s.y > o->hi - 4) dir = -1; else if (s.y < o->lo + 4) dir = 1;
                    else if (i - m->last >= o->minSeg && onBeat(abs)) { if (s.y < tgt - db) dir = 1; else if (s.y > tgt + db) dir = -1; }
                    if (dir != m->dir) { m->dir = dir; m->last = i; }
                    return (m->dir > 0) == (s.gs > 0) ? 1 : 0;
                }
                case UFO: {
                    if (m->held) { m->held = 0; return 0; }
                    if ((tgt - s.y) * up > 0 && s.vy * up < 40 && i - m->lastTap >= o->minTap && onBeat(abs)) { m->held = 1; m->lastTap = i; return 1; }
                    return 0;
                }
                case SWING: {
                    if (m->held) { m->held = 0; return 0; }
                    bool pullDown = s.gs > 0;
                    if (i - m->lastFlip >= o->minTap && onBeat(abs) && ((pullDown && s.y < tgt && s.vy < 30) || (!pullDown && s.y > tgt && s.vy > -30))) { m->held = 1; m->lastFlip = i; return 1; }
                    return 0;
                }
                default: return 0;
            }
        };
    }
    Sim simCtl(State const& s0, Ctl const& ctl, double untilX, int maxT) {
        Sim r; r.s = s0;
        for (int i = 0; i < maxT; i++) {
            int h = ctl(r.s, i); step(r.s, h, W, 0, Q); r.seq.push_back(h); r.path.push_back({ r.s.x, r.s.y, params(r.s).hs });
            if (r.s.dead || r.s.x >= untilX) break;
        }
        return r;
    }

    // ---- ground modes (cube / robot) ----
    bool makePattern(bool nearEnd, int attempt, Pattern& P) {
        auto& F = cfg.features; int Hc = H; int maxH = nearEnd ? std::min(2, cfg.maxHeight) : std::max(0, std::min(6, cfg.maxHeight));
        std::vector<int> orbs, pads;
        if (F.orbYellow) orbs.push_back(ORB_Y); if (F.orbPink) orbs.push_back(ORB_P); if (F.orbRed) orbs.push_back(ORB_R);
        if (F.padYellow) pads.push_back(PAD_Y); if (F.padPink) pads.push_back(PAD_P);
        std::vector<std::pair<std::string, double>> types;
        if (F.spikes) types.push_back({ "spikes", 4 });
        if (F.platforms && Hc < maxH) types.push_back({ "step", 2 });
        if (F.platforms && Hc > 0) types.push_back({ "drop", nearEnd ? 3.0 : 1.5 });
        if (F.pits && Hc > 0) types.push_back({ "pit", 2 });
        if (!orbs.empty() && F.spikes && attempt < 4) types.push_back({ "orb", 1.3 });
        if (!pads.empty() && attempt < 4) types.push_back({ "pad", 1 });
        if (types.empty()) return false;
        std::string type = attempt >= 6 ? (F.spikes ? "spikes" : types[0].first) : R.weighted(types);
        if (nearEnd && Hc > maxH) type = "drop";
        auto& objs = P.objs;
        int r = R.integer(D.runMin, D.runMax), c = C;
        if (type == "pad") r = std::max(1, r);
        for (int i = 0; i < r; i++) floorCol(c++, Hc, &objs);
        int hz = c, Hn = Hc, orb = -1;
        auto clampH = [&](int h) { return std::max(0, std::min(maxH, h)); };
        bool easy = attempt >= 3;
        if (type == "spikes") {
            int k = easy ? 1 : R.integer(1, D.maxSpikes);
            bool tower = D.towers && k <= 2 && R.chance(0.22);
            for (int i = 0; i < k; i++) {
                floorCol(c, Hc, &objs);
                if (tower && i == k - 1) { objs.push_back(mk::block(c, Hc + 1)); objs.push_back(mk::spike(c, (Hc + 1) * U)); }
                else objs.push_back(mk::spike(c, Hc * U));
                c++;
            }
            if (F.platforms && !easy && R.chance(0.3)) Hn = clampH(Hc + (R.chance(0.5) ? -1 : 1));
        } else if (type == "step") {
            if (F.spikes && !easy && R.chance(0.4)) { floorCol(c, Hc, &objs); objs.push_back(mk::spike(c, Hc * U)); c++; }
            Hn = clampH(Hc + (easy ? 1 : R.integer(1, 2)));
        } else if (type == "drop") {
            Hn = clampH(Hc - R.integer(1, std::min(2, Hc)));
            if (nearEnd) Hn = std::min(Hn, maxH);
            int k = easy || !F.spikes ? 0 : R.integer(1, 2);
            for (int i = 0; i < k; i++) { floorCol(c, Hn, &objs); objs.push_back(mk::spike(c, Hn * U)); c++; }
        } else if (type == "pit") {
            int k = easy ? 1 : R.integer(1, D.maxSpikes);
            for (int i = 0; i < k; i++) { if (F.spikes) objs.push_back(mk::spike(c, 0)); c++; }
            Hn = clampH(Hc + R.integer(-1, 1)); if (Hn == 0 && !F.spikes) Hn = Hc;
        } else if (type == "orb") {
            int k = R.integer(4, 6 + (st.vx > 400 ? 2 : 0));
            bool usePit = F.pits && Hc > 0 && R.chance(0.5);
            for (int i = 0; i < k; i++) { if (usePit) objs.push_back(mk::spike(c, 0)); else { floorCol(c, Hc, &objs); objs.push_back(mk::spike(c, Hc * U)); } c++; }
            Hn = clampH(Hc + R.integer(-1, 1));
            Params p = params(st); double ta = p.jump / p.g, dt = ta + R.range(-0.04, 0.12);
            double x0 = hz * U - p.hs - 6 + st.vx * dt, y0 = Hc * U + p.hs + p.jump * dt - p.g * dt * dt / 2;
            std::vector<std::pair<int, double>> ow; for (int id : orbs) ow.push_back({ id, id == ORB_Y ? 3.0 : 1.0 });
            objs.push_back(mk::orb(R.weighted(ow), jround(x0 / 15) * 15, jround(y0 / 15) * 15)); orb = (int)objs.size() - 1;
        } else if (type == "pad") {
            int pid = R.pick(pads);
            objs.push_back(mk::pad(pid, c - 1, Hc * U));
            int k = pid == PAD_P ? R.integer(1, 2) : R.integer(2, 4);
            bool usePit = F.pits && Hc > 0 && R.chance(0.5);
            for (int i = 0; i < k; i++) { if (F.spikes) { if (usePit) objs.push_back(mk::spike(c, 0)); else { floorCol(c, Hc, &objs); objs.push_back(mk::spike(c, Hc * U)); } } else floorCol(c, Hc, &objs); c++; }
            Hn = clampH(Hc + (pid == PAD_P ? R.integer(0, 1) : R.integer(0, 3)));
        }
        int ls = c, Ln = R.integer(D.landMin, D.landMin + 2) + (type == "pad" || type == "orb" ? 1 : 0);
        for (int i = 0; i < Ln; i++) floorCol(c++, Hn, &objs);
        P.type = type; P.hz = hz; P.ls = ls; P.le = c; P.Hn = Hn; P.orb = orb; P.autoP = type == "pad"; P.narrow = -1;
        return true;
    }

    bool makePatternClassic(bool nearEnd, int attempt, Pattern& P) {
        // Main-level (Dry Out style) vocabulary: ground-level play, thin pillars, spike-blocks, floating platforms, rests.
        auto& F = cfg.features; int Hc = H; bool FL = flip;
        int maxH = nearEnd ? std::min(2, cfg.maxHeight) : std::max(0, std::min(6, cfg.maxHeight)); if (FL) maxH = std::min(maxH, (int)(Yc / U) - 3);
        std::vector<int> orbs, pads;
        if (F.orbYellow) orbs.push_back(ORB_Y); if (F.orbPink) orbs.push_back(ORB_P); if (F.orbRed) orbs.push_back(ORB_R);
        if (!FL) { if (F.padYellow) pads.push_back(PAD_Y); if (F.padPink) pads.push_back(PAD_P); }
        bool fl = floating; std::vector<std::pair<std::string, double>> types;
        if (fl) {
            types.push_back({ "drop", 4 });
            if (F.platforms && F.spikes && !nearEnd) types.push_back({ "float", 1.2 });
            if (!orbs.empty() && F.spikes && attempt < 4) types.push_back({ "orb", 1 });
        } else {
            if (F.spikes) types.push_back({ "spikes", Hc > 0 ? 2.0 : 4.0 });
            if (F.spikes && F.towers) types.push_back({ "spikeBlock", 2 });
            if (F.saws) types.push_back({ "saw", 2.4 });
            if (F.platforms && Hc < maxH) types.push_back({ "pillar", FL ? 4.5 : 2.6 });
            if (F.platforms && Hc > 0) types.push_back({ "drop", nearEnd ? 6.0 : (FL ? 3.0 : 2.0) + Hc });
            if (F.platforms && Hc == 0) types.push_back({ "strip", 1.1 });
            if (F.platforms && F.spikes && Hc <= 1 && !nearEnd && !FL) types.push_back({ "float", 1.1 });
            if (F.pits && Hc > 0 && !FL) types.push_back({ "pit", 1 });
            if (!orbs.empty() && F.spikes && attempt < 4) types.push_back({ "orb", FL ? 1.2 : 4.6 });
            if (!pads.empty() && attempt < 4) types.push_back({ "pad", 4.2 });
        }
        if (types.empty()) return false;
        std::string type = attempt >= 6 ? (fl ? "drop" : F.spikes ? "spikes" : types[0].first) : R.weighted(types);
        if (nearEnd && Hc > maxH) type = "drop";
        auto& objs = P.objs; bool easy = attempt >= 3;
        auto clampH = [&](int h) { return std::max(0, std::min(maxH, h)); };
        int c = C;
        int r = fl || lastNarrow ? 0 : Hc > 0 ? R.integer(std::max(1, D.runMin), std::max(2, D.runMax - 1)) : R.integer(D.runMin, D.runMax);
        if (type == "pad") r = std::max(1, r);
        for (int i = 0; i < r; i++) surfCol(c++, Hc, &objs);
        int hz = c, Hn = Hc, orb = -1; bool floatLand = false, autoDrop = false; int Ln = R.integer(D.landMin, D.landMin + 2);
        auto pitCol = [&]() { if (F.spikes) objs.push_back(mk::gspike(c, 0)); c++; };
        auto gCol = [&]() { surfCol(c, Hc, &objs); objs.push_back(R.chance(0.25) ? mk::sspike(c, SURF(Hc), FL) : spikeLvl(c, Hc)); c++; };
        auto spikeCol = [&](bool isSmall) { surfCol(c, Hc, &objs); objs.push_back(isSmall ? mk::sspike(c, SURF(Hc), FL) : spikeLvl(c, Hc)); c++; };
        if (type == "spikes") {
            int k = easy ? 1 : R.integer(1, D.maxSpikes);
            int smallAt = R.chance(0.3) ? R.integer(0, k - 1) : -1;
            for (int i = 0; i < k; i++) spikeCol(i == smallAt);
        } else if (type == "saw") {
            // saw half-buried in the floor, like the main levels' pit saws
            auto const& set = R.pick(SAW_SETS);
            int id = D.d >= 5 && R.chance(0.35) ? set[0] : set[1]; double rr = sawR(id); int w = rr > 25 ? 3 : 2;
            for (int i = 0; i < w; i++) surfCol(c + i, Hc, &objs);
            objs.push_back(mk::saw(id, (c + w / 2.0) * U, SURF(Hc) + (FL ? 4 : -4)));
            c += w;
        } else if (type == "spikeBlock") {
            int k = easy || st.vx < 380 ? 1 : R.integer(1, 2); // a double spike-block is (nearly) impossible at 1x
            for (int i = 0; i < k; i++) { surfCol(c, Hc, &objs); objs.push_back(blockLvl(c, Hc + 1)); objs.push_back(spikeLvl(c, Hc + 1)); c++; }
        } else if (type == "pillar") {
            if (!easy && F.spikes && R.chance(0.3)) spikeCol(false);
            Hn = clampH(Hc + (easy ? 1 : R.integer(1, 2))); Ln = R.integer(1, 2);
        } else if (type == "drop") {
            Hn = R.chance(0.7) ? 0 : clampH(Hc - 1); if (Hn >= Hc) Hn = std::max(0, Hc - 1);
            int k = F.spikes && !easy ? R.integer(0, 2) : 0; autoDrop = k == 0;
            for (int i = 0; i < k; i++) { surfCol(c, Hn, &objs); objs.push_back(spikeLvl(c, Hn)); c++; }
        } else if (type == "strip") {
            if (F.spikes && !easy && R.chance(0.4)) spikeCol(false);
            Hn = 1; Ln = R.integer(4, 9);
        } else if (type == "float") {
            int k = R.integer(2, 4);
            for (int i = 0; i < k; i++) { if (fl || Hc == 0) pitCol(); else spikeCol(false); }
            Hn = fl ? std::max(2, std::min(maxH + 1, Hc + R.integer(-1, 1))) : Hc + 2; Ln = R.integer(D.d >= 6 ? 1 : 2, 3); floatLand = true;
        } else if (type == "pit") {
            int k = easy ? 1 : R.integer(1, D.maxSpikes);
            for (int i = 0; i < k; i++) pitCol();
            Hn = clampH(Hc + R.integer(-1, 1)); if (Hn == 0 && !F.spikes) Hn = Hc;
        } else if (type == "orb") {
            Params pj = params(st); int reach = (int)std::ceil(st.vx * (2 * pj.jump / pj.g) / U);
            int k = reach + R.integer(0, 2);
            for (int i = 0; i < k; i++) { if (!FL && (fl || (F.pits && Hc > 0))) pitCol(); else gCol(); }
            if (F.platforms && !FL && R.chance(0.35)) { Hn = std::max(2, Hc + R.integer(1, 2)); floatLand = true; Ln = R.integer(2, 3); }
            else Hn = fl ? 0 : clampH(Hc + R.integer(-1, 1));
            Params p = params(st); double ta = p.jump / p.g, dt = ta + R.range(-0.04, 0.12);
            double rise = p.jump * dt - p.g * dt * dt / 2, x0 = hz * U - p.hs - 6 + st.vx * dt, y0 = FL ? SURF(Hc) - p.hs - rise : Hc * U + p.hs + rise;
            std::vector<std::pair<int, double>> ow; for (int id : orbs) ow.push_back({ id, id == ORB_Y ? 3.0 : 1.0 });
            objs.push_back(mk::orb(R.weighted(ow), jround(x0 / 15) * 15, jround(y0 / 15) * 15)); orb = (int)objs.size() - 1; Ln += 1;
        } else if (type == "pad") {
            int pid = R.pick(pads);
            objs.push_back(mk::pad(pid, c - 1, Hc * U));
            int k = pid == PAD_P ? R.integer(1, 2) : R.integer(1, 3);
            for (int i = 0; i < k; i++) { if (F.spikes) spikeCol(false); else surfCol(c++, Hc, &objs); }
            if (F.platforms && R.chance(0.6)) { Hn = clampH(Hc + (pid == PAD_P ? 1 : R.integer(2, 3))); Ln = R.integer(1, 2); } else Hn = Hc;
            Ln += 1;
        }
        int ls = c;
        for (int i = 0; i < Ln; i++) { if (floatLand) objs.push_back(blockLvl(c, Hn)); else surfCol(c, Hn, &objs); c++; }
        bool narrow = floatLand || type == "pillar" || (type == "pad" && Hn > Hc);
        P.type = type; P.hz = hz; P.ls = ls; P.le = c; P.Hn = Hn; P.orb = orb; P.autoP = type == "pad" || autoDrop; P.floatLand = floatLand; P.narrow = narrow ? 1 : 0;
        return true;
    }

    // A jump taken from the main levels: placed on the current floor, real hitboxes, verified by searchJump like any pattern.
    bool makePatternUnit(bool nearEnd, int attempt, Pattern& P) {
        if (flip || floating || st.mode != CUBE) return false;
        auto const& lib = units();
        int maxH = nearEnd ? std::min(2, cfg.maxHeight) : std::max(0, std::min(6, cfg.maxHeight));
        auto& F = cfg.features;
        std::vector<std::pair<int, double>> pool;
        for (int i = 0; i < (int)lib.size(); i++) {
            auto const& u = lib[i];
            if (u.mini != (st.mini ? 1 : 0) || u.speed != st.speed) continue;
            int Hn = H + u.dL;
            if (Hn < 0 || Hn > maxH) continue;
            if (u.band > D.d + 1) continue;
            if (u.hasOrb && !(F.orbYellow || F.orbPink)) continue;
            if (u.hasPad && !(F.padYellow || F.padPink)) continue;
            if (u.hasHazard && !F.spikes && !F.saws) continue;
            double w = std::exp(-0.7 * std::abs(u.band - D.d)) * (u.hasOrb ? 1.3 : 1);
            pool.push_back({ i, w });
        }
        if (pool.size() < 3) { use["~unit: pool too small"]++; return false; }
        auto const& u = lib[R.weighted(pool)];
        // flat ground before the jump, as measured in the main levels (median about half a column at every difficulty)
        int r = lastNarrow ? 0 : R.weighted<int>({ { 0, 0.45 }, { 1, 0.3 }, { 2, 0.17 }, { 3, 0.08 } });
        int Hc = H, baseCol = C + r;
        double X0 = baseCol * U, S0 = Hc * U;
        auto& objs = P.objs;
        int takeoffCol = baseCol + (int)std::floor((u.x0 + 15) / U);
        for (int c = C; c <= takeoffCol; c++) surfCol(c, Hc, &objs);
        double cropX = u.landX + 30;   // everything past the landing belongs to RobTop's next jump
        for (auto const& o : u.objs) {
            if (o.dx > cropX) continue;
            if (o.cat == 'H' && o.rad > 0 && !F.saws) continue;
            if (o.cat == 'H' && o.rad == 0 && !F.spikes) continue;
            if (o.cat == 'O' && ((o.id == ORB_P && !F.orbPink) || (o.id != ORB_P && !F.orbYellow))) continue;
            if (o.cat == 'P' && ((o.id == PAD_P && !F.padPink) || (o.id != PAD_P && !F.padYellow))) continue;
            Obj ob; ob.id = o.id; ob.x = X0 + o.dx; ob.y = o.anc ? o.dy : S0 + o.dy; ob.rot = o.rot; ob.fx = o.fx; ob.fy = o.fy; ob.sc = o.sc;
            ob.cat = o.cat == 'S' ? SOLID : o.cat == 'H' ? HAZARD : o.cat == 'O' ? ORB : PAD;
            ob.r = o.rad; ob.hasHb = true;
            ob.hb = { ob.x + o.hx, ob.x + o.hx + o.hw, ob.y + o.hy, ob.y + o.hy + o.hh };
            if (ob.hb.y0 < -1) continue;   // under a platform that now sits lower: unreachable, leave it out
            if (ob.hb.y1 > 290) continue;
            objs.push_back(ob);
            if (ob.cat == ORB && P.orb < 0) P.orb = (int)objs.size() - 1;
        }
        P.type = u.jump ? "unit" : (u.hasPad ? "unit-pad" : "drop");
        P.fromUnit = true;
        P.hz = takeoffCol + 1;
        P.Hn = Hc + u.dL;
        P.ls = (int)std::floor((X0 + u.landX - 15) / U);
        P.le = (int)std::floor((X0 + u.landX + 15) / U) + 1;
        // make sure the landing surface continues up to where the generator takes over
        for (int c = P.ls; c < P.le; c++) {
            bool has = false;
            for (auto const& ob : objs) if (ob.cat == SOLID && std::fabs(ob.hb.y1 - P.Hn * U) < 0.6 && ob.hb.x0 < c * U + 29 && ob.hb.x1 > c * U + 1) has = true;
            if (!has) surfCol(c, P.Hn, &objs);
        }
        P.autoP = !u.jump;
        P.narrow = 0;
        return true;
    }

    void hangSpikes(int c0, int c1) {
        // Dry Out style hanging spikes above the route, kept clear of the bot's arc
        if (!D.classic || !cfg.features.spikes || !cfg.features.ceilSpikes) return;
        std::vector<Obj*> tmp;
        for (int c = c0 + 2; c < c1 - 2; c++) {
            auto it = span.find(c); if (it == span.end() || !R.chance(0.05 * D.density + 0.01)) continue;
            auto r = it->second;
            bool nearFlip = false; for (auto& fc : flipCols) if (c >= fc.first - 1 && c <= fc.second + 3) nearFlip = true;
            if (nearFlip) continue;
            double base = std::ceil((r.second + D.margin + 24 + R.range(10, 45)) / U) * U;
            if (base > 255 || base < 90) continue;
            int n = R.integer(1, 3); bool ok = true;
            for (int k = 0; k < n; k++) {
                auto rk = span.find(c + k); if (rk == span.end() || rk->second.second + D.margin + 24 > base) ok = false;
                for (Obj* o : W.query((c + k) * U + 2, (c + k) * U + 28, tmp)) if (!o->gone && o->hasHb && o->hb.y1 > base - 30 && o->hb.y0 < base + 60) ok = false;
            }
            if (!ok) continue;
            if (cfg.features.saws && R.chance(0.45)) {
                int id = R.pick(SAW_SETS)[R.integer(1, 2)]; double rr = sawR(id), cy = r.second + D.margin + rr + R.range(10, 40);
                if (cy + rr < 290) W.add(mk::saw(id, c * U + 15, jround(cy)));
            } else for (int k = 0; k < n; k++) { Obj* hb = W.add(mk::block(c + k, (int)(base / U) + 1)); hb->hang = true; W.add(mk::spike(c + k, base, true)); }
            c += n + 6;
        }
    }

    struct JumpRes { Seq seq; double win; bool ok = false; };
    JumpRes searchJump(Pattern const& pat, Obj* orbObj) {
        State s0 = st; Params p0 = params(s0); double hzX = pat.hz * U;
        auto landed = [&](State const& s) {
            double hs = params(s).hs;
            bool onSurf = flip ? (s.gs < 0 && std::fabs((s.y + hs) - SURF(pat.Hn)) < 0.6) : (s.gs > 0 && std::fabs((s.y - hs) - pat.Hn * U) < 0.6);
            return s.grounded && onSurf && s.x + hs > pat.ls * U + 1;
        };
        auto finish = [&](State& s, int maxT) -> int {
            for (int n = 0; n < maxT; n++) {
                if (s.dead) return -1;
                if (landed(s)) return s.x - params(s).hs < (pat.narrow == 0 ? pat.le + 7 : pat.le) * U - 1 ? n : -1;
                step(s, 0, W, D.margin, Q);
            }
            return -1;
        };
        JumpRes res;
        if (pat.autoP) {
            State s = s0; int n = 0;
            for (; n < TPS * 3; n++) { if (s.dead || s.x > hzX + 60) break; if (!s.grounded && (s.vy > 0 || pat.type == "drop")) break; step(s, 0, W, D.margin, Q); }
            if (s.dead) return res;
            int f = finish(s, TPS * 3); if (f < 0) return res;
            res.seq.assign(n + f, 0); res.win = INFINITY; res.ok = true; return res;
        }
        struct Cand { int i; State s; };
        std::vector<Cand> cands; State s = s0; double reach = s0.vx * 0.5 + 40;
        for (int i = 0; i < TPS * 4; i++) {
            if (s.dead || s.x - p0.hs > hzX + 2) break;
            if (s.grounded && s.x > hzX - reach) cands.push_back({ i, s });
            step(s, 0, W, D.margin, Q);
        }
        if (cands.empty()) return res;
        std::vector<Seq> okSeq(cands.size()); std::vector<bool> ok(cands.size(), false);
        for (size_t k = 0; k < cands.size(); k++) {
            auto& c = cands[k];
            if (!orbObj) {
                // the robot's height comes from holding (up to 0.275 s); try a few hold lengths, longest first
                static const std::vector<int> CUBE_HOLD = { 1 }, ROBOT_HOLD = { 66, 50, 34, 18, 1 };
                for (int hd : st.mode == ROBOT ? ROBOT_HOLD : CUBE_HOLD) {
                    State s1 = c.s; bool dead = false;
                    for (int t = 0; t < hd && !dead; t++) { step(s1, 1, W, D.margin, Q); dead = s1.dead; }
                    if (dead) continue;
                    State sf = s1; int f = finish(sf, TPS * 3);
                    if (f >= 0) { Seq q(c.i, 0); q.insert(q.end(), hd, 1); q.insert(q.end(), f, 0); okSeq[k] = q; ok[k] = true; break; }
                }
                continue;
            }
            State s1 = c.s; step(s1, 1, W, D.margin, Q);
            { State sf = s1; if (finish(sf, TPS * 3) >= 0) continue; } // orb would be pointless from this jump
            struct Sub { bool good; int n, f; };
            std::vector<Sub> sub;
            for (int n = 0; n < TPS * 2; n++) {
                if (s1.dead || landed(s1)) break;
                if (ov(s1, params(s1).hs, orbObj->hb, 0)) {
                    State s2 = s1; step(s2, 1, W, D.margin, Q);
                    int f = finish(s2, TPS * 3); sub.push_back({ f >= 0, n, f });
                } else if (!sub.empty()) break;
                step(s1, 0, W, D.margin, Q);
            }
            std::vector<Sub> run, bestRun;
            for (auto& x : sub) { if (x.good) { run.push_back(x); if (run.size() > bestRun.size()) bestRun = run; } else run.clear(); }
            if ((double)bestRun.size() >= std::max(2.0, D.minWin / 3.0)) {
                auto best = bestRun[bestRun.size() / 2];
                Seq q(c.i, 0); q.push_back(1); q.insert(q.end(), best.n, 0); q.push_back(1); q.insert(q.end(), best.f, 0);
                okSeq[k] = q; ok[k] = true;
            }
        }
        std::vector<std::vector<int>> runs; std::vector<int> cur;
        for (int k = 0; k < (int)cands.size(); k++) {
            if (ok[k] && (cur.empty() || cands[k].i == cands[cur.back()].i + 1)) cur.push_back(k);
            else { if (!cur.empty()) runs.push_back(cur); cur.clear(); if (ok[k]) cur.push_back(k); }
        }
        if (!cur.empty()) runs.push_back(cur);
        // on a thin pillar / floating platform the window is bounded by its width, like real pillar hopping
        int needWin = lastNarrow || floating ? std::min(D.minWin, std::max(10, (int)std::floor(cands.size() * 0.45))) : D.minWin;
        runs.erase(std::remove_if(runs.begin(), runs.end(), [&](auto& r) { return (int)r.size() < needWin; }), runs.end());
        if (runs.empty()) return res;
        int pickK = -1; double win = 0;
        if (cfg.sync) {
            double bd = 1e9;
            for (auto& r : runs) for (int k : r) { double d = beatDist(tick + cands[k].i); if (d < bd) { bd = d; pickK = k; win = r.size(); } }
            if (bd > 2.5) return res;
        } else {
            auto* r = &runs[0]; for (auto& x : runs) if (x.size() > r->size()) r = &x;
            pickK = (*r)[r->size() / 2]; win = r->size();
        }
        res.seq = okSeq[pickK]; res.win = win; res.ok = true; return res;
    }
    void runCols(int n) {
        for (int c = C; c < C + n; c++) surfCol(c, H);
        C += n;
        double target = (C - 1) * U - 20; State s = st; Seq seq;
        while (s.x < target && (int)seq.size() < TPS * 4) { step(s, 0, W, D.margin, Q); seq.push_back(0); if (s.dead) break; }
        commit(seq);
    }
    bool enterFlip() {
        // yellow gravity portal: fall up onto a ceiling platform (Dry Out style upside-down cube)
        int saveC = C, pc = C + 1;
        Yc = U * R.integer(5, 7); flip = true;
        std::vector<Obj*> added;
        Eff e; e.gs = -1; added.push_back(W.add(mk::portal(GRAV_F, pc * U + 15, 45, e)));
        for (int c = pc - 1; c < pc + 12; c++) { Obj* b = W.add(blockLvl(c, 0)); b->col = c; added.push_back(b); }
        State s = st; Seq seq;
        for (int i = 0; i < TPS * 3; i++) { step(s, 0, W, D.margin, Q); seq.push_back(0); if (s.dead || (s.grounded && s.gs < 0)) break; }
        if (s.dead || !(s.grounded && s.gs < 0) || !commit(seq)) { for (Obj* o : added) W.remove(o); flip = false; C = saveC; return false; }
        int need = (int)std::ceil((st.x + 15) / U) + 1;
        for (Obj* b : added) if (b->col != INT_MIN && b->col >= need) W.remove(b);
        C = need; H = 0; flipStart = pc; flipEnd = tick + R.range(3, 6) * TPS; lastNarrow = false; floating = false;
        return true;
    }
    void exitFlip() {
        // blue gravity portal back to the ground; spikes on the ground under the upside-down part
        int pc = C + 1;
        for (int c = C; c < pc + 2; c++) surfCol(c, H);
        Eff e; e.gs = 1; W.add(mk::portal(GRAV_N, pc * U + 15, SURF(H) - 45, e));
        State s = st; Seq seq;
        for (int i = 0; i < TPS * 3; i++) { step(s, 0, W, D.margin, Q); seq.push_back(0); if (s.dead || (s.grounded && s.gs > 0)) break; }
        commit(seq);
        if (cfg.features.spikes) for (int c = flipStart + 3; c < pc - 1; c++) { auto it = span.find(c); if (it != span.end() && it->second.first - (24 + D.margin + 30) > 0) W.add(mk::spike(c, 0)); }
        flipCols.push_back({ flipStart - 1, pc + 2 });
        flip = false; H = 0; C = std::max(pc + 2, (int)std::ceil((st.x + 15) / U) + 1); lastNarrow = false; floating = false;
    }
    void groundSection(double endTick) {
        if (!st.grounded) {
            H = 0; State s = st; Seq seq;
            while (!s.grounded && (int)seq.size() < TPS * 3) { step(s, 0, W, D.margin, Q); seq.push_back(0); if (s.dead) break; }
            commit(seq); C = std::max(C, (int)std::ceil((st.x + 20) / U));
        }
        int guard = 0, c0sec = C; floating = false;
        while (tick < endTick && guard++ < 400) {
            bool nearEnd = endTick - tick < 1.8 * TPS;
            if (flip && !floating && (tick > flipEnd || endTick - tick < 3 * TPS)) exitFlip();
            else if (D.classic && cfg.features.gravity && !flip && !floating && H == 0 && endTick - tick > 6 * TPS && R.chance(cubeFlipChance())) enterFlip();
            bool done = false;
            for (int attempt = 0; attempt < 8 && !done; attempt++) {
                Pattern pat;
                bool okp = false;
                if (D.classic && cfg.mainLevelUnits && attempt < 5 && R.chance(0.85)) okp = makePatternUnit(nearEnd, attempt, pat);
                if (!okp) { pat = Pattern(); okp = D.classic ? makePatternClassic(nearEnd, attempt, pat) : makePattern(nearEnd, attempt, pat); }
                if (!okp) break;
                std::vector<Obj*> added; Obj* orbObj = nullptr;
                for (size_t k = 0; k < pat.objs.size(); k++) { Obj* o = W.add(pat.objs[k]); added.push_back(o); if ((int)k == pat.orb) orbObj = o; }
                std::vector<Obj*> temp;
                for (int c = pat.le; c < pat.le + 10; c++) { std::vector<Obj> tb; surfCol(c, pat.Hn, &tb); for (auto& b : tb) { Obj* o = W.add(b); o->col = c; temp.push_back(o); } }
                // main-level jumps are known to be fair, and the physics and hitboxes are now measured, so they need less padding
                double savedMargin = D.margin;
                bool isUnit = pat.fromUnit;
                if (isUnit) D.margin = std::max(2.0, D.margin * 0.5);
                JumpRes res = searchJump(pat, orbObj);
                if (pat.fromUnit) use[res.ok ? "~unit: jump found" : "~unit: no jump"]++;
                if (pat.narrow != 0) for (Obj* o : temp) W.remove(o);
                bool committed = res.ok && commit(res.seq);
                D.margin = savedMargin;
                if (committed) {
                    C = pat.le; H = pat.Hn; floating = pat.floatLand; lastNarrow = pat.narrow == 1;
                    // open landing: keep the stand-in floor the bot actually used, drop the rest
                    if (pat.narrow == 0) { int need = (int)std::ceil((st.x + params(st).hs) / U) + 1; for (Obj* o : temp) if (o->col >= need) W.remove(o); C = std::max(C, need); }
                    if (std::isfinite(res.win)) windows.push_back((int)res.win);
                    use[pat.fromUnit ? "unit:" + pat.type : pat.type]++;
                    done = true;
                } else { for (Obj* o : added) W.remove(o); for (Obj* o : temp) W.remove(o); }
            }
            if (!done) {
#ifdef GDGEN_DEBUG
                std::fprintf(stderr, "  run: x=%.0f y=%.1f gs=%d grounded=%d H=%d C=%d flip=%d floating=%d lastNarrow=%d\n", st.x, st.y, st.gs, st.grounded, H, C, flip, floating, lastNarrow);
#endif
                runCols(2); floating = false; lastNarrow = false; use["(run)"]++; }
        }
        if (flip) exitFlip();
        hangSpikes(c0sec, C);
    }

    // Plan a flight path; if the bot dies nearby the start, clear what killed it and retry, else shorten the section.
    std::pair<Sim, int> planFlight(State const& s0, std::function<Ctl()> const& factory, int endCol) {
        Sim sim;
        for (int attempt = 0; attempt < 6; attempt++) {
            sim = simCtl(s0, factory(), endCol * U, TPS * 120);
            if (!sim.s.dead) return { sim, endCol };
            Obj* o = W.at(sim.s.killer);
            if (o && o->x < s0.x + 240) { W.remove(o); continue; }
        }
        int cut = std::max((int)std::floor(s0.x / U) + 2, (int)std::floor((sim.s.x - 90) / U));
        int keep = std::max(1, (int)sim.seq.size() - (int)jround(90 / std::max(1.0, s0.vx) * TPS));
        if ((int)sim.seq.size() > keep) sim.seq.resize(keep);
        if ((int)sim.path.size() > keep) sim.path.resize(keep);
        return { sim, cut };
    }
    static Span spanOf(std::vector<PathPt> const& path) {
        Span sp;
        for (auto& p : path) for (int c = (int)std::floor((p.x - p.hs) / U), e = (int)std::floor((p.x + p.hs) / U); c <= e; c++) {
            auto it = sp.find(c);
            if (it != sp.end()) { it->second.first = std::min(it->second.first, p.y - p.hs); it->second.second = std::max(it->second.second, p.y + p.hs); }
            else sp[c] = { p.y - p.hs, p.y + p.hs };
        }
        return sp;
    }
    // Lowering a floor or raising a ceiling never touches the route, so smoothing only ever moves walls away from it.
    static void smoothTerrain(std::vector<double>& fA, std::vector<double>& cA) {
        auto at = [](std::vector<double> const& a, int k, double dflt) { return (k < 0 || k >= (int)a.size() || isNil(a[k])) ? dflt : a[k]; };
        for (int pass = 0; pass < 3; pass++) for (int k = 0; k < (int)fA.size(); k++) {
            if (isNil(fA[k])) continue;
            double l = at(fA, k - 1, fA[k]), r = at(fA, k + 1, fA[k]);
            if (fA[k] > l && fA[k] > r) fA[k] = std::max(l, r);
            double lc = at(cA, k - 1, cA[k]), rc = at(cA, k + 1, cA[k]);
            if (cA[k] < lc && cA[k] < rc) cA[k] = std::min(lc, rc);
        }
    }

    // ---- corridor modes (ship / ufo / wave / swing) ----
    void corridorSection(double endTick) {
        State s0 = st; int mode = s0.mode; double bt = bound(mode);
        double endXs = s0.x + s0.vx * (endTick - tick) / TPS; int endCol = (int)std::ceil(endXs / U) + 1;
        double lo = mode == WAVE ? 60 : 75, hi = mode == WAVE ? 240 : 225;
        double endAt = (endTick - tick) * 0.78;
        int minSeg = (int)jround(D.segMin * TPS * (mode == WAVE ? 1 : 0.6));
        CtlOpts o; o.tgt = std::max(lo, std::min(hi, s0.y + 40)); o.lo = lo - 15; o.hi = hi + 15; o.minSeg = minSeg; o.minTap = (int)jround(TPS * (0.13 + 0.12 * (1 - D.t)));
        o.retarget = [this, endAt, mode, lo, hi](CtlMem& m, int i, State& s) {
            if (i > endAt) { m.tgt = 90; return; }
            if (mode == WAVE) {
                if (std::fabs(s.y - m.tgt) < 6 || i >= m.next) {
                    bool goingUp = m.tgt > s.y;
                    m.tgt = goingUp ? R.range(lo, std::max(lo, s.y - 30)) : R.range(std::min(hi, s.y + 30), hi);
                    m.next = i + (int)jround(R.range(D.segMin, D.segMax) * TPS * 1.6);
                }
                return;
            }
            if (i >= m.next) { m.tgt = R.range(lo, hi); m.next = i + (int)jround(R.range(D.segMin, D.segMax) * TPS * 1.4); }
        };
        Ctl ctl = makeCtl(o);
        auto [sim, ec] = planFlight(s0, [&] { return ctl; }, endCol); endCol = ec;
        Span sp = spanOf(sim.path);
        double gap = D.gap;
        std::map<int, double> ft, cb;
        for (int c = C; c < endCol; c++) {
            auto it = sp.find(c); if (it == sp.end()) continue;
            ft[c] = std::max(0.0, std::floor((it->second.first - gap) / U) * U);
            cb[c] = std::min(bt, std::ceil((it->second.second + gap) / U) * U);
        }
        {
            std::vector<int> cols; for (int c = C; c < endCol; c++) cols.push_back(c);
            std::vector<double> fA, cA;
            for (int c : cols) { fA.push_back(ft.count(c) ? ft[c] : NIL); cA.push_back(cb.count(c) ? cb[c] : NIL); }
            smoothTerrain(fA, cA);
            for (size_t i = 0; i < cols.size(); i++) if (!isNil(fA[i])) { ft[cols[i]] = fA[i]; cb[cols[i]] = cA[i]; }
        }
        bool solid = cfg.solidFill;
        for (int c = C; c < endCol; c++) {
            if (!ft.count(c)) continue;
            int Rf = (int)(ft[c] / U);
            int nb = std::min(ft.count(c - 1) ? (int)(ft[c - 1] / U) : 0, ft.count(c + 1) ? (int)(ft[c + 1] / U) : 0);
            for (int r = solid ? 1 : std::max(1, std::min(Rf, nb + 1)); r <= Rf; r++) W.add(mk::block(c, r));
            if (cb[c] < bt) {
                int Rc = (int)(cb[c] / U) + 1, top = (int)(bt / U);
                int nh = std::max(cb.count(c - 1) && cb[c - 1] < bt ? (int)(cb[c - 1] / U) : Rc - 1, cb.count(c + 1) && cb[c + 1] < bt ? (int)(cb[c + 1] / U) : Rc - 1);
                for (int r = Rc; r <= (solid ? top : std::max(Rc, nh)); r++) W.add(mk::block(c, r));
            }
        }
        if (cfg.features.spikes) for (int c = C + 1; c < endCol - 1; c++) {
            auto it = sp.find(c); if (it == sp.end() || !ft.count(c)) continue;
            auto r = it->second;
            if (r.first - (ft[c] + 23) >= D.margin + 1 && R.chance(D.density)) W.add(mk::spike(c, ft[c]));
            if (cfg.features.ceilSpikes && cb[c] < bt && cb[c] - 23 - r.second >= D.margin + 1 && R.chance(D.density)) W.add(mk::spike(c, cb[c], true));
        }
        commit(sim.seq);
        C = endCol; H = 0;
    }

    // Wave between two parallel 45-degree slope walls (Blast Processing style).
    bool waveSlopeSection(double endTick) {
        double bt = bound(WAVE), hs = params(st).hs;
        double endXs = st.x + st.vx * (endTick - tick) / TPS;
        auto heldFor = [](State const& s, int d) { return d * s.gs > 0 ? 1 : 0; };
        for (int attempt = 0; attempt < 6; attempt++) {
            double O = attempt >= 3 || D.t < 0.35 ? 120 : (R.chance(0.5) ? 90 : 120);
            double yMin = O / 2, yMax = bt - O / 2;
            State s = st; Seq seq;
            auto run = [&](int d, double untilX) { while (s.x < untilX - 0.01 && (int)seq.size() < TPS * 20) { int h = heldFor(s, d); step(s, h, W, D.margin, Q); seq.push_back(h); if (s.dead) return false; } return true; };
            while (s.y > hs + 0.5 && (int)seq.size() < TPS * 4 && !s.dead) { int h = heldFor(s, -1); step(s, h, W, D.margin, Q); seq.push_back(heldFor(s, -1)); }
            if (s.dead) continue;
            double X = std::ceil((s.x + 75) / U) * U, Y = yMin + R.integer(0, 2) * 30; if (Y > yMax) Y = yMin;
            double xr = X - (Y - hs);
            if (xr < s.x + 20) X += U * std::ceil((s.x + 20 - xr) / U);
            double lift = X - (Y - hs);
            if (!run(-1, lift)) continue;
            std::vector<std::pair<double, double>> verts = { { lift, hs }, { X, Y } };
            double x = X, y = Y; int dir = -1;
            while (x < endXs - 2 * U) {
                double room = dir > 0 ? (yMax - y) / U : (y - yMin) / U;
                if (room < 1) { dir = -dir; continue; }
                double L = std::max(1.0, std::min(room, (double)R.integer(D.t > 0.6 ? 1 : 2, D.t > 0.6 ? 4 : 6)));
                x += L * U; y += dir * L * U; verts.push_back({ x, y }); dir = -dir;
            }
            bool ok = true;
            for (size_t i = 1; i < verts.size() && ok; i++) ok = run(verts[i].second > verts[i - 1].second ? 1 : -1, verts[i].first);
            if (!ok) continue;
            std::vector<Obj*> added;
            auto P = [&](double xx) -> double {
                for (size_t i = 1; i < verts.size(); i++) if (xx <= verts[i].first + 1e-6) {
                    auto [ax, ay] = verts[i - 1]; auto [bx, by] = verts[i];
                    return ay + (by - ay) * (xx - ax) / (bx - ax);
                }
                return NIL;
            };
            int c0 = (int)std::ceil(X / U) - 1, c1 = (int)std::floor(x / U);
            int band = cfg.solidFill ? 99 : 2;
            int liftCol = (int)std::ceil(lift / U);
            for (int c = liftCol; c < c1; c++) {
                double pa = P(c * U), pb = P(c * U + U); if (isNil(pa) || isNil(pb)) continue;
                long fa = std::lround(pa - O / 2), fb = std::lround(pb - O / 2), ca = std::lround(pa + O / 2), cbb = std::lround(pb + O / 2);
                if (c >= c0 && fa % 30 == 0 && std::labs(fa - fb) == 30) {
                    int row = (int)(std::min(fa, fb) / 30);
                    if (row >= 0) { added.push_back(W.add(mk::slope(c, row + 1, fb > fa ? SL_FR : SL_FF))); for (int r = row; r >= std::max(1, row + 1 - band); r--) added.push_back(W.add(mk::block(c, r))); }
                }
                if (ca % 30 == 0 && std::labs(ca - cbb) == 30) {
                    int row = (int)(std::min(ca, cbb) / 30);
                    if (row < bt / U) { added.push_back(W.add(mk::slope(c, row + 1, cbb > ca ? SL_CR : SL_CF))); for (int r = row + 2; r <= std::min((int)(bt / U), row + 1 + band); r++) added.push_back(W.add(mk::block(c, r))); }
                }
            }
            if (cfg.features.saws) for (size_t i = 2; i + 1 < verts.size(); i++) {
                if (!R.chance(0.3 * D.density + 0.1)) continue;
                auto [vx, vy] = verts[i]; bool peak = verts[i].second > verts[i - 1].second;
                int id = R.pick(SAW_SETS)[R.integer(1, 2)]; double cy = peak ? vy + O / 2 : vy - O / 2;
                if (cy <= 0 || cy >= bt) continue;
                added.push_back(W.add(mk::saw(id, vx, cy)));
            }
            for (int k = 0; k < 8; k++) {
                State t = st; int bad = -1;
                for (uint8_t h : seq) { step(t, h, W, D.margin, Q); if (t.dead) { bad = t.killer; break; } }
                if (bad < 0) { ok = true; break; }
                Obj* ob = W.at(bad); ok = false;
                if (ob && ob->r > 0) { W.remove(ob); continue; }
                break;
            }
            if (!ok || !commit(seq)) { for (Obj* ob : added) W.remove(ob); continue; }
            C = c1 + 1; H = 0;
            return true;
        }
        corridorSection(endTick);
        return false;
    }

    void openFlightSection(double endTick) {
        // Main-level ship/UFO/swing: open air, separate pillars and floating (spiked) blocks instead of a tunnel.
        State s0 = st; int mode = s0.mode; double bt = bound(mode);
        double endXs = s0.x + s0.vx * (endTick - tick) / TPS; int endCol = (int)std::ceil(endXs / U) + 1;
        double lo = 80, hi = 205, endAt = (endTick - tick) * 0.8;
        auto mkCtl = [&]() {
            CtlOpts o; o.tgt = std::max(lo, std::min(hi, s0.y + 40)); o.minTap = (int)jround(TPS * (0.15 + 0.12 * (1 - D.t)));
            o.retarget = [this, endAt, lo, hi](CtlMem& m, int i, State&) {
                if (i > endAt) { m.tgt = 90; return; }
                if (i >= m.next) { m.tgt = R.range(lo, hi); m.next = i + (int)jround(R.range(D.segMin, D.segMax) * TPS * 2); }
            };
            return makeCtl(o);
        };
        auto gPortCols = std::make_shared<std::set<int>>();
        auto gPorts = std::make_shared<std::vector<Obj*>>();
        auto mkCtlG = [&]() -> Ctl {
            Ctl ctl = mkCtl(); auto nextG = std::make_shared<int>((int)jround(R.range(2.5, 6) * TPS));
            for (Obj* o : *gPorts) W.remove(o); gPorts->clear(); gPortCols->clear();
            return [this, ctl, nextG, gPorts, gPortCols, mode, endAt, bt](State& s, int i) -> int {
                if (cfg.features.gravity && mode != SWING && i >= *nextG && i < endAt - TPS) {
                    double px = jround((s.x + 45) / 15) * 15, py = std::max(60.0, std::min(bt - 60, jround(s.y / 15) * 15));
                    Eff e; e.gs = -s.gs;
                    gPorts->push_back(W.add(mk::portal(s.gs > 0 ? GRAV_F : GRAV_N, px, py, e)));
                    for (int k = -1; k <= 1; k++) gPortCols->insert((int)std::floor(px / U) + k);
                    *nextG = i + (int)jround(R.range(4, 8) * TPS);
                }
                return ctl(s, i);
            };
        };
        auto [sim, ec] = planFlight(s0, mkCtlG, endCol); endCol = ec;
        Span sp = spanOf(sim.path);
        auto uni = [&](int a, int b, std::pair<double, double>& out) {
            bool have = false;
            for (int c = a; c <= b; c++) {
                auto it = sp.find(c); if (it == sp.end()) return false;
                if (!have) { out = it->second; have = true; }
                else { out.first = std::min(out.first, it->second.first); out.second = std::max(out.second, it->second.second); }
            }
            return have;
        };
        double gap = D.gap + 4; bool spk = cfg.features.spikes; double M = D.margin + 1;
        int c = C + 3;
        while (c < endCol - 3) {
            std::pair<double, double> r1, r2, rw;
            if (!uni(c, c, r1) || !uni(c, c + 1, r2) || !uni(c - 1, c + 2, rw) || gPortCols->count(c) || gPortCols->count(c + 1)) { c++; continue; }
            double ftv = std::floor((r2.first - gap) / U) * U, cbv = std::ceil((r2.second + gap) / U) * U;
            std::vector<std::pair<std::string, double>> opts;
            if (ftv >= 30) opts.push_back({ "floor", 3 });
            if (cbv <= bt - 30) opts.push_back({ "ceil", 3 });
            if (ftv >= 30 && cbv <= bt - 30 && D.d >= 4) opts.push_back({ "gate", 1.5 });
            double aB = std::ceil((rw.second + gap + (spk ? 24 : 0)) / U) * U; if (aB + 60 + (spk ? 30 : 0) <= bt) opts.push_back({ "above", 1.6 });
            double bT = std::floor((rw.first - gap - (spk ? 24 : 0)) / U) * U; if (bT - 60 - (spk ? 30 : 0) >= 0) opts.push_back({ "below", 1.6 });
            if (c + 10 < endCol - 3) opts.push_back({ "terrain", 1.4 });
            if (cfg.features.saws) opts.push_back({ "saw", 1.8 });
            if (opts.empty()) { c++; continue; }
            std::string t = R.weighted(opts); bool spiky = spk && R.chance(0.35 + 0.5 * D.t);
            if (t == "terrain") {
                int n = std::min(R.integer(6, 16), endCol - 3 - c); double tg = gap * 1.05;
                std::vector<double> fA, cA;
                for (int k = 0; k < n; k++) {
                    std::pair<double, double> q;
                    if (uni(c + k - 1, c + k + 1, q)) { fA.push_back(std::max(0.0, std::floor((q.first - tg) / U) * U)); cA.push_back(std::min(bt, std::ceil((q.second + tg) / U) * U)); }
                    else { fA.push_back(NIL); cA.push_back(NIL); }
                }
                smoothTerrain(fA, cA);
                for (int k = 0; k < n; k++) {
                    std::pair<double, double> q;
                    if (!uni(c + k - 1, c + k + 1, q) || gPortCols->count(c + k) || isNil(fA[k])) continue;
                    double f = fA[k], cc = cA[k];
                    for (int row = 1; row <= (int)(f / U); row++) W.add(mk::block(c + k, row));
                    for (int row = (int)(cc / U) + 1; row <= (int)(bt / U); row++) W.add(mk::block(c + k, row));
                    auto qq = sp.find(c + k);
                    if (spk && qq != sp.end() && R.chance(0.45 * D.density)) {
                        if (qq->second.first - (f + 23) >= M && f > 0) W.add(mk::spike(c + k, f));
                        else if (cc < bt && cc - 23 - qq->second.second >= M) W.add(mk::spike(c + k, cc, true));
                    }
                }
                c += n + R.integer(D.gapCols[0], D.gapCols[1]);
                continue;
            }
            if (t == "saw") {
                int id = R.pick(SAW_SETS)[R.integer(0, 2)]; double rr = sawR(id), cx = (c + 1) * U;
                double upY = jround(rw.second + gap + rr), dnY = jround(rw.first - gap - rr);
                std::vector<double> cand; if (upY + rr <= bt + rr * 0.5) cand.push_back(upY); if (dnY >= -rr * 0.3) cand.push_back(dnY);
                if (!cand.empty()) W.add(mk::saw(id, cx, R.pick(cand)));
                c += 2 + R.integer(D.gapCols[0], D.gapCols[1]);
                continue;
            }
            int w = (t == "above" || t == "below") ? 2 : R.integer(1, 2);
            if (t == "floor" || t == "gate") for (int k = 0; k < w; k++) {
                for (int row = 1; row <= (int)(ftv / U); row++) W.add(mk::block(c + k, row));
                if (spiky && r2.first - (ftv + 23) >= M) W.add(mk::spike(c + k, ftv));
            }
            if (t == "ceil" || t == "gate") for (int k = 0; k < w; k++) {
                for (int row = (int)(cbv / U) + 1; row <= (int)(bt / U); row++) W.add(mk::block(c + k, row));
                if (spiky && cbv - 23 - r2.second >= M) W.add(mk::spike(c + k, cbv, true));
            }
            if (t == "above" || t == "below") {
                double y0 = t == "above" ? aB : bT - 60;
                for (int k = 0; k < 2; k++) for (int row = (int)(y0 / U) + 1; row <= (int)(y0 / U) + 2; row++) W.add(mk::block(c + k, row));
                if (spiky) {
                    for (int k = 0; k < 2; k++) { W.add(mk::spike(c + k, y0 + 60)); W.add(mk::spike(c + k, y0, true)); }
                    auto clearY = [&](int col) { auto it = sp.find(col); if (it == sp.end()) return true; auto q = it->second; return q.second + M < y0 - 6 || q.first - M > y0 + 66; };
                    if (clearY(c - 1)) for (int k = 0; k < 2; k++) W.add(mk::spikeAt(c * U - 15, y0 + 15 + 30 * k, 270));
                    if (clearY(c + 2)) for (int k = 0; k < 2; k++) W.add(mk::spikeAt((c + 2) * U + 15, y0 + 15 + 30 * k, 90));
                }
            }
            c += w + R.integer(D.gapCols[0], D.gapCols[1]);
        }
        commit(sim.seq);
        C = endCol; H = 0;
    }

    // Ball the way the official levels do it: a spike-lined tunnel and short floating platforms you flip between.
    bool ballTunnelSection(double endTick) {
        double hs = params(st).hs, TOP = bound(BALL);
#ifdef GDGEN_DEBUG
        std::fprintf(stderr, " ballTunnel start x=%.0f y=%.1f gs=%d grounded=%d H=%d C=%d\n", st.x, st.y, st.gs, st.grounded, H, C);
#endif
        double endXs = st.x + st.vx * (endTick - tick) / TPS; int endCol = (int)std::ceil(endXs / U) + 1;
        std::vector<Obj*> added; int snapC = C;
        auto put = [&](Obj const& o) { Obj* r = W.add(o); added.push_back(r); return r; };
        State snapSt = st; size_t snapHl = held.size(); int snapTick = tick, snapCC = C, snapH = H;
        auto rollback = [&]() { for (Obj* o : added) W.remove(o); st = snapSt; held.resize(snapHl); tick = snapTick; C = snapCC; H = snapH; return false; };
        { State t = st; Seq seq; while (!t.grounded && (int)seq.size() < TPS * 3) { step(t, 0, W, D.margin, Q); seq.push_back(0); if (t.dead) break; } if (t.dead || !t.grounded || !commit(seq)) return rollback(); }
        int lead = (int)std::ceil((st.x + hs) / U) + 5;
        bool gRow = R.chance(0.5);
        for (int c = lead; c < endCol + 1; c++) put(gRow ? mk::gspike(c, 0) : mk::spike(c, 0));
        for (int c = std::max(snapC, lead - 4); c < endCol + 1; c++) { put(mk::block(c, (int)(TOP / U) + 1)); if (c >= lead) put(mk::spike(c, TOP, true)); }
        std::vector<Obj*> curCells; int curGs = st.gs; (void)curGs;
        int row0 = INT_MIN;
        std::vector<Obj*> tmp;
        { double fy = st.y - hs; if (fy > 1) { row0 = (int)jround(fy / U); for (Obj* o : W.query(st.x - 40, st.x + 40, tmp)) if (o->cat == SOLID && !o->gone && std::fabs(o->hb.y1 - fy) < 1) curCells.push_back(o); } }
        auto hasCell = [&](int c) { for (Obj* o : curCells) if (!o->gone && (int)std::floor(o->x / U) == c) return true; return false; };
        int flips = 0;
        while (st.x < endXs - 3 * U) {
            bool done = false;
            for (int a = 0; a < 10 && !done; a++) {
                int k = flips == 0 && row0 == INT_MIN ? R.integer(1, 2) : R.integer(1, D.t > 0.6 ? 2 : 4) + (a > 5 ? 1 : 0);
                double clickX = st.x + (k - 0.5) * U;
                int ng = -st.gs;
                double curY = st.y - st.gs * hs;
                std::vector<double> opts;
                if (ng > 0) { for (double y : { 60.0, 90.0, 120.0 }) if (y <= curY - 60) opts.push_back(y); }
                else { for (double y : { 120.0, 150.0, 180.0 }) if (y >= curY + 60) opts.push_back(y); }
                if (opts.empty()) break;
                double yN = R.pick(opts);
                int rowN = ng > 0 ? (int)(yN / U) : (int)(yN / U) + 1;
                int cc = (int)std::floor(clickX / U);
                std::vector<Obj*> ext;
                if (row0 != INT_MIN) for (int c = (int)std::floor((st.x - hs) / U); c <= cc; c++) if (!hasCell(c)) { Obj* o = put(mk::block(c, row0)); curCells.push_back(o); ext.push_back(o); }
                std::vector<Obj*> temp; for (int c = cc + 1; c < cc + 30; c++) temp.push_back(W.add(mk::block(c, rowN)));
                State t = st; Seq seq; bool pressed = false; double landX = NIL;
                for (int i = 0; i < TPS * 5; i++) {
                    int h = 0;
                    if (!pressed && t.x >= clickX && onBeat(tick + i)) { h = 1; pressed = true; }
                    else if (!pressed && t.x >= clickX + U * 0.6) { h = 1; pressed = true; }
                    step(t, h, W, D.margin, Q); seq.push_back(h);
                    if (t.dead) break;
                    if (pressed && t.grounded && t.gs == ng) { landX = t.x; break; }
                }
                for (Obj* o : temp) W.remove(o);
                if (isNil(landX)) { for (Obj* o : ext) W.remove(o); continue; }
                int lc = (int)std::floor((landX - hs + 3) / U);
                int len = R.integer(2, 4);
                std::vector<Obj*> cells; for (int c = lc; c < lc + len; c++) cells.push_back(put(mk::block(c, rowN)));
                for (Obj* o : curCells) if (!o->gone && (int)std::floor(o->x / U) > cc + 1) W.remove(o);
                if (!commit(seq)) { for (Obj* o : cells) W.remove(o); for (Obj* o : ext) W.remove(o); continue; }
                curCells = cells; row0 = rowN; flips++; done = true;
                if (cfg.features.towers && R.chance(0.35 * D.density + 0.1)) {
                    int pc = (cc + lc) / 2; auto spIt = span.find(pc);
                    if (spIt != span.end() && pc > cc + 1 && pc < lc - 1) {
                        bool fromTop = R.chance(0.5); int hgt = R.integer(1, 2);
                        bool okT = fromTop ? TOP - hgt * U - 22 > spIt->second.second + D.margin + 2 : hgt * U + 22 < spIt->second.first - D.margin - 2;
                        if (okT) {
                            for (Obj* o : W.query(pc * U + 2, pc * U + 28, tmp)) if (o->cat == HAZARD && !o->gone && (int)std::floor(o->x / U) == pc && ((fromTop && o->y > 200) || (!fromTop && o->y < 40))) W.remove(o);
                            for (int r = 1; r <= hgt; r++) put(mk::block(pc, fromTop ? (int)(TOP / U) + 1 - r : r));
                            put(fromTop ? mk::spike(pc, TOP - hgt * U, true) : mk::spike(pc, hgt * U));
                        }
                    }
                }
            }
            if (!done) break;
        }
        if (st.gs < 0) return rollback();
        int finishRow = row0 == INT_MIN ? 0 : row0;
        for (int c = (int)std::floor((st.x - hs) / U); c < endCol + 1; c++) if (finishRow > 0 && !hasCell(c)) curCells.push_back(put(mk::block(c, finishRow)));
        { State t = st; Seq seq; while (t.x < endCol * U && (int)seq.size() < TPS * 6) { step(t, 0, W, D.margin, Q); seq.push_back(0); if (t.dead) break; } if (t.dead || !commit(seq)) return rollback(); }
        if (flips < 2) return rollback();
        C = endCol + 1; H = finishRow;
        return true;
    }

    void surfaceSectionClassic(double endTick) {
        State s0 = st;
        double endXs = s0.x + s0.vx * (endTick - tick) / TPS; int endCol = (int)std::ceil(endXs / U) + 1;
        std::vector<int> ballOrbs; if (cfg.features.orbYellow) ballOrbs.push_back(ORB_Y); if (cfg.features.orbPink) ballOrbs.push_back(ORB_P);
        double F = s0.grounded && s0.gs > 0 ? std::min(2, H) * U : 0;
        double T = std::min(240.0, F + D.ballGap * U); if (T - F < 4 * U) F = std::max(0.0, T - 4 * U);
#ifdef GDGEN_DEBUG
        std::fprintf(stderr, " surfaceClassic start x=%.0f y=%.1f gs=%d grounded=%d H=%d F=%.0f T=%.0f C=%d\n", st.x, st.y, st.gs, st.grounded, H, F, T, C);
#endif
        std::map<int, double> fTop, cBot; std::set<int> busy; int c0 = C;
        int c = C, chunkNo = 0;
        auto colGeom = [&](int cc, double f, double t, std::vector<Obj>& objs, bool noFloor) {
            if (!noFloor) for (int r = 1; r <= (int)(f / U); r++) objs.push_back(mk::block(cc, r));
            objs.push_back(mk::block(cc, (int)(t / U) + 1));
        };
        struct SolveRes { Seq seq; int flips; std::set<int> usedOrbs; };
        auto solve = [&](int cEnd, bool needFloorEnd, std::vector<Obj*> const& orbs, SolveRes& out) {
            for (int a = 0; a < 48; a++) {
                double dMin = std::max(D.dwellMin, R.range(0.1, 0.35)) * TPS, pFlip = 1 / (R.range(0.12, 0.55) * TPS), pOrb = R.range(0.3, 0.9); // main levels: a flip every ~0.4 s
                int last = -1000000000, hd = 0, flips = 0; std::set<int> usedOrbs;
                State s = st; Seq seq;
                for (int i = 0; i < TPS * 8; i++) {
                    int h = 0;
                    if (hd) hd = 0;
                    else {
                        int abs = tick + i; bool overOrb = false;
                        for (Obj* o : orbs) if (ov(s, params(s).hs, o->hb, 0)) overOrb = true;
                        if (!s.grounded && overOrb && R.chance(pOrb)) { h = 1; hd = 1; }
                        else if (s.grounded && i - last >= dMin && onBeat(abs)) {
                            bool wantFloor = needFloorEnd && s.x > (cEnd - 4) * U;
                            if (wantFloor ? s.gs < 0 : R.chance(pFlip)) { h = 1; hd = 1; last = i; flips++; }
                        }
                    }
                    step(s, h, W, D.margin, Q); seq.push_back(h); for (int k = 0; k < s.nUsed; k++) usedOrbs.insert(s.used[k]);
                    if (s.dead) break;
                    if (s.x >= cEnd * U - 10) break;
                }
                if (s.dead || s.x < cEnd * U - 10) continue;
                if (needFloorEnd && !(s.gs > 0)) continue;
                out = { seq, flips, usedOrbs }; return true;
            }
            return false;
        };
        while (c < endCol - 2) {
            int left = endCol - c, L = left < 14 ? left : R.integer(6, 11);
            bool last = c + L >= endCol - 2;
            bool done = false;
            for (int attempt = 0; attempt < 7 && !done; attempt++) {
                bool easy = attempt >= 4 || chunkNo == 0;
                double nF = F; int gb = D.ballGap;
                if (!easy && R.chance(0.45)) nF = U * std::max(0, std::min(2, (int)(F / U) + (R.chance(0.5) ? -1 : 1)));
                if (!easy && R.chance(0.3)) gb += R.chance(0.5) ? -1 : 1;
                gb = std::max(4, std::min(7, gb));
                double nT = std::min(240.0, nF + gb * U); if (nT - nF < 4 * U) nF = nT - 4 * U;
                std::vector<Obj> objs; std::vector<int> orbIdx; std::vector<int> feat;
                const int lead = 2;
                std::vector<std::string> feats;
                if (!easy) feats.push_back(R.weighted<std::string>({ { "pit", 2 }, { "ceilRow", 1.6 }, { "block", 2 }, { "saw", cfg.features.saws ? 1.4 : 0 }, { "orb", ballOrbs.empty() ? 0 : 1.6 }, { "none", 0.8 } }));
                if (!easy && R.chance(0.35)) feats.push_back(R.weighted<std::string>({ { "ceilRow", 1 }, { "block", 1 }, { "orb", ballOrbs.empty() ? 0 : 1.0 } }));
                int fs = c + lead + 1, fe = c + L - 1;
                std::set<int> pitCols;
                for (auto& f : feats) {
                    if (fe - fs < 2) break;
                    int at = R.integer(fs, std::max(fs, fe - 3)), w = R.integer(2, 3);
                    if (f == "pit" && cfg.features.spikes) { for (int k = 0; k < w && at + k < fe; k++) { pitCols.insert(at + k); objs.push_back(nF > 0 ? mk::gspike(at + k, 0) : mk::spike(at + k, 0)); feat.push_back(at + k); } }
                    else if (f == "ceilRow" && cfg.features.spikes) { for (int k = 0; k < w && at + k < fe; k++) { objs.push_back(mk::spike(at + k, nT, true)); feat.push_back(at + k); } }
                    else if (f == "block") {
                        bool top = R.chance(0.5); int hgt = R.integer(1, 2); int nk = R.integer(1, 2);
                        for (int k = 0; k < nk; k++) for (int r = 1; r <= hgt; r++) { objs.push_back(mk::block(at + k, top ? (int)(nT / U) + 1 - r : (int)(nF / U) + r)); feat.push_back(at + k); }
                    } else if (f == "saw") {
                        int id = R.pick(SAW_SETS)[1]; bool top = R.chance(0.5);
                        objs.push_back(mk::saw(id, (at + 1) * U, top ? nT + 2 : nF - 2)); feat.push_back(at); feat.push_back(at + 1);
                    } else if (f == "orb") {
                        objs.push_back(mk::orb(R.pick(ballOrbs), at * U + 15, jround((nF + nT) / 2 / 15) * 15)); orbIdx.push_back((int)objs.size() - 1);
                    }
                }
                for (int k = 0; k < L; k++) {
                    int cc = c + k; double ff = k < lead ? F : nF, tt = k < lead ? T : nT;
                    colGeom(cc, ff, tt, objs, pitCols.count(cc) && ff > 0);
                }
                std::vector<Obj*> added, orbs;
                for (size_t k = 0; k < objs.size(); k++) { Obj* o = W.add(objs[k]); added.push_back(o); if (std::find(orbIdx.begin(), orbIdx.end(), (int)k) != orbIdx.end()) orbs.push_back(o); }
                SolveRes res;
                if (solve(c + L, last, orbs, res) && commit(res.seq)) {
                    done = true;
                    for (Obj* o : orbs) if (!res.usedOrbs.count(o->i)) W.remove(o);
                    for (int k = 0; k < L; k++) { double ff = k < lead ? F : nF, tt = k < lead ? T : nT; fTop[c + k] = pitCols.count(c + k) ? -1 : ff; cBot[c + k] = tt; }
                    for (int x : feat) busy.insert(x);
                    F = nF; T = nT;
                } else for (Obj* o : added) W.remove(o);
            }
            if (!done) {
                std::vector<Obj> objs; for (int k = 0; k < L; k++) colGeom(c + k, F, T, objs, false);
                for (auto& o : objs) W.add(o);
                SolveRes res;
                if (solve(c + L, last, {}, res)) commit(res.seq);
                else { State s = st; Seq seq; while (s.x < (c + L) * U - 10 && (int)seq.size() < TPS * 6) { step(s, 0, W, D.margin, Q); seq.push_back(0); if (s.dead) break; } commit(seq); }
                for (int k = 0; k < L; k++) { fTop[c + k] = F; cBot[c + k] = T; }
            }
            c += L; chunkNo++;
        }
        if (cfg.features.spikes) for (int cc = c0 + 2; cc < endCol - 1; cc++) {
            auto it = span.find(cc); if (it == span.end() || busy.count(cc) || !fTop.count(cc)) continue;
            auto r = it->second;
            if (fTop[cc] >= 0 && r.first - (fTop[cc] + 21) >= D.margin + 1 && R.chance(D.density * 0.75)) W.add(R.chance(0.2) ? mk::sspike(cc, fTop[cc]) : mk::spike(cc, fTop[cc]));
            if (cfg.features.ceilSpikes && cBot[cc] - 21 - r.second >= D.margin + 1 && R.chance(D.density * 0.75)) W.add(mk::spike(cc, cBot[cc], true));
        }
        C = endCol; H = (int)(F / U);
    }

    void surfaceSection(double endTick) {
        State s0 = st;
        double F = s0.grounded && s0.gs > 0 ? std::min(2, H) * U : 0;
        double T = F + D.ballGap * U; if (T > 240) { T = 240; F = std::max(0.0, std::min(F, T - 4 * U)); }
        double endXs = s0.x + s0.vx * (endTick - tick) / TPS; int endCol = (int)std::ceil(endXs / U) + 1;
        for (int c = C; c < endCol; c++) { floorCol(c, (int)(F / U)); W.add(mk::block(c, (int)(T / U) + 1)); }
        double endAt = (endTick - tick) * 0.8;
        auto mem = std::make_shared<std::array<int, 4>>(std::array<int, 4>{ -9999, 0, -9999, -1 }); // last, held, lastOrb, orbPress
        std::vector<int> ballOrbs; if (cfg.features.orbYellow) ballOrbs.push_back(ORB_Y); if (cfg.features.orbPink) ballOrbs.push_back(ORB_P);
        Ctl ctl = [this, mem, ballOrbs, endAt, F, T](State& s, int i) -> int {
            auto& [last, hd, lastOrb, orbPress] = *mem;
            if (hd) { hd = 0; return 0; }
            if (orbPress == i) { hd = 1; return 1; }
            if (!s.grounded) {
                if (D.classic && s.mode == BALL && !ballOrbs.empty() && i < endAt && i - lastOrb > 0.35 * TPS && s.y - F > 50 && T - s.y > 50 && R.chance(1 / (0.12 * TPS))) {
                    W.add(mk::orb(R.pick(ballOrbs), jround((s.x + 10) * 2) / 2, jround(s.y * 2) / 2)); lastOrb = i; orbPress = i + 2;
                }
                return 0;
            }
            int abs = tick + i;
            if (i > endAt) { if (s.gs < 0 && i - last > 20) { hd = 1; last = i; return 1; } return 0; }
            if (i - last < D.dwellMin * TPS || !onBeat(abs)) return 0;
            double pr = cfg.sync ? 0.5 : 1 / (D.dwellMean * TPS);
            if (R.chance(pr) || i - last > D.dwellMean * 3 * TPS) { hd = 1; last = i; return 1; }
            return 0;
        };
        auto [sim, ec] = planFlight(s0, [&] { return ctl; }, endCol); endCol = ec;
        Span sp = spanOf(sim.path);
        if (cfg.features.spikes) for (int c = C + 2; c < endCol - 1; c++) {
            auto it = sp.find(c); if (it == sp.end()) continue;
            auto r = it->second;
            if (r.first - (F + 23) >= D.margin + 1 && R.chance(D.density)) W.add(mk::spike(c, F));
            if (cfg.features.ceilSpikes && T - 23 - r.second >= D.margin + 1 && R.chance(D.density)) W.add(mk::spike(c, T, true));
        }
        commit(sim.seq);
        C = endCol; H = (int)(F / U);
    }

    // ---- transitions ----
    void neutralTo(double untilX) {
        CtlOpts o; o.tgt = std::max(45.0, std::min(105.0, st.y)); o.neutral = true; o.lo = 30; o.hi = 150; o.minSeg = 12; o.minTap = 30;
        Ctl ctl = makeCtl(o);
        Sim sim = simCtl(st, ctl, untilX, TPS * 6);
        commit(sim.seq);
    }
    double transition(Spec const& next) {
        State cur = st; struct PT { int id; Eff eff; }; std::vector<PT> list;
        bool groundNext = groundMode(next.mode);
        if (next.speed != cur.speed) { Eff e; e.speed = next.speed; list.push_back({ SPEED_PORTAL[next.speed], e }); }
        int gsNow = cur.gs;
        // mode portal first: a swing / UFO could flip itself again between a gravity portal and the mode portal
        if (next.mode != cur.mode) { Eff e; e.mode = next.mode; list.push_back({ MODE_PORTAL[next.mode], e }); }
        if (groundNext && gsNow < 0) { Eff e; e.gs = 1; list.push_back({ GRAV_N, e }); gsNow = 1; }
        int wantGs = groundNext ? 1 : (next.flip ? -1 : 1);
        if (gsNow != wantGs) { Eff e; e.gs = wantGs; list.push_back({ wantGs < 0 ? GRAV_F : GRAV_N, e }); }
        if (next.mini != cur.mini) { Eff e; e.mini = next.mini; list.push_back({ next.mini ? MINI : BIG, e }); }
        if (next.mirror != cur.mirror) { Eff e; e.mirror = next.mirror; list.push_back({ next.mirror ? MIRROR_ON : MIRROR_OFF, e }); }
        if (list.empty()) return NIL;
        bool groundNow = groundMode(cur.mode) && cur.gs > 0;
        if (next.mode == WAVE && groundNow && H > 0) {
            // a wave dies on block tops, so never switch to it on a raised platform
            Seq sq; State ss = st;
            while ((int)sq.size() < TPS * 3 && !ss.dead && !(ss.grounded && ss.y - params(ss).hs < 1)) { step(ss, 0, W, D.margin, Q); sq.push_back(0); }
            if (!ss.dead) commit(sq);
            H = 0; C = std::max(C, (int)std::ceil((st.x + params(st).hs) / U) + 1);
        }
        int c0 = C;
        if (groundNow && H > 0) for (int c = c0; c < c0 + (int)list.size() + 3; c++) floorCol(c, H);
        double lastX = 0; std::vector<Obj*> tmp;
        for (size_t j = 0; j < list.size(); j++) {
            auto& pt = list[j];
            double px = (c0 + 1 + (int)j) * U + 15;
            neutralTo(px - 15 - params(st).hs - 18);
            // keep the portal sprite out of the floor/ceiling
            double HH = pt.eff.speed >= 0 ? 22 : 38, py = st.y;
            double below = 0, above = bound(st.mode) > 0 ? bound(st.mode) : 1e9;
            for (Obj* o : W.query(px - 15, px + 15, tmp)) if (o->cat == SOLID && !o->gone && o->hb.x1 > px - 14 && o->hb.x0 < px + 14) {
                if (o->hb.y1 <= py + 0.5 && o->hb.y1 > below) below = o->hb.y1;
                if (o->hb.y0 >= py - 0.5 && o->hb.y0 < above) above = o->hb.y0;
            }
            double y = jround(py / 15) * 15;
            y = std::min(std::max(y, below + HH), above - HH);
            if (std::fabs(y - py) > 40) y = py;
            W.add(mk::portal(pt.id, px, y, pt.eff)); lastX = px;
        }
        neutralTo(lastX + 15 + params(st).hs + 4);
        C = c0 + (int)list.size() + 2;
        return c0 * U;
    }

    // Pacing measured from the main levels, by difficulty 1..10 (Stereo Madness .. Deadlocked).
    struct Profile { double changesPerMin, cubeShare, miniPerMin, speedPerMin, cubeFlipsPerMin; };
    Profile profile() const {
        static const Profile T[10] = {
            { 1.8, 0.77, 0, 0, 0 }, { 1.3, 0.87, 0, 0, 0 }, { 1.45, 0.84, 0, 0, 1.5 }, { 1.5, 0.87, 0, 0, 1.5 }, { 2.4, 0.80, 0, 0, 7 },
            { 4.8, 0.37, 0, 0, 8 }, { 7.0, 0.45, 3.5, 2.5, 10 }, { 6.8, 0.48, 6.8, 2.8, 10 }, { 10.2, 0.48, 5.1, 3.4, 12 }, { 10.8, 0.31, 9.6, 10.8, 12 },
        };
        return T[std::clamp(D.d, 1, 10) - 1];
    }
    // which gamemodes the main levels use at this difficulty (intersected with the enabled ones)
    std::vector<int> pacedModes() const {
        std::vector<int> out;
        for (int m : allowedModes) {
            bool ok = m == CUBE || m == SHIP || (D.d >= 6 && (m == BALL || m == UFO || m == WAVE)) || D.d >= 7;
            if (ok) out.push_back(m);
        }
        return out.empty() ? allowedModes : out;
    }
    double sectionSeconds(int mode) {
        if (!cfg.mainPacing) {
            static const double PACE[MODE_COUNT] = { 1, 0.8, 0.55, 0.55, 0.45, 0.75, 0.35, 0.65 };
            return std::max(2.5, R.range(std::max(2.0, cfg.secMin), std::max(cfg.secMin + 0.1, cfg.secMax)) * (D.classic ? PACE[mode] : 1));
        }
        auto P = profile();
        double avg = 60.0 / P.changesPerMin;
        double mean = mode == CUBE ? 2 * P.cubeShare * avg : 2 * (1 - P.cubeShare) * avg;
        return std::max(2.0, mean * R.range(0.6, 1.4));
    }
    Spec nextSpec() {
        Spec next;
        if (!cfg.mainPacing) {
            std::vector<std::pair<int, double>> mw;
            for (int m : allowedModes) if (m != st.mode) mw.push_back({ m, cfg.modes[m].w > 0 ? cfg.modes[m].w : 1 });
            next.mode = allowedModes.size() > 1 ? R.weighted(mw) : allowedModes[0];
            next.speed = R.chance(cfg.speedChange) ? R.pick(allowedSpeeds) : st.speed;
            next.mini = R.chance(cfg.mini);
            next.flip = !groundMode(next.mode) && R.chance(cfg.flip);
            next.mirror = R.chance(cfg.mirror);
        } else {
            auto P = profile(); auto modes = pacedModes();
            // main levels alternate: cube, something else, back to cube; the other modes in the proportions they are used
            static const double SHARE[MODE_COUNT] = { 0, 0.25, 0.14, 0.12, 0.10, 0.10, 0.06, 0.06 };
            bool hasCube = std::count(modes.begin(), modes.end(), (int)CUBE) > 0;
            if (st.mode != CUBE && hasCube && R.chance(D.d <= 5 ? 1.0 : 0.6)) next.mode = CUBE;
            else {
                std::vector<std::pair<int, double>> mw;
                for (int m : modes) if (m != st.mode && m != CUBE) mw.push_back({ m, SHARE[m] });
                next.mode = mw.empty() ? (hasCube ? (int)CUBE : modes[0]) : R.weighted(mw);
            }
            double perChange = 1.0 / std::max(0.5, P.changesPerMin);
            next.speed = st.speed;
            if (cfg.speedChange > 0 && R.chance(std::min(1.0, P.speedPerMin * perChange))) next.speed = R.pick(allowedSpeeds);
            next.mini = st.mini;
            if (cfg.mini > 0 && R.chance(std::min(0.9, P.miniPerMin * perChange * 0.6))) next.mini = !st.mini;
            if (P.miniPerMin == 0) next.mini = false;
            next.flip = !groundMode(next.mode) && D.d >= 5 && R.chance(cfg.flip);
            next.mirror = cfg.mirror > 0 && R.chance(cfg.mirror);
        }
        if (!std::count(allowedSpeeds.begin(), allowedSpeeds.end(), next.speed)) next.speed = R.pick(allowedSpeeds);
        return next;
    }
    double cubeFlipChance() const {
        if (!cfg.mainPacing) return 0.25;
        return std::min(0.25, profile().cubeFlipsPerMin / 60.0);   // ~1 pattern per second in a cube part
    }

    void run() {
        for (int m = 0; m < MODE_COUNT; m++) if (cfg.modes[m].on) allowedModes.push_back(m);
        if (allowedModes.empty()) allowedModes.push_back(CUBE);
        for (int k = 0; k < 5; k++) if (cfg.speeds[k]) allowedSpeeds.push_back(k);
        if (allowedSpeeds.empty()) allowedSpeeds.push_back(1);
        buildGrid();
        auto pickSpeed = [&]() { return R.pick(allowedSpeeds); };
        int mode0;
        if (cfg.startMode >= 0 && cfg.startMode < MODE_COUNT && std::count(allowedModes.begin(), allowedModes.end(), cfg.startMode)) mode0 = cfg.startMode;
        else if (cfg.mainPacing && std::count(allowedModes.begin(), allowedModes.end(), (int)CUBE)) mode0 = CUBE;   // every main level starts as a cube
        else mode0 = R.pick(cfg.mainPacing ? pacedModes() : allowedModes);
        spec0.mode = mode0;
        spec0.speed = std::count(allowedSpeeds.begin(), allowedSpeeds.end(), cfg.startSpeed) ? cfg.startSpeed : pickSpeed();
        spec0.mini = cfg.mainPacing ? false : R.chance(cfg.mini);
        spec0.flip = !groundMode(mode0) && R.chance(cfg.flip);
        spec0.mirror = false;
        st = newState(spec0);
        colors0 = palette(R, cfg.theme);
        C = 6;
        double totalTicks = std::max(10, cfg.length) * (double)TPS;
        int guard = 0;
        while (guard++ < 200) {
            double dur = sectionSeconds(st.mode);
            double endTick = std::min(tick + dur * TPS, std::max(tick + 2.0 * TPS, totalTicks));
            Section sec{ st.mode, st.speed, st.mini, st.gs < 0, st.mirror, st.x, 0, tick, 0 };
            if (st.mode == CUBE || st.mode == ROBOT) groundSection(endTick);
            else if (st.mode == BALL && D.classic && !st.mini && st.gs > 0) { if (!ballTunnelSection(endTick)) surfaceSectionClassic(endTick); }
            else if (st.mode == BALL || st.mode == SPIDER) { if (D.classic) surfaceSectionClassic(endTick); else surfaceSection(endTick); }
            else if (st.mode == WAVE && !st.mini && cfg.slopes) waveSlopeSection(endTick);
            else if (D.classic && st.mode != WAVE) openFlightSection(endTick);
            else corridorSection(endTick);
            sec.x1 = st.x; sec.t1 = tick; sections.push_back(sec);
            if (tick >= totalTicks - TPS) break;
            Spec next = nextSpec();
#ifdef GDGEN_DEBUG
            std::fprintf(stderr, "sec mode=%d gs=%d x=%.0f tick=%d C=%d -> next mode=%d speed=%d mini=%d\n", st.mode, st.gs, st.x, tick, C, next.mode, next.speed, next.mini);
#endif
            double tx = transition(next);
            if (cfg.colorTriggers && !isNil(tx)) {
                Pal pal = palette(R, cfg.theme);
                W.add(mk::colorTrig(tx + 15, 345, 1000, pal.bg));
                W.add(mk::colorTrig(tx + 15, 375, 1001, pal.gr));
            }
        }
        bool groundNow = groundMode(st.mode) && st.gs > 0;
        if (groundNow && H > 0) for (int c = C; c < C + 14; c++) floorCol(c, H);
        neutralTo((C + 6) * U);
        endX = (C + 8) * U + 15;
        W.add(mk::trig(END, endX, 105));
        neutralTo((C + 12) * U);
    }

    // ---------- block styles + decoration ----------
    void decorate() {
        static const std::map<std::string, std::array<int, 4>> AUTOTILE = {
            { "0000", { 1, 0, 0, 0 } }, { "1111", { 5, 0, 0, 0 } }, { "1101", { 2, 0, 0, 1 } }, { "0111", { 2, 0, 0, 0 } },
            { "1110", { 2, 270, 0, 0 } }, { "1011", { 2, 90, 0, 0 } }, { "1010", { 7, 0, 0, 0 } }, { "0101", { 7, 90, 0, 0 } },
            { "0110", { 3, 0, 0, 0 } }, { "0011", { 3, 0, 1, 0 } }, { "1100", { 3, 0, 0, 1 } }, { "1001", { 3, 0, 1, 1 } },
            { "0010", { 6, 0, 0, 0 } }, { "0001", { 6, 90, 0, 0 } }, { "1000", { 6, 180, 0, 0 } }, { "0100", { 6, 270, 0, 0 } },
        };
        RNG DR(cfg.seed + ":deco");
        std::vector<Obj*> live; for (auto& o : W.objs) if (!o.gone) live.push_back(&o);
        std::map<std::pair<int, int>, Obj*> cells; std::set<std::pair<int, int>> slopes;
        auto isCell = [](double v) { double r = std::fmod(v - 15, U); return std::fabs(r) < 1e-6; };
        for (Obj* o : live) if (o->cat == SOLID && o->id == BLOCK && isCell(o->x) && isCell(o->y)) cells[{ (int)jround((o->x - 15) / U), (int)jround((o->y - 15) / U) }] = o;
        for (Obj* o : live) if (o->sl) slopes.insert({ (int)jround((o->x - 15) / U), (int)jround((o->y - 15) / U) });
        auto has = [&](int cx, int cy) { return cells.count({ cx, cy }) || slopes.count({ cx, cy }); };
        if (!cfg.plainBlocks) for (auto& [k, o] : cells) {
            auto [cx, cy] = k;
            std::string sig; sig += has(cx, cy + 1) ? '1' : '0'; sig += has(cx + 1, cy) ? '1' : '0'; sig += has(cx, cy - 1) ? '1' : '0'; sig += has(cx - 1, cy) ? '1' : '0';
            auto t = AUTOTILE.at(sig); o->vid = t[0]; o->rot = t[1]; o->fx = t[2]; o->fy = t[3];
        }
        if (!cfg.decoration) return;
        // ground decoration (18/19/20) only goes with ground spikes, behind them
        std::vector<int> gs9; for (Obj* o : live) if (o->id == 9 && !o->rot && o->y < 10) gs9.push_back((int)std::floor(o->x / U));
        std::sort(gs9.begin(), gs9.end());
        static const std::vector<std::pair<int, int>> GROUND = { { 18, 19 }, { 19, 19 }, { 20, 13 } };
        int lastDeco = -9;
        for (int c : gs9) {
            if (c - lastDeco < 2 || !DR.chance(0.6)) continue;
            auto [id, y] = DR.pick(GROUND);
            Obj d; d.id = id; d.x = c * U + 15; d.y = y; d.cat = DECO; W.add(d); lastDeco = c;
        }
        // one chain above each hanging thing
        for (Obj* o : live) {
            double y = NIL, x = o->x;
            if (o->cat == HAZARD && o->r > 0 && o->y > 90) y = o->y + (o->r > 25 ? 57 : o->r > 15 ? 51 : 45);
            else if (o->cat == SOLID && o->hang) y = o->y + 48;
            if (isNil(y) || y > 330) continue;
            int cx = (int)std::floor(x / U); bool clear = true;
            for (double yy = y - 30; yy <= y + 30; yy += 15) if (has(cx, (int)std::floor(yy / U)) && (int)std::floor(yy / U) != (int)std::floor(o->y / U)) clear = false;
            if (clear) { Obj d; d.id = 41; d.x = x; d.y = y; d.cat = DECO; W.add(d); }
        }
    }
    // Replay the bot from the start (no margin).
    bool replay(int& killer) {
        State s = newState(spec0); std::vector<Obj*> q;
        for (size_t t = 0; t < held.size(); t++) { step(s, held[t], W, 0, q); if (s.dead) { killer = s.killer; return false; } }
        return true;
    }

    std::string fmt(double n) const {
        double r = jround(n * 1000) / 1000;
        char buf[64]; std::snprintf(buf, sizeof buf, "%.3f", r);
        std::string s = buf;
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
        if (s == "-0") s = "0";
        return s;
    }
    static std::string rgbStr(int ch, std::array<int, 3> c) {
        return "1_" + std::to_string(c[0]) + "_2_" + std::to_string(c[1]) + "_3_" + std::to_string(c[2]) + "_11_255_12_255_13_255_4_-1_6_" + std::to_string(ch) + "_7_1_15_1_18_0_8_1";
    }
    std::string levelString() {
        std::string cols = rgbStr(1000, colors0.bg) + "|" + rgbStr(1001, colors0.gr) + "|" + rgbStr(1009, colors0.gr) + "|" + rgbStr(1002, { 255, 255, 255 }) + "|" + rgbStr(1004, { 255, 255, 255 }) + "|";
        std::string out = "kS38," + cols + ",kA13,0,kA15,0,kA16,0,kA14,,kA6," + std::to_string(cfg.bgId) + ",kA7," + std::to_string(cfg.groundId) +
            ",kA17,0,kA18,0,kS39,0,kA2," + std::to_string(spec0.mode) + ",kA3," + (spec0.mini ? "1" : "0") + ",kA8,0,kA4," + std::to_string(SPEED_HEADER[spec0.speed]) +
            ",kA9,0,kA10,0,kA11," + (spec0.flip && !groundMode(spec0.mode) ? "1" : "0") + ";";
        out.reserve(W.objs.size() * 40);
        for (auto& o : W.objs) {
            if (o.gone) continue;
            out += "1," + std::to_string(o.vid ? o.vid : o.id) + ",2," + fmt(o.x) + ",3," + fmt(o.y);
            if (o.fx) out += ",4,1";
            if (o.fy) out += ",5,1";
            if (o.rot) out += ",6," + std::to_string(o.rot);
            if (o.sc != 1) out += ",32," + fmt(o.sc);
            if (o.id == COLOR) out += ",7," + std::to_string(o.rgb[0]) + ",8," + std::to_string(o.rgb[1]) + ",9," + std::to_string(o.rgb[2]) + ",10,0.5,23," + std::to_string(o.trigCh) + ",35,1";
            out += ";";
        }
        return out;
    }
};

} // namespace

Result generate(Config cfg) {
    if (cfg.seed.empty()) {
        std::random_device rd; cfg.seed = std::to_string(rd() % 1000000000u);
    }
    Gen g(cfg);
    g.run();
    Result res;
    int killer = -1, repairs = 0;
    bool ok = g.replay(killer);
    while (!ok && repairs < 60 && killer >= 0) { g.W.remove(g.W.at(killer)); repairs++; ok = g.replay(killer); }
    g.decorate();
    ok = g.replay(killer);
    {
        State s = newState(g.spec0); std::vector<Obj*> q;
        for (size_t t = 0; t < g.held.size() && !s.dead; t++) {
            res.modeSeconds[s.mode] += 1.0 / TPS;
            if (g.held[t] && (t == 0 || !g.held[t - 1])) res.modeClicks[s.mode] += 1;
            if (cfg.debugDump && t % 3 == 0) res.debugPath.push_back({ s.x, s.y, s.mode, s.mini, g.held[t] != 0 });
            step(s, g.held[t], g.W, 0, q);
        }
    }
    res.verified = ok; res.repairs = repairs;
    res.seconds = g.held.size() / (double)TPS;
    for (auto& o : g.W.objs) if (!o.gone) res.objects++;
    for (size_t t = 0; t < g.held.size(); t++) if (g.held[t] && (t == 0 || !g.held[t - 1])) res.clicks++;
    res.startMode = g.spec0.mode; res.startSpeed = g.spec0.speed;
    res.sections = g.sections;
    res.seed = g.cfg.seed;
    if (cfg.debugDump) for (auto& o : g.W.objs) if (!o.gone) {
        const char* cats = "SHOPTTD"; // solid hazard orb pad portal trigger deco
        res.debugObjects.push_back({ o.vid ? o.vid : o.id, cats[o.cat], o.hb.x0, o.hb.y0, o.hb.x1, o.hb.y1, o.r, o.x, o.y });
    }
    for (auto& [k, v] : g.use) res.patternUse.push_back({ k, v });
    res.levelString = g.levelString();
    return res;
}

} // namespace gdgen
