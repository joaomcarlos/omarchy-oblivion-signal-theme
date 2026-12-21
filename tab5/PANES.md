# Tab5 media panes on Linux

Double tap anywhere within 300 ms to cycle through FFT, FFT over video, video, FFT with lyrics, and video with lyrics. A single tap toggles Spotify except on previous and next. The top strip stays outside the video. The device starts on the original FFT pane.

Use the updated firmware and Linux feed together. In addition to the base feed dependencies, install `yt-dlp`, `ffmpeg`, `fontconfig` and Pillow for the Python interpreter running the service. Alternatively install Pillow locally with `uv pip install --python /usr/bin/python --target ~/.local/lib/oblivion-tab5 pillow`. Run `/usr/bin/python -m unittest test_media` from this directory.

Video panes send artist and title to YouTube. The feed selects a close duration match, resolves an HTTPS stream and pipes silent frames through FFmpeg in memory. Lyric panes request timestamped lines from LRCLIB using artist, title, album and duration. Neither source guarantees coverage. Different edits or intros can shift the picture relative to Spotify. Spotify supplies the playback clock, pause state and track changes.

The Linux host sends one JPEG at a time and waits for the display to acknowledge it. The original FFT runs locally. The macOS feed only supports the original FFT pane.
