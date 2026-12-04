# Sonica for iPhone

The iPhone app will live here. Nothing is built yet; this folder is reserved for it.

## What goes here

- **SwiftUI screens that match the Android app**: the same layout, the same features, the same behavior. The
  current Android app (in [dxtchman/sonica](https://github.com/dxtchman/sonica)) is the reference.
- **The engine underneath**: Swift calls the shared C++ engine through its C interface,
  `engine/include/sonica/sonica.h`. All playback, sound processing, Automix, the DJ Deck and library sync happen
  in the engine, exactly as on every other platform, so the sound is bit-identical to Android and the desktop.
- **What only an iPhone has**: background audio (an `AVAudioSession` playback category), the lock screen and
  Control Center (`MPNowPlayingInfoCenter`, `MPRemoteCommandCenter`), CarPlay, AirPlay, and headphone and
  Bluetooth controls. Sound goes out through miniaudio's Core Audio backend, which the engine already builds for
  iOS (as Objective-C, `engine/src/output/miniaudio_impl.m`, so it can use `AVAudioSession`).

## What exists today

- The engine builds for the iPhone in CI (the `ios` job in `.github/workflows/ci.yml`): FFmpeg made with
  `cmake/ffmpeg/build-ffmpeg.sh ios`, then the engine, its tests and `sonica-play` compiled and linked for
  `arm64` iOS 15+. CI can't run iPhone code, so this proves the code compiles and links, nothing more.
- It has not run on an iPhone. There is no Mac here, so iPhone builds happen only on GitHub's Macs for now.

## Still to decide or do

- The Xcode project (or a Swift package) for the app, how it includes the engine (most likely a static library
  or an XCFramework built by CMake), signing and TestFlight.
- An iPhone-simulator build (`build-ffmpeg.sh ios-simulator` already exists) so the golden test can run in CI.
- The order: the iPhone is stage 5 of the plan in the main README, after the engine, the desktop and Android.

See the main [README](../../README.md) for how to build the engine for iOS today.
