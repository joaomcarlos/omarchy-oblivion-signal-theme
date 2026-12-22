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

## Linux host

```sh
/usr/bin/python3 tab5/feed.py "$PORT"
```

Use a stable /dev/serial/by-id path for PORT. The host needs CAVA with
PipeWire and Python with PyGObject. Run in the desktop user's session.
For automatic reconnection use a systemd user service with Restart=always
and RestartSec=3. Only one host feed may own the port.

## macOS host

macOS 14.2 or newer with the Xcode command line tools (`swiftc`). Build and
install the native host and its LaunchAgent:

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

USB lines use F plus 48 two-digit hex levels, M for Spotify metadata, S/L for
status and lyrics, and escaped B/J/E packets for JPEG video frames. A bare M
clears the track. Touch sends P, T or N for previous, play/pause or next.
SRC+/SRC- change the video source. On Linux, HEART toggles the current track
saved state and H+/H- confirm the result to the firmware. FPS reports display
loop iterations.
