#include "GeneratorPopup.hpp"
#include "RandomLevel.hpp"
#include "Study.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/utils/file.hpp>
#include <asp/fs/std.hpp>

using namespace geode::prelude;

GeneratorPopup* GeneratorPopup::create() {
    auto ret = new GeneratorPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool GeneratorPopup::init() {
    if (!Popup::init(340.f, 250.f)) return false;
    this->setTitle("Random Level");

    // seed row
    auto seedLabel = CCLabelBMFont::create("Seed", "goldFont.fnt");
    seedLabel->setScale(0.55f);
    m_mainLayer->addChildAtPosition(seedLabel, Anchor::Top, ccp(-125, -55));

    m_seedInput = TextInput::create(180.f, "random");
    m_seedInput->setCommonFilter(CommonFilter::Alphanumeric);
    m_seedInput->setMaxCharCount(24);
    m_seedInput->setString(Mod::get()->getSavedValue<std::string>("last-seed", ""));
    m_mainLayer->addChildAtPosition(m_seedInput, Anchor::Top, ccp(0, -55));

    auto menu = CCMenu::create();
    menu->setContentSize(m_mainLayer->getContentSize());
    menu->ignoreAnchorPointForPosition(false);
    m_mainLayer->addChildAtPosition(menu, Anchor::Center);

    auto diceSpr = CCSprite::create("dice.png"_spr);
    if (diceSpr) diceSpr->setScale(0.32f);
    auto diceBtn = CCMenuItemExt::createSpriteExtra(diceSpr ? (CCNode*)diceSpr : (CCNode*)ButtonSprite::create("?"), [this](auto) {
        m_seedInput->setString(rlg::randomSeed());
    });
    menu->addChildAtPosition(diceBtn, Anchor::Top, ccp(125, -55));

    // settings summary
    m_summary = CCLabelBMFont::create("", "chatFont.fnt");
    m_summary->setAlignment(kCCTextAlignmentCenter);
    m_summary->setScale(0.7f);
    m_mainLayer->addChildAtPosition(m_summary, Anchor::Center, ccp(0, 12));
    this->refreshSummary();

    // buttons
    auto playSpr = ButtonSprite::create("Play", "goldFont.fnt", "GJ_button_01.png");
    auto playBtn = CCMenuItemExt::createSpriteExtra(playSpr, [this](auto) { this->onPlay(true); });
    menu->addChildAtPosition(playBtn, Anchor::Bottom, ccp(-95, 58));

    auto openSpr = ButtonSprite::create("Open", "goldFont.fnt", "GJ_button_02.png");
    auto openBtn = CCMenuItemExt::createSpriteExtra(openSpr, [this](auto) { this->onPlay(false); });
    menu->addChildAtPosition(openBtn, Anchor::Bottom, ccp(5, 58));

    auto setSpr = ButtonSprite::create("Settings", "goldFont.fnt", "GJ_button_04.png");
    setSpr->setScale(0.8f);
    auto setBtn = CCMenuItemExt::createSpriteExtra(setSpr, [this](auto) {
        openSettingsPopup(Mod::get());
    });
    menu->addChildAtPosition(setBtn, Anchor::Bottom, ccp(110, 58));

    auto studySpr = ButtonSprite::create("Study files", "bigFont.fnt", "GJ_button_05.png");
    studySpr->setScale(0.45f);
    auto studyBtn = CCMenuItemExt::createSpriteExtra(studySpr, [](auto) {
        auto dir = study::folder();
        if (!utils::file::openFolder(asp::fs::Path::fromStdPath(dir))) {
            FLAlertLayer::create("Study files", dir.string(), "OK")->show();
        }
    });
    menu->addChildAtPosition(studyBtn, Anchor::Bottom, ccp(-105, 20));

    auto atlasSpr = ButtonSprite::create("Object atlas", "bigFont.fnt", "GJ_button_05.png");
    atlasSpr->setScale(0.45f);
    auto atlasBtn = CCMenuItemExt::createSpriteExtra(atlasSpr, [](auto) {
        createQuickPopup("Object atlas",
            "Render <cy>every object</c> in the game to labelled pictures in the study folder (<cg>study/atlas</c>)?\n"
            "It takes a few seconds and the game may stutter.",
            "Cancel", "Render", [](auto, bool render) { if (render) study::buildAtlas(); });
    });
    menu->addChildAtPosition(atlasBtn, Anchor::Bottom, ccp(0, 20));

    auto spritesSpr = ButtonSprite::create("Export sprites", "bigFont.fnt", "GJ_button_05.png");
    spritesSpr->setScale(0.45f);
    auto spritesBtn = CCMenuItemExt::createSpriteExtra(spritesSpr, [](auto) {
        createQuickPopup("Export sprites",
            "Save every object's sprites, uncoloured, to <cg>study/sprites</c> so levels can be drawn outside the game?\n"
            "It takes a few seconds and the game may stutter.",
            "Cancel", "Export", [](auto, bool go) { if (go) study::exportSprites(); });
    });
    menu->addChildAtPosition(spritesBtn, Anchor::Bottom, ccp(110, 20));

    return true;
}

void GeneratorPopup::refreshSummary() {
    auto cfg = rlg::configFromSettings("x");
    std::string modes;
    for (int m = 0; m < gdgen::MODE_COUNT; m++) {
        if (!cfg.modes[m].on) continue;
        if (!modes.empty()) modes += ", ";
        modes += gdgen::MODE_NAMES[m];
    }
    std::string speeds;
    for (int s = 0; s < 5; s++) {
        if (!cfg.speeds[s]) continue;
        if (!speeds.empty()) speeds += " ";
        speeds += gdgen::SPEED_NAMES[s];
    }
    auto text = fmt::format("Difficulty {}/10, {} seconds, {} pacing\nModes: {}\nSpeeds: {}\nChange these in Settings.",
        cfg.difficulty, cfg.length, cfg.mainPacing ? "main-level" : "custom", modes.empty() ? "Cube" : modes, speeds.empty() ? "1x" : speeds);
    m_summary->setString(text.c_str());
    m_summary->limitLabelWidth(310.f, 0.7f, 0.3f);
}

void GeneratorPopup::onPlay(bool autoplay) {
    auto seed = m_seedInput->getString();
    Mod::get()->setSavedValue<std::string>("last-seed", seed);
    auto level = rlg::generateInto(nullptr, seed);
    if (!level) return;
    this->onClose(nullptr);
    rlg::launch(level, autoplay);
}
