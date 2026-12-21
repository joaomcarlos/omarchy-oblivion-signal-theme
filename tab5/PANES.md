# Tab5 media panes on Linux

Tap anywhere outside the playback buttons once to cycle through FFT, FFT over video, video, FFT with lyrics, and video with lyrics. Only the center button pauses or resumes Spotify. The top strip stays outside the video. The device starts on the original FFT pane.

Use the updated firmware and Linux feed together. In addition to the base feed dependencies, install `yt-dlp`, `ffmpeg`, and Pillow for the Python interpreter running the service. Alternatively install Pillow locally with `uv pip install --python /usr/bin/python --target ~/.local/lib/oblivion-tab5 pillow`. Run `/usr/bin/python -m unittest test_media` from this directory.

Video panes send artist and title to YouTube. The feed selects a close duration match, resolves an HTTPS stream and pipes silent frames through FFmpeg in memory. If the first search or stream fails, the feed tries alternate matches and a shorter artist and title query. Video and lyric panes request timestamped lines from LRCLIB using artist, title, album and duration. When video is missing, the display shows timed lyrics if available and otherwise leaves the background blank. Different edits or intros can shift the picture relative to Spotify. Spotify supplies the playback clock, pause state and track changes.

The host interleaves small video chunks with FFT values and timed text. The Tab5 draws the spectrum, peak markers, reflections and lyrics at display resolution. Only the video is JPEG compressed. The host skips superseded video frames while waiting for an acknowledgement. The macOS feed only supports the original FFT pane.
