// Random level generator: GD physics measured from the main levels, levels built from gameplay phrases cut from
// the 22 main levels (one consistent block style), verified by replaying the phrases with a bot.
#include "Generator.hpp"
#include "Phrases.hpp"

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

using Seq = std::vector<uint8_t>;
constexpr double NIL = std::numeric_limits<double>::quiet_NaN();
inline bool isNil(double v) { return std::isnan(v); }

// ---------- phrase library (cut from the main levels) ----------
struct PObj { int id; double dx, dy; int rot, fx, fy; char cat; double hx, hy, hw, hh, r; };
struct Phrase {
    int mode = 0, mini = 0, speed = 1, band = 1, level = 0; bool whole = false;
    double len = 0, entryY = 0, entryVy = 0, exitY = 0, phase = 0; int entryGs = 1, exitGs = 1;
    std::vector<std::pair<double, double>> holds;
    std::vector<float> path;            // recorded y every 8 units
    std::vector<PObj> objs;
    bool hasSaw = false, hasSlope = false, hasOrb = false, hasPad = false, hasGravity = false;
};
std::vector<Phrase> const& phrases() {
    static std::vector<Phrase> lib = [] {
        std::vector<Phrase> out;
        for (int i = 0; i < PHRASE_COUNT; i++) {
            std::string line = PHRASES[i];
            size_t a = line.find(';'), b = line.find(';', a + 1), c = line.find(';', b + 1);
            if (a == std::string::npos || b == std::string::npos || c == std::string::npos) continue;
            Phrase p;
            int whole = 0;
            std::sscanf(line.c_str(), "%d,%d,%d,%d,%d,%lf,%lf,%lf,%d,%lf,%d,%lf,%d", &p.mode, &p.mini, &p.speed, &p.band, &whole, &p.len,
                &p.entryY, &p.entryVy, &p.entryGs, &p.exitY, &p.exitGs, &p.phase, &p.level);
            p.whole = whole;
            std::string holds = line.substr(a + 1, b - a - 1), path = line.substr(b + 1, c - b - 1), objs = line.substr(c + 1);
            for (size_t pos = 0; pos < holds.size();) {
                size_t end = holds.find('/', pos); std::string tok = holds.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                double h0, h1; if (std::sscanf(tok.c_str(), "%lf-%lf", &h0, &h1) == 2) p.holds.push_back({ h0, h1 });
                if (end == std::string::npos) break; pos = end + 1;
            }
            for (size_t pos = 0; pos < path.size();) {
                size_t end = path.find(' ', pos); p.path.push_back((float)std::atof(path.substr(pos, end - pos).c_str()));
                if (end == std::string::npos) break; pos = end + 1;
            }
            for (size_t pos = 0; pos < objs.size();) {
                size_t end = objs.find('|', pos); std::string tok = objs.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                PObj o{}; char cat = 'S';
                if (std::sscanf(tok.c_str(), "%d,%lf,%lf,%d,%d,%d,%c,%lf,%lf,%lf,%lf,%lf", &o.id, &o.dx, &o.dy, &o.rot, &o.fx, &o.fy, &cat, &o.hx, &o.hy, &o.hw, &o.hh, &o.r) == 12) {
                    o.cat = cat; p.objs.push_back(o);
                    if (cat == 'H' && o.r > 0) p.hasSaw = true;
                    if (cat == 'L') p.hasSlope = true;
                    if (cat == 'O' || cat == 'B') p.hasOrb = true;
                    if (cat == 'P' || cat == 'Q') p.hasPad = true;
                    if (cat == 'G' || cat == 'B' || cat == 'Q') p.hasGravity = true;
                }
                if (end == std::string::npos) break; pos = end + 1;
            }
            out.push_back(std::move(p));
        }
        return out;
    }();
    return lib;
}

// where a slope's right angle ends up after GD's flip, then clockwise rotation (0 BR, 1 BL, 2 TL, 3 TR)
Slope slopeKind(int rot, int fx, int fy) {
    int c = 0;                                   // an unflipped slope is solid under a diagonal rising to the right
    if (fx) c = c == 0 ? 1 : c == 1 ? 0 : c == 2 ? 3 : 2;
    if (fy) c = c == 0 ? 3 : c == 3 ? 0 : c == 1 ? 2 : 1;
    c = (c + ((rot % 360) + 360) % 360 / 90) % 4;   // clockwise: BR -> BL -> TL -> TR
    return c == 0 ? SL_FR : c == 1 ? SL_FF : c == 2 ? SL_CR : SL_CF;
}

