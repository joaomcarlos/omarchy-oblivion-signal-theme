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
import unicodedata
from urllib.parse import urlencode
from urllib.request import urlopen

sys.path.append(str(Path.home() / '.local/lib/oblivion-tab5'))
from PIL import Image, ImageChops, ImageOps, ImageStat

SIZE = (640, 264)
FPS = 60
PANEL_PUNCTUATION = str.maketrans({
    '\u00a0': ' ', '\u2010': '-', '\u2011': '-', '\u2012': '-', '\u2013': '-',
    '\u2014': '-', '\u2018': "'", '\u2019': "'", '\u201a': "'", '\u201b': "'",
    '\u201c': '"', '\u201d': '"', '\u201e': '"', '\u201f': '"', '\u2026': '...',
    '\u2122': '(TM)', '\u00df': 'ss', '\u00e6': 'ae', '\u00c6': 'AE',
    '\u00f8': 'o', '\u00d8': 'O', '\u0153': 'oe', '\u0152': 'OE',
    '\u0142': 'l', '\u0141': 'L',
})


def panel_text(text):
    normalized = unicodedata.normalize('NFKD', text.translate(PANEL_PUNCTUATION))
    output = []
    for char in normalized:
        if 0x20 <= ord(char) <= 0x7e:
            output.append(char)
        elif char.isspace():
            output.append(' ')
        elif not unicodedata.combining(char):
            output.append('?')
    return ''.join(output)


@lru_cache(maxsize=16)
def lyrics(title, artist, album, duration):
    query = urlencode(dict(track_name=title, artist_name=artist, album_name=album,
                           duration=round(duration)))
    with urlopen('https://lrclib.net/api/get?' + query, timeout=8) as response:
        lrc = json.load(response).get('syncedLyrics') or ''
    return sorted((60 * int(m) + float(s), text.strip())
                  for m, s, text in re.findall(r'\[(\d+):(\d+(?:\.\d+)?)\](.*)', lrc))


@lru_cache(maxsize=24)
def lookup(hour, *args):
    return subprocess.check_output(['yt-dlp', '--ignore-config', '--no-cache-dir',
                                    '--no-playlist', *args], timeout=12, text=True)


def source_rank(item, artist, duration):
    name = item['title'].casefold()
    channel = (item.get('channel') or item.get('uploader') or '').casefold()
    compact = lambda s: re.sub(r'[^\w]', '', s.casefold())
    owner = compact(channel) in {compact(artist) + suffix for suffix in ('', 'vevo', 'official', 'music')}
    verified = bool(item.get('channel_is_verified'))
    if channel.endswith(' - topic') or re.search(r'\b(audio only|official audio|full album|art track)\b', name):
        return None
    alternate = re.search(r'\b(visuali[sz]er|lyrics?|live|performance|concert|fan made)\b', name)
    official = not alternate and (re.search(r'\bofficial (music )?video\b', name) or
                                  (owner and verified))
    delta = abs((item.get('duration') or 0) - duration)
    if delta > (min(30, duration * .12) if official else 8):
        return None
    if official and owner:
        tier = 0
    elif official and verified:
        tier = 1
    elif owner or (verified and 'official' in name):
        tier = 2
    else:
        tier = 3
    labelled = re.search(r'\bofficial (music )?video\b', name)
    return tier, bool(alternate), not labelled, not verified, delta


def video(title, artist, duration, hour):
    # Keep version names in the first query. Strip credits and release tags on retry.
    short = re.split(r'\s*[(\[]|\s+-\s+|\s+feat\.', title, flags=re.I)[0].strip() or title
    words = re.findall(r'\w+', short.casefold())
    artists = re.findall(r'\w+', artist.casefold())
    tried = set()
    candidates = {}
    for attempt, query in enumerate((f'{artist} {title} official music video', f'{artist} {short}')):
        try:
            results = lookup(hour, '--flat-playlist', '-j', f'ytsearch10:{query}')
        except subprocess.SubprocessError:
            results = ''
        for row in results.splitlines():
            item = json.loads(row)
            name = (item.get('title') or '').casefold()
            channel = (item.get('channel') or item.get('uploader') or '').casefold()
            if not words or not all(w in name for w in words):
                continue
            if artists and not all(w in name or w in channel for w in artists):
                continue
            if any(w in name and w not in title.casefold() for w in
                   ('cover', 'karaoke', 'reaction', 'instrumental', 'slowed', 'sped up', 'remix')):
                continue
            if item.get('id') and item['id'] not in tried:
                rank = source_rank(item, artist, duration)
                if rank is not None:
                    candidates[item['id']] = rank
        # Give the simplified search a chance before settling for a visualizer.
        for key in sorted(candidates, key=candidates.get):
            if key in tried or (not attempt and candidates[key][0] > 1):
                continue
            if len(tried) >= 4:
                return
            tried.add(key)
            try:
                url = lookup(hour, '-f', 'bv[height<=480][protocol=https]/b[protocol=https]', '-g',
                             'https://www.youtube.com/watch?v=' + key).strip()
                if url.startswith('https://'):
                    print('YouTube candidate', key, 'tier', candidates[key][0], flush=True)
                    yield url
            except subprocess.SubprocessError:
                continue


