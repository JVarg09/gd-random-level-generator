// Random level generator (v3). GD physics measured from the main levels. Gameplay is composed fresh for every seed:
//  - cube / robot: obstacle ideas from the main levels (spike groups, platforms over pits, stairs, hops, ceilings,
//    orb and pad jumps) with random sizes and spacing; a solver finds the inputs and measures each timing window,
//    which is what difficulty controls
//  - ship / ufo / wave / swing / ball / spider: a smooth random path is flown first, then blocks and spikes are built
//    around it with a clearance that depends on difficulty, so every section is possible by construction
// Pacing (section lengths, mode / speed / size changes) follows the main levels per difficulty. Decoration follows the
// classic style of the first main levels (grid block set with RobTop's tiling rules, ground deco, rods, chains).
#include "Generator.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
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
    o.hb = box(o.x, o.y, 4.5, 5.4); return o;
}
// isSmall spike (39): sits at base+6, hitbox 6x6 from 2 to 8
Obj sspike(int col, double baseY, bool down = false) {
    Obj o; o.id = 39; o.x = col * U + 15; o.y = down ? baseY - 6 : baseY + 6; o.rot = down ? 180 : 0; o.cat = HAZARD; o.hasHb = true;
    o.hb = box(o.x, o.y, 3, 2.8); return o;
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
// A slope fills half of its hitbox; sl says where the right angle is (FR bottom-right, FF bottom-left, CR top-left, CF top-right).
bool slopeHit(State const& s, double hs, Obj const& o, double m) {
    double x0 = o.hb.x0, x1 = o.hb.x1, y0 = o.hb.y0, y1 = o.hb.y1, w = x1 - x0, h = y1 - y0, H = hs + m;
    if (!(s.x + H > x0 && s.x - H < x1 && s.y + H > y0 && s.y - H < y1)) return false;
    auto clampX = [&](double x) { return std::max(x0, std::min(x1, x)); };
    switch (o.sl) {
        case SL_FR: { double cx = clampX(s.x + H); return s.y - H < y0 + (cx - x0) / w * h; }
        case SL_FF: { double cx = clampX(s.x - H); return s.y - H < y1 - (cx - x0) / w * h; }
        case SL_CR: { double cx = clampX(s.x - H); return s.y + H > y0 + (cx - x0) / w * h; }
        default: { double cx = clampX(s.x + H); return s.y + H > y1 - (cx - x0) / w * h; }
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
    if (o.id == 84) { s.gs = -s.gs; s.vy = 0; s.boost = 0; return true; }   // blue orb: flips gravity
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
    if (o.id == 67) { s.gs = -s.gs; s.vy = 0; s.grounded = false; s.boost = 0; return; }   // blue pad: flips gravity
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
        double snap = std::max(0.5, std::fabs(s.vy) * DT + 1.0);
        if (py - hs >= h.y1 - snap) {
            s.y = h.y1 + hs;
            if (s.gs > 0) { if (s.vy < 0) s.vy = 0; s.grounded = true; }
            else { if (!cOK) return kill(s, o->i); if (s.vy < 0) s.vy = 0; }
        } else if (py + hs <= h.y0 + snap) {
            s.y = h.y0 - hs;
            if (s.gs < 0) { if (s.vy > 0) s.vy = 0; s.grounded = true; }
            else { if (!cOK) return kill(s, o->i); if (s.vy > 0) s.vy = 0; }
        } else {
            double in = hs * 0.3;   // GD's inner hitbox: brushing a block's side or corner is fine, only the centre kills
            if (s.x + in > h.x0 && s.x - in < h.x1 && s.y + in > h.y0 && s.y - in < h.y1) return kill(s, o->i);
        }
    }
    for (Obj* o : nearby) {
        if (o->gone) continue;
        if (o->cat == HAZARD) { if (o->r > 0 ? circHit(s, hs, *o, margin) : ov(s, hs, o->hb, margin)) return kill(s, o->i); }
        else if (o->cat == PAD) { if (!s.hasUsed(o->i) && ov(s, hs, o->hb, 0)) { applyPad(s, *o); s.pushUsed(o->i); } }
        else if (o->cat == PORTAL) { if (ov(s, hs, o->hb, 0)) applyPortal(s, o->eff); }
    }
    return s;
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
constexpr double NIL = std::numeric_limits<double>::quiet_NaN();
inline bool isNil(double v) { return std::isnan(v); }

// Pacing measured from the main levels, by difficulty 1..10 (Stereo Madness .. Deadlocked).
struct Profile { double changesPerMin, cubeShare, miniPerMin, speedPerMin; };
Profile profileFor(int d) {
    static const Profile T[10] = {
        { 1.8, 0.77, 0, 0 }, { 1.3, 0.87, 0, 0 }, { 1.45, 0.84, 0, 0 }, { 1.5, 0.87, 0, 0 }, { 2.4, 0.80, 0, 0 },
        { 4.8, 0.37, 0, 0 }, { 7.0, 0.45, 3.5, 2.5 }, { 6.8, 0.48, 6.8, 2.8 }, { 10.2, 0.48, 5.1, 3.4 }, { 10.8, 0.31, 9.6, 10.8 },
    };
    return T[std::clamp(d, 1, 10) - 1];
}

// classic deco ids (levels 1-9)
enum DecoID { PLANK = 40, CHAIN = 41, ROD_L = 15, ROD_M = 16, ROD_S = 17, GSPIKE = 9, SSPIKE = 39 };

Obj plank(int col, int topRow) {   // half-height slab, top flush with the grid line at topRow * 30
    Obj o; o.id = PLANK; o.x = col * U + 15; o.y = topRow * U - 7; o.cat = SOLID; o.hasHb = true; o.hb = box(o.x, o.y, 15, 7); return o;
}
Obj deco(int id, double x, double y, int rot = 0, int fy = 0) { Obj o; o.id = id; o.x = x; o.y = y; o.rot = rot; o.fy = fy; o.cat = DECO; return o; }

// ---------- generator ----------
struct Gen {
    Config cfg; RNG R; int d; double t01; double margin; World W; std::vector<Obj*> Q;
    Seq held; int tick = 0; State st; Spec spec0; Pal colors0;
    std::vector<Section> sections; std::map<std::string, int> use;
    std::vector<int> allowedModes, allowedSpeeds;
    double frontier = 0;   // everything up to here is built
    double endX = 0;
    int bgId = 1, groundId = 1;

    Gen(Config c) : cfg(std::move(c)), R(cfg.seed) {
        d = std::clamp(cfg.difficulty, 1, 10);
        t01 = (d - 1) / 9.0;
        // safety pad on hazards while building (the forgiveness); the final check runs without it
        margin = cfg.margin < 0 ? 4.0 - 2.5 * t01 : std::max(0.0, cfg.margin);
    }
    double lerp(double a, double b) const { return a + (b - a) * t01; }
    static int colOf(double x) { return (int)std::floor(x / U); }
    bool flying(int m) const { return m == SHIP || m == UFO || m == WAVE || m == SWING; }

    bool commit(Seq const& seq) {
        State snap = st; size_t hl = held.size(); int tk = tick;
        for (uint8_t h : seq) { step(st, h, W, margin, Q); held.push_back(h ? 1 : 0); tick++; if (st.dead) { st = snap; held.resize(hl); tick = tk; return false; } }
        return true;
    }

    // ---------------- controllers for free movement ----------------
    struct Steer { double tgt = 75; int last = -9999, held = 0; };
    int steer(State const& s, Steer& m, int i) {
        int up = s.gs > 0 ? 1 : -1;
        switch (s.mode) {
            case SHIP: {
                if (i - m.last < (m.held ? 14 : 20)) return m.held;
                double want = std::max(-240.0, std::min(240.0, (m.tgt - s.y) * 4)), err = (want - s.vy) * up;
                int h = err > 45 ? 1 : err < -45 ? 0 : m.held;
                if (h != m.held) { m.held = h; m.last = i; }
                return m.held;
            }
            case UFO: {
                if (m.held) { m.held = 0; return 0; }
                if ((m.tgt - s.y) * up > 0 && s.vy * up < 40 && i - m.last >= 30) { m.held = 1; m.last = i; return 1; }
                return 0;
            }
            case WAVE: {
                int want = s.y < m.tgt - 1.5 ? 1 : s.y > m.tgt + 1.5 ? -1 : (m.held ? 1 : -1);
                if (i - m.last < 4) want = m.held ? 1 : -1;
                int h = (want > 0) == (s.gs > 0) ? 1 : 0;
                if ((h != 0) != (m.held != 0)) m.last = i;
                m.held = want > 0 ? 1 : 0;
                return h;
            }
            case SWING: {
                if (m.held) { m.held = 0; return 0; }
                bool pulledDown = s.gs > 0;
                if (i - m.last >= 24 && ((pulledDown && s.y < m.tgt && s.vy < 20) || (!pulledDown && s.y > m.tgt && s.vy > -20))) { m.held = 1; m.last = i; return 1; }
                return 0;
            }
            default: return 0;
        }
    }
    // move ahead to x without touching anything: roll for ground modes, hold a cruising height when flying
    bool cruiseTo(double x, double tgtY = 75) {
        State s = st; Seq seq; Steer m; m.tgt = tgtY;
        for (int i = 0; s.x < x && i < TPS * 10; i++) { int h = steer(s, m, i); step(s, h, W, margin, Q); seq.push_back(h); if (s.dead) return false; }
        return commit(seq);
    }

    // ---------------- building helpers ----------------
    struct Build { std::vector<Obj*> objs; double x1 = 0; };
    Obj* put(Build& b, Obj const& o) {
        Obj* p = W.add(o); b.objs.push_back(p);
        b.x1 = std::max(b.x1, o.hasHb ? o.hb.x1 : o.x + 15);
        return p;
    }
    void undo(Build& b) { for (Obj* o : b.objs) W.remove(o); b.objs.clear(); }
    bool cellFree(int c, int row) {   // no solid / hazard already in this grid cell (rows start at 1 above the ground)
        std::vector<Obj*> tmp;
        double x0 = c * U + 1, x1 = c * U + U - 1, y0 = (row - 1) * U + 1, y1 = row * U - 1;
        for (Obj* o : W.query(x0, x1, tmp)) if (!o->gone && (o->cat == SOLID || o->cat == HAZARD) && o->hb.x1 > x0 && o->hb.x0 < x1 && o->hb.y1 > y0 && o->hb.y0 < y1) return false;
        return true;
    }

    // ---------------- input solver (cube / robot) ----------------
    // Runs forward without input; whenever the player would die, it tries every earlier tap time (every 2 ticks,
    // and for the robot three hold lengths) and keeps the middle of the widest window of tap times that survive.
    // The narrowest window used is what the difficulty limits.
    struct Solved { Seq seq; int minWin = INT_MAX; int taps = 0; };
    bool solve(double xEnd, Solved& out) {
        State s = st; out = {};
        std::vector<State> traj; traj.reserve(TPS * 8);
        static const std::vector<int> TAP = { 3 }, ROBOT_HOLDS = { 3, 22, 62 };
        auto const& holds = s.mode == ROBOT ? ROBOT_HOLDS : TAP;
        constexpr int STEPC = 2;
        for (int iter = 0; iter < 48; iter++) {
            traj.clear(); State f = s; bool died = false;
            while (f.x < xEnd && (int)traj.size() < TPS * 8) { traj.push_back(f); step(f, 0, W, margin, Q); if (f.dead) { died = true; break; } }
            if (!died) { out.seq.insert(out.seq.end(), traj.size(), (uint8_t)0); return true; }
            int T = (int)traj.size();
            int look = std::min(T, (int)(TPS * 0.75)), horizon = (int)(TPS * 0.45);
            int bestW = 0, bestT = -1, bestH = 0, fbScore = -1, fbT = -1, fbH = 0;
            for (int h : holds) {
                int run = 0, runEnd = -1;
                // a tap time works if the player gets well past the spot where it died (later dangers are the
                // next decision's problem)
                double clearX = std::min(xEnd, traj[T - 1].x + 48);
                for (int t = T - look; t < T; t += STEPC) {
                    State c = traj[t]; int k = 0, limit = (T - t) + horizon;
                    for (; k < limit && c.x < clearX; k++) { step(c, k < h ? 1 : 0, W, margin, Q); if (c.dead) break; }
                    bool ok = !c.dead;
                    int score = ok ? 1 << 20 : t + k;
                    if (!ok && score > fbScore) { fbScore = score; fbT = t; fbH = h; }
                    if (ok) { run++; runEnd = t; if (run * STEPC > bestW) { bestW = run * STEPC; bestT = runEnd - ((run - 1) / 2) * STEPC; bestH = h; } }
                    else run = 0;
                }
            }
            int t, h;
            if (bestT >= 0) { t = bestT; h = bestH; out.minWin = std::min(out.minWin, bestW); }
            else if (fbT >= 0 && fbScore > T + 10) { t = fbT; h = fbH; out.minWin = std::min(out.minWin, STEPC); }   // only progress: needs a follow-up tap soon
            else {
                if (getenv("GDGEN_DEBUG")) { Obj* k = W.at(f.killer); fprintf(stderr, "  death at x=%.1f y=%.1f vy=%.0f by id=%d (%.0f,%.0f) T=%d start x=%.1f y=%.1f g=%d\n", f.x, f.y, f.vy, k ? k->id : f.killer, k ? k->x : 0, k ? k->y : 0, T, s.x, s.y, s.grounded); }
                return false;
            }
            out.seq.insert(out.seq.end(), (size_t)t, (uint8_t)0);
            s = traj[t];
            for (int k = 0; k < h; k++) { step(s, 1, W, margin, Q); out.seq.push_back(1); if (s.dead) return false; }
            out.taps++;
        }
        return false;
    }
    // smallest acceptable timing window (ticks of 1/240 s) for a difficulty
    int minWindow() const { return (int)std::round(lerp(34, 9)); }

    // ---------------- cube / robot: terrain walk ----------------
    // Like the early main levels: the floor rises and falls in long block structures, pits of ground spikes are
    // crossed on planks or pillars, spikes sit on the terrain, orbs and pads lift you over walls. Every segment is
    // built, then solved; a segment whose timing window is too tight for the difficulty is thrown away.
    int H = 0;        // terrain height in blocks at the build column
    int tc = 0;       // next terrain column to build
    double jumpV() const { return params(st).jump; }
    double jumpHeight() const { double v = jumpV(), g = params(st).g; return st.mode == ROBOT ? v * 0.275 + v * v / (2 * g) : v * v / (2 * g); }
    double jumpLen() const { double v = jumpV(), g = params(st).g; return st.vx * 2 * v / g; }
    int maxStepUp() const { return std::max(1, (int)std::floor((jumpHeight() - 8) / U)); }
    int maxGap() const { return std::clamp((int)std::floor((jumpLen() - 20) / U), 1, 5); }
    void terrain(Build& b, int c, int h) { for (int r = 1; r <= h; r++) put(b, mk::block(c, r)); }
    void spikesOn(Build& b, int c, int h, int n, bool small) { for (int k = 0; k < n; k++) put(b, small ? mk::sspike(c + k, h * U) : mk::spike(c + k, h * U)); }
    int groupSize() {
        int maxN = std::clamp((int)std::floor((jumpLen() - 40) / U), 1, 3);
        if (d <= 2) maxN = std::min(maxN, 2);
        return std::min(maxN, R.weighted<int>({ { 1, 0.45 }, { 2, 0.4 }, { 3, 0.15 + 0.2 * t01 } }));
    }

    // flat terrain with spike groups on it
    int segRun(Build& b, int c, int& h) {
        int len = R.integer((int)lerp(5, 4), (int)lerp(10, 7));
        for (int k = 0; k < len; k++) terrain(b, c + k, h);
        int groups = R.weighted<int>({ { 0, lerp(0.35, 0.05) }, { 1, 0.5 }, { 2, 0.15 + 0.3 * t01 } });
        int at = c + R.integer(2, 3);
        for (int g = 0; g < groups && at < c + len - 1; g++) {
            int n = std::min(groupSize(), c + len - 1 - at);
            if (n <= 0) break;
            spikesOn(b, at, h, n, d >= 2 && R.chance(0.15));
            at += n + R.integer(std::max(2, (int)(jumpLen() / U) - 1), (int)(jumpLen() / U) + 2);
        }
        return len;
    }
    // the terrain steps up or down
    int segStep(Build& b, int c, int& h) {
        int maxH = st.mode == ROBOT ? 6 : 5;
        bool up = h == 0 || (h < maxH && R.chance(0.55));
        int nh = up ? std::min(maxH, h + R.integer(1, std::min(maxStepUp(), d >= 3 ? 2 : 1))) : R.integer(0, h - 1);
        h = nh;
        int len = R.integer(3, 6);
        for (int k = 0; k < len; k++) terrain(b, c + k, h);
        if (len >= 5 && d >= 3 && R.chance(0.4)) spikesOn(b, c + len - 2, h, 1, false);
        return len;
    }
    // a pit of ground spikes crossed on planks or pillars
    int segPit(Build& b, int c, int& h) {
        bool planks = R.chance(0.55);
        int len = R.integer(4, (int)lerp(8, 14));
        int cc = c, curH = std::max(h, 1);
        std::vector<int> stoneCols;
        while (true) {
            int gap = R.integer(1, maxGap());
            if (cc + gap >= c + len) break;
            cc += gap;
            int nh = std::clamp(curH + R.integer(-1, std::min(1, maxStepUp())), 1, 5);
            int w = R.weighted<int>({ { 1, 0.45 }, { 2, 0.4 }, { 3, 0.15 } });
            for (int j = 0; j < w; j++) {
                if (planks) put(b, plank(cc + j, nh)); else terrain(b, cc + j, nh);
                stoneCols.push_back(cc + j);
            }
            // now and then a spike on a wider stone
            if (w >= 2 && d >= 5 && R.chance(0.3)) spikesOn(b, cc + w - 1, nh, 1, true);
            cc += w; curH = nh;
        }
        int end = std::max(cc, c + 2) + 1;   // the landing gap
        for (int x = c; x < end; x++) if (std::find(stoneCols.begin(), stoneCols.end(), x) == stoneCols.end() || planks) put(b, mk::gspike(x, 0));
        h = std::clamp(curH + R.integer(-1, 0), 0, 5);
        return end - c;
    }
    // a pit too long to jump, with an orb above it; or a wall with an orb in front
    int segOrb(Build& b, int c, int& h) {
        if (!cfg.features.orbYellow && !cfg.features.orbPink) return 0;
        int orbId = cfg.features.orbPink && (!cfg.features.orbYellow || R.chance(0.25)) ? ORB_P : ORB_Y;
        terrain(b, c, h); terrain(b, c + 1, h);
        if (R.chance(0.45)) {
            int nh = std::min(6, h + (orbId == ORB_P ? 2 : 3));
            put(b, mk::orb(orbId, (c + 1) * U + 15, h * U + 75));
            int len = R.integer(3, 5);
            for (int k = 0; k < len; k++) terrain(b, c + 3 + k, nh);
            h = nh; return 3 + len;
        }
        int n = orbId == ORB_P ? 3 : R.integer(4, 5);
        for (int k = 0; k < n; k++) { terrain(b, c + 2 + k, h); put(b, mk::spike(c + 2 + k, h * U)); }
        put(b, mk::orb(orbId, (c + 2) * U + 15, h * U + (R.chance(0.5) ? 75 : 90)));
        for (int k = 0; k < 3; k++) terrain(b, c + 2 + n + k, h);
        return 2 + n + 3;
    }
    // a pad launching onto high terrain
    int segPad(Build& b, int c, int& h) {
        if (!cfg.features.padYellow && !cfg.features.padPink) return 0;
        bool pink = cfg.features.padPink && (!cfg.features.padYellow || R.chance(0.3));
        terrain(b, c, h); terrain(b, c + 1, h);
        put(b, mk::pad(pink ? PAD_P : PAD_Y, c + 1, h * U));
        int nh = std::min(st.mode == ROBOT ? 7 : 6, h + (pink ? 2 : R.integer(3, 4)));
        int len = R.integer(3, 6);
        terrain(b, c + 2, h);
        for (int k = 0; k < len; k++) terrain(b, c + 3 + k, nh);
        h = nh; return 3 + len;
    }
    // a low ceiling with hanging spikes
    int segCeiling(Build& b, int c, int& h) {
        if (d < 3) return 0;
        int len = R.integer(5, 8), row = h + 5;
        for (int k = 0; k < len; k++) { terrain(b, c + k, h); put(b, mk::block(c + k, row)); }
        for (int k = 1; k < len - 1; k += R.integer(2, 3)) put(b, mk::spike(c + k, (row - 1) * U, true));
        spikesOn(b, c + R.integer(2, len - 3), h, 1, R.chance(0.4));
        return len;
    }

    // builds and solves one terrain segment; false if none fits
    // undo points: the state before each committed terrain segment, and that segment's objects
    struct Check { State st; size_t held; int tick; int tc, H; double frontier; std::vector<Obj*> objs; };
    std::vector<Check> checks;
    bool rollback() {
        if (checks.empty()) return false;
        Check c = checks.back(); checks.pop_back();
        for (Obj* o : c.objs) W.remove(o);
        st = c.st; held.resize(c.held); tick = c.tick; tc = c.tc; H = c.H; frontier = c.frontier;
        return true;
    }
    bool groundIdea() {
        using F = int (Gen::*)(Build&, int, int&);
        std::vector<std::pair<std::pair<F, const char*>, double>> ideas = {
            { { &Gen::segRun, "run" }, 3.0 }, { { &Gen::segStep, "step" }, 2.0 }, { { &Gen::segPit, "pit" }, 2.0 },
            { { &Gen::segOrb, "orb" }, 0.35 + 0.7 * t01 }, { { &Gen::segPad, "pad" }, 0.3 + 0.5 * t01 }, { { &Gen::segCeiling, "ceiling" }, 0.3 + 0.6 * t01 },
        };
        int c = tc;
        for (int attempt = 0; attempt < 10; attempt++) {
            std::pair<F, const char*> pick = attempt < 8 ? R.weighted(ideas) : std::make_pair((F)&Gen::segRun, "run");
            Build b; int h = H;
            int len = (this->*(pick.first))(b, c, h);
            if (len <= 0) { undo(b); continue; }
            if (attempt >= 8) {   // last resort: plain terrain at the current height
                undo(b); h = H; len = 4; for (int k = 0; k < len; k++) terrain(b, c + k, h);
            }
            Solved sv;
            double xEnd = (c + len) * U;
            bool solved = solve(xEnd, sv);
            if (getenv("GDGEN_DEBUG") && !(solved && (sv.taps == 0 || sv.minWin >= minWindow())))
                fprintf(stderr, "%s: solved=%d win=%d need=%d taps=%d x=%.0f y=%.0f grounded=%d\n", pick.second, solved, sv.minWin, minWindow(), sv.taps, st.x, st.y, st.grounded);
            if (solved && (sv.taps == 0 || sv.minWin >= minWindow())) {
                // commit only the inputs up to a jump before the segment's end: the next segment may need the
                // player to react earlier than this one did (e.g. jump onto a step right at the boundary)
                double xCommit = (c + len) * U - jumpLen() - 2 * U;
                Seq part; State s = st;
                for (uint8_t hh : sv.seq) { if (s.x >= xCommit) break; step(s, hh, W, margin, Q); part.push_back(hh); }
                Check ck{ st, held.size(), tick, tc, H, frontier, b.objs };
                if (!commit(part)) { undo(b); continue; }
                checks.push_back(std::move(ck));
                if (checks.size() > 6) checks.erase(checks.begin());
                tc = c + len; H = h; frontier = std::max(frontier, (c + len) * U);
                use[std::string(MODE_NAMES[st.mode]) + " " + pick.second]++;
                return true;
            }
            undo(b); use[std::string("~failed ") + pick.second]++;
        }
        if (getenv("GDGEN_DEBUG")) fprintf(stderr, "stuck: x=%.1f y=%.1f vy=%.1f grounded=%d H=%d tc=%d c=%d frontier=%.0f dead=%d\n", st.x, st.y, st.vy, st.grounded, H, tc, c, frontier, st.dead);
        return false;
    }

    // ---------------- flying / flipping modes: path first, then the level around it ----------------
    struct PathPt { double x, y; };
    double clearance() const { return lerp(52, 26) * (st.mini ? 0.85 : 1.0); }
    double areaTop(int mode) const { return bound(mode); }

    // flies a random smooth path to xEnd and returns the inputs and the trajectory
    bool flyPath(double xEnd, Seq& seq, std::vector<PathPt>& path) {
        State s = st; Steer m; double top = areaTop(s.mode), hs = params(s).hs;
        double lo = hs + 40, hi = top - hs - 40;
        double nextChange = s.x;
        int waveRun = 0, waveHold = 0;
        for (int i = 0; s.x < xEnd && i < TPS * 30; i++) {
            if (s.x >= nextChange) {
                m.tgt = R.range(lo, hi);
                nextChange = s.x + R.range(lerp(220, 90), lerp(420, 200)) * (s.vx / SPEED_VX[1]);
            }
            int h;
            if (s.mode == WAVE) {   // the wave flies zigzags: straight diagonal runs of random length
                if (waveRun <= 0) {
                    bool canUp = s.y < hi - 20, canDown = s.y > lo + 20;
                    bool up = canUp && (!canDown || R.chance(0.5));
                    waveHold = (up == (s.gs > 0)) ? 1 : 0;
                    waveRun = (int)(R.range(lerp(0.35, 0.12), lerp(0.8, 0.35)) * TPS);
                }
                waveRun--;
                h = waveHold;
                double yNext = s.y + ((waveHold ? 1 : -1) * s.gs) * s.vx * params(s).slope * DT * 3;
                if (yNext > hi + 25 || yNext < lo - 25) { waveHold ^= 1; h = waveHold; }
            } else h = steer(s, m, i);
            step(s, h, W, margin, Q); seq.push_back(h);
            if (s.dead) return false;
            path.push_back({ s.x, s.y });
        }
        return true;
    }
    // blocks and spikes around a flown path: floor and ceiling structures that follow it at a safe distance
    void buildAround(Build& b, std::vector<PathPt> const& path, int mode, double clr) {
        if (path.empty()) return;
        double hs = params(st).hs, top = areaTop(mode);
        int c0 = colOf(path.front().x) + 1, c1 = colOf(path.back().x) - 1;
        if (c1 <= c0) return;
        int n = c1 - c0 + 1;
        std::vector<double> ymin(n, 1e9), ymax(n, -1e9);
        for (auto const& p : path) {
            int a = colOf(p.x - hs - 3) - c0, z = colOf(p.x + hs + 3) - c0;
            for (int k = std::max(0, a); k <= std::min(n - 1, z); k++) { ymin[k] = std::min(ymin[k], p.y); ymax[k] = std::max(ymax[k], p.y); }
        }
        // structures in runs of a few columns, each run as low / high as the whole run allows
        int maxRows = (int)(top / U);
        std::vector<int> floorRows(n, 0), ceilRows(n, 0);
        for (int k = 0; k < n;) {
            int len = std::min(n - k, R.integer(2, 5));
            double lo = 1e9, hiY = -1e9;
            for (int j = k; j < k + len; j++) { lo = std::min(lo, ymin[j]); hiY = std::max(hiY, ymax[j]); }
            int fr = (int)std::floor((lo - hs - clr) / U), cr = (int)std::floor((top - (hiY + hs + clr)) / U);
            fr = std::clamp(fr, 0, maxRows); cr = std::clamp(cr, 0, maxRows);
            if (R.chance(0.15)) fr = 0;          // open stretches now and then
            if (R.chance(0.15)) cr = 0;
            for (int j = k; j < k + len; j++) { floorRows[j] = fr; ceilRows[j] = cr; }
            k += len;
        }
        for (int k = 0; k < n; k++) {
            int c = c0 + k;
            for (int r = 1; r <= floorRows[k]; r++) put(b, mk::block(c, r));
            for (int r = 0; r < ceilRows[k]; r++) put(b, mk::block(c, maxRows - r));
            // spikes where there is room for them and still the clearance above
            double floorTop = floorRows[k] * U, roomBelow = ymin[k] - hs - floorTop;
            if (floorRows[k] > 0 && roomBelow > clr + 16 && R.chance(lerp(0.25, 0.6))) put(b, mk::spike(c, floorTop));
            double ceilBot = top - ceilRows[k] * U, roomAbove = ceilBot - (ymax[k] + hs);
            if (ceilRows[k] > 0 && roomAbove > clr + 16 && R.chance(lerp(0.25, 0.6))) put(b, mk::spike(c, ceilBot, true));
        }
    }
    // ball and spider: random flips first, then hazards on the side the player is not on
    bool flipPath(double xEnd, Seq& seq, std::vector<PathPt>& path) {
        State s = st; double nextFlip = s.x + R.range(60, 150);
        for (int i = 0; s.x < xEnd && i < TPS * 30; i++) {
            int h = 0;
            if (s.x >= nextFlip && s.grounded) { h = 1; nextFlip = s.x + R.range(lerp(150, 70), lerp(330, 170)) * (s.vx / SPEED_VX[1]); }
            step(s, h, W, margin, Q); seq.push_back(h);
            if (s.dead) return false;
            path.push_back({ s.x, s.y });
        }
        return true;
    }
    void buildFlipHazards(Build& b, std::vector<PathPt> const& path, int mode) {
        double hs = params(st).hs, top = areaTop(mode);
        int c0 = colOf(path.front().x) + 2, c1 = colOf(path.back().x) - 1;
        int maxRows = (int)(top / U);
        // which side the player is on in each column (0 floor, 1 ceiling, -1 moving)
        std::map<int, int> side;
        for (auto const& p : path) {
            int a = colOf(p.x - hs - 6), z = colOf(p.x + hs + 6);
            int sd = p.y < hs + 2 ? 0 : p.y > top - hs - 2 ? 1 : -1;
            for (int c = a; c <= z; c++) { auto it = side.find(c); if (it == side.end()) side[c] = sd; else if (it->second != sd) it->second = -1; }
        }
        for (int c = c0; c <= c1; c++) {
            auto it = side.find(c); if (it == side.end() || it->second < 0) continue;
            bool onFloor = it->second == 0;
            if (!R.chance(lerp(0.35, 0.7))) continue;
            if (!cellFree(c, onFloor ? maxRows : 1)) continue;
            if (R.chance(0.25) && d >= 3) {   // a short wall from the other side
                int h = R.integer(1, std::max(1, maxRows - 4));
                for (int r = 0; r < h; r++) put(b, mk::block(c, onFloor ? maxRows - r : r + 1));
            } else put(b, onFloor ? mk::spike(c, top, true) : mk::spike(c, 0));
        }
    }
    // one whole section of a flying / flipping mode
    bool airSection(double xEnd) {
        for (int attempt = 0; attempt < 6; attempt++) {
            Seq seq; std::vector<PathPt> path;
            double from = std::max(st.x, frontier + U);
            if (!cruiseTo(from, 75)) return false;
            bool flip = st.mode == BALL || st.mode == SPIDER;
            if (!(flip ? flipPath(xEnd, seq, path) : flyPath(xEnd, seq, path))) continue;
            Build b;
            double clr = clearance() + attempt * 6;
            buildAround(b, path, st.mode, flip ? clr * 0.8 : clr);
            if (flip) buildFlipHazards(b, path, st.mode);
            if (commit(seq)) { frontier = std::max(frontier, b.x1); use[std::string(MODE_NAMES[st.mode]) + " path"]++; return true; }
            undo(b); use[std::string("~path failed ") + MODE_NAMES[st.mode]]++;
        }
        return false;
    }

    // ---------------- sections, portals, pacing ----------------
    void groundSection(double endTick) {
        H = 0; tc = colOf(std::max(frontier, st.x)) + 3; checks.clear();
        int fails = 0, rollbacks = 0;
        while (tick < endTick && fails < 6) {
            if (groundIdea()) { fails = 0; continue; }
            fails++;
            // nothing new fits: play out what is built, or undo the last segment if that is a dead end
            Solved sv;
            if (solve(std::max(st.x, tc * U) + 3 * U, sv) && commit(sv.seq)) {
                H = 0; frontier = std::max(frontier, st.x); tc = std::max(tc, colOf(st.x) + 2); checks.clear();
            } else if (rollbacks < 12 && rollback()) rollbacks++;
            else break;
        }
        // come back down to the ground before whatever comes next, and play out the last segment
        if (H > 0) { Build b; int len = R.integer(2, 3); for (int k = 0; k < len; k++) terrain(b, tc + k, H); tc += len; frontier = std::max(frontier, tc * U); H = 0; }
        Solved sv;
        while (!(solve(frontier + 2 * U, sv) && commit(sv.seq))) if (!rollback()) break;
        cruiseTo(frontier + U);
    }
    double transition(Spec const& next) {
        State cur = st; struct PT { int id; Eff eff; }; std::vector<PT> list;
        bool groundNext = groundMode(next.mode);
        if (next.speed != cur.speed) { Eff e; e.speed = next.speed; list.push_back({ SPEED_PORTAL[next.speed], e }); }
        if (next.mode != cur.mode) { Eff e; e.mode = next.mode; list.push_back({ MODE_PORTAL[next.mode], e }); }
        int gsNow = cur.gs;
        if (groundNext && gsNow < 0) { Eff e; e.gs = 1; list.push_back({ GRAV_N, e }); gsNow = 1; }
        int wantGs = groundNext ? 1 : (next.flip ? -1 : 1);
        if (gsNow != wantGs) { Eff e; e.gs = wantGs; list.push_back({ wantGs < 0 ? GRAV_F : GRAV_N, e }); }
        if (next.mini != cur.mini) { Eff e; e.mini = next.mini; list.push_back({ next.mini ? MINI : BIG, e }); }
        if (list.empty()) return NIL;
        // the flying area is centred on the portal: keep portals low so it sits on the ground
        double maxY = (next.mode == BALL || next.mode == SPIDER) ? 120 : 150;
        if (!cruiseTo(std::max(st.x, frontier) + 2 * U, 60)) { if (getenv("GDGEN_DEBUG")) fprintf(stderr, "transition: cruise failed x=%.0f frontier=%.0f y=%.1f\n", st.x, frontier, st.y); return NIL; }
        double lastX = 0, x0 = st.x;
        for (auto& pt : list) {
            double px = std::floor(st.x / U) * U + 2 * U + 15;
            if (!cruiseTo(px - 15 - params(st).hs - 18, 60)) return NIL;
            double HH = pt.eff.speed >= 0 ? 22 : 38, py = st.y;
            double y = jround(py / 15) * 15;
            y = std::min(std::max(y, HH), std::max(HH, maxY));
            if (std::fabs(y - py) > 30) y = py;
            W.add(mk::portal(pt.id, px, y, pt.eff)); lastX = px;
        }
        if (!cruiseTo(lastX + 15 + params(st).hs + 4, 60)) return NIL;
        frontier = std::max(frontier, lastX + 30);
        return x0;
    }
    std::vector<int> pacedModes() const {
        std::vector<int> out;
        for (int m : allowedModes) {
            bool ok = !cfg.mainPacing || m == CUBE || m == SHIP || (d >= 4 && (m == BALL || m == UFO)) || (d >= 6 && m == WAVE) || d >= 7;
            if (ok) out.push_back(m);
        }
        return out.empty() ? allowedModes : out;
    }
    double sectionSeconds(int mode) {
        if (!cfg.mainPacing) return std::max(2.5, R.range(std::max(2.0, cfg.secMin), std::max(cfg.secMin + 0.1, cfg.secMax)));
        auto P = profileFor(d);
        double avg = 60.0 / P.changesPerMin;
        double mean = mode == CUBE ? 2 * P.cubeShare * avg : 2 * (1 - P.cubeShare) * avg;
        return std::clamp(mean * R.range(0.6, 1.4), 3.0, 30.0);
    }
    Spec nextSpec() {
        auto P = profileFor(d); auto modes = pacedModes();
        double perChange = 1.0 / std::max(0.5, P.changesPerMin);
        std::vector<std::pair<int, double>> cands; std::vector<Spec> specs;
        static const double SHARE[MODE_COUNT] = { 0, 0.30, 0.14, 0.14, 0.10, 0.10, 0.06, 0.06 };
        for (int m : modes) for (int mini = 0; mini < 2; mini++) for (int sp : allowedSpeeds) {
            if (m == st.mode && (bool)mini == st.mini && sp == st.speed) continue;
            double w;
            if (!cfg.mainPacing) w = cfg.modes[m].w > 0 ? cfg.modes[m].w : 1;
            else {
                w = m == CUBE ? (st.mode != CUBE ? (d <= 5 ? 50.0 : 1.5) : 0.0) : SHARE[m] * (st.mode == CUBE ? 4 : 1);
                if ((bool)mini != st.mini) w *= std::min(0.9, P.miniPerMin * perChange * 0.6);
                if (sp != st.speed) w *= std::min(1.0, P.speedPerMin * perChange);
            }
            if (mini && cfg.mini <= 0) w = 0;
            if (sp != st.speed && cfg.speedChange <= 0) w = 0;
            if (w <= 0) continue;
            Spec s; s.mode = m; s.mini = mini; s.speed = sp; s.flip = false;
            if (flying(m) && d >= 5 && cfg.flip > 0 && R.chance(cfg.flip)) s.flip = true;
            specs.push_back(s); cands.push_back({ (int)specs.size() - 1, w });
        }
        if (cands.empty()) { Spec s; s.mode = st.mode == CUBE && modes.size() > 1 ? modes[1] : CUBE; s.speed = st.speed; return s; }
        return specs[R.weighted(cands)];
    }
    void fillSection(double endTick) {
        if (groundMode(st.mode) && st.mode != BALL && st.mode != SPIDER) groundSection(endTick);
        else {
            double secs = std::max(1.0, (endTick - tick) / (double)TPS);
            if (!airSection(st.x + secs * st.vx)) cruiseTo(st.x + 4 * U);
        }
    }

    void run() {
        for (int m = 0; m < MODE_COUNT; m++) if (cfg.modes[m].on) allowedModes.push_back(m);
        if (allowedModes.empty()) allowedModes.push_back(CUBE);
        for (int k = 0; k < 5; k++) if (cfg.speeds[k]) allowedSpeeds.push_back(k);
        if (std::find(allowedSpeeds.begin(), allowedSpeeds.end(), 1) == allowedSpeeds.end()) allowedSpeeds.push_back(1);
        int mode0 = cfg.startMode >= 0 && cfg.startMode < MODE_COUNT ? cfg.startMode : CUBE;
        if (std::find(allowedModes.begin(), allowedModes.end(), mode0) == allowedModes.end()) mode0 = allowedModes[0];
        spec0.mode = mode0; spec0.speed = 1;
        st = newState(spec0);
        colors0 = palette(R, cfg.theme);
        if (cfg.randomScenery) { bgId = R.integer(1, 59); groundId = R.integer(1, 22); }
        else { bgId = cfg.bgId; groundId = cfg.groundId; }
        frontier = 6 * U;
        double totalTicks = std::max(10, cfg.length) * (double)TPS;
        for (int guard = 0; guard < 200; guard++) {
            double endTick = std::min(tick + sectionSeconds(st.mode) * TPS, std::max(tick + 2.0 * TPS, totalTicks));
            Section sec{ st.mode, st.speed, st.mini, st.gs < 0, st.mirror, st.x, 0, tick, 0 };
            fillSection(endTick);
            sec.x1 = st.x; sec.t1 = tick; sections.push_back(sec);
            if (tick >= totalTicks - TPS) break;
            bool moved = false;
            for (int attempt = 0; attempt < 6 && !moved; attempt++) {
                size_t objs0 = W.objs.size(); State st0 = st; size_t hl0 = held.size(); int tick0 = tick; double fr0 = frontier;
                Spec next = nextSpec();
                double tx = transition(next);
                if (!isNil(tx)) {
                    moved = true;
                    if (cfg.colorTriggers) {
                        Pal pal = palette(R, cfg.theme);
                        W.add(mk::colorTrig(tx + 15, 345, 1000, pal.bg));
                        W.add(mk::colorTrig(tx + 15, 375, 1001, pal.gr));
                    }
                } else {
                    for (size_t k = objs0; k < W.objs.size(); k++) W.remove(&W.objs[k]);
                    st = st0; held.resize(hl0); tick = tick0; frontier = fr0;
                }
            }
            if (!moved) cruiseTo(st.x + 4 * U);
        }
        // the end: back on the ground if possible, then a calm runway into the end wall (no end trigger: that one
        // makes the player float away before reaching the wall)
        if (!groundMode(st.mode) || st.gs < 0) {
            Spec s; s.mode = CUBE; s.speed = st.speed; s.mini = false;
            if (std::find(allowedModes.begin(), allowedModes.end(), CUBE) != allowedModes.end()) transition(s);
        }
        cruiseTo(std::max(st.x, frontier) + 4 * U, 60);
        endX = std::floor(st.x / U) * U + 10 * U;
        cruiseTo(endX + 4 * U, 60);
    }

    // ---------------- decoration: classic style (levels 1-9) ----------------
    void decorate() {
        // block tiling, measured from the levels: outline on every open side
        static const std::map<std::string, std::array<int, 4>> AUTOTILE = {
            { "0000", { 1, 0, 0, 0 } }, { "1111", { 5, 0, 0, 0 } }, { "1101", { 2, 0, 0, 1 } }, { "0111", { 2, 0, 0, 0 } },
            { "1110", { 2, 270, 0, 0 } }, { "1011", { 2, 90, 0, 0 } }, { "1010", { 7, 0, 0, 0 } }, { "0101", { 7, 90, 0, 0 } },
            { "0110", { 3, 0, 0, 0 } }, { "0011", { 3, 0, 1, 0 } }, { "1100", { 3, 0, 0, 1 } }, { "1001", { 3, 0, 1, 1 } },
            { "0010", { 6, 0, 0, 0 } }, { "0001", { 6, 90, 0, 0 } }, { "1000", { 6, 0, 0, 1 } }, { "0100", { 6, 270, 0, 0 } },
        };
        std::map<std::pair<int, int>, Obj*> cells;
        std::set<std::pair<int, int>> solid, busy;
        for (auto& o : W.objs) {
            if (o.gone || !o.hasHb) continue;
            std::pair<int, int> c{ colOf(o.x), (int)std::floor(o.y / U) };
            busy.insert(c);
            if (o.cat == SOLID && o.id == BLOCK) { solid.insert(c); cells[c] = &o; }
        }
        auto has = [&](int cx, int cy) { return solid.count({ cx, cy }) > 0; };
        // floating one-block-high platforms: like the early levels, some are built from the plain outlined block
        std::set<std::pair<int, int>> plainRow;
        for (auto& [k, o] : cells) {
            auto [cx, cy] = k;
            if (cy == 0 || has(cx - 1, cy) || plainRow.count(k)) continue;
            int e = cx; bool thin = true;
            while (has(e, cy)) { if (has(e, cy + 1) || has(e, cy - 1)) thin = false; e++; }
            if (thin && e - cx <= 8 && R.chance(0.45)) for (int x = cx; x < e; x++) plainRow.insert({ x, cy });
        }
        if (!cfg.plainBlocks) {
            for (auto& [k, o] : cells) {
                auto [cx, cy] = k;
                std::string sig; sig += has(cx, cy + 1) ? '1' : '0'; sig += has(cx + 1, cy) ? '1' : '0'; sig += has(cx, cy - 1) || cy == 0 ? '1' : '0'; sig += has(cx - 1, cy) ? '1' : '0';
                if (plainRow.count(k)) sig = "0000";
                auto t = AUTOTILE.at(sig); o->vid = t[0]; o->rot = t[1]; o->fx = t[2]; o->fy = t[3];
            }
        }
        if (!cfg.decoration) return;
        double last = endX + 4 * U;
        // the spiky ground silhouettes (18-21), in rows along open ground
        static const int GD_IDS[4] = { 18, 19, 20, 21 }; static const double GD_Y[4] = { 19, 19, 13, 7 };
        for (int c = 2; c * U < last;) {
            bool open = true;
            for (int k = 0; k < 3; k++) if (busy.count({ c + k, 0 }) || has(c + k, 0)) open = false;
            if (open && R.chance(0.22)) {
                int len = R.integer(2, 6);
                for (int k = 0; k < len && !busy.count({ c + k, 0 }); k++) { int t = R.integer(0, 3); W.add(deco(GD_IDS[t], (c + k) * U + 15, GD_Y[t])); }
                c += len + R.integer(2, 6);
            } else c++;
        }
        // rods on top of tall structures
        for (auto& [k, o] : cells) {
            auto [cx, cy] = k;
            if (!has(cx, cy + 1) && cy >= 2 && !busy.count({ cx, cy + 1 }) && R.chance(0.05)) {
                int t = R.integer(0, 2); static const int RID[3] = { ROD_L, ROD_M, ROD_S }; static const double RY[3] = { 21, 14, 7 };
                W.add(deco(RID[t], cx * U + 15, (cy + 1) * U + RY[t]));
            }
        }
        // faces hanging from planks on a short rod, like the stepping stones of the first levels
        for (auto& o : W.objs) {
            if (o.gone || o.id != PLANK) continue;
            int cx = colOf(o.x), cy = (int)std::floor(o.y / U);
            if (cy < 2 || busy.count({ cx, cy - 1 }) || busy.count({ cx, cy - 2 }) || !R.chance(0.35)) continue;
            W.add(deco(ROD_S, o.x, o.y - 12, 0, 1));
            W.add(deco(37, o.x, o.y - 28.2));
        }
        // the end of the level: deco right up to the end wall, so the level is as long as the runway
        W.add(deco(18, endX + 2 * U + 15, 19));
    }

    bool replayAll(int& killer) {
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
        // P1 / P2 colour channels as the main levels set them: the player's colours, blending on (the ground
        // silhouettes and faces use P1 and glow almost white on the background)
        cols += "1_76_2_124_3_175_11_255_12_255_13_255_4_-1_6_1005_5_1_7_1_15_1_18_0_8_1|1_0_2_187_3_187_11_255_12_255_13_255_4_-1_6_1006_5_1_7_1_15_1_18_0_8_1|";
        std::string out = "kS38," + cols + ",kA13,0,kA15,0,kA16,0,kA14,,kA6," + std::to_string(bgId) + ",kA7," + std::to_string(groundId) +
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
    if (cfg.seed.empty()) { std::random_device rd; cfg.seed = std::to_string(rd() % 1000000000u); }
    Gen g(cfg);
    g.run();
    Result res;
    int killer = -1, repairs = 0;
    bool ok = g.replayAll(killer);
    while (!ok && repairs < 60 && killer >= 0) { g.W.remove(g.W.at(killer)); repairs++; ok = g.replayAll(killer); }
    g.decorate();
    ok = g.replayAll(killer);
    res.verified = ok; res.repairs = repairs;
    res.seconds = g.held.size() / (double)TPS;
    for (auto& o : g.W.objs) if (!o.gone) res.objects++;
    {
        State s = newState(g.spec0); std::vector<Obj*> q;
        for (size_t t = 0; t < g.held.size() && !s.dead; t++) {
            res.modeSeconds[s.mode] += 1.0 / TPS;
            if (g.held[t] && (t == 0 || !g.held[t - 1])) { res.modeClicks[s.mode] += 1; res.clicks++; }
            if (cfg.debugDump && t % 3 == 0) res.debugPath.push_back({ s.x, s.y, s.mode, s.mini, g.held[t] != 0 });
            step(s, g.held[t], g.W, 0, q);
        }
    }
    res.startMode = g.spec0.mode; res.startSpeed = g.spec0.speed;
    res.sections = g.sections;
    res.seed = g.cfg.seed;
    for (auto& [k, v] : g.use) res.patternUse.push_back({ k, v });
    if (cfg.debugDump) for (auto& o : g.W.objs) if (!o.gone) {
        const char* cats = "SHOPTTD";
        char c = o.sl == SL_FR ? 'a' : o.sl == SL_FF ? 'b' : o.sl == SL_CR ? 'c' : o.sl == SL_CF ? 'd' : cats[o.cat];
        res.debugObjects.push_back({ o.vid ? o.vid : o.id, c, o.hb.x0, o.hb.y0, o.hb.x1, o.hb.y1, o.r, o.x, o.y });
    }
    res.levelString = g.levelString();
    return res;
}

} // namespace gdgen