// Pacing measured from the main levels, by difficulty 1..10 (Stereo Madness .. Deadlocked).
struct Profile { double changesPerMin, cubeShare, miniPerMin, speedPerMin; };
Profile profileFor(int d) {
    static const Profile T[10] = {
        { 1.8, 0.77, 0, 0 }, { 1.3, 0.87, 0, 0 }, { 1.45, 0.84, 0, 0 }, { 1.5, 0.87, 0, 0 }, { 2.4, 0.80, 0, 0 },
        { 4.8, 0.37, 0, 0 }, { 7.0, 0.45, 3.5, 2.5 }, { 6.8, 0.48, 6.8, 2.8 }, { 10.2, 0.48, 5.1, 3.4 }, { 10.8, 0.31, 9.6, 10.8 },
    };
    return T[std::clamp(d, 1, 10) - 1];
}

// ---------- generator ----------
struct Gen {
    Config cfg; RNG R; int d; double margin; World W; std::vector<Obj*> Q;
    Seq held; int tick = 0; State st; Spec spec0; Pal colors0;
    std::vector<Section> sections; std::map<std::string, int> use;
    std::vector<int> allowedModes, allowedSpeeds, usedCount;
    double lastEnd = 0;   // x where the last placed phrase ends
    double endX = 0;

    Gen(Config c) : cfg(std::move(c)), R(cfg.seed) {
        d = std::clamp(cfg.difficulty, 1, 10);
        margin = cfg.margin < 0 ? 1.5 : std::max(0.0, cfg.margin * 0.4);   // phrases are proven by a human run; keep a small safety pad
    }

    bool commit(Seq const& seq) {
        State snap = st; size_t hl = held.size(); int tk = tick;
        for (uint8_t h : seq) { step(st, h, W, margin, Q); held.push_back(h ? 1 : 0); tick++; if (st.dead) { st = snap; held.resize(hl); tick = tk; return false; } }
        return true;
    }

    // ---- small controllers ----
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
    bool flying(int m) const { return m == SHIP || m == UFO || m == WAVE || m == SWING; }
    // move ahead to x without touching anything: roll for ground modes, hold a cruising height when flying
    bool cruiseTo(double x, double tgtY = 75) {
        State s = st; Seq seq; Steer m; m.tgt = tgtY;
        for (int i = 0; s.x < x && i < TPS * 8; i++) { int h = steer(s, m, i); step(s, h, W, margin, Q); seq.push_back(h); if (s.dead) return false; }
        return commit(seq);
    }

