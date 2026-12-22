"""Toggle the current Spotify desktop track from the Tab5 Linux bridge."""
import json
import os
import subprocess
import sys
import time

os.environ['GDK_BACKEND'] = 'x11'
import gi
gi.require_version('Gdk', '3.0')
from gi.repository import Gdk, GdkX11


def spotify_window():
    clients = json.loads(subprocess.check_output(['hyprctl', 'clients', '-j'], timeout=1))
    client = next(c for c in clients if c['class'] == 'Spotify' and c['xwayland'] and c['mapped'])
    for window in Gdk.Screen.get_default().get_window_stack():
        props = subprocess.check_output(['xprop', '-id', str(window.get_xid()),
                                         '_NET_WM_PID', 'WM_CLASS'], text=True, timeout=1)
        if f'= {client["pid"]}\n' in props and '"Spotify"' in props:
            return window, client['address']
    raise RuntimeError('Spotify window not found')


def saved(window):
    # The green saved check sits beside the title in the desktop player's footer.
    # Exclude the cover and the central transport buttons.
    width = min(600, window.get_width() // 3) - 80
    region = Gdk.pixbuf_get_from_window(window, 80, window.get_height()-60, width, 32)
    pixels = region.get_pixels()
    count = 0
    for i in range(0, len(pixels)-2, region.get_n_channels()):
        r, g, b = pixels[i:i+3]
        if g > 145 and g > r + 75 and g > b + 50:
            count += 1
    return count >= 50


def current(track):
    result = subprocess.check_output(['busctl', '--user', 'get-property',
        'org.mpris.MediaPlayer2.spotify', '/org/mpris/MediaPlayer2',
        'org.mpris.MediaPlayer2.Player', 'Metadata'], timeout=1, text=True)
    return f'"mpris:trackid" s "{track}"' in result


def toggle(track):
    window, address = spotify_window()
    before = saved(window)
    if not track.startswith('/com/spotify/track/') or not current(track):
        return '?'
    action = 'hl.dsp.send_shortcut({mods="ALT SHIFT",key="B",window="address:' + address + '"})'
    subprocess.run(['hyprctl', 'dispatch', action], check=True, stdout=subprocess.DEVNULL, timeout=1)
    for _ in range(20):
        time.sleep(.1)
        if saved(window) != before:
            time.sleep(.15)
            if saved(window) != before and current(track):
                return '-' if before else '+'
    return '?'


if __name__ == '__main__':
    print(toggle(sys.argv[1]))
