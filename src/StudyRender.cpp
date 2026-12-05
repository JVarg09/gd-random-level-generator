// Study tools that produce pictures:
//  - object atlas: every object ID from the editor toolbox, rendered with the game's own sprites on labelled sheets
//  - sprite export / live sprites: every object's pieces on transparent sheets, for drawing levels outside the game
#include "Study.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/EffectGameObject.hpp>
#include <Geode/binding/AnimatedGameObject.hpp>
#include <Geode/binding/CCSpritePart.hpp>
#include <Geode/binding/CCPartAnimSprite.hpp>
#include <Geode/binding/CCAnimatedSprite.hpp>
#include <Geode/binding/ObjectToolbox.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/binding/UILayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include <fstream>
#include <set>

using namespace geode::prelude;

namespace study {
namespace {

// Renders `node` (laid out in a wPts x hPts point area) into an image of pxW x pxH pixels. Caller releases the image.
CCImage* renderNode(CCNode* node, float wPts, float hPts, int pxW, int pxH, ccColor4F clear) {
    float csf = CCDirector::get()->getContentScaleFactor();
    auto rt = CCRenderTexture::create((int)std::ceil(pxW / csf), (int)std::ceil(pxH / csf), kCCTexture2DPixelFormat_RGBA8888);
    if (!rt) return nullptr;
    rt->beginWithClear(clear.r, clear.g, clear.b, clear.a);
    // map the point area onto the whole texture, whatever its pixel size
    kmGLMatrixMode(KM_GL_PROJECTION);
    kmGLLoadIdentity();
    kmMat4 ortho;
    kmMat4OrthographicProjection(&ortho, 0, wPts, 0, hPts, -1024, 1024);
    kmGLMultMatrix(&ortho);
    kmGLMatrixMode(KM_GL_MODELVIEW);
    kmGLLoadIdentity();
    node->visit();
    rt->end();
    return rt->newCCImage(true);
}



// Objects made with createWithKey outside a level are missing the per-ID setup the level loader gives them
// (object type, colour sprite, default colours and layers). customSetup() is that per-ID setup; it is only run
// when a probe shows createWithKey left it out, so it is never applied twice.
int s_setupMode = -1; // -1 unknown, 0 not needed, 1 call customSetup

// Crash breadcrumbs: "<id> <step>" is written (and flushed) before each risky step, so after a hard crash
// the next run knows which object and which step killed the game.
std::filesystem::path s_markFile;
void mark(int id, int step) {
    if (s_markFile.empty()) return;
    std::ofstream f(s_markFile, std::ios::trunc);
    f << id << " " << step << std::flush;
}

// reads the breadcrumb a crashed run left behind: adds the object to the skip list and logs the step
void recoverFromCrash(std::filesystem::path const& dir, std::set<int>& skip) {
    std::ifstream cur(dir / "_current.txt");
    std::string line;
    if (std::getline(cur, line) && !line.empty()) {
        int bad = std::atoi(line.c_str());
        std::ofstream(dir / "_skip.txt", std::ios::app) << bad << "\n";
        std::ofstream(dir / "_crashes.txt", std::ios::app) << line << "\n";
        log::warn("Object {} crashed last time (id step: {}), skipping it", bad, line);
    }
    cur.close();
    std::ifstream sk(dir / "_skip.txt");
    int id;
    while (sk >> id) skip.insert(id);
}

GameObject* makeObject(int id) {
    if (s_setupMode < 0) {
        s_setupMode = 0;
        mark(8, 0);
        auto probe = GameObject::createWithKey(8); // spike: must come out as a hazard
        int before = probe ? (int)probe->m_objectType : -1;
        int after = before;
        if (probe && before != 2) {
            probe->customSetup();
            after = (int)probe->m_objectType;
            if (after == 2) s_setupMode = 1;
        }
        std::ofstream(folder() / "object_setup.txt", std::ios::trunc)
            << "spike type after createWithKey: " << before << "\nafter customSetup: " << after << "\nmode: " << s_setupMode << "\n";
    }
    mark(id, 1);
    auto obj = GameObject::createWithKey(id);
    mark(id, 2);
    // triggers, orbs, pads, portals and coins (EffectGameObject) crash in customSetup outside a level, and their
    // look does not depend on it, so they keep the plain createWithKey setup
    if (obj && s_setupMode == 1 && !typeinfo_cast<EffectGameObject*>(obj)) obj->customSetup();
    mark(id, 3);
    return obj;
}

// ---------------------------------------------------------------- object atlas

constexpr int COLS = 10, ROWS = 10, PER_SHEET = COLS * ROWS;
constexpr float CELL = 64.f;        // points per cell (a block is 30 points)
constexpr int PX_PER_POINT = 2;      // output resolution: a block is 60 px wide

ccColor4F rgba(int r, int g, int b, float a = 1.f) { return { r / 255.f, g / 255.f, b / 255.f, a }; }

ccColor4F hitboxColor(int type) {
    switch (type) {
        case 0: return rgba(0, 255, 90);                      // solid
        case 25: return rgba(0, 255, 90);                     // slope
        case 2: case 47: return rgba(255, 40, 40);            // hazard
        case 7: return rgba(0, 0, 0, 0);                      // decoration: no hitbox
        default: return rgba(255, 230, 0);                    // portals, orbs, pads, triggers...
    }
}

void outlineRect(CCDrawNode* d, CCPoint c, float w, float h, ccColor4F col) {
    CCPoint v[4] = { { c.x - w / 2, c.y - h / 2 }, { c.x + w / 2, c.y - h / 2 }, { c.x + w / 2, c.y + h / 2 }, { c.x - w / 2, c.y + h / 2 } };
    d->drawPolygon(v, 4, rgba(0, 0, 0, 0), 0.35f, col);
}

void outlineCircle(CCDrawNode* d, CCPoint c, float r, ccColor4F col) {
    CCPoint v[32];
    for (int i = 0; i < 32; i++) v[i] = ccp(c.x + r * std::cos(i * 6.2831853f / 32), c.y + r * std::sin(i * 6.2831853f / 32));
    d->drawPolygon(v, 32, rgba(0, 0, 0, 0), 0.35f, col);
}

class AtlasJob : public CCObject {
public:
    std::vector<std::pair<int, std::string>> keys;
    std::set<int> skip;
    std::filesystem::path dir;
    std::ofstream csv;
    size_t next = 0;
    int sheet = 0, done = 0;
    bool hitboxes = true;
    Notification* note = nullptr;

