# v1.0.0
* First version: in-game generator, reroll from the pause menu and the level complete screen, keep copies, full settings.

# v1.1.0
* Study mode: records levels you play (objects) and your attempts (per-tick player state, inputs, deaths).

# v1.2.0
* Gameplay rebuilt from study recordings of all 22 main levels:
  * Physics for every gamemode, orbs and pads measured from real runs; real player hitboxes (wave, spider).
  * Cube parts built from ~1000 jumps taken from the main levels, with GD's real hitboxes.
  * Pacing like the main levels: section lengths, gamemodes, speed / mini / gravity changes by difficulty.
  * Flying parts use measured corridor widths; human-like ship tapping; ball and spider flip more often.
