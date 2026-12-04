#pragma once
#include <Geode/Geode.hpp>

// The hub opened from the Create menu: seed box, a summary of the current settings, Play and Settings.
class GeneratorPopup : public geode::Popup {
protected:
    geode::TextInput* m_seedInput = nullptr;
    cocos2d::CCLabelBMFont* m_summary = nullptr;

    bool init();
    void refreshSummary();
    void onPlay(bool autoplay);

public:
    static GeneratorPopup* create();
};