class MotionCheck:
    def __init__(self):
        self.previous = None
        self.sampled = self.changed = -1

    def frozen(self, frame, position):
        # Sample playback time, so pauses and decoder stalls cannot trigger a skip.
        if position - self.sampled < .5:
            return False
        self.sampled = position
        sample = frame.resize((48, 20)).convert('L')
        if self.previous is None or ImageStat.Stat(ImageChops.difference(sample, self.previous)).mean[0] > 1:
            self.previous = sample
            self.changed = position
        return position - self.changed >= 8


class VideoSources:
    def __init__(self):
        self.urls = []
        self.results = None
        self.index = 0
        self.lock = threading.Lock()

    def resolve(self, args, index):
        # Only decoder workers wait for network lookups. A seek may overlap a search.
        with self.lock:
            if self.results is None:
                self.results = iter(video(*args, int(time.time() // 3600)))
            while index < 0 or index >= len(self.urls):
                url = next(self.results, None)
                if url is None:
                    break
                if url not in self.urls:
                    self.urls.append(url)
            if self.urls:
                return index % len(self.urls)


class Media:
    def __init__(self):
        self.source_step = 0
        self.source_track = None
        self.sources = VideoSources()
        self.key = None
        self.sent_frame = None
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
        step, self.source_step = self.source_step, 0
        if track != self.source_track:
            self.source_track = track
            self.sources = VideoSources()
            step = 0
        # All video panes already fetch lyrics for fallback.
        key = (track, pane in (1, 2, 4, 5)) if pane not in (0, 7) and track else None
        if self.key == key and not seek and not step:
            return
        if key == self.key and not key:
            return
        self.key = key
        self.generation += 1
        self.sources.index += step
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
            self.video_status = 'Finding video...'
            threading.Thread(target=self.play, args=(self.generation, title, artist, duration), daemon=True).start()
        self.lyric_status = 'Finding lyrics...'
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
            self.lyric_status = ''

    def switch_source(self, step):
        if self.key and self.key[1]:
            self.source_step += step

    def play(self, generation, *args):
        sources = self.sources
        index = sources.index
        tried = set()
        try:
            while generation == self.generation:
                index = sources.resolve(args, index)
                if generation != self.generation or index is None or index in tried:
                    break
                sources.index = index
                tried.add(index)
                self.decode(generation, sources.urls[index])
                index += 1
                if generation != self.generation:
                    return
                self.frame = None
                if self.position() >= args[2] - 2:
                    break
        except Exception as error:
            print('Video:', type(error).__name__, flush=True)
        if generation == self.generation:
            self.frame = None
            self.video_status = ''

    def decode(self, generation, url):
        try:
            start = self.position()
            command = ['ffmpeg', '-nostdin', '-loglevel', 'error', '-rw_timeout', '8000000',
                       '-ss', str(start), '-i', url, '-an', '-vf',
                       'scale=640:264:force_original_aspect_ratio=decrease:force_divisible_by=2,'
                       f'format=yuv420p,framerate=fps={FPS}:flags=scd,pad=640:264:(ow-iw)/2:(oh-ih)/2',
                       '-pix_fmt', 'rgb24', '-f', 'rawvideo', 'pipe:1']
            with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
                try:
                    if generation != self.generation:
                        return
                    self.decoder = proc
                    index = 0
                    last_raw = None
                    motion = MotionCheck()
                    while generation == self.generation:
                        when = start + index / FPS
                        wait = when - self.position()
                        if wait > 0:
                            time.sleep(min(wait, .015))
                            continue
                        raw = proc.stdout.read(SIZE[0] * SIZE[1] * 3)
                        if len(raw) != SIZE[0] * SIZE[1] * 3:
                            break
                        index += 1
                        if when >= self.position() - .15:
                            frame = Image.frombytes('RGB', SIZE, raw)
                            if motion.frozen(frame, when):
                                print('Static video, trying next source', flush=True)
                                break
                            # Skip exact repeats, including stills held across scene cuts.
                            if generation == self.generation and raw != last_raw:
                                self.frame = frame
                                last_raw = raw
                finally:
                    proc.kill()
        except OSError as error:
            print('Decoder:', type(error).__name__, flush=True)

    def render(self, pane):
        image = self.frame
        if pane not in (1, 2, 4, 5) or image is None or self.sent_frame is image:
            return b''
        self.sent_frame = image
        if pane in (1, 5):
            mirror = ImageOps.flip(image.crop((0, 162, 640, 213)))
            image.paste(mirror.point(lambda c: c // 2), (0, 213))
        binary = getattr(self, 'binary', False)
        qualities = (40, 25, 15) if pane in (1, 5) else (62, 44, 32, 20)
        for quality in qualities:
            buf = io.BytesIO()
            image.save(buf, 'JPEG', quality=quality)
            if binary:
                data = buf.getvalue()
                if len(data) <= (10000 if quality != qualities[-1] else 24576):
                    return data
                continue
            data = base64.b64encode(buf.getvalue())
            if len(data) < 32768:
                return data
        return b''

    def caption(self, pane):
        if pane in (0, 7):
            return ''
        if pane not in (3, 4, 5, 6) and (self.frame is not None or self.video_status):
            return ''
        lines = self.lines
        if not lines:
            return self.lyric_status if pane in (3, 6) or self.frame is not None else ''
        index = bisect.bisect_right(lines, self.position(), key=lambda row: row[0]) - 1
        return panel_text(lines[index][1]) if index >= 0 else ''
