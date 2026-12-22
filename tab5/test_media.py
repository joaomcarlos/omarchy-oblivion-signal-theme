import base64
import io
import unittest
from unittest.mock import patch

from media import Media, MotionCheck, SIZE, panel_text, source_rank, video
from PIL import Image


class PaneTest(unittest.TestCase):
    def test_lyrics_are_limited_to_panel_font(self):
        self.assertEqual(panel_text('Caf\u00e9 \u2014 I\u2019m singing\u2026'),
                         "Cafe - I'm singing...")
        self.assertTrue(panel_text('Stra\u00dfe \u00c6sir \u041f\u043e\u043b').isascii())

    def test_video_source_navigation(self):
        from unittest.mock import patch
        from media import Media
        media = Media()
        props = {'Metadata': {'mpris:trackid': 'a'}, 'Position': 12000000}
        with patch('media.threading.Thread'), patch('media.video', return_value=['a', 'b', 'c']) as search, \
                patch.object(media, 'decode') as decode:
            def play(pane, step=0):
                media.switch_source(step)
                media.update(pane, props)
                # Simulate playback through the end of the track.
                media.play(media.generation, 'song', 'artist', 13)
                return decode.call_args.args[1]

            self.assertEqual(play(1), 'a')
            generation = media.generation
            media.update(2, props)
            media.update(4, props)
            self.assertEqual(media.generation, generation)
            self.assertEqual(play(4, 1), 'b')
            media.update(3, props)
            media.update(0, props)
            self.assertEqual(play(1), 'b')
            self.assertEqual(play(1, -1), 'a')
            self.assertEqual(play(1, -1), 'c')
            self.assertEqual(play(1, 1), 'a')
            self.assertEqual(search.call_count, 1)
            self.assertEqual(play(1, 1), 'b')
            props['Metadata']['mpris:trackid'] = 'other'
            self.assertEqual(play(2), 'a')
            self.assertEqual(search.call_count, 2)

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

    def test_official_video_beats_exact_length_visualizer(self):
        def rank(title, channel, seconds, verified=True):
            return source_rank(dict(title=title, channel=channel, duration=seconds,
                                    channel_is_verified=verified), 'Muse', 301.825)
        official = rank('MUSE - Cryogen (Official Music Video)', 'Muse', 311)
        self.assertLess(official, rank('MUSE - Cryogen (Official Visualiser)', 'Muse', 302))
        self.assertLess(official, rank('Muse - Cryogen (Official Video)', 'Fan', 302, False))
        self.assertIsNone(rank('Cryogen', 'Muse - Topic', 302))
        self.assertIsNone(rank('Muse - Cryogen (Official Audio)', 'Muse', 302))
        self.assertIsNone(rank('Muse - Cryogen (Official Video)', 'Muse', 420))

    def test_still_frames_use_playback_time(self):
        check = MotionCheck()
        still = Image.new('RGB', SIZE, 'red')
        for t in (10, 10, 10, 17):
            self.assertFalse(check.frozen(still, t))
        self.assertTrue(check.frozen(still, 18))
        self.assertFalse(check.frozen(Image.new('RGB', SIZE, 'blue'), 19))

    @patch('media.lookup')
    def test_shorter_query_and_artist_match(self, lookup):
        lookup.side_effect = ['', '\n'.join([
            '{"id":"wrong","title":"Someone Else - Song","duration":180}',
            '{"id":"match","title":"Artist - Song","duration":182}']),
            'https://stream']
        self.assertEqual(list(video('Song (feat. Guest)', 'Artist', 180, 0)), ['https://stream'])
        self.assertEqual(lookup.call_args_list[1].args[-1], 'ytsearch10:Artist Song')
        self.assertTrue(lookup.call_args_list[2].args[-1].endswith('=match'))

    @patch('media.video', return_value=iter(['first', 'second']))
    def test_decoder_retry_and_silent_fallback(self, search):
        media = Media()
        media.video_status = 'Finding video...'
        media.lines = [(0, 'Timed line')]
        self.assertEqual(media.caption(2), '')
        with patch.object(media, 'decode') as decode:
            media.play(0, 'Song', 'Artist', 180)
            self.assertEqual([call.args[1] for call in decode.call_args_list], ['first', 'second'])
        self.assertEqual(media.video_status, '')
        for pane in (1, 2, 4):
            self.assertEqual(media.caption(pane), 'Timed line')
        media.lines = []
        for pane in (1, 2, 3, 4):
            self.assertEqual(media.caption(pane), '')

    def test_layers_and_serial_budget(self):
        media = Media()
        media.frame = Image.new('RGB', SIZE, 'red')
        media.lines = [(0, 'Current line'), (10, 'Next line')]
        self.assertEqual(media.caption(3), 'Current line')
        media.clock = (10, 0, False)
        self.assertEqual(media.caption(4), 'Next line')
        self.assertEqual(media.caption(2), '')
        self.assertEqual(media.caption(5), 'Next line')
        self.assertEqual(media.caption(6), 'Next line')
        self.assertEqual(media.caption(7), '')
        for pane in (0, 3, 6, 7):
            self.assertEqual(media.render(pane), b'')
        frames = {}
        for pane in (1, 2, 4, 5):
            media.frame = media.frame.copy()
            packet = media.render(pane)
            self.assertLess(len(packet), 32768)
            decoded = Image.open(io.BytesIO(base64.b64decode(packet)))
            self.assertEqual(decoded.size, (640, 264))
            frames[pane] = decoded.tobytes()
            self.assertEqual(media.render(pane), b'')
        self.assertEqual(frames[1], frames[5])
        self.assertEqual(frames[2], frames[4])
        self.assertNotEqual(frames[1], frames[2])
