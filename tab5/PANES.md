# Tab5 media controls on Linux

Tap **FFT**, **Lyrics** or **Video** beside the playback buttons to toggle each layer independently. An orange square marks an active layer. The display starts with FFT alone. You can enable all three together or turn everything off and leave the track information and playback controls visible.

With Video enabled, tap the left or right edge to select the previous or next video for the current song. Changing layers keeps that selection. The playback buttons still control Spotify. Tapping the middle of the video does nothing.

Use the updated firmware and Linux feed together. In addition to the base feed dependencies, install `yt-dlp`, `ffmpeg`, and Pillow for the Python interpreter running the service. Alternatively install Pillow locally with `uv pip install --python /usr/bin/python --target ~/.local/lib/oblivion-tab5 pillow`. Run `/usr/bin/python -m unittest test_media` from this directory.

Enabling video sends artist and title to YouTube. Spotify supplies track metadata and playback position but no playable music video URL through MPRIS. The feed prefers artist and VEVO music videos, then verified uploads and other matches. It skips Topic and official audio uploads, resolves an HTTPS stream and pipes silent frames through FFmpeg in memory. Eight seconds of nearly unchanged imagery triggers another candidate. A long still scene can also trigger this check. If the first search or stream fails, the feed tries alternate matches and a shorter artist and title query. Enabling video or lyrics requests timestamped lines from LRCLIB using artist, title, album and duration. When video is missing, the display shows timed lyrics if available and otherwise leaves the background blank. Different edits or intros can shift the picture relative to Spotify. Spotify supplies the playback clock, pause state and track changes.

The host interleaves small video chunks with FFT values and timed text. The Tab5 draws the spectrum, peak markers, reflections and lyrics at display resolution. Only the video is JPEG compressed. The host skips superseded video frames while waiting for an acknowledgement. The macOS feed only supports FFT.
