# Oblivion for M5Stack Tab5

Standalone landscape firmware for the ESP32-P4 Tab5. The Linux host sends the
rail's 48 mono PipeWire bands over USB and reads Spotify through session MPRIS.
The spectrum follows the desktop output, including other apps.

Build with M5Stack ESP32 3.3.10, M5Unified and M5GFX. The default Tab5 target
is for pre-v3 silicon. Check the chip revision and back up the entire flash
before replacing another dashboard. Stop any previous serial feed first.

```sh
arduino-cli compile -b m5stack:esp32:m5stack_tab5 tab5/Oblivion
arduino-cli upload -b m5stack:esp32:m5stack_tab5 -p "$PORT" tab5/Oblivion
/usr/bin/python3 tab5/feed.py "$PORT"
```

Use a stable /dev/serial/by-id path for PORT. The host needs CAVA with
PipeWire and Python with PyGObject. Run in the desktop user's session.
For automatic reconnection use a systemd user service with Restart=always
and RestartSec=3. Only one host feed may own the port.

USB lines use F plus 48 two-digit hex levels, or M plus a playing flag,
tab, title, tab and artist. A bare M clears the track. Touch sends P, T or N
for previous, play/pause or next. FPS reports count display loop iterations.