    // ---- placing a phrase ----
    std::vector<Obj*> place(Phrase const& p, double X0) {
        std::vector<Obj*> added;
        for (auto const& o : p.objs) {
            Obj ob; ob.id = o.id; ob.x = X0 + o.dx; ob.y = o.dy; ob.rot = o.rot; ob.fx = o.fx; ob.fy = o.fy; ob.r = o.r; ob.hasHb = true;
            ob.hb = { ob.x + o.hx, ob.x + o.hx + o.hw, ob.y + o.hy, ob.y + o.hy + o.hh };
            switch (o.cat) {
                case 'S': ob.cat = SOLID; break;
                case 'L': ob.cat = SOLID; ob.sl = slopeKind(o.rot, o.fx, o.fy); break;
                case 'H': ob.cat = HAZARD; break;
                case 'O': case 'B': ob.cat = ORB; break;
                case 'P': case 'Q': ob.cat = PAD; break;
                case 'G': ob.cat = PORTAL; ob.eff.gs = o.id == 11 ? -1 : 1; break;
                default: continue;
            }
            added.push_back(W.add(ob));
        }
        return added;
    }
    // replay the recorded inputs (by x, so it does not matter how fast we arrived), allowing a small timing shift
    bool replay(Phrase const& p, double X0, double shift, Seq& seq) {
        State s = st; seq.clear(); size_t k = 0;
        for (int i = 0; i < TPS * 20; i++) {
            double rel = s.x - X0 + shift;
            if (rel >= p.len) break;
            while (k < p.holds.size() && rel >= p.holds[k].second) k++;
            int h = (k < p.holds.size() && rel >= p.holds[k].first) ? 1 : 0;
            step(s, h, W, margin, Q); seq.push_back(h);
            if (s.dead) return false;
        }
        return s.mode == p.mode;   // a phrase never changes mode on its own
    }
    // follow the recorded path instead (flying modes): forgiving of a slightly different entry
    bool follow(Phrase const& p, double X0, Seq& seq) {
        State s = st; seq.clear(); Steer m;
        for (int i = 0; i < TPS * 20; i++) {
            double rel = s.x - X0;
            if (rel >= p.len) break;
            double look = rel + (s.mode == SHIP ? 24 : s.mode == WAVE ? 6 : 36);
            int idx = std::clamp((int)(look / 8), 0, (int)p.path.size() - 1);
            m.tgt = p.path.empty() ? 75 : p.path[idx];
            int h = steer(s, m, i);
            step(s, h, W, margin, Q); seq.push_back(h);
            if (s.dead) return false;
        }
        return true;
    }
    bool groundMode2(int m) const { return m == CUBE || m == ROBOT || m == BALL || m == SPIDER; }
    // get the player into the phrase's starting state, then return where the phrase must start
    bool prepare(Phrase const& p, double& X0) {
        double hs = params(st).hs;
        double minX = std::max(st.x + 6, lastEnd + 12);
        if (groundMode2(st.mode)) {
            if (p.entryGs != st.gs) return false;
            // settle onto the floor (or the ceiling for an upside-down ball/spider)
            State s = st; Seq seq;
            double target = st.gs > 0 ? hs : bound(st.mode) - hs;
            for (int i = 0; i < TPS * 3 && !(s.grounded && std::fabs(s.y - target) < 0.6); i++) { step(s, 0, W, margin, Q); seq.push_back(0); if (s.dead) return false; }
            if (!(s.grounded && std::fabs(s.y - target) < 0.6)) return false;
            if (!commit(seq)) return false;
            minX = std::max(minX, st.x + 6);
            // a little flat ground before the next phrase, like the gaps in the main levels
            minX += R.weighted<double>({ { 0, 0.45 }, { 15, 0.3 }, { 30, 0.17 }, { 50, 0.08 } });
        } else {
            if (p.entryGs != st.gs) return false;
            State s = st; Seq seq; Steer m; m.tgt = p.entryY;
            double tol = st.mode == SHIP ? 8 : st.mode == WAVE ? 4 : 18;
            int stable = 0;
            for (int i = 0; i < TPS * 4; i++) {
                int h = steer(s, m, i); step(s, h, W, margin, Q); seq.push_back(h);
                if (s.dead) return false;
                bool calm = st.mode == WAVE || std::fabs(s.vy) < 140;   // the wave always moves diagonally
                stable = std::fabs(s.y - p.entryY) < tol && calm ? stable + 1 : 0;
                if (stable > (st.mode == WAVE ? 0 : 12) && s.x >= minX) break;
            }
            if (stable <= (st.mode == WAVE ? 0 : 12)) return false;
            if (!commit(seq)) return false;
            minX = std::max(minX, st.x + 2);
        }
        X0 = p.phase + U * std::ceil((minX - p.phase) / U);   // keep RobTop's grid alignment
        // ride up to the start without touching anything
        State s = st; Seq seq; Steer m; m.tgt = groundMode2(st.mode) ? 75 : p.entryY;
        for (int i = 0; s.x + s.vx * DT < X0 && i < TPS * 4; i++) { int h = steer(s, m, i); step(s, h, W, margin, Q); seq.push_back(h); if (s.dead) return false; }
        return commit(seq);
    }
    bool tryPhrase(int idx) {
        auto const& p = phrases()[idx];
        size_t objs0 = W.objs.size(); State snapSt = st; size_t hl = held.size(); int tk = tick; double snapEnd = lastEnd;
        auto undo = [&](std::vector<Obj*> const& added) { for (Obj* o : added) W.remove(o); st = snapSt; held.resize(hl); tick = tk; lastEnd = snapEnd; (void)objs0; };
        double X0;
        if (!prepare(p, X0)) { undo({}); use[std::string("~prepare failed ") + MODE_NAMES[p.mode]]++; return false; }
        // the phrase must not overlap anything already placed
        std::vector<Obj*> tmp;
        for (Obj* o : W.query(X0 - 6, X0 + p.len + 6, tmp)) if (!o->gone && o->cat != TRIGGER && o->hb.x1 > X0 - 6) { undo({}); use["~overlap"]++; return false; }
        auto added = place(p, X0);
        Seq seq; bool ok = false;
        static const double SHIFTS[] = { 0, -2, 2, -4, 4, -7, 7, -11, 11 };
        for (double sh : SHIFTS) if (replay(p, X0, sh, seq)) { ok = true; break; }   // your recorded inputs (a wave just runs a few units off, in parallel)
        if (!ok && flying(st.mode)) ok = follow(p, X0, seq);                      // else track the recorded line
        if (!ok || !commit(seq)) { undo(added); use[std::string("~replay failed ") + MODE_NAMES[p.mode]]++; return false; }
        lastEnd = X0 + p.len;
        usedCount[idx]++;
        use[std::string(MODE_NAMES[p.mode]) + " phrase (level " + std::to_string(p.level) + ")"]++;
        return true;
    }
    bool phraseAllowed(Phrase const& p) const {
        auto& F = cfg.features;
        if (p.band > d + 1) return false;
        if (p.level == 22) return false;   // Dash moves its layout with triggers: the saved positions are not what you play
        if (p.hasSaw && !F.saws) return false;
        if (p.hasSlope && !cfg.slopes) return false;
        if (p.hasOrb && !(F.orbYellow || F.orbPink)) return false;
        if (p.hasPad && !(F.padYellow || F.padPink)) return false;
        if (p.hasGravity && !F.gravity) return false;
        return true;
    }
    int countFor(int mode, bool mini, int speed) const {
        int n = 0;
        for (auto const& p : phrases()) if (p.mode == mode && p.mini == (int)mini && p.speed == speed && phraseAllowed(p)) n++;
        return n;
    }
    bool pickAndPlace(bool first) {
        std::vector<std::pair<int, double>> pool;
        auto const& lib = phrases();
        for (int i = 0; i < (int)lib.size(); i++) {
            auto const& p = lib[i];
            if (p.mode != st.mode || p.mini != (int)st.mini || p.speed != st.speed || !phraseAllowed(p) || p.entryGs != st.gs || usedCount[i]) continue;
            double w = std::exp(-0.8 * std::abs(p.band - d));
            if (p.whole && !first) w *= 0.3;
            pool.push_back({ i, w });
        }
        for (int a = 0; a < 8 && !pool.empty(); a++) {
            double tot = 0; for (auto& pw : pool) tot += pw.second; if (tot <= 0) break;
            int idx = R.weighted(pool);
            if (tryPhrase(idx)) return true;
            for (auto& pw : pool) if (pw.first == idx) pw.second = 0;
        }
        return false;
    }
    bool firstPlaced = false;
    bool tryFirstPhrase() { firstPlaced = pickAndPlace(true); return firstPlaced; }
    // fill one section with phrases
    void section(double endTick) {
        bool first = !firstPlaced; firstPlaced = false;
        while (tick < endTick || first) {
            if (!pickAndPlace(first)) break;   // nothing else fits this state: end the section here, no empty filler
            first = false;
        }
        if (first) cruiseTo(st.x + 4 * U);    // only at the very start of a level
    }

