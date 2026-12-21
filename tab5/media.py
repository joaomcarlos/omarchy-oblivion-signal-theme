"""In-memory YouTube and timed lyric compositor for the Linux Tab5 feed."""
import base64
import bisect
from functools import lru_cache
import io
import json
from pathlib import Path
import re
import subprocess
import sys
import threading
import time
from urllib.parse import urlencode
from urllib.request import urlopen

sys.path.append(str(Path.home() / '.local/lib/oblivion-tab5'))
from PIL import Image, ImageDraw, ImageFont, ImageOps

SIZE = (480, 198)
BG = '#080d14'
FPS = 12
FONT = subprocess.check_output(['fc-match', '-f', '%{file}', 'sans:bold'], text=True)


@lru_cache(maxsize=16)
def lyrics(title, artist, album, duration):
    query = urlencode(dict(track_name=title, artist_name=artist, album_name=album,
                           duration=round(duration)))
    with urlopen('https://lrclib.net/api/get?' + query, timeout=8) as response:
        lrc = json.load(response).get('syncedLyrics') or ''
    return sorted((60 * int(m) + float(s), text.strip())
                  for m, s, text in re.findall(r'\[(\d+):(\d+(?:\.\d+)?)\](.*)', lrc))


@lru_cache(maxsize=4)
def video(title, artist, duration, hour):
    def lookup(*args):
        return subprocess.check_output(['yt-dlp', '--ignore-config', '--no-cache-dir',
                                        '--no-playlist', *args], timeout=25, text=True)
    results = lookup('--flat-playlist', '-j', f'ytsearch8:{artist} {title} official music video')
    candidates = []
    for row in results.splitlines():
        item = json.loads(row)
        name = item['title'].casefold()
        delta = abs((item.get('duration') or 0) - duration)
        words = re.findall(r'\w+', title.casefold().split('(')[0])
        if delta > 8 or not words or not all(w in name for w in words):
            continue
        if any(w in name and w not in title.casefold() for w in ('cover', 'karaoke', 'reaction', 'instrumental')):
            continue
        candidates.append((delta - 5 * ('official' in name) - 5 * ('video' in name), item['id']))
    for _, key in sorted(candidates)[:2]:
        try:
            url = lookup('-f', 'bv[height<=480][protocol=https]/b[protocol=https]', '-g',
                         'https://www.youtube.com/watch?v=' + key).strip()
            if url.startswith('https://'):
                return url
        except subprocess.SubprocessError:
            continue
    raise ValueError('No matching stream')


