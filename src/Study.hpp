#pragma once
#include <filesystem>

namespace study {
// Folder the recordings go to (created if missing).
std::filesystem::path folder();
bool enabled();
}
