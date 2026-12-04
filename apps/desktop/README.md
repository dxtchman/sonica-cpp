# Sonica for Windows, Mac and Linux

The desktop apps will live here. Nothing is built yet: the desktop screens are stage 2 (Linux) and stage 3
(Windows and Mac) of the plan; stage 1 is the engine.

## What goes here

- **Screens that match the current Linux desktop app** (the Compose Desktop app in
  [dxtchman/sonica](https://github.com/dxtchman/sonica)): the same layout, features and behavior, on Windows,
  macOS and Linux.
- **The engine underneath**: the shared C++ engine does all the playing, sound processing, Automix, DJ Deck and
  library sync. The screens only show it and send it commands.
- **What each system has**: media keys and the system's now-playing controls (MPRIS on Linux, the Now Playing
  center on the Mac, System Media Transport Controls on Windows), notifications, the tray, file associations,
  updates.

## Decided: native screens for each system

Speed and the least resources come first, so each system gets its own native screens instead of one shared
toolkit (Qt Quick was the other option). That means three sets of screens, kept identical by hand:

| System | Screens |
|---|---|
| macOS | SwiftUI / AppKit, calling the engine through `sonica.h` |
| Windows | the system's own UI (WinUI 3 or Win32 with Direct2D: to settle at stage 3) |
| Linux | **still to choose when stage 2 starts:** GTK 4 or Qt Widgets. The reference PC runs KDE Plasma, whose own toolkit is Qt |

The screens copy the current app's own look (its colors, cover-art gradients, layout), not each system's stock
widgets, so the choice is about weight and how well each toolkit draws custom screens, not about looks.

Until then, the desktop work is the engine itself, tried through `sonica-play` (`tools/sonica-play`), which
already plays songs on Linux with the full sound chain.

## What exists today

- The engine and `sonica-play` build and pass their tests on Linux. Windows (MSVC, FFmpeg from vcpkg) and macOS
  (Apple Silicon) have CI jobs that build, test and smoke-test them; the engine hasn't been tried on a real
  Windows PC or Mac.

See the main [README](../../README.md) for the plan and how to build.
