#pragma once
#include <filesystem>

namespace study {
// Folder the recordings go to (created if missing).
std::filesystem::path folder();
bool enabled();
// Folder of the level being recorded right now, or empty when not recording.
std::filesystem::path currentDir();
// Renders every object ID to labelled sheets in study/atlas (runs over several frames).
void buildAtlas();
}
