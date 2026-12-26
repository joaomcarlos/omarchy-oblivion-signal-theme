# Oblivion for M5Stack Tab5

Standalone landscape firmware for the ESP32-P4 Tab5. The host sends the rail's
48 mono bands over USB and reads Spotify track metadata and playback controls.
The spectrum follows the desktop output, including other apps.

Build with M5Stack ESP32 3.3.10, M5Unified and M5GFX. The default Tab5 target
is for pre-v3 silicon. Check the chip revision and back up the entire flash
before replacing another dashboard. Stop any previous serial feed first.

```sh
arduino-cli compile -b m5stack:esp32:m5stack_tab5 tab5/Oblivion
arduino-cli upload -b m5stack:esp32:m5stack_tab5 -p "$PORT" tab5/Oblivion
```

## Room sensor

The Tab5 listens for a Xiaomi MJ_HT_V1 thermometer over its own Bluetooth and
shows temperature and humidity under the artist. It needs no pairing or host
support. The line disappears after five minutes without a reading. Changes are
logged as `RATE room` lines. Check the packet decoder with:

```sh
c++ tab5/test_mijia.cpp -o /tmp/test_mijia && /tmp/test_mijia
```

## Linux host

```sh
/usr/bin/python3 tab5/feed.py "$PORT"
```

Use a stable /dev/serial/by-id path for PORT. The host needs CAVA with
PipeWire and Python with PyGObject. Run in the desktop user's session.
For automatic reconnection use a systemd user service with Restart=always
and RestartSec=3. Only one host feed may own the port.

## macOS host

macOS 14.2 or newer with the Xcode command line tools (`swiftc`) and an Apple
Development signing identity. The stable signature keeps the system-audio
permission across rebuilds. Build and install the native host and its LaunchAgent:

```sh
sh tab5/install-mac.sh
```

It installs the app bundle at `~/Applications/OblivionTab5.app` and
`~/Library/LaunchAgents/com.joaocarlos.oblivion-tab5.plist`, then starts it.
The host waits for the Tab5 USB port (`/dev/cu.usbmodem*`) and uses Core Audio
process taps for system audio and AppleScript for Spotify. Lyrics come from
LRCLIB. Video uses `yt-dlp` and `ffmpeg`; install them with Homebrew:

```sh
brew install yt-dlp ffmpeg
```

On the first Tab5 connection, allow **System Audio Recording** and control of
**Spotify** when macOS asks. If a prompt was dismissed, enable them in System
Settings > Privacy & Security > Screen & System Audio Recording and Automation,
then reload the agent with `launchctl kickstart -k
gui/$(id -u)/com.joaocarlos.oblivion-tab5`.

Logs go to `~/Library/Logs/oblivion-tab5.log` and
`~/Library/Logs/oblivion-tab5.err.log`. To test the USB protocol without audio
Spotify or media, run `~/Applications/OblivionTab5.app/Contents/MacOS/OblivionTab5
--no-audio --no-spotify --no-media --port "$PORT"`; `--selftest` checks the FFT math.

### macOS handoff checklist

Run this on the Mac that will host the Tab5:

```sh
git pull --ff-only
brew install yt-dlp ffmpeg jpeg-turbo
jpeg_prefix=$(brew --prefix jpeg-turbo)
cc -O3 -I"$jpeg_prefix/include" -c tab5/mac/jpeg_encoder.c -o /tmp/jpeg_encoder.o
swiftc -O -swift-version 5 -target "$(uname -m)-apple-macos14.2" \
  -framework Accelerate -framework AppKit -framework AudioToolbox -framework CoreAudio \
  -import-objc-header tab5/mac/jpeg_encoder.h -L"$jpeg_prefix/lib" -ljpeg \
  tab5/mac/OblivionTab5.swift /tmp/jpeg_encoder.o -o /tmp/OblivionTab5
/tmp/OblivionTab5 --selftest
sh tab5/install-mac.sh
```

Connect the Tab5 and allow **System Audio Recording** and **Spotify automation**.
Open an FFT+Video pane, then verify in
`~/Library/Logs/oblivion-tab5.log` that the process connects, reports audio,
receives pane changes, finds video, and continues sending frames. Confirm that:

1. Timed lyrics update and Unicode punctuation/accents render without mojibake.
2. Video and FFT appear together without darkening the video.
3. Tapping either edge changes the video source.
4. Playback controls and the FFT continue working while video/lyrics run.

Use these diagnostics:

```sh
tail -f ~/Library/Logs/oblivion-tab5.log
tail -f ~/Library/Logs/oblivion-tab5.err.log
launchctl kickstart -k "gui/$(id -u)/com.joaocarlos.oblivion-tab5"
```

If the build fails, fix the Swift/macOS API error before changing protocol
behavior. If media fails at runtime, verify `yt-dlp`, `ffmpeg`, and `/usr/bin/curl`
are callable by the LaunchAgent; use `--no-media` to isolate the FFT/Spotify path.

USB lines use F plus 48 two-digit hex levels, M for Spotify metadata, S/L for
status and lyrics, and escaped B/J/E packets for JPEG video frames. A bare M
clears the track. Touch sends P, T or N for previous, play/pause or next.
SRC+/SRC- change the video source. On Linux, HEART toggles the current track
saved state and H+/H- confirm the result to the firmware. FPS reports display
loop iterations.
