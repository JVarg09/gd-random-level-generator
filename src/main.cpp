#include <Geode/Geode.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/EditLevelLayer.hpp>
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>

#include "GeneratorPopup.hpp"
#include "RandomLevel.hpp"

using namespace geode::prelude;

namespace {
CCNode* diceSprite(float scale, CircleBaseColor color = CircleBaseColor::Green) {
    auto spr = CircleButtonSprite::createWithSprite("dice.png"_spr, 0.9f, color, CircleBaseSize::Medium);
    if (spr) spr->setScale(scale);
    return spr ? (CCNode*)spr : (CCNode*)ButtonSprite::create("Random");
}

CCNode* textButton(const char* text, const char* bg, float scale) {
    auto spr = ButtonSprite::create(text, "goldFont.fnt", bg);
    spr->setScale(scale);
    return spr;
}

GJGameLevel* currentLevel() {
    auto pl = PlayLayer::get();
    return pl ? pl->m_level : nullptr;
}
} // namespace

// Create menu: a dice button that opens the generator.
class $modify(RLGCreatorLayer, CreatorLayer) {
    bool init() {
        if (!CreatorLayer::init()) return false;
        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("random-level-menu"_spr);
        menu->setPosition({ win.width - 40.f, win.height / 2.f - 20.f });
        auto btn = CCMenuItemExt::createSpriteExtra(diceSprite(0.85f), [](auto) {
            if (auto popup = GeneratorPopup::create()) popup->show();
        });
        btn->setID("random-level-button"_spr);
        menu->addChild(btn);
        this->addChild(menu, 10);
        return true;
    }
};

// The level page of a generated level: Reroll, Keep a copy, Settings. Also runs pending reroll / autoplay.
class $modify(RLGEditLevelLayer, EditLevelLayer) {
    bool init(GJGameLevel* level) {
        bool reroll = rlg::consumeReroll(level);
        if (reroll) rlg::generateInto(level, "");
        if (!EditLevelLayer::init(level)) return false;
        if (!rlg::isRandomLevel(level)) return true;

        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("random-level-menu"_spr);
        menu->setPosition({ 0, 0 });
        menu->setContentSize(win);

        auto rerollBtn = CCMenuItemExt::createSpriteExtra(textButton("Reroll", "GJ_button_01.png", 0.7f), [this](auto) {
            if (rlg::generateInto(m_level, "")) rlg::launch(m_level, true);
        });
        rerollBtn->setPosition({ 60.f, 85.f });
        rerollBtn->setID("reroll-button"_spr);
        menu->addChild(rerollBtn);

        auto keepBtn = CCMenuItemExt::createSpriteExtra(textButton("Keep", "GJ_button_02.png", 0.7f), [this](auto) {
            if (auto copy = rlg::keepCopy(m_level)) {
                Notification::create(fmt::format("Saved to My Levels as \"{}\"", std::string(copy->m_levelName)), NotificationIcon::Success)->show();
            }
        });
        keepBtn->setPosition({ 60.f, 55.f });
        keepBtn->setID("keep-button"_spr);
        menu->addChild(keepBtn);

        auto setBtn = CCMenuItemExt::createSpriteExtra(textButton("Settings", "GJ_button_04.png", 0.55f), [](auto) {
            openSettingsPopup(Mod::get());
        });
        setBtn->setPosition({ 60.f, 25.f });
        setBtn->setID("settings-button"_spr);
        menu->addChild(setBtn);

        auto seed = rlg::seedOf(level);
        if (!seed.empty()) {
            auto label = CCLabelBMFont::create(fmt::format("Seed: {}", seed).c_str(), "chatFont.fnt");
            label->setScale(0.6f);
            label->setPosition({ 60.f, 112.f });
            label->setID("seed-label"_spr);
            this->addChild(label, 10);
        }
        this->addChild(menu, 10);

        if (rlg::consumeAutoplay(level) || reroll) {
            // wait for the scene transition to finish before starting the level
            this->scheduleOnce(schedule_selector(RLGEditLevelLayer::autoPlay), 0.6f);
        }
        return true;
    }

    void autoPlay(float) {
        this->onPlay(nullptr);
    }
};

// Pause menu: reroll the level and play the new one.
class $modify(RLGPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto level = currentLevel();
        if (!rlg::isRandomLevel(level)) return;
        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("random-level-menu"_spr);
        menu->setPosition({ win.width - 45.f, 45.f });
        auto btn = CCMenuItemExt::createSpriteExtra(diceSprite(0.8f), [this, level](auto) {
            rlg::requestReroll(level);
            this->onQuit(nullptr);
        });
        btn->setID("reroll-button"_spr);
        menu->addChild(btn);
        this->addChild(menu, 10);
    }
};

// Level complete screen: "Next" generates a fresh level.
class $modify(RLGEndLevelLayer, EndLevelLayer) {
    void customSetup() {
        EndLevelLayer::customSetup();
        auto level = currentLevel();
        if (!rlg::isRandomLevel(level)) return;
        auto menu = CCMenu::create();
        menu->setID("random-level-menu"_spr);
        auto win = CCDirector::get()->getWinSize();
        menu->setPosition({ win.width / 2.f + 150.f, win.height / 2.f - 95.f });
        auto btn = CCMenuItemExt::createSpriteExtra(diceSprite(0.8f), [this, level](auto) {
            rlg::requestReroll(level);
            this->onMenu(nullptr);
        });
        btn->setID("next-random-button"_spr);
        menu->addChild(btn);
        m_mainLayer->addChild(menu, 10);
    }
};
