# Clifford the Big Red Dog: Learning Activities for macOS and Windows 10/11

An unofficial port of **Clifford the Big Red Dog: Learning Activities** (Scholastic / ImaginEngine, 2001)
to Apple Silicon Macs and modern 64-bit Windows.

It isn't a remake. The app runs the game's own program, `Clifford.exe` from your CD, unchanged, inside a
small purpose-built Windows environment: an x86 interpreter plus native versions of the Windows, DirectDraw
and Miles Sound System functions the game uses. So Clifford, Cleo, T-Bone and the activities look, sound
and play as they did in 2001.

![The Birdwell Island map of Clifford Learning Activities, running in the port on a Mac](docs/screenshot.jpg)

*The Birdwell Island map, running on a Mac. Game artwork © 2001 Scholastic.*

**Status:** tested by playing it fully on real machines: an Apple Silicon Mac (macOS) and a Windows PC. Every
activity works except printing in the poster maker (see [Playing](#playing)).

**You need your own CD.** Apart from the screenshot above, nothing from the game is included in this
repository or in the downloads. On first
launch the app asks for an image of your disc and copies the game files out of it.

## Download and install

Get the latest version from the [Releases page](https://github.com/vanseters/Clifford/releases/latest):

* **Mac** (Apple Silicon, macOS 11 or later): `Clifford-Mac.dmg`. Open it, drag **Clifford** into
  Applications. The first time, macOS can't verify the app: click **Done**, then **System Settings →
  Privacy & Security → Open Anyway**.
* **Windows 10/11** (64-bit): `Clifford-Windows.exe`. There's nothing to install; put it anywhere and
  double-click it. If "Windows protected your PC" appears, click **More info → Run anyway**.

The warnings appear because the builds aren't signed with a paid Apple or Microsoft developer certificate.

## First launch

Click **Choose CD image…** and pick your disc image: an `.iso` of the disc, or a `.cue` file (keep the
matching `.bin` in the same folder). You can also drag the file onto the window.

The app copies what the original setup installed plus the game's data file from the CD, about 430 MB in
all; after that the disc image isn't needed any more and you can move or delete it. The disc has no copy
protection, so a plain `.iso` is all you need. The Mac half of this hybrid disc (a Classic Mac OS program)
isn't used.

## Playing

Everything works as in the original: the mouse for everything, the keyboard to type a player's name. The
**STOP** sign quits (after the credits).

| | |
|---|---|
| Full screen on/off | **Alt+Enter** or **F11** (Windows), **⌘F** or **F11** (Mac) |
| Quit | the **STOP** sign, or close the window / **⌘Q** |

The game's 640×480 screen keeps its shape at any window size; pixels are scaled sharply, with black bars in
full screen.

In T-Bone's maze you steer by moving the mouse, as on the original, where the game re-centred the
pointer behind the scenes. The port moves your real pointer the same way and keeps it inside the game
picture while you're steering, so it can't wander off the window.

Printing (the posters and pictures) isn't supported: the game behaves as if no printer were installed.

## Where your players are kept

* **Mac:** `~/Library/Application Support/Scholastic/Clifford Learning Activities/`
* **Windows:** `%APPDATA%\Scholastic\Clifford Learning Activities\`

Inside, `CD` holds the data file copied from your disc (it plays as the CD drive, D:), and
`C/Program Files/Scholastic/Clifford` is the installed game, laid out the way Scholastic's setup does it,
with the players' progress in `SAVE000.IEU`. `C/WINDOWS/FONTS` holds the game's two ScholBroadway fonts.
`clifford.log` is the port's log, started fresh at each launch. To re-import the CD, quit and delete the
`CD` folder.

## Faithfulness notes

* The game runs at its original 640×480 in 16-bit high colour, drawn through GDI DIB sections as on
  Windows 98 (the game switches the display mode with DirectDraw, then draws with GDI).
* Speech, music and sound effects are mixed natively from the game's own Miles Sound System calls.
* The installed layout is recreated as the original setup made it: `Clifford.exe` and `CL_Cache.ief` are
  unpacked from the CD's InstallShield cabinet, the ScholBroadway fonts go into the Windows fonts folder, and
  the big data file `DATA\CLIFFORD.IEF` is read from the "CD".

## Reporting a problem

Please [open an issue](https://github.com/vanseters/Clifford/issues/new/choose). The form asks for
`clifford.log` from the data folder (see above), which records the port's version, which copy of the game
was loaded and anything the port didn't handle. Please don't attach game files, disc images or saved games.

## Building from source

You need CMake 3.20+ and a C++17 compiler (Xcode command line tools on the Mac, Visual Studio 2022 on
Windows). SDL2 and FreeType are downloaded and built automatically.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

On Linux the same build works too; it's used for automated testing. To use system SDL2/FreeType instead of
downloading them, add `-DDH_FETCH_DEPS=OFF`.

For testing and bug-hunting there are a few environment variables: `CLF_DATA` (use another data folder),
`CLF_HEADLESS=1` (no window or sound), `CLF_SCRIPT` (scripted mouse and keyboard input plus screenshots; the
commands are listed at the top of `src/main.cpp`), `CLF_LOG` and `CLF_TRACE=1` (log every Windows call the
game makes). `Clifford --import <image>` imports a disc image from the command line.

**Releasing:** CI builds every push to `main`. To publish a version, raise the version in `CMakeLists.txt`
and add its section to `CHANGELOG.md` in the same push. CI then builds the Mac and Windows downloads and
publishes them as release `vX.Y.Z`. Pushes that don't change the version publish nothing.

## How it works

```
src/
  cpu.cpp          32-bit x86 interpreter (i486 + x87)
  emu.cpp          guest memory, heap, API thunks           modules.cpp     PE loader for the EXE and its DLLs
  kernel32*.cpp    files, memory, time                      advapi32.cpp    registry; WINMM
  msvcrt.cpp       the Visual C++ 6 runtime functions       extras.cpp      file mappings, IMM32, printing stubs
  ui_user_core.cpp windows, messages, input                 ui_user32.cpp   the USER32 functions
  ui_gdi.cpp       DCs in 1/8/16/24/32 bpp, DIB sections    ui_font.cpp     fonts (FreeType), incl. the game's own
  ui_menu.cpp      menus                                    ui_controls.cpp buttons, edits, list boxes, scroll bars
  ui_dialog.cpp    dialog templates, message boxes
  ddraw.cpp        DirectDraw (display mode, surfaces)      mss.cpp         Miles (MSS32) sample API + mixer
  host_sdl.cpp     window, scaling, input, audio            importer.cpp    CD image (ISO 9660, .cue/.bin) and
  welcome.cpp      first-run screen                                         InstallShield cabinet reader
```

The runtime comes from the [Civil War General port](https://github.com/vanseters/CivilWar) (interpreter from
the [Duck Hunter port](https://github.com/vanseters/DuckHunter), window manager from the
[Yukon Trail port](https://github.com/vanseters/YukonTrail)). For Clifford, GDI was extended from 8-bit
palettized drawing to high colour, and MSVCRT, file mappings and an InstallShield 5 cabinet reader were added.

## Legal

This is an unofficial fan project, not affiliated with Scholastic, ImaginEngine or Norman Bridwell's estate.
*Clifford the Big Red Dog* is a trademark of Norman Bridwell; *Clifford the Big Red Dog: Learning
Activities* is © 2001 Scholastic Inc. The game's program, art, sound and fonts come only from the user's
own CD; the one exception is the screenshot in `docs/`, shown to illustrate the port. The app icon was made
for this port; it isn't taken from the game.

The port's source code is licensed under the GNU General Public License v3.0 (see `LICENSE`). SDL2 is used
under the zlib license and FreeType under the FreeType License. The fonts in `fonts/` are renamed subsets of
the Liberation fonts, under the SIL Open Font License 1.1.
