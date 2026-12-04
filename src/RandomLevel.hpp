#pragma once
#include <Geode/Geode.hpp>
#include "gen/Generator.hpp"

namespace rlg {

// Reads the mod settings into a generator config.
gdgen::Config configFromSettings(std::string const& seed);
std::string randomSeed();

// True for levels this mod made (the reusable slot and kept copies).
bool isRandomLevel(GJGameLevel* level);
// The seed stored in a generated level's description, or "".
std::string seedOf(GJGameLevel* level);

// Generates a level and writes it into `target` (or into the reusable slot / a new level when target is null).
// Returns the level, or nullptr if generation failed (an error notification is shown).
GJGameLevel* generateInto(GJGameLevel* target, std::string const& seed);

// Saves a separate copy of a generated level in My Levels.
GJGameLevel* keepCopy(GJGameLevel* level);

// Opens the level's page (and starts it right away when autoplay is set).
void launch(GJGameLevel* level, bool autoplay);

// Set before leaving a level so its page rerolls and restarts when it opens.
void requestReroll(GJGameLevel* level);
bool consumeReroll(GJGameLevel* level);
bool consumeAutoplay(GJGameLevel* level);

} // namespace rlg