    static void start() {
        auto job = new AtlasJob();
        if (!job->init()) { delete job; return; }
        CCScheduler::get()->scheduleSelector(schedule_selector(AtlasJob::step), job, 0.f, false);
        // the scheduler retains the job; drop our reference
        job->release();
    }

    bool init() {
        dir = folder() / "atlas";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);

        // an object that crashed the game during the previous run is skipped from now on
        recoverFromCrash(dir, skip);
        s_markFile = dir / "_current.txt";

        auto tb = ObjectToolbox::sharedState();
        if (!tb) return false;
        for (auto const& [id, frame] : tb->m_allKeys) keys.emplace_back(id, frame);
        std::sort(keys.begin(), keys.end());
        hitboxes = Mod::get()->getSettingValue<bool>("atlas-hitboxes");

        csv.open(dir / "atlas.csv", std::ios::binary | std::ios::trunc);
        csv << "id,frame,type,sheet,cell,col,row,render_scale,size_w,size_h,hitbox_w,hitbox_h,hitbox_dx,hitbox_dy,radius,color_sprite,status\n";

        note = Notification::create(fmt::format("Object atlas: 0 / {}", keys.size()), NotificationIcon::Loading, 0.f);
        note->retain();
        note->show();
        return true;
    }

    void finish() {
        CCScheduler::get()->unscheduleSelector(schedule_selector(AtlasJob::step), this);
        csv.close();
        std::error_code ec;
        std::filesystem::remove(dir / "_current.txt", ec);
        s_markFile.clear();
        if (note) {
            note->setString(fmt::format("Object atlas done: {} objects on {} sheets", done, sheet));
            note->setIcon(NotificationIcon::Success);
            note->setTime(4.f);
            note->release();
            note = nullptr;
        }
    }

