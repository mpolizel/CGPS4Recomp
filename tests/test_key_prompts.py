"""The keys drawn in the game's button prompts (scripts/key_prompts.py), without game files."""
import re
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import game_language  # noqa: E402
import key_prompts as keys  # noqa: E402


def same(letter):
    return letter


def boxes(label):
    """In place of the game's letters: a box for each."""
    return [[(600 * i, 0), (600 * i, 700), (600 * i + 500, 700), (600 * i + 500, 0)] for i in range(len(label))], 0, 700


class Labels(unittest.TestCase):
    def test_defaults_are_the_runtimes(self):
        source = (ROOT / 'src' / 'runtime_pad.c').read_text(encoding='utf-8')
        table = source.split('static ButtonMap key_map={{')[1].split('},15};')[0]
        names = {'SPACE': 'Space', 'LSHIFT': 'Left Shift', 'RETURN': 'Return'}
        found = {b.lower(): names.get(k, k) for k, b in re.findall(r'\{SDL_SCANCODE_(\w+),BTN_(\w+)\}', table)}
        self.assertEqual({**found, 'touchpad': 'Tab'}, keys.KEYS)

    def test_changed_keys(self):
        shown = keys.labels('cross=Return, L1=Left Ctrl,square=Up,bad,up=Keypad 8,r1=', letter=same)
        self.assertEqual((shown['cross'], shown['l1'], shown['square'], shown['up'], shown['r1']),
                         ('ENTER', 'CTRL', '↑', 'N8', '3'))
        self.assertEqual((shown['l2'], shown['stick_l']), ('R', 'WASD'))

    def test_mouse(self):
        shown = keys.labels(mouse=True, letter=same)
        self.assertEqual((shown['r2'], shown['l2'], shown['stick_r']), ('mouse:l', 'mouse:r', 'mouse:'))

    def test_layout(self):
        french = dict(zip('QWAZ', 'AZQW'))
        self.assertEqual(keys.labels(letter=lambda k: french.get(k, k))['stick_l'], 'ZQSD')

    def test_every_label_can_be_drawn(self):
        for language in ('', *keys.WORDS):
            for label in keys.labels(mouse=language == '', language=language, letter=same).values():
                width, key, text = keys.draw(label, boxes, longest=1080)
                self.assertLessEqual(width, 1080)
                for x, y in (point for outline in key + text for point in outline):
                    self.assertTrue(-20 <= x <= width + 20 and -20 <= y <= 720, (label, x, y))
                self.assertEqual(keys.draw(label, boxes, longest=1080), (width, key, text))  # always the same

    def test_languages(self):
        self.assertLessEqual(set(keys.WORDS), set(game_language.CODES))
        self.assertLessEqual({language for language, words in keys.WORDS.items()
                              if any(word[0] >= '\u0590' for word in words.values())}, set(keys.OTHER_FONTS))
        self.assertEqual(keys.labels(language='pt-BR', letter=same)['cross'], 'ESPAÇO')
        self.assertEqual(keys.labels(language='fr', letter=same)['circle'], 'MAJ')
        self.assertEqual(keys.labels('cross=E', language='fr', letter=same)['cross'], 'E')
        self.assertEqual(keys.labels(language='th', letter=same)['cross'], 'SPACE')


