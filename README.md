# Random Level Generator (Geode mod)

Generates random, bot-verified Geometry Dash levels inside the game. Port of the web "GD Level Generator" to C++.

**Requires:** Geometry Dash 2.2091 with Geode v6.1 or newer.

## Getting the .geode file

### Option A: GitHub Actions (no tools needed on your PC)
1. Create a new GitHub repository and upload everything in this folder (keep the `.github` folder).
2. Open the repo's **Actions** tab. The "Build Geode Mod" workflow runs on every push (or press *Run workflow*).
3. When it finishes, download the **Build Output** artifact and unzip it. Inside is `jayden.random-level-generator.geode`.

### Option B: Build on Windows
1. Install Visual Studio 2022 (with "Desktop development with C++"), CMake, and the [Geode CLI](https://docs.geode-sdk.org/getting-started/geode-cli).
2. `geode sdk install` then `geode sdk install-binaries`
3. In this folder: `geode build`

## Installing
Copy the `.geode` file into `Geometry Dash/geode/mods/` and restart the game.

## Using it
* **Create menu → dice button**: seed box, Play / Open / Settings.
* **Pause menu → dice button**: replace the current level with a new one and play it.
* **Level complete → dice button**: next random level.
* **Level page** (generated levels only): Reroll, Keep (saves a copy to My Levels), Settings.

By default one level in My Levels (named "Random Level") is reused for every roll; turn off *Reuse one level slot* in settings to get a new level each time.

## Layout
* `src/gen/` – the generator: physics sim, section builders, bot verification, level string export. No Geode dependency.
* `src/RandomLevel.cpp` – settings → config, writing levels into My Levels, launching.
* `src/GeneratorPopup.cpp`, `src/main.cpp` – UI and hooks (CreatorLayer, EditLevelLayer, PauseLayer, EndLevelLayer).
* `test/` – native tests for the generator (`g++ -std=c++20 -O2 test/main.cpp src/gen/*.cpp`).

## Note on publishing
This mod was written with an AI assistant. That's fine for personal use, but the Geode Index does not accept mods whose code is mostly AI-generated, so it can't be published there as-is.