    void step(float) {
        if (next >= keys.size()) { finish(); return; }

        auto root = CCNode::create();
        float W = COLS * CELL, H = ROWS * CELL + 14.f;
        root->setContentSize({ W, H });

        // GD's default editor background colour, which object art is drawn to be seen on
        auto bg = CCLayerColor::create(ccc4(40, 125, 255, 255), W, H);
        root->addChild(bg, -10);

        auto grid = CCDrawNode::create();
        root->addChild(grid, -5);
        auto boxes = CCDrawNode::create();
        root->addChild(boxes, 10);

        int firstId = keys[next].first, lastId = firstId;
        for (int cell = 0; cell < PER_SHEET && next < keys.size(); next++) {
            auto [id, frame] = keys[next];
            int col = cell % COLS, row = cell / COLS;
            CCPoint c = { col * CELL + CELL / 2, H - 14.f - row * CELL - CELL / 2 - 4.f };
            std::string status = "ok";
            float scale = 1.f, sw = 0, sh = 0, hw = 0, hh = 0, hdx = 0, hdy = 0, rad = 0;
            int type = -1;
            bool colorSpr = false;

            if (skip.contains(id)) {
                status = "skipped";
            } else {
                                auto obj = makeObject(id);
                if (!obj) {
                    status = "null";
                } else {
                    type = (int)obj->m_objectType;
                    if (obj->m_colorSprite && !obj->m_colorSprite->getParent()) obj->addColorSpriteToSelf();
                    colorSpr = obj->m_colorSprite != nullptr;
                    if (obj->m_glowSprite && obj->m_glowSprite->getParent() == obj) obj->m_glowSprite->setVisible(false);

                    // hitbox at scale 1, centred on the cell, before any display scaling
                    // (measured at the origin: the cached rect does not follow setPosition outside a level)
                    obj->setPosition({ 0, 0 });
                    auto const& r = obj->getObjectRect();
                    hw = r.size.width; hh = r.size.height;
                    hdx = r.getMidX(); hdy = r.getMidY();
                    if (std::abs(hdx) > 60 || std::abs(hdy) > 60) { hdx = 0; hdy = 0; }
                    rad = obj->m_objectRadius;
                    obj->setPosition(c);

                    auto cs = obj->getContentSize();
                    sw = cs.width; sh = cs.height;
                    if (obj->m_colorSprite) {
                        auto cc = obj->m_colorSprite->getContentSize();
                        sw = std::max(sw, cc.width); sh = std::max(sh, cc.height);
                    }
                    float fit = CELL - 14.f;
                    float big = std::max({ sw, sh, hw, hh, rad * 2 });
                    if (big > fit) scale = fit / big;
                    obj->setScale(scale);
                    root->addChild(obj, 0);

                    if (hitboxes && type != 7) {
                        auto col4 = hitboxColor(type);
                        if (rad > 0) outlineCircle(boxes, { c.x + hdx * scale, c.y + hdy * scale }, rad * scale, rgba(255, 40, 40));
                        else if (hw > 0 && hh > 0) outlineRect(boxes, { c.x + hdx * scale, c.y + hdy * scale }, hw * scale, hh * scale, col4);
                    }
                }
            }

            // label: id (and scale when shrunk), top-left of the cell
            auto label = CCLabelBMFont::create(
                scale < 0.999f ? fmt::format("{} x{:.2f}", id, scale).c_str() : fmt::format("{}", id).c_str(), "chatFont.fnt");
            label->setAnchorPoint({ 0, 1 });
            label->setScale(0.42f);
            label->setPosition({ col * CELL + 2.f, H - 14.f - row * CELL - 1.f });
            if (status != "ok") label->setColor({ 255, 120, 120 });
            root->addChild(label, 20);

            // cell border
            CCPoint v[4] = { { col * CELL, H - 14.f - row * CELL }, { (col + 1) * CELL, H - 14.f - row * CELL },
                             { (col + 1) * CELL, H - 14.f - (row + 1) * CELL }, { col * CELL, H - 14.f - (row + 1) * CELL } };
            grid->drawPolygon(v, 4, rgba(0, 0, 0, 0), 0.25f, rgba(0, 40, 120));

            csv << fmt::format("{},{},{},{},{},{},{},{:.3f},{:.1f},{:.1f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{},{}\n", id, frame, type,
                sheet, cell, col, row, scale, sw, sh, hw, hh, hdx, hdy, rad, colorSpr ? 1 : 0, status);
            lastId = id;
            cell++;
            done += status == "ok";
        }

        auto title = CCLabelBMFont::create(
            fmt::format("sheet {}  ids {}-{}   green = solid  red = hazard  yellow = other hitbox", sheet, firstId, lastId).c_str(), "chatFont.fnt");
        title->setAnchorPoint({ 0, 0.5f });
        title->setScale(0.45f);
        title->setPosition({ 3.f, H - 7.f });
        root->addChild(title, 20);

        auto img = renderNode(root, W, H, (int)(W * PX_PER_POINT), (int)(H * PX_PER_POINT), rgba(0, 0, 0));
        if (img) {
            img->saveToFile((dir / fmt::format("atlas_{:02}.png", sheet)).string().c_str(), true);
            img->release();
        }
        csv.flush();
        sheet++;
        if (note) note->setString(fmt::format("Object atlas: {} / {}", next, keys.size()));
    }
};


// ---------------------------------------------------------------- sprite stamps
// Every object drawn on its own, untinted, at 4 px per level unit, on transparent sheets: one sheet with the
// base layer (the main sprite and its children) and a matching sheet with the detail layer (the colour sprite),
// so an outside renderer can tint each layer with the level's colour channels the way the game does.
// The sheets hold premultiplied alpha (straight from the GPU).

constexpr float PPU = 4.f;           // pixels per level unit (the game's UHD textures are 120 px per block)
constexpr float PAGE = 1024.f;       // page size in units -> 4096 px
constexpr float PAD = 1.5f;          // units of empty space around each stamp
constexpr float MAX_STAMP = 256.f;   // bigger objects are scaled down to fit this many units

// bounding box of everything visible under `n` (in world space; the object is not in a scene, so world = parent chain)
void visualBounds(CCNode* n, CCNode* skip, CCRect& out, bool& any) {
    if (!n || n == skip || !n->isVisible()) return;
    auto cs = n->getContentSize();
    if (cs.width > 0.01f && cs.height > 0.01f && typeinfo_cast<CCSprite*>(n)) {
        auto r = CCRectApplyAffineTransform(CCRect(0, 0, cs.width, cs.height), n->nodeToWorldTransform());
        if (!any) { out = r; any = true; }
        else {
            float x0 = std::min(out.getMinX(), r.getMinX()), y0 = std::min(out.getMinY(), r.getMinY());
            float x1 = std::max(out.getMaxX(), r.getMaxX()), y1 = std::max(out.getMaxY(), r.getMaxY());
            out = CCRect(x0, y0, x1 - x0, y1 - y0);
        }
    }
    if (auto ch = n->getChildren()) {
        for (auto c : CCArrayExt<CCNode*>(ch)) visualBounds(c, skip, out, any);
    }
}

class StampJob : public CCObject {
public:
    std::vector<std::pair<int, std::string>> keys;
    std::set<int> skip;
    std::filesystem::path dir;
    std::ofstream csv;
    size_t next = 0;
    int page = 0, done = 0;
    Notification* note = nullptr;

