import unittest
from unittest.mock import patch

import spotify_like


TRACK = '/com/spotify/track/7vZ9v4c0ft0ro30awMw32V'


class SpotifyLikeTest(unittest.TestCase):
    def toggle(self, states):
        with patch.object(spotify_like, 'spotify_window', return_value=(object(), '0xabc')), \
             patch.object(spotify_like, 'saved', side_effect=states), \
             patch.object(spotify_like, 'current', return_value=True), \
             patch.object(spotify_like, 'send_save_shortcut') as shortcut, \
             patch.object(spotify_like.time, 'sleep'):
            result = spotify_like.toggle(TRACK)
        shortcut.assert_called_once()
        return result

    def test_reports_like(self):
        self.assertEqual(self.toggle([False, True, True]), '+')

    def test_reports_unlike(self):
        self.assertEqual(self.toggle([True, False, False]), '-')

    def test_rejects_another_track(self):
        with patch.object(spotify_like, 'spotify_window', return_value=(object(), '0xabc')), \
             patch.object(spotify_like, 'saved', return_value=False), \
             patch.object(spotify_like, 'current', return_value=False), \
             patch.object(spotify_like, 'send_save_shortcut') as shortcut:
            self.assertEqual(spotify_like.toggle(TRACK), '?')
        shortcut.assert_not_called()


if __name__ == '__main__':
    unittest.main()