    // ---- portals between sections ----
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
        // the flying area is centred on the portal: keep portals low so it sits on the ground, like our phrases expect
        double maxY = (next.mode == BALL || next.mode == SPIDER) ? 125 : 155;
        if (!cruiseTo(std::max(st.x, lastEnd) + 2 * U, 60)) return NIL;
        double lastX = 0, x0 = st.x;
        for (size_t j = 0; j < list.size(); j++) {
            auto& pt = list[j];
            double px = std::floor(st.x / U) * U + 2 * U + 15;
            if (!cruiseTo(px - 15 - params(st).hs - 18, 60)) return NIL;
            double HH = pt.eff.speed >= 0 ? 22 : 38, py = st.y;
            double y = jround(py / 15) * 15;
            y = std::min(std::max(y, HH), std::max(HH, maxY));
            if (std::fabs(y - py) > 30) y = py;
            W.add(mk::portal(pt.id, px, y, pt.eff)); lastX = px;
        }
        if (!cruiseTo(lastX + 15 + params(st).hs + 4, 60)) return NIL;
        lastEnd = std::max(lastEnd, lastX + 30);
        return x0;
    }

    // ---- pacing ----
    std::vector<int> pacedModes() const {
        std::vector<int> out;
        for (int m : allowedModes) {
            bool ok = !cfg.mainPacing || m == CUBE || m == SHIP || (d >= 6 && (m == BALL || m == UFO || m == WAVE)) || d >= 7;
            if (ok) out.push_back(m);
        }
        return out.empty() ? allowedModes : out;
    }
    double sectionSeconds(int mode) {
        if (!cfg.mainPacing) return std::max(2.5, R.range(std::max(2.0, cfg.secMin), std::max(cfg.secMin + 0.1, cfg.secMax)));
        auto P = profileFor(d);
        double avg = 60.0 / P.changesPerMin;
        double mean = mode == CUBE ? 2 * P.cubeShare * avg : 2 * (1 - P.cubeShare) * avg;
        return std::max(2.0, mean * R.range(0.6, 1.4));
    }
    Spec nextSpec() {
        auto P = profileFor(d); auto modes = pacedModes();
        double perChange = 1.0 / std::max(0.5, P.changesPerMin);
        // candidate states, each only if the library has phrases for it
        std::vector<std::pair<int, double>> cands; std::vector<Spec> specs;
        static const double SHARE[MODE_COUNT] = { 0, 0.25, 0.14, 0.12, 0.10, 0.10, 0.06, 0.06 };
        for (int m : modes) for (int mini = 0; mini < 2; mini++) for (int sp : allowedSpeeds) {
            if (m == st.mode && (bool)mini == st.mini && sp == st.speed) continue;
            int n = countFor(m, mini, sp); if (n < 2) continue;
            double w;
            if (!cfg.mainPacing) w = 1;
            else {
                w = m == CUBE ? (st.mode != CUBE ? (d <= 5 ? 50.0 : 1.5) : 0.0) : SHARE[m] * (st.mode == CUBE ? 4 : 1);
                if ((bool)mini != st.mini) w *= std::min(0.9, P.miniPerMin * perChange * 0.6);
                if (sp != st.speed) w *= std::min(1.0, P.speedPerMin * perChange) * (cfg.speedChange > 0 ? 1 : 0);
                if (mini && cfg.mini <= 0) w = 0;
            }
            w *= std::min(1.0, n / 3.0);     // states with very few phrases come up less (they would repeat)
            if (w <= 0) continue;
            Spec s; s.mode = m; s.mini = mini; s.speed = sp; s.flip = false;
            if (flying(m) && d >= 5 && cfg.flip > 0 && R.chance(cfg.flip)) s.flip = true;
            specs.push_back(s); cands.push_back({ (int)specs.size() - 1, w });
        }
        if (cands.empty()) { Spec s; s.mode = CUBE; s.speed = st.speed; return s; }
        return specs[R.weighted(cands)];
    }

    void run() {
        for (int m = 0; m < MODE_COUNT; m++) if (cfg.modes[m].on) allowedModes.push_back(m);
        if (allowedModes.empty()) allowedModes.push_back(CUBE);
        for (int k = 0; k < 5; k++) if (cfg.speeds[k]) allowedSpeeds.push_back(k);
        if (std::find(allowedSpeeds.begin(), allowedSpeeds.end(), 1) == allowedSpeeds.end()) allowedSpeeds.push_back(1);
        usedCount.assign(phrases().size(), 0);
        int mode0 = cfg.startMode >= 0 && cfg.startMode < MODE_COUNT && countFor(cfg.startMode, false, 1) ? cfg.startMode : CUBE;
        spec0.mode = mode0; spec0.speed = 1; spec0.mini = false; spec0.flip = false; spec0.mirror = false;
        st = newState(spec0);
        colors0 = palette(R, cfg.theme);
        lastEnd = 4 * U;
        double totalTicks = std::max(10, cfg.length) * (double)TPS;
        for (int guard = 0; guard < 200; guard++) {
            double endTick = std::min(tick + sectionSeconds(st.mode) * TPS, std::max(tick + 2.0 * TPS, totalTicks));
            Section sec{ st.mode, st.speed, st.mini, st.gs < 0, st.mirror, st.x, 0, tick, 0 };
            section(endTick);
            sec.x1 = st.x; sec.t1 = tick; sections.push_back(sec);
            if (tick >= totalTicks - TPS) break;
            // a portal only stays if the first phrase after it fits; otherwise undo it and try another state
            bool moved = false;
            for (int attempt = 0; attempt < 6 && !moved; attempt++) {
                size_t objs0 = W.objs.size(); State st0 = st; size_t hl0 = held.size(); int tick0 = tick; double end0 = lastEnd;
                Spec next = nextSpec();
                double tx = transition(next);
                if (!isNil(tx) && tryFirstPhrase()) {
                    moved = true;
                    if (cfg.colorTriggers) {
                        Pal pal = palette(R, cfg.theme);
                        W.add(mk::colorTrig(tx + 15, 345, 1000, pal.bg));
                        W.add(mk::colorTrig(tx + 15, 375, 1001, pal.gr));
                    }
                } else {
                    for (size_t k = objs0; k < W.objs.size(); k++) W.remove(&W.objs[k]);
                    st = st0; held.resize(hl0); tick = tick0; lastEnd = end0;
                }
            }
            if (!moved) cruiseTo(st.x + 4 * U);
        }
        // runway and the end of the level
        cruiseTo(std::max(st.x, lastEnd) + 6 * U, 60);
        endX = std::floor(st.x / U) * U + 4 * U + 15;
        W.add(mk::trig(END, endX, 105));
        cruiseTo(endX + 6 * U, 60);
    }

    // ---------- block style: every block of a level in one set, edges and corners fitted ----------
    void decorate() {
        static const std::map<std::string, std::array<int, 4>> AUTOTILE = {
            { "0000", { 1, 0, 0, 0 } }, { "1111", { 5, 0, 0, 0 } }, { "1101", { 2, 0, 0, 1 } }, { "0111", { 2, 0, 0, 0 } },
            { "1110", { 2, 270, 0, 0 } }, { "1011", { 2, 90, 0, 0 } }, { "1010", { 7, 0, 0, 0 } }, { "0101", { 7, 90, 0, 0 } },
            { "0110", { 3, 0, 0, 0 } }, { "0011", { 3, 0, 1, 0 } }, { "1100", { 3, 0, 0, 1 } }, { "1001", { 3, 0, 1, 1 } },
            { "0010", { 6, 0, 0, 0 } }, { "0001", { 6, 90, 0, 0 } }, { "1000", { 6, 180, 0, 0 } }, { "0100", { 6, 270, 0, 0 } },
        };
        if (cfg.plainBlocks) return;
        std::map<std::pair<int, int>, Obj*> cells; std::set<std::pair<int, int>> solidCells;
        auto cellOf = [](double v) { return (int)std::floor(v / U); };
        for (auto& o : W.objs) {
            if (o.gone || o.cat != SOLID) continue;
            bool full = o.id == BLOCK && std::fabs(o.hb.x1 - o.hb.x0 - 30) < 0.5 && std::fabs(o.hb.y1 - o.hb.y0 - 30) < 0.5;
            bool aligned = std::fabs(std::fmod(o.x - 15, U)) < 0.5 && std::fabs(std::fmod(o.y - 15 + 3000, U)) < 0.5;
            std::pair<int, int> c{ cellOf(o.x), cellOf(o.y) };
            if (o.sl || (o.hb.x1 - o.hb.x0 >= 29 && o.hb.y1 - o.hb.y0 >= 29)) solidCells.insert(c);
            if (full && aligned) cells[c] = &o;
        }
        auto has = [&](int cx, int cy) { return solidCells.count({ cx, cy }) > 0; };
        for (auto& [k, o] : cells) {
            auto [cx, cy] = k;
            std::string sig; sig += has(cx, cy + 1) ? '1' : '0'; sig += has(cx + 1, cy) ? '1' : '0'; sig += has(cx, cy - 1) ? '1' : '0'; sig += has(cx - 1, cy) ? '1' : '0';
            // a block resting on the ground counts as connected below
            if (cy == 0) sig[2] = '1';
            auto t = AUTOTILE.at(sig); o->vid = t[0]; o->rot = t[1]; o->fx = t[2]; o->fy = t[3];
        }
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
        std::string out = "kS38," + cols + ",kA13,0,kA15,0,kA16,0,kA14,,kA6," + std::to_string(cfg.bgId) + ",kA7," + std::to_string(cfg.groundId) +
            ",kA17,0,kA18,0,kS39,0,kA2," + std::to_string(spec0.mode) + ",kA3," + (spec0.mini ? "1" : "0") + ",kA8,0,kA4," + std::to_string(SPEED_HEADER[spec0.speed]) +
            ",kA9,0,kA10,0,kA11," + (spec0.flip && !groundMode(spec0.mode) ? "1" : "0") + ";";
        out.reserve(W.objs.size() * 40);
        for (auto& o : W.objs) {
            if (o.gone) continue;
            out += "1," + std::to_string(o.vid ? o.vid : o.id) + ",2," + fmt(o.x) + ",3," + fmt(o.y + 90 - 90);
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
