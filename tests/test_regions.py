"""Concrete Genie's two regions: each with its own update and DLC, in both setups."""
from paths import ROOT  # noqa: F401 (puts scripts/ on the path)
from pathlib import Path
import contextlib
import io
import tempfile
import unittest
from unittest.mock import patch
import game_profiles
import launcher_backend as backend
import patches
import recomplauncher_setup as setup

US, EU = 'CUSA11834', 'CUSA11875'


def sfo_stub(data):
    title, category, content = data.decode().split()
    return {'TITLE': 'Concrete Genie', 'TITLE_ID': title, 'CATEGORY': category, 'CONTENT_ID': f'XX-{title}_00-{content}'}


def folder(root, title, category, content='GAME'):
    path = Path(root) / f'{title}-{category}'
    (path / 'sce_sys').mkdir(parents=True)
    (path / 'sce_sys/param.sfo').write_bytes(f'{title} {category} {content}'.encode())
    (path / 'eboot.bin').write_bytes(title.encode())
    return path


class RegionTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.sfo = patch.object(backend.pkg_extract, 'parse_sfo', side_effect=sfo_stub)
        self.sfo.start()
        self.dumps = {(t, k): folder(self.root / 'dumps', t, k) for t in (US, EU) for k in ('gd', 'gp', 'ac')}

    def tearDown(self):
        self.sfo.stop()
        for link in sorted(self.root.glob('data/games/**/*'), reverse=True):
            if setup.is_link(link):
                setup.clear(link)
        self.tmp.cleanup()

    def run_setup(self, **rows):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = setup.main([f'--data={self.root / "data"}'] + [f'--{k}={v}' for k, v in rows.items()])
        return code, out.getvalue()

    def check(self, games, title, kind):
        info = {'title': 'Concrete Genie', 'title_id': title, 'category': kind, 'kind': backend.KINDS[kind],
                'app_ver': {'gd': '01.00', 'gp': '01.07'}.get(kind, ''), 'content_id': 'X-GAME', 'size': 1}
        with patch.object(backend, 'open_pkg', return_value=(unittest.mock.Mock(), info)), \
                patch.object(backend, 'free_space', return_value=None):
            return backend.check('x.pkg', games)

    def test_both_regions_are_known(self):
        self.assertIs(game_profiles.PROFILES[US], game_profiles.PROFILES[EU])
        for version in ('01.00', '01.07'):
            self.assertEqual(patches.game_profile(US, version), patches.game_profile(EU, version))

    def test_recomplauncher_european_game(self):
        code, out = self.run_setup(game=self.dumps[EU, 'gd'], update=self.dumps[EU, 'gp'], dlc=self.dumps[EU, 'ac'])
        self.assertEqual(code, 0, out)
        games = self.root / 'data/games'
        for name in (US, f'{US}-UPDATE', f'{US}-DLC/GAME'):
            self.assertEqual((games / name / 'eboot.bin').read_bytes(), EU.encode())

    def test_recomplauncher_refuses_the_other_regions_update(self):
        code, out = self.run_setup(game=self.dumps[EU, 'gd'], update=self.dumps[US, 'gp'])
        self.assertEqual(code, 1)
        self.assertIn('wrong-input update', out)

    def test_recomplauncher_changing_region_drops_the_old_update(self):
        self.run_setup(game=self.dumps[US, 'gd'], update=self.dumps[US, 'gp'], dlc=self.dumps[US, 'ac'])
        code, out = self.run_setup(game=self.dumps[EU, 'gd'])
        self.assertEqual(code, 0, out)
        games = self.root / 'data/games'
        self.assertEqual((games / US / 'eboot.bin').read_bytes(), EU.encode())
        self.assertFalse((games / f'{US}-UPDATE').exists())
        self.assertFalse((games / f'{US}-DLC').exists())
        for dump in self.dumps.values():   # the player's own folders stay
            self.assertTrue((dump / 'eboot.bin').is_file())

    def test_launcher_packages(self):
        games = self.root / 'data/games'
        with self.assertRaises(backend.Refused) as r:
            self.check(games, EU, 'gp')
        self.assertEqual(r.exception.code, 'needs_game')
        (games / EU / 'sce_sys').mkdir(parents=True)
        (games / EU / 'sce_sys/param.sfo').write_bytes(f'{EU} gd GAME'.encode())
        (games / EU / 'eboot.bin').write_bytes(b'x')
        self.assertEqual(self.check(games, EU, 'gp')['verdict'], 'ok')
        self.assertEqual(self.check(games, US, 'gd')['verdict'], 'ok')
        with self.assertRaises(backend.Refused) as r:
            self.check(games, US, 'gp')
        self.assertEqual(r.exception.line(), f'region_mismatch|{US}|{EU}')


if __name__ == '__main__':
    unittest.main()
