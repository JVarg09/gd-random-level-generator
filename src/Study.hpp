#pragma once
#include <filesystem>

class PlayLayer;

namespace study {
// Folder the recordings go to (created if missing).
std::filesystem::path folder();
bool enabled();
// Folder of the level being recorded right now, or empty when not recording.
std::filesystem::path currentDir();
// Renders every object ID to labelled sheets in study/atlas (runs over several frames).
void buildAtlas();
// Exports every object's base and detail sprites, untinted, to study/sprites for the outside level renderer.
void exportSprites();
// Copies the look of every object type in a level as it loads (study/live_sprites).
void captureLevelSprites(PlayLayer* pl);
}
