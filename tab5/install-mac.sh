#!/bin/sh
# Build and install the macOS Oblivion Tab5 host as a LaunchAgent.
set -eu

cd "$(dirname "$0")"
label=com.joaocarlos.oblivion-tab5
app="$HOME/Applications/OblivionTab5.app"
agent="$HOME/Library/LaunchAgents/$label.plist"

if ! command -v yt-dlp >/dev/null 2>&1 || ! command -v ffmpeg >/dev/null 2>&1; then
    echo "Warning: yt-dlp and ffmpeg are recommended for Tab5 video. Install with: brew install yt-dlp ffmpeg" >&2
fi

mkdir -p "$HOME/Applications" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"
tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT

jpeg_prefix=$(brew --prefix jpeg-turbo)
cc -O3 -I"$jpeg_prefix/include" -c mac/jpeg_encoder.c -o "$tmpdir/jpeg_encoder.o"
swiftc -O -swift-version 5 -target "$(uname -m)-apple-macos14.2" \
    -framework Accelerate -framework AppKit -framework AudioToolbox -framework CoreAudio \
    -import-objc-header mac/jpeg_encoder.h -L"$jpeg_prefix/lib" -ljpeg \
    mac/OblivionTab5.swift "$tmpdir/jpeg_encoder.o" -o "$tmpdir/OblivionTab5"

identity=$(security find-identity -v -p codesigning | awk -F '"' '/Apple Development/ { print $2; exit }')
if [ -z "$identity" ]; then
    echo "error: no Apple Development signing identity found; create one in Xcode > Settings > Accounts" >&2
    exit 1
fi

mkdir -p "$app/Contents/MacOS"
install -m 755 "$tmpdir/OblivionTab5" "$app/Contents/MacOS/OblivionTab5"
cat > "$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key><string>OblivionTab5</string>
    <key>CFBundleIdentifier</key><string>com.joaocarlos.oblivion-tab5</string>
    <key>CFBundleName</key><string>Oblivion Tab5</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>1.0</string>
    <key>LSUIElement</key><true/>
    <key>LSMinimumSystemVersion</key><string>14.2</string>
    <key>NSAudioCaptureUsageDescription</key>
    <string>Oblivion Tab5 reads the desktop audio spectrum for the Tab5 display.</string>
    <key>NSAppleEventsUsageDescription</key>
    <string>Oblivion Tab5 reads the current Spotify track and sends playback controls.</string>
</dict>
</plist>
PLIST

codesign --force --timestamp=none --sign "$identity" "$app"

cat > "$agent" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key><string>$label</string>
    <key>ProgramArguments</key>
    <array><string>$app/Contents/MacOS/OblivionTab5</string></array>
    <key>RunAtLoad</key><true/>
    <key>KeepAlive</key><true/>
    <key>ThrottleInterval</key><integer>3</integer>
    <key>StandardOutPath</key><string>$HOME/Library/Logs/oblivion-tab5.log</string>
    <key>StandardErrorPath</key><string>$HOME/Library/Logs/oblivion-tab5.err.log</string>
</dict>
</plist>
PLIST

launchctl bootout "gui/$(id -u)/$label" >/dev/null 2>&1 || true
for _ in 1 2 3 4 5; do
    launchctl print "gui/$(id -u)/$label" >/dev/null 2>&1 || break
    sleep 1
done
launchctl bootstrap "gui/$(id -u)" "$agent"
launchctl kickstart -k "gui/$(id -u)/$label"
echo "Installed $app and started $label"