    // current page
    CCNode* baseRoot = nullptr;
    CCNode* detailRoot = nullptr;
    float shelfX = 0, shelfY = 0, shelfH = 0;   // in units, y measured from the top of the page
    std::string pending;                        // csv rows of the current page

    static void start() {
        auto job = new StampJob();
        if (!job->init()) { delete job; return; }
        CCScheduler::get()->scheduleSelector(schedule_selector(StampJob::step), job, 0.f, false);
        job->release();
    }

    bool init() {
        dir = folder() / "sprites";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        recoverFromCrash(dir, skip);
        s_markFile = dir / "_current.txt";
        auto tb = ObjectToolbox::sharedState();
        if (!tb) return false;
        for (auto const& [id, frame] : tb->m_allKeys) keys.emplace_back(id, frame);
        std::sort(keys.begin(), keys.end());

        csv.open(dir / "sprites.csv", std::ios::binary | std::ios::trunc);
        // x, y, w, h: the stamp's rectangle on the page in pixels (y from the top)
        // ax, ay: where the object's position lies inside the stamp, in pixels from the stamp's left / bottom edge
        // scale: 1 unless the object was shrunk to fit; pixels per unit = 4 * scale
        csv << "id,frame,type,page,x,y,w,h,ax,ay,scale,has_detail,detail_z,base_color,detail_color,z_layer,z_order,"
               "color_zlayer_related,high_detail,status,offset_x,offset_y,object_black,detail_black\n";
        newPage();
        note = Notification::create(fmt::format("Exporting sprites: 0 / {}", keys.size()), NotificationIcon::Loading, 0.f);
        note->retain();
        note->show();
        return true;
    }

    void newPage() {
        if (baseRoot) baseRoot->release();
        if (detailRoot) detailRoot->release();
        baseRoot = CCNode::create();
        detailRoot = CCNode::create();
        baseRoot->retain();
        detailRoot->retain();
        shelfX = shelfY = shelfH = 0;
        pending.clear();
    }

    void flushPage() {
        if (pending.empty()) return;
        int px = (int)(PAGE * PPU);
        mark(-1, 100 + page); // rendering a page
        auto base = renderNode(baseRoot, PAGE, PAGE, px, px, { 0, 0, 0, 0 });
        auto detail = renderNode(detailRoot, PAGE, PAGE, px, px, { 0, 0, 0, 0 });
        auto save = [](CCImage* img, std::filesystem::path f) {
            if (!img) return;
            // saved on the main thread: cocos' file helpers are not thread-safe, and saving in the background
            // corrupted the game's memory while the next level was loading
            img->saveToFile(f.string().c_str(), false);
            img->release();
        };
        save(base, dir / fmt::format("base_{:02}.png", page));
        save(detail, dir / fmt::format("detail_{:02}.png", page));
        csv << pending;
        csv.flush();
        page++;
        newPage();
    }

    void finish() {
        flushPage();
        CCScheduler::get()->unscheduleSelector(schedule_selector(StampJob::step), this);
        csv.close();
        if (baseRoot) { baseRoot->release(); baseRoot = nullptr; }
        if (detailRoot) { detailRoot->release(); detailRoot = nullptr; }
        std::error_code ec;
        std::filesystem::remove(dir / "_current.txt", ec);
        s_markFile.clear();
        if (note) {
            note->setString(fmt::format("Sprites exported: {} objects on {} pages", done, page));
            note->setIcon(NotificationIcon::Success);
            note->setTime(4.f);
            note->release();
            note = nullptr;
        }
    }

    void row(int id, std::string const& frame, int type, std::string_view status) {
        pending += fmt::format("{},{},{},-1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,{},0,0,0,0\n", id, frame, type, status);
    }

