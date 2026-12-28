"""The launcher's languages: each table has every text the launcher shows, with the same {0}, {1}
and line breaks, and the list is the one the game takes (scripts/game_language.py)."""
import json
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import game_language  # noqa: E402

LAUNCHER = ROOT / 'launcher_ps4'
TEXT = r'L"((?:[^"\\]|\\.)*)"'


def table(path):
    return dict(re.findall(r'\{' + TEXT + r',\s*' + TEXT + r'\}', path.read_text(encoding='utf-8')))


class LauncherStrings(unittest.TestCase):
    def test_tables(self):
        used = set()
        for name in ('launcher.cpp', ):
            used |= set(re.findall(r'\bT\(' + TEXT + r'\)', (LAUNCHER / name).read_text(encoding='utf-8')))
        self.assertGreater(len(used), 100)
        tables = sorted((LAUNCHER / 'lang').glob('*.h'))
        self.assertEqual(len(tables), 24)
        for path in tables:
            strings = table(path)
            self.assertEqual(used - set(strings), set(), path.name)
            for english, text in strings.items():
                for mark in (r'\{\d\}', r'\\n'):
                    self.assertEqual(sorted(re.findall(mark, english)), sorted(re.findall(mark, text)),
                                     f'{path.name}: {english}')

    def test_languages_are_the_games(self):
        source = (LAUNCHER / 'strings.h').read_text(encoding='utf-8')
        codes = re.findall(r'^    \{L"([^"]+)", L"', source, re.M)
        self.assertEqual(sorted(codes), sorted(game_language.CODES))
        self.assertEqual(len(set(codes)), 27)
        settings = json.loads((ROOT / 'recomplauncher.json').read_text(encoding='utf-8'))['settings']
        choices = next(s for s in settings if s['id'] == 'language')['choices']
        self.assertEqual([c['set']['language'] for c in choices], codes)


class Region(unittest.TestCase):
    def test_own_region_is_kept(self):
        self.assertEqual(game_language.region('fr', 0), 0)
        self.assertEqual(game_language.region('fr', 1), 1)
        self.assertEqual(game_language.region('xx', 1), 1)

    def test_other_regions(self):
        for language, own, expected in (('it', 0, 1), ('es', 0, 1), ('es-419', 1, 0), ('ja', 0, 2),
                                        ('ko', 1, 3), ('zh-Hans', 0, 4), ('en-US', 1, 0)):
            self.assertEqual(game_language.region(language, own), expected, language)

    def test_every_language_has_a_region(self):
        for language in game_language.CODES:
            self.assertIn(language, game_language.REGIONS[game_language.region(language, 0)])


if __name__ == '__main__':
    unittest.main()
