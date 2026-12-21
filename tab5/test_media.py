import base64
import io
import unittest
from unittest.mock import patch

from media import Media, SIZE
from PIL import Image


class PaneTest(unittest.TestCase):
    @patch('media.threading.Thread')
    def test_spotify_clock_and_track_changes(self, worker):
        media = Media()
        props = {'Metadata': {'mpris:trackid': 'first'}, 'Position': 42000000,
                 'PlaybackStatus': 'Paused'}
        media.update(4, props)
        self.assertEqual(media.position(), 42)
        self.assertEqual(worker.call_count, 2)
        media.update(4, props)
        self.assertEqual(worker.call_count, 2)
        props['Position'] = 12000000
        media.update(4, props)
        self.assertEqual(media.position(), 12)
        self.assertEqual(worker.call_count, 4)
        media.frame = Image.new('RGB', SIZE, 'red')
        media.lines = [(0, 'old')]
        props['Metadata']['mpris:trackid'] = 'second'
        media.update(4, props)
        self.assertIsNone(media.frame)
        self.assertEqual(media.lines, [])
        self.assertEqual(worker.call_count, 6)
        media.update(0, props)
        self.assertIsNone(media.key)
        self.assertEqual(worker.call_count, 6)

    def test_layers_and_serial_budget(self):
        media = Media()
        media.frame = Image.new('RGB', SIZE, 'red')
        media.lines = [(0, 'Current line'), (10, 'Next line')]
        media.bands = bytes([255] * 48)
        frames = []
        for pane in range(1, 5):
            packet = media.render(pane)
            self.assertTrue(packet.startswith(b'J%d' % pane))
            self.assertLess(len(packet), 32771)
            decoded = Image.open(io.BytesIO(base64.b64decode(packet[2:])))
            self.assertEqual(decoded.size, (320, 132))
            frames.append(decoded.tobytes())
        self.assertEqual(len(set(frames)), 4)
        clean = media.render(2)
        media.bands = bytes(48)
        media.lines = []
        self.assertEqual(media.render(2), clean)