class Media:
    def __init__(self):
        self.key = None
        self.bands = bytes(48)
        self.lines = []
        self.frame = None
        self.clock = (0, 0, False)
        self.decoder = None
        self.generation = 0
        self.video_status = self.lyric_status = ''

    def position(self):
        pos, stamp, playing = self.clock
        return pos + (time.monotonic() - stamp if playing else 0)

    def update(self, pane, props):
        meta = props.get('Metadata', {})
        track = meta.get('mpris:trackid')
        pos = props.get('Position', 0) / 1e6
        playing = props.get('PlaybackStatus') == 'Playing'
        seek = abs(pos - self.position()) > .75
        self.clock = pos, time.monotonic(), playing
        key = (track, pane in (1, 2, 4), pane in (3, 4)) if pane and track else None
        if self.key == key and not seek:
            return
        if key == self.key and not key:
            return
        self.key = key
        self.generation += 1
        if self.decoder and self.decoder.poll() is None:
            self.decoder.kill()
        self.frame = None
        self.lines = []
        self.video_status = self.lyric_status = 'Waiting for Spotify'
        if not key:
            return
        title = meta.get('xesam:title', '')
        artist = (meta.get('xesam:artist') or [''])[0]
        duration = meta.get('mpris:length', 0) / 1e6
        if key[1]:
            self.video_status = 'Finding video…'
            threading.Thread(target=self.play, args=(self.generation, title, artist, duration), daemon=True).start()
        if key[2]:
            self.lyric_status = 'Finding lyrics…'
            threading.Thread(target=self.fetch, args=(self.generation, title, artist,
                             meta.get('xesam:album', ''), duration), daemon=True).start()

    def fetch(self, generation, *args):
        try:
            lines = lyrics(*args)
        except Exception as error:
            print('Lyrics:', type(error).__name__, flush=True)
            lines = []
        if generation == self.generation:
            self.lines = lines
            self.lyric_status = 'No timed lyrics'

    def play(self, generation, *args):
        try:
            url = video(*args, int(time.time() // 3600))
            if generation != self.generation:
                return
            start = self.position()
            command = ['ffmpeg', '-nostdin', '-loglevel', 'error', '-rw_timeout', '8000000',
                       '-ss', str(start), '-i', url, '-an', '-vf',
                       f'fps={FPS},scale=480:198:force_original_aspect_ratio=decrease,pad=480:198:(ow-iw)/2:(oh-ih)/2',
                       '-pix_fmt', 'rgb24', '-f', 'rawvideo', 'pipe:1']
            with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
                try:
                    if generation != self.generation:
                        return
                    self.decoder = proc
                    index = 0
                    while generation == self.generation:
                        when = start + index / FPS
                        if when > self.position():
                            time.sleep(.015)
                            continue
                        raw = proc.stdout.read(480 * 198 * 3)
                        if len(raw) != 480 * 198 * 3:
                            break
                        index += 1
                        if when >= self.position() - .15:
                            frame = Image.frombytes('RGB', SIZE, raw)
                            if generation == self.generation:
                                self.frame = frame
                finally:
                    proc.kill()
        except Exception as error:
            print('Video:', type(error).__name__, flush=True)
        if generation == self.generation:
            self.frame = None
            self.video_status = 'Video unavailable'

    def render(self, pane):
        frame = self.frame
        image = frame.copy() if frame and pane != 3 else Image.new('RGB', SIZE, BG)
        if pane == 1:
            image = Image.blend(Image.new('RGB', SIZE, BG), image, .38)
            mirror = ImageOps.flip(image.crop((0, 130, 480, 164)))
            image.paste(Image.blend(Image.new('RGB', mirror.size, BG), mirror, .45), (0, 164))
        draw = ImageDraw.Draw(image)

        def caption(text, y, size, color):
            while size >= 9:
                font = ImageFont.truetype(FONT, size)
                if font.getlength(text) <= 460:
                    break
                size -= 1
            draw.text((240, y), text, font=font, anchor='mm', fill=color,
                      stroke_width=2, stroke_fill='#05090e')

        if not frame and pane != 3:
            caption(self.video_status, 22 if pane == 1 else 90, 14, '#aac4d4')
        if pane in (3, 4):
            lines = self.lines
            i = bisect.bisect_right(lines, self.position(), key=lambda row: row[0]) - 1
            if not lines:
                caption(self.lyric_status, 49 if pane == 3 else 170, 14, '#aac4d4')
            elif i >= 0:
                caption(lines[i][1], 52 if pane == 3 else 170, 21,
                        '#86adbf' if pane == 3 else 'white')
        if pane in (1, 3):
            peak = max(self.bands)
            for i, value in enumerate(self.bands):
                x = 4 + 10 * i
                accent = value == peak
                for h in range(0, value * (92 if pane == 3 else 144) // 255, 4):
                    draw.rectangle((x, 160-h, x+6, 162-h), '#ff7549' if accent else '#b7d9ed')
                for h in range(0, value * 30 // 255, 4):
                    draw.rectangle((x, 166+h, x+6, 167+h), '#893e2a' if accent else '#315369')
        image = image.resize((320, 132), Image.Resampling.LANCZOS)
        for quality in (62, 40, 20, 8):
            buf = io.BytesIO()
            image.save(buf, 'JPEG', quality=quality)
            data = base64.b64encode(buf.getvalue())
            if len(data) < 32768:
                return b'J%d' % pane + data + b'\n'
        return b''
