"""Stream the Oblivion rail FFT and Spotify MPRIS state over USB CDC."""
import os
from pathlib import Path
import selectors
import subprocess
import sys
import termios
import time
import tty

from gi.repository import Gio, GLib

PLAYER = "org.mpris.MediaPlayer2.Player"
ACTIONS = {b"P": "Previous", b"T": "PlayPause", b"N": "Next"}
CONFIG = Path(__file__).resolve().parents[1] / "rail/cava.conf"


def metadata(player):
    result = player.call_sync("org.freedesktop.DBus.Properties.GetAll",
                              GLib.Variant("(s)", (PLAYER,)),
                              Gio.DBusCallFlags.NONE, 150, None)
    props = result.unpack()[0]
    meta = props.get("Metadata", {})
    title = meta.get("xesam:title", "Spotify")
    artist = ", ".join(meta.get("xesam:artist", []))
    playing = int(props.get("PlaybackStatus") == "Playing")
    clean = lambda s: " ".join(s.split())[:80]
    return props, f"M{playing}\t{clean(title)}\t{clean(artist)}\n".encode()


def spectrum(line):
    values = line.rstrip(b";\r\n").split(b";")
    if len(values) != 48:
        return b""
    return b"F" + bytes(min(255, max(0, round(int(n)*.255))) for n in values).hex().encode() + b"\n"


def stream(fd, cava, player):
    sel = selectors.DefaultSelector()
    sel.register(fd, selectors.EVENT_READ)
    sel.register(cava.stdout, selectors.EVENT_READ)
    incoming = b""
    refresh = 0
    pane = 0
    media = None
    ready = True
    sent = 0
    pending = b''
    previous = None
    generation = -1
    displayed_track = None
    like = None
    while True:
        if like and like.poll() is not None:
            reply = like.communicate()[0].strip()
            reply = reply if reply in (b'+', b'-') else b'?'
            print('Double-tap like result', reply.decode(), flush=True)
            os.write(fd, b'H' + reply + b'\n')
            like = None
        timeout = .002 if ready and pane in (1, 2, 4, 5) else .025
        for key, _ in sel.select(0 if pending else timeout):
            if key.fd == fd:
                data = os.read(fd, 1024)
                if not data:
                    return
                incoming += data
                while b"\n" in incoming:
                    msg, incoming = incoming.split(b"\n", 1)
                    msg = msg.strip()
                    if msg in (b'V0', b'V1', b'V2', b'V3', b'V4', b'V5', b'V6', b'V7') or msg.startswith(b'FPS '):
                        requested = 0 if msg.startswith(b'FPS ') else int(msg[1:])
                        if requested != pane:
                            if media is None:
                                from media import Media
                                media = Media()
                                media.binary = True
                            pane = requested
                            previous = None
                            pending = b''
                            media.sent_frame = None
                            refresh = 0
                            ready = True
                            print('Pane', pane + 1, flush=True)
                    if msg.startswith(b'RATE '):
                        print(msg.decode(errors='replace'), flush=True)
                    if msg == b'K':
                        ready = True
                    elif msg in (b'SRC-', b'SRC+') and pane in (1, 2, 4, 5):
                        media.switch_source(1 if msg == b'SRC+' else -1)
                        refresh = 0
                    elif msg == b'HEART' and displayed_track and like is None:
                        print('Double-tap like requested', flush=True)
                        # Keep the video loop responsive while the desktop confirms the change.
                        like = subprocess.Popen([sys.executable, Path(__file__).with_name('spotify_like.py'),
                                                 displayed_track], stdout=subprocess.PIPE)
                    elif msg in ACTIONS:
                        try:
                            player.call_sync(ACTIONS[msg], None, Gio.DBusCallFlags.NONE, 500, None)
                        except GLib.Error as error:
                            print(error, flush=True)
                        refresh = 0
                    elif msg.startswith(b"FPS "):
                        print(msg.decode(errors="replace"), flush=True)
                incoming = incoming[-512:]
            else:
                line = cava.stdout.readline()
                if not line:
                    raise RuntimeError("CAVA stopped")
                fft = spectrum(line)
                if pane in (0, 1, 3, 5):
                    os.write(fd, fft)
        if time.monotonic() >= refresh:
            try:
                props, packet = metadata(player)
            except GLib.Error:
                props, packet = {}, b"M\n"
            if media:
                media.update(pane, props)
            displayed_track = props.get('Metadata', {}).get('mpris:trackid')
            os.write(fd, packet)
            refresh = time.monotonic() + (.25 if pane else .5)
        if pane in (0, 7):
            continue
        if generation != media.generation:
            generation = media.generation
            pending = b''
            previous = None
        status = media.video_status if pane not in (3, 6) and media.frame is None else ''
        caption = media.caption(pane)
        # Keep explicit lyrics in their own row even while video is unavailable.
        if pane in (1, 2) and media.frame is None and not status:
            status, caption = caption, ''
        text = (status, caption, pane not in (3, 6) and media.frame is None)
        if text != previous:
            for tag, value in zip(('S', 'L'), text):
                clean = ' '.join(value.split())[:180]
                # A nonempty status clears the last video buffer on the device.
                if tag == 'S' and text[2] and not clean:
                    clean = ' '
                os.write(fd, f'{tag}{pane}{clean}\n'.encode())
            previous = text
        if not pending and (ready or time.monotonic() - sent > 1):
            pending = media.render(pane)
            if pending:
                os.write(fd, b'B%dJ\n' % pane)
                ready = False
        # Yield between chunks so spectrum, touch and text never queue behind a JPEG.
        if pending:
            chunk, pending = pending[:768], pending[768:]
            escaped = chunk.replace(b'\x0b', b'\x0b+').replace(b'\n', b'\x0b*')
            os.write(fd, b'J' + escaped + b'\n')
            if not pending:
                os.write(fd, b'E%d\n' % pane)
                sent = time.monotonic()


if __name__ == "__main__":
    player = Gio.DBusProxy.new_for_bus_sync(
        Gio.BusType.SESSION, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None,
        "org.mpris.MediaPlayer2.spotify", "/org/mpris/MediaPlayer2", PLAYER, None)
    with open(sys.argv[1], "r+b", buffering=0) as port:
        tty.setraw(port.fileno())
        termios.tcflush(port.fileno(), termios.TCIOFLUSH)
        with subprocess.Popen(["cava", "-p", CONFIG], stdout=subprocess.PIPE, bufsize=0) as cava:
            try:
                stream(port.fileno(), cava, player)
            finally:
                cava.terminate()
