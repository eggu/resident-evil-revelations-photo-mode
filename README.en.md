# RE Revelations Photo Mode

A photo mode for Resident Evil Revelations (PC, Steam). From an in-game panel you freeze the world, fly a free camera, hide the HUD and characters, move characters, add depth of field and colour grading, and save high-resolution PNG photos.

[한국어](README.md)

## Requirements

- Resident Evil Revelations, Steam PC version
- A 32-bit ASI loader in the game folder. If you use FusionFix, you already have one. Otherwise see [Installing an ASI loader](#installing-an-asi-loader).

## Installing an ASI loader

Skip this if the game folder (the folder with `rerev.exe`) already has `winmm.dll`.

1. Open the Ultimate ASI Loader releases page: https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases
2. From the latest release, download **`Ultimate-ASI-Loader.zip`** (the 32-bit file, without `_x64`).
3. Copy `dinput8.dll` from the archive into the game folder and rename it to **`winmm.dll`**. Other mods (for example Partner Raid Mode) may use `dinput8.dll` in the game folder, so `winmm.dll` is the safer name.

## Installation

1. Close the game.
2. In your Steam library, right-click Resident Evil Revelations and choose **Manage → Browse local files** to open the game folder.
3. Extract the `scripts` folder from the archive into the game folder. If asked to merge folders, choose **Yes**. `RERev.PhotoMode.asi` and `RERev.PhotoMode.ini` must end up in the `scripts` folder.
4. Start the game.

## Usage

Press **F5** in game to open or close the panel. While the mouse is over the panel or you are typing in a field, keyboard and mouse input go to the panel only; otherwise they go to the game. Esc returns from the free camera to the game camera without closing the panel. The panel has a **Shoot** tab and a **Settings** tab; PageDown and PageUp switch tabs, and Shift+F5 folds the panel to its title bar and back.

Basic shooting:

1. Press **Insert** to freeze the world. The HUD is hidden while the world is frozen. **Delete** hides or shows the HUD on its own.
2. Press **[** for the free camera. W/A/S/D move, Z/X rise and fall, Q/E roll, R/F change the field of view, the mouse turns the view, and holding Shift moves faster. With the panel open, hold the right mouse button over the game to turn the view. **]** keeps the current framing as a fixed camera.
3. On the **Shoot** tab, choose the frame and composition guides, character hiding and position, depth of field, colour grading and output size.
4. Press **V** (or the **Take photo** button) to save a photo. Hold **B** to hide the panel and guides and preview the shot.

The button shows the estimated time.

Photos are saved as PNG files in `Pictures\RE Revelations Photo Mode`. They carry camera data that photo viewers show (aperture, focal length, focus distance, lens and exposure); the shutter speed and ISO are estimates from the picture's brightness. **Open photo folder** under the shutter opens it.

Other keys:

| Key | Action |
|---|---|
| Home / End | Hide my character / the partner |
| / | Save the current camera to a slot |
| . / , | Next / previous saved camera |
| \\ | Reset the camera |
| ; / ' | Switch camera / return to the game camera |

An Xbox (XInput) controller uses the buttons alone in the free camera and Back + the same buttons in the game and fixed cameras. **A** takes a photo, **RB** (hold) previews, **X** freezes the world, **Y** switches between the free and fixed camera, **B** returns to the game camera and **R3** resets the camera. Hold **LB** for the less common actions: d-pad down/up for the next/previous saved camera, L3 to save a camera, Y for the HUD, X / B to hide me / the partner, R3 for the panel, RT for the tab and LT to fold the panel. In the free camera the sticks move and look, the d-pad rises, falls and rolls, RT/LT zoom and L3 moves faster.

### Features

- **Camera**: free camera, fixed camera, field of view, saved cameras
- **Composition**: aspect frames, grid, golden ratio, centre cross and horizon level guides
- **World freeze**: enemies, characters, effects, flickering lights and moving clouds stop
- **Characters**: hide my character, the partner and each one's weapon; turn off the light that follows characters; move and turn a character while the world is frozen (unfreezing puts it back)
- **Depth of field**: auto, the game engine's DOF (real time), or lens samples (several renders combined, with circle, bubble, blades, cat eye, star, heart and other bokeh shapes). **Shot quality → High** removes the dots in large bokeh and takes longer. Manual focus, focus on a clicked point or the frame centre, and Lock-On tracking of a character
- **Colour grading**: contrast, highlights, blacks, colour filter, black and white, film grain, bloom, halation and more, with built-in and user presets
- **Output**: tiled photos several times the screen resolution, sample accumulation, downscaled saving and a shutter sound

## Settings file

Keys, camera speeds and the save folder are in `scripts\RERev.PhotoMode.ini`. Edit it while the game is closed.

- `[Keys]`: every keyboard key. Use a letter, a digit, `F1`–`F24`, `SHIFT`, `HOME`, `END`, `PAGEUP`, `PAGEDOWN`, `INSERT`, `ENTER`, `DELETE`, `` ` ``, `[`, `]`, `\`, `SEMICOLON` (;), `QUOTE` ('), `,`, `.`, `/` or a Windows virtual-key number. `SHIFT+` in front of a key means it needs Shift too (for example `SHIFT+F5`). Controller buttons cannot be changed.
- `Directory` in `[Capture]`: another folder for photos. Empty uses `Pictures\RE Revelations Photo Mode`; `%USERPROFILE%` works.
- `Language` in `[UI]`: `en` or `ko`. Without it the Windows display language is used. `AutoFreeze=1` / `AutoFreeCamera=1` freeze the world / start the free camera when the panel opens.

Grading, depth of field, output settings, presets, saved cameras and the panel layout are saved automatically.

## Known limitations

- The world freeze is available in single-player only.
- High-resolution and lens-sample depth of field photos need the world frozen and the free or fixed camera on. A normal 1x photo can be taken at any time.
- A character moved far from where it stood may disappear from view.
- Story cutscenes are videos, so the world freeze and free camera do not apply to them.
- If the tiles of a high-resolution photo do not line up, the photo is saved at screen resolution instead and the panel says so.

## Uninstall

Close the game and delete `RERev.PhotoMode.asi`, `RERev.PhotoMode.ini` and `RERev.PhotoMode.log` from the `scripts` folder. Your photos stay in `Pictures\RE Revelations Photo Mode`.

## Reporting problems

Reports go to the **Bugs** tab of this mod's Nexus Mods page.

1. Play until the problem happens, then close the game.
2. Before starting the game again, put these files from the `scripts` folder into one ZIP, upload it somewhere like Google Drive and add the share link to your report (the log is rewritten every time the game starts):
   - `RERev.PhotoMode.log`
   - `RERev.PhotoMode.ini`
3. Describe what you saw, the episode, what you were doing in the photo mode (for example world freeze, free camera, high-resolution photo) and the other mods you use.

The files contain only game and mod data (settings and activity), no personal information.

## Building

On macOS or Linux you need a C++17 compiler, Python 3 and the MinGW-w64 i686 compilers (`i686-w64-mingw32-gcc`, `i686-w64-mingw32-g++`). Dear ImGui and MinHook are included in `vendor`.

```sh
./build.sh
```

The result is `dist/RERev.PhotoMode.asi`. See `LICENSE` and `THIRD_PARTY_LICENSES.txt` for licences.
