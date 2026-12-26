"""The feed must follow Spotify across a restart. Run: dbus-run-session /usr/bin/python3 tab5/test_feed.py"""
import os
import subprocess
import sys
import time

from gi.repository import Gio, GLib

NAME = 'org.mpris.MediaPlayer2.spotify'
XML = '''<node><interface name="org.mpris.MediaPlayer2.Player">
<property name="PlaybackStatus" type="s" access="read"/>
<property name="Metadata" type="a{sv}" access="read"/></interface></node>'''


def fake_spotify(title):
    values = {'PlaybackStatus': GLib.Variant('s', 'Playing'),
              'Metadata': GLib.Variant('a{sv}', {'xesam:title': GLib.Variant('s', title)})}
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    bus.register_object('/org/mpris/MediaPlayer2', Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0],
                        None, lambda *args: values[args[4]], None)
    Gio.bus_own_name_on_connection(bus, NAME, Gio.BusNameOwnerFlags.NONE, None, None)
    GLib.MainLoop().run()


def wait_for(feed, player, title):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        try:
            if feed.metadata(player)[1] == f'M1\t{title}\t\n'.encode():
                return
        except GLib.Error:
            pass
        time.sleep(.05)
    raise AssertionError(f'feed never saw {title!r}')


if __name__ == '__main__':
    if len(sys.argv) > 1:
        fake_spotify(sys.argv[1])
    # Never claim Spotify's name on the desktop's real session bus.
    assert os.environ.get('DBUS_SESSION_BUS_ADDRESS') != f'unix:path=/run/user/{os.getuid()}/bus', __doc__
    import feed
    player = Gio.DBusProxy.new_for_bus_sync(
        Gio.BusType.SESSION, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None,
        NAME, '/org/mpris/MediaPlayer2', feed.PLAYER, None)
    for title in ('first', 'after restart'):
        process = subprocess.Popen([sys.executable, __file__, title])
        try:
            wait_for(feed, player, title)
        finally:
            process.kill()
            process.wait()
    print('ok')