    void step(float) {
        for (int n = 0; n < 120 && next < keys.size(); n++, next++) {
            auto [id, frame] = keys[next];
            if (skip.contains(id)) { row(id, frame, -1, "skipped"); continue; }
            
            auto obj = makeObject(id);
            if (!obj) { row(id, frame, -1, "null"); continue; }
            int type = (int)obj->m_objectType;
            mark(id, 4);
            if (obj->m_colorSprite && !obj->m_colorSprite->getParent()) obj->addColorSpriteToSelf();
            mark(id, 5);
            // the game attaches most colour (detail) sprites only when a level loads; they use the frame
            // "<name>_color_001.png" next to the object's own "<name>_001.png", so add that frame ourselves
            CCSprite* madeDetail = nullptr;
            if (!obj->m_colorSprite && frame.ends_with("_001.png") && frame.find("_color_") == std::string::npos) {
                auto colorFrame = frame.substr(0, frame.size() - 8) + "_color_001.png";
                if (CCSpriteFrameCache::get()->spriteFrameByName(colorFrame.c_str())) {
                    madeDetail = CCSprite::createWithSpriteFrameName(colorFrame.c_str());
                    if (madeDetail) {
                        auto cs = obj->getContentSize();
                        madeDetail->setPosition({ cs.width / 2, cs.height / 2 });
                        obj->addChild(madeDetail, -1);
                    }
                }
            }
            mark(id, 51);
            if (obj->m_glowSprite && obj->m_glowSprite->getParent()) obj->m_glowSprite->setVisible(false);
            // plain sprite setters: the GameObject overrides also update level state that does not exist here
            obj->CCSprite::setColor({ 255, 255, 255 });
            obj->CCSprite::setOpacity(255);
            CCSprite* detailSpr = obj->m_colorSprite && obj->m_colorSprite->getParent() == obj ? obj->m_colorSprite : madeDetail;
            if (detailSpr) { detailSpr->setColor({ 255, 255, 255 }); detailSpr->setOpacity(255); }

            // measure at the origin, scale 1
            mark(id, 6);
            auto holder = CCNode::create();
            holder->addChild(obj);
            obj->CCSprite::setPosition({ 0, 0 });
            mark(id, 7);
            CCRect box;
            bool any = false;
            visualBounds(obj, obj->m_glowSprite, box, any);
            mark(id, 8);
            if (!any || box.size.width < 0.25f || box.size.height < 0.25f) {
                obj->removeFromParent();
                row(id, frame, type, "empty");
                continue;
            }
            float big = std::max(box.size.width, box.size.height);
            float s = big > MAX_STAMP ? MAX_STAMP / big : 1.f;
            float w = box.size.width * s + 2 * PAD, h = box.size.height * s + 2 * PAD;

            // shelf packing, top to bottom
            if (shelfX + w > PAGE) { shelfX = 0; shelfY += shelfH; shelfH = 0; }
            if (shelfY + h > PAGE) {
                obj->removeFromParent();
                flushPage();
                next--; n--;     // retry this object on the fresh page
                continue;
            }
            float sx = shelfX, sy = shelfY;
            shelfX += w;
            shelfH = std::max(shelfH, h);

            // stamp's bottom-left corner in page coordinates (y up)
            float left = sx + PAD, bottom = PAGE - (sy + h) + PAD;
            CCPoint pos = { left - box.origin.x * s, bottom - box.origin.y * s };

            obj->removeFromParent();
            obj->CCSprite::setScale(s);
            obj->CCSprite::setPosition(pos);
            baseRoot->addChild(obj);
            mark(id, 9);

            int detailZ = 0;
            if (detailSpr) {
                // the colour sprite moves to a stand-in parent with the object's exact transform
                detailZ = detailSpr->getZOrder();
                auto stand = CCNode::create();
                stand->setContentSize(obj->getContentSize());
                stand->setAnchorPoint(obj->getAnchorPoint());
                stand->setScaleX(obj->getScaleX());
                stand->setScaleY(obj->getScaleY());
                stand->setRotation(obj->getRotation());
                stand->setPosition(pos);
                detailSpr->retain();
                detailSpr->removeFromParent();
                stand->addChild(detailSpr, detailZ);
                detailSpr->release();
                detailRoot->addChild(stand);
            }

            float ax = (pos.x - (left - PAD)) * PPU, ay = (pos.y - (bottom - PAD)) * PPU;
            int baseCol = obj->m_baseColor ? obj->m_baseColor->m_defaultColorID : 0;
            int detailCol = obj->m_detailColor ? obj->m_detailColor->m_defaultColorID : 0;
            if (detailSpr == madeDetail && madeDetail) detailCol = -1; // detail added by us: default unknown
            mark(id, 10);
            pending += fmt::format("{},{},{},{},{},{},{},{},{:.2f},{:.2f},{:.4f},{},{},{},{},{},{},{},{},ok,{:.3f},{:.3f},{},{}\n", id, frame, type, page,
                (int)std::round(sx * PPU), (int)std::round(sy * PPU), (int)std::round(w * PPU), (int)std::round(h * PPU), ax, ay, s,
                detailSpr ? 1 : 0, detailZ, baseCol, detailCol, (int)obj->m_defaultZLayer, obj->m_defaultZOrder,
                obj->m_colorZLayerRelated ? 1 : 0, obj->m_isHighDetail ? 1 : 0, obj->m_positionXOffset, obj->m_positionYOffset,
                obj->m_isObjectBlack ? 1 : 0, obj->m_isColorSpriteBlack ? 1 : 0);
            done++;
        }
        if (note) note->setString(fmt::format("Exporting sprites: {} / {}", next, keys.size()));
        if (next >= keys.size()) finish();
    }
};

// ---------------------------------------------------------------- live sprites
// Sprites copied from objects exactly as a running level shows them: every piece (main sprite, colour sprite,
// extra children the game adds when it loads a level) is cloned with its real frame and placement. Pieces that follow
// the object's base colour go to base_XX.png, pieces that follow its detail colour to detail_XX.png (both white, to be
// tinted), and pieces with a colour of their own (e.g. black filler children) are drawn in that colour on the base sheet.
// Same sheet / csv layout as the sprite export, in study/live_sprites.

bool sameColor(ccColor3B a, ccColor3B b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

struct LiveCapture {
    std::filesystem::path dir;
    std::set<int> captured;
    std::set<int> skipIds;                       // object types that crashed a capture before
    std::set<CCTexture2D*> textures;             // textures the game really has loaded
    CCNode* baseRoot = nullptr;
    CCNode* detailRoot = nullptr;
    float shelfX = 0, shelfY = 0, shelfH = 0;
    std::string pending;
    int page = 0;
    bool ready = false;

    void open() {
        if (ready) return;
        ready = true;
        dir = folder() / "live_sprites";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        bool exists = std::filesystem::exists(dir / "sprites.csv");
        // continue after earlier sessions: skip ids already captured, number new pages after the old ones
        if (exists) {
            std::ifstream in(dir / "sprites.csv");
            std::string line;
            std::getline(in, line);
            while (std::getline(in, line)) {
                int id = std::atoi(line.c_str());
                auto c = line.find(',', line.find(',', line.find(',') + 1) + 1);
                if (c != std::string::npos) page = std::max(page, std::atoi(line.c_str() + c + 1) + 1);
                captured.insert(id);
            }
        }
        // a capture that crashed the game left its object id behind: never try that type again
        {
            std::ifstream cur(dir / "_current.txt");
            int bad = 0;
            if (cur >> bad) {
                std::ofstream(dir / "_skip.txt", std::ios::app) << bad << "\n";
                log::warn("Live sprites: object {} crashed last time, skipping it", bad);
            }
            cur.close();
            std::error_code ec2;
            std::filesystem::remove(dir / "_current.txt", ec2);
            std::ifstream sk(dir / "_skip.txt");
            int id;
            while (sk >> id) skipIds.insert(id);
        }
        if (!exists) {
            std::ofstream(dir / "sprites.csv", std::ios::binary)
                << "id,frame,type,page,x,y,w,h,ax,ay,scale,has_detail,detail_z,base_color,detail_color,z_layer,z_order,"
                   "color_zlayer_related,high_detail,status,offset_x,offset_y,object_black,detail_black,flip_x,flip_y\n";
        }
        newPage();
    }

    void newPage() {
        if (baseRoot) baseRoot->release();
        if (detailRoot) detailRoot->release();
        baseRoot = CCNode::create(); baseRoot->retain();
        detailRoot = CCNode::create(); detailRoot->retain();
        shelfX = shelfY = shelfH = 0;
        pending.clear();
    }

    void flush() {
        if (!ready || pending.empty()) return;
        int px = (int)(PAGE * PPU);
        auto base = renderNode(baseRoot, PAGE, PAGE, px, px, { 0, 0, 0, 0 });
        auto detail = renderNode(detailRoot, PAGE, PAGE, px, px, { 0, 0, 0, 0 });
        auto save = [](CCImage* img, std::filesystem::path f) {
            if (!img) return;
            // saved on the main thread: cocos' file helpers are not thread-safe, and saving in the background
            // corrupted the game's memory while the next level was loading
            img->saveToFile(f.string().c_str(), false);
            img->release();
        };
        save(base, dir / fmt::format("base_{:02}.png", page));
        save(detail, dir / fmt::format("detail_{:02}.png", page));
        std::ofstream(dir / "sprites.csv", std::ios::binary | std::ios::app) << pending;
        page++;
        newPage();
    }

    void refreshTextures() {
        textures.clear();
        auto cache = CCTextureCache::sharedTextureCache();
        if (!cache || !cache->m_pTextures) return;
        for (auto [key, tex] : CCDictionaryExt<std::string, CCTexture2D*>(cache->m_pTextures)) {
            if (tex) textures.insert(tex);
        }
    }

    void markCurrent(int id) { std::ofstream(dir / "_current.txt", std::ios::trunc) << id << std::flush; }
    void clearCurrent() { std::error_code ec; std::filesystem::remove(dir / "_current.txt", ec); }

    // one cloned piece: same frame, same placement relative to the object's own content space
    static CCSprite* clonePiece(CCSprite* sp, CCAffineTransform const& toObject) {
        auto frame = sp->displayFrame();
        if (!frame) return nullptr;
        auto c = CCSprite::createWithSpriteFrame(frame);
        if (!c) return nullptr;
        c->setFlipX(sp->isFlipX());
        c->setFlipY(sp->isFlipY());
        c->setAnchorPoint({ 0, 0 });
        c->setPosition({ 0, 0 });
        c->setBlendFunc(sp->getBlendFunc());
        auto t = CCAffineTransformConcat(sp->nodeToWorldTransform(), toObject);
        c->setAdditionalTransform(t);
        return c;
    }

    // collects the visible sprite pieces under `n` (n included), skipping `skip` subtrees
    static void pieces(CCNode* n, std::vector<CCSprite*> const& skip, std::vector<CCSprite*>& out, bool root = true) {
        // the object itself may be hidden while it is off screen; its pieces' own visibility still counts
        if (!n || (!root && !n->isVisible())) return;
        for (auto s : skip) if (n == s) return;
        // animated part-sprites (monsters and other animated objects) crash when cloned; leave them out
        if (typeinfo_cast<CCSpritePart*>(n) || typeinfo_cast<CCPartAnimSprite*>(n) || typeinfo_cast<CCAnimatedSprite*>(n)) return;
        // sprites flagged "don't draw" are containers the game never shows (e.g. the flat base frame of slope
        // decorations, whose visible part is a sloped child); their children still count
        if (auto sp = typeinfo_cast<CCSprite*>(n)) if (!sp->getDontDraw()) out.push_back(sp);
        if (auto ch = n->getChildren()) for (auto c : CCArrayExt<CCNode*>(ch)) pieces(c, skip, out, false);
    }

    // returns false when the page is full (the caller flushes and retries)
    // mirrored: the object is flipped. Its pieces are then measured with only its position, rotation and scale size
    // removed, so the stamp is the flipped look exactly as the game shows it (whether the game flips the sprites or
    // the node), and the csv says so; the renderer flips it back.
    bool capture(GameObject* obj, bool mirrored = false) {
        // animated objects (the big monsters etc.) are built from animation parts that crash when cloned; their
        // exported sprite is used instead
        if (typeinfo_cast<AnimatedGameObject*>(obj)) { captured.insert(obj->m_objectID); return true; }
        auto objColor = obj->getColor();
        auto detail = obj->m_colorSprite;
        auto detailColor = detail ? detail->getColor() : ccColor3B{ 255, 255, 255 };
        auto toObject = CCAffineTransformInvert(obj->nodeToWorldTransform());
        bool flipX = false, flipY = false;
        if (mirrored) {
            flipX = obj->isFlipX() || obj->getScaleX() < 0.f;
            flipY = obj->isFlipY() || obj->getScaleY() < 0.f;
            auto ref = CCNode::create();
            ref->setContentSize(obj->getContentSize());
            ref->setAnchorPoint(obj->getAnchorPoint());
            ref->setPosition(obj->getPosition());
            ref->setRotation(obj->getRotation());
            ref->setScaleX(std::abs(obj->getScaleX()));
            ref->setScaleY(std::abs(obj->getScaleY()));
            auto world = obj->getParent() ? CCAffineTransformConcat(ref->nodeToParentTransform(), obj->getParent()->nodeToWorldTransform())
                                          : ref->nodeToParentTransform();
            toObject = CCAffineTransformInvert(world);
        }

        auto baseNode = CCNode::create();
        auto detailNode = CCNode::create();
        std::vector<CCSprite*> basePieces, detailPieces;
        std::vector<CCSprite*> skip = { obj->m_glowSprite };
        if (detail) skip.push_back(detail);
        pieces(obj, skip, basePieces);
        if (detail) pieces(detail, { obj->m_glowSprite }, detailPieces);
        if (basePieces.empty() && detailPieces.empty()) { captured.insert(obj->m_objectID); return true; }

        CCRect box; bool any = false;
        auto addTo = [&](CCNode* parent, CCSprite* sp, ccColor3B follow, bool isRoot) {
            // some special sprites have no real texture (or a stale one); cloning those crashes
            auto tex = sp->getTexture();
            if (!tex || !textures.contains(tex)) return;
            auto c = clonePiece(sp, toObject);
            if (!c) return;
            auto col = sp->getColor();
            // pieces that do not follow the layer's colour keep their own (e.g. black filler); white pieces follow
            bool follows = isRoot || sameColor(col, follow) || sameColor(col, { 255, 255, 255 });
            c->setColor(follows ? ccColor3B{ 255, 255, 255 } : col);
            c->setOpacity(isRoot ? 255 : sp->getOpacity());
            parent->addChild(c, sp->getZOrder());
            auto cs = c->getContentSize();
            auto r = CCRectApplyAffineTransform(CCRect(0, 0, cs.width, cs.height), c->nodeToParentTransform());
            if (!any) { box = r; any = true; }
            else {
                float x0 = std::min(box.getMinX(), r.getMinX()), y0 = std::min(box.getMinY(), r.getMinY());
                float x1 = std::max(box.getMaxX(), r.getMaxX()), y1 = std::max(box.getMaxY(), r.getMaxY());
                box = CCRect(x0, y0, x1 - x0, y1 - y0);
            }
        };
        for (auto sp : basePieces) addTo(baseNode, sp, objColor, sp == obj);
        for (auto sp : detailPieces) addTo(detailNode, sp, detailColor, sp == detail);
        if (!any || box.size.width < 0.25f || box.size.height < 0.25f) { captured.insert(obj->m_objectID); return true; }

        float big = std::max(box.size.width, box.size.height);
        float s = big > MAX_STAMP ? MAX_STAMP / big : 1.f;
        float w = box.size.width * s + 2 * PAD, h = box.size.height * s + 2 * PAD;
        if (shelfX + w > PAGE) { shelfX = 0; shelfY += shelfH; shelfH = 0; }
        if (shelfY + h > PAGE) return false;
        float sx = shelfX, sy = shelfY;
        shelfX += w;
        shelfH = std::max(shelfH, h);

        float left = sx + PAD, bottom = PAGE - (sy + h) + PAD;
        // the nodes hold the object's content space; place it so the box lands in the slot
        CCPoint origin = { left - box.origin.x * s, bottom - box.origin.y * s };
        for (auto n : { baseNode, detailNode }) {
            n->setAnchorPoint({ 0, 0 });
            n->setScale(s);
            n->setPosition(origin);
        }
        baseRoot->addChild(baseNode);
        detailRoot->addChild(detailNode);

        // the object's position is the anchor point of its content space
        auto ap = obj->getAnchorPointInPoints();
        float ax = (origin.x + ap.x * s - (left - PAD)) * PPU, ay = (origin.y + ap.y * s - (bottom - PAD)) * PPU;
        int baseCol = obj->m_baseColor ? (obj->m_baseColor->m_colorID ? obj->m_baseColor->m_colorID : obj->m_baseColor->m_defaultColorID) : 0;
        int detailCol = obj->m_detailColor ? (obj->m_detailColor->m_colorID ? obj->m_detailColor->m_colorID : obj->m_detailColor->m_defaultColorID) : 0;
        pending += fmt::format("{},live,{},{},{},{},{},{},{:.2f},{:.2f},{:.4f},{},-1,{},{},{},{},{},{},ok,{:.3f},{:.3f},{},{},{},{}\n",
            obj->m_objectID, (int)obj->m_objectType, page,
            (int)std::round(sx * PPU), (int)std::round(sy * PPU), (int)std::round(w * PPU), (int)std::round(h * PPU), ax, ay, s,
            detailPieces.empty() ? 0 : 1, baseCol, detailCol, (int)obj->m_defaultZLayer, obj->m_defaultZOrder,
            obj->m_colorZLayerRelated ? 1 : 0, obj->m_isHighDetail ? 1 : 0, obj->m_positionXOffset, obj->m_positionYOffset,
            obj->m_isObjectBlack ? 1 : 0, obj->m_isColorSpriteBlack ? 1 : 0, flipX ? 1 : 0, flipY ? 1 : 0);
        captured.insert(obj->m_objectID);
        return true;
    }

    // any copy works except flipped ones: pieces are measured relative to the object's own transform, so its
    // rotation and scale cancel out, but a flip is done on the sprites themselves and would be baked in
    static bool plain(GameObject* obj) {
        return !obj->isFlipX() && !obj->isFlipY() && !obj->m_isHide && obj->getScaleX() > 0.f && obj->getScaleY() > 0.f;
    }

    // when a level loads: one copy of every object type in it (no need to play the level)
    void captureLevel(PlayLayer* pl) {
        if (!pl->m_objects) return;
        open();
        refreshTextures();
        int n = 0;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!obj || captured.contains(obj->m_objectID) || skipIds.contains(obj->m_objectID) || !plain(obj)) continue;
            markCurrent(obj->m_objectID);
            if (!capture(obj)) { flush(); capture(obj); }
            n++;
        }
        // types that only appear flipped: copy a flipped one as it looks, marked as flipped
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!obj || captured.contains(obj->m_objectID) || skipIds.contains(obj->m_objectID) || obj->m_isHide) continue;
            if (obj->getScaleX() == 0.f || obj->getScaleY() == 0.f) continue;
            markCurrent(obj->m_objectID);
            if (!capture(obj, true)) { flush(); capture(obj, true); }
            n++;
        }
        markCurrent(-1);
        flush();
        clearCurrent();
        log::info("Live sprites: copied {} object types from this level", n);
    }

    // while playing: object types that only appear rotated / flipped were skipped at load; copy what is on screen
    void scan(PlayLayer* pl) {
        if (!pl->m_objects) return;
        open();
        int budget = 40;
        bool refreshed = false;
        for (auto obj : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (!obj || captured.contains(obj->m_objectID) || skipIds.contains(obj->m_objectID)) continue;
            if (!obj->getParent() || !obj->isVisible() || !plain(obj)) continue;
            if (!refreshed) { refreshTextures(); refreshed = true; }
            markCurrent(obj->m_objectID);
            if (!capture(obj)) { flush(); capture(obj); }
            clearCurrent();
            if (--budget <= 0) break;
        }
    }
};
LiveCapture s_live;

} // namespace

void buildAtlas() { AtlasJob::start(); }
void exportSprites() { StampJob::start(); }
void captureLevelSprites(PlayLayer* pl) {
    if (Mod::get()->getSettingValue<bool>("live-sprites")) s_live.captureLevel(pl);
}

} // namespace study

// copies the look of every object type a level uses while you play it (study mode)
class $modify(LiveSpritePlayLayer, PlayLayer) {
    struct Fields { int frame = 0; };

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (!study::enabled() || !Mod::get()->getSettingValue<bool>("live-sprites")) return;
        if (++m_fields->frame % 10) return;
        study::s_live.scan(this);
    }

    void levelComplete() {
        study::s_live.flush();
        PlayLayer::levelComplete();
    }

    void onQuit() {
        study::s_live.flush();
        PlayLayer::onQuit();
    }
};