class Texture(unittest.TestCase):
    def body(self, name, block, ubulk):
        data = struct.pack('<iii', 128, 128, 1) + struct.pack('<i', len(name) + 1) + name + b'\0' + struct.pack('<ii', 0, 8)
        bulk = b''
        for i in range(8):
            size = max(1, 128 >> i)
            length = max(64, (max(1, size // 4)) ** 2) * block
            outside = ubulk and i == 0
            data += struct.pack('<iIiiq', 1, 0x501 if outside else 0x48, length, length, 0)
            if outside:
                bulk = bytes(length)
            else:
                data += bytes(length)
            data += struct.pack('<ii', max(4, size), max(4, size))
        return data + bytes(12), bulk

    def test_layout_is_kept(self):
        for name, block, color in ((b'PF_BC4', 8, None), (b'PF_DXT5', 16, (196, 64, 255))):
            body, bulk = self.body(name, block, bool(color))
            new, new_bulk = keys.new_texture(body, bulk, 'E', color, boxes)
            self.assertEqual((len(new), len(new_bulk)), (len(body), len(bulk)))
            self.assertNotEqual((new, new_bulk), (body, bulk))
            self.assertEqual(new[-12:], body[-12:])

    def test_painted_button(self):
        """Only the button's place changes, and the paper there comes back around the key."""
        size, place = 128, (30, 30, 100, 100)
        paper, ink = (248, 216, 32, 255), (0, 0, 0, 255)
        pixels = [ink if 40 <= x < 90 and 40 <= y < 90 else paper for y in range(size) for x in range(size)]
        keys.repaint(pixels, size, 'E', place, None, boxes)
        for y in range(size):
            for x in range(size):
                if not (28 <= x < 102 and 28 <= y < 102):
                    self.assertEqual(pixels[y * size + x], paper)
        self.assertEqual(pixels[45 * size + 45], paper)  # ink before, inside the key now
        with self.assertRaises(ValueError):
            keys.repaint([paper] * size * size, size, 'E', place, None, boxes)

    def test_blocks(self):
        texels = [(248, 216, 32, 255)] * 8 + [(0, 0, 0, 255)] * 8
        back = keys.decode_block(keys.encode_block(texels))
        self.assertTrue(all(abs(a - b) < 9 for one, two in zip(texels, back) for a, b in zip(one, two)))

    def test_keys_stand_upright_on_every_side(self):
        # What the pages do with the picture: mirrored (a negative width), then a quarter turn clockwise.
        paper = (248, 216, 32, 255)
        size, (x0, y0, x1, y1) = 256, keys.TAB_PLACE
        seen = {}
        for side, (_, turn) in keys.QUARTERS.items():
            pixels = [paper] * size * size
            for n in range(20):
                pixels[(y0 + 40 + n) * size + x0 + 40:(y0 + 40 + n) * size + x0 + 60] = [(10, 10, 10, 255)] * 20
            keys.repaint(pixels, size, 'E', keys.TAB_PLACE, None, boxes, turn)
            ink = {(x - (x0 + x1 - 1) / 2, y - (y0 + y1 - 1) / 2) for y in range(size) for x in range(size)
                   if sum(pixels[y * size + x][:3]) < 200}
            if side in ('left', 'up'):
                ink = {(-x, y) for x, y in ink}
            if side in ('up', 'down'):
                ink = {(-y, x) for x, y in ink}
            seen[side] = ink
        self.assertGreater(len(seen['right']), 500)
        for side, ink in seen.items():
            self.assertLess(len(ink ^ seen['right']), len(ink) * .12, side)

    def test_controller_pictures(self):
        def texture(name, wide, high, block):
            out = bytes(44) + struct.pack('<4i', wide, high, 1, len(name) + 1) + name + b'\0' + struct.pack('<ii', 0, 1)
            length = max(1, wide // 4) * max(1, high // 4) * block
            return out + struct.pack('<iIiiq', 1, 0x48, length, length, 0) + bytes(length + 8 + 12)
        for mouse in (False, True):
            shown = keys.labels(mouse=mouse, letter=same)
            outlines = keys.board(shown, boxes)
            self.assertTrue(all(0 <= x <= 1024 and -512 <= y <= 0 for points in outlines for x, y in points))
        old = texture(b'PF_BC4', 1024, 512, 8)
        new, _ = keys.new_drawing(old, b'', (1024, 512), outlines)
        self.assertEqual(len(new), len(old))
        self.assertNotEqual(new, old)
        with self.assertRaises(ValueError):
            keys.new_drawing(old, b'', (256, 512), outlines)
        old = texture(b'PF_DXT5', 512, 256, 16)
        new, _ = keys.new_motion(old, b'', boxes)
        self.assertEqual(len(new), len(old))

    def test_keys_of_the_controller_do_not_touch(self):
        for label in ('ENTER', 'E'):
            places = []
            for button, (x, y, height, widest) in keys.BOARD.items():
                half = min(widest, max(height, keys.draw(label, boxes)[0] * height / 700)) / 2
                places.append((button, x - half, x + half, y - height / 2, y + height / 2))
            for i, (one, a0, a1, b0, b1) in enumerate(places):
                for two, c0, c1, d0, d1 in places[i + 1:]:
                    self.assertFalse(a0 < c1 and c0 < a1 and b0 < d1 and d0 < b1, (label, one, two))

    def test_other_files_are_refused(self):
        with self.assertRaises(ValueError):
            keys.new_texture(b'nothing', b'', 'E', None, boxes)
        with self.assertRaises(ValueError):
            keys.new_font(b'\0\1\0\0' + bytes(20), keys.labels(letter=same), boxes)


if __name__ == '__main__':
    unittest.main()
