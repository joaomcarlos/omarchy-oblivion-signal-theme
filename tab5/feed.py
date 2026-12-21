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
    return f"M{playing}\t{clean(title)}\t{clean(artist)}\n".encode()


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
    while True:
        for key, _ in sel.select(.1):
            if key.fd == fd:
                data = os.read(fd, 1024)
                if not data:
                    return
                incoming += data
                while b"\n" in incoming:
                    msg, incoming = incoming.split(b"\n", 1)
                    msg = msg.strip()
                    if msg in ACTIONS:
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
                os.write(fd, spectrum(line))
        if time.monotonic() >= refresh:
            try:
                packet = metadata(player)
            except GLib.Error:
                packet = b"M\n"
            os.write(fd, packet)
            refresh = time.monotonic() + .5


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
