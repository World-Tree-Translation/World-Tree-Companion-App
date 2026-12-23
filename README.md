# World Tree Companion App

Apps for players of the English translation of Dragon Quest XI (3DS, Japanese release), and the source code of the translation plugin.

## DQXI Bug Reporter

DQXI Bug Reporter sends what the translation plugin captured in the game to the translation team, as a private report. The plugin ships inside the app.

Requirements: a 3DS with Luma3DS 13.5 or later, the game with the translation installed (LayerPatches), and Wi-Fi to send reports.

Installation: download the [latest release](https://github.com/World-Tree-Translation/World-Tree-Companion-App/releases/latest), then either install `dqxi-reporter.cia` with FBI, or copy `dqxi-reporter.3dsx` to `sd:/3ds/` and start it from the Homebrew Launcher.

Usage:

1. In the app, choose *Install the plugin*, then turn on *Luma plugin loader*. Start the game. Already using an earlier version? Install the new version of the app, then choose *Update the plugin* on the same screen.
2. When something looks wrong in the game, press SELECT + Up and choose a capture in the plugin menu. Crashes are captured on their own.
3. Back in the app, choose *Send a bug report*, select the captures and describe what happened.

Reports carry no name. Each one has an anonymous console id, which cannot be traced back to the console. A save file is sent only if you choose to include it. Do not write anything personal in the comment or the title.

## Plugin source

The `dqxi-plugin/` folder holds the complete source code of the plugin. To build it you need devkitARM with libctru, and `3gxtool` (the 3GX plugin builder, not included) in `dqxi-plugin/tools/`. Then run `make` in `dqxi-plugin/`. On Linux, `dqxi-plugin/tools/build_linux.sh` does the same with Docker.

## License

The plugin is distributed under the GNU General Public License, version 3: see [LICENSE](LICENSE). The licences of the software the apps use are in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).
