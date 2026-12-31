"""Concrete Genie with keyboard keys and mouse buttons in its button prompts.

The game writes its prompts with a font of controller buttons (hints, menus) and with small textures
(over the objects, the painting screens). This draws keys in their place, with the keys the runtime
reads (src/runtime_pad.c: the defaults and GOW3_KEY_MAP), into the player's own copies of those files,
and lays them over the game as a small patch pak through links (mods.update_view). The outlines are
drawn here, uneven as the game's own brush lines; the letters are those of the game's text, read from
the player's copy, and the names of the keys are in the game's language. None of the game's files is
changed, and none comes with the port.
"""
import argparse
import math
import os
import random
import re
import struct
import sys
from pathlib import Path

import mods
import ue4_override

VERSION = 5  # of the drawings: a new one builds the pak again
# The engine puts paks named after the game over others: with another name the game's patch pak wins.
PAK = 'concretegenie-ps4_9_p.pak'
FONT = 'ConcreteGenie/Content/UI/Fonts/Concretegenie_buttons.ufont'
TEXTURES = 'ConcreteGenie/Content/UI/Buttons/'
PICTURES = 'ConcreteGenie/Content/UI/'

# src/runtime_pad.c: key_map and the sticks. The touchpad's two halves are Tab and Backspace.
KEYS = {'cross': 'Space', 'circle': 'Left Shift', 'square': 'E', 'triangle': 'Q', 'l1': '1', 'r1': '3',
        'l2': 'R', 'r2': 'F', 'l3': 'Z', 'r3': 'C', 'options': 'Return', 'touchpad': 'Tab',
        'up': 'I', 'down': 'K', 'left': 'J', 'right': 'L'}
GLYPHS = {0xE000: 'triangle', 0xE001: 'square', 0xE002: 'circle', 0xE003: 'cross', 0xE004: 'dpad',
          0xE005: 'l2', 0xE006: 'r2', 0xE007: 'l1', 0xE008: 'r1', 0xE009: 'touchpad', 0xE00A: 'options',
          0xE013: 'left', 0xE014: 'down', 0xE015: 'up', 0xE016: 'right',
          0xE017: 'stick_l', 0xE018: 'stick_r', 0xE019: 'l3', 0xE01A: 'r3'}
IMAGES = {'square': 'square', 'cross': 'cross', 'circle': 'circle', 'triangle': 'triangle', 'dpad': 'dpad',
          'L1': 'l1', 'L2': 'l2', 'R1': 'r1', 'R2': 'r2', 'square_colored': 'square', 'triangle_colored': 'triangle'}
COLORS = {'square_colored': (0xC4, 0x40, 0xFF), 'triangle_colored': (0x40, 0xE0, 0xA0)}

# Pictures with a button painted in them: the button, its place (x0, y0, x1, y1), and its color with how
# far a pixel may be from it (the notebook's tabs: any dark ink). The notebook's d-pad tab stays: the
# game turns that one picture to all four sides, letters would be upside down.
PAINTED = {'Notebook/Tab_L1': ('l1', (72, 68, 208, 153), None), 'Notebook/Tab_R1': ('r1', (57, 81, 189, 165), None),
           'Combat/combatattack_square': ('square', (28, 28, 100, 100), ((178, 92, 190), 70)),
           'Combat/circle_combat_empty': ('circle', (25, 22, 103, 104), ((232, 100, 140), 85)),
           'Combat/triangle_combat_empty': ('triangle', (24, 22, 104, 98), ((72, 178, 100), 70))}

# Shorter names on the keys than SDL's.
SHORT = {'Return': 'ENTER', 'Escape': 'ESC', 'Backspace': 'BKSP', 'CapsLock': 'CAPS', 'PageUp': 'PGUP',
         'PageDown': 'PGDN', 'Insert': 'INS', 'Delete': 'DEL', 'Left': '←', 'Right': '→', 'Up': '↑', 'Down': '↓'}
# US scancodes of the keys whose letter depends on the keyboard's layout.
SCANCODES = dict(zip('1234567890', range(0x02, 0x0C))) | dict(zip('QWERTYUIOP', range(0x10, 0x1A))) | \
    dict(zip('ASDFGHJKL', range(0x1E, 0x27))) | dict(zip('ZXCVBNM', range(0x2C, 0x33)))

# The names of keys that keyboards and games write in the language; the others are as in English.
WORDS = {
    'ar': {'SPACE': '\ufee3\ufeb4\ufe8e\ufed3\ufe94'},  # as shaped, first letter first
    'cs': {'SPACE': 'MEZERNÍK'}, 'da': {'SPACE': 'MELLEMRUM'},
    'de': {'SPACE': 'LEERTASTE', 'CTRL': 'STRG', 'DEL': 'ENTF', 'INS': 'EINFG'},
    'el': {'SPACE': 'ΚΕΝΟ'}, 'es': {'SPACE': 'ESPACIO', 'SHIFT': 'MAYÚS', 'ENTER': 'INTRO', 'DEL': 'SUPR'},
    'es-419': {'SPACE': 'ESPACIO', 'DEL': 'SUPR'}, 'fi': {'SPACE': 'VÄLI'},
    'fr': {'SPACE': 'ESPACE', 'SHIFT': 'MAJ', 'ENTER': 'ENTRÉE', 'DEL': 'SUPPR', 'ESC': 'ÉCHAP'},
    'hu': {'SPACE': 'SZÓKÖZ'}, 'it': {'SPACE': 'SPAZIO', 'SHIFT': 'MAIUSC', 'ENTER': 'INVIO', 'DEL': 'CANC'},
    'ja': {'SPACE': 'スペース'}, 'ko': {'SPACE': '스페이스'}, 'nl': {'SPACE': 'SPATIE'},
    'no': {'SPACE': 'MELLOMROM'}, 'pl': {'SPACE': 'SPACJA'}, 'pt': {'SPACE': 'ESPAÇO'},
    'pt-BR': {'SPACE': 'ESPAÇO'}, 'ro': {'SPACE': 'SPAȚIU'}, 'ru': {'SPACE': 'ПРОБЕЛ'},
    'sv': {'SPACE': 'MELLANSLAG'}, 'tr': {'SPACE': 'BOŞLUK'}, 'zh-Hans': {'SPACE': '空格'}, 'zh-Hant': {'SPACE': '空白'}}

# The game's fonts: its text, and the scripts that one lacks.
FONTS = 'ConcreteGenie/Content/UI/Fonts/%s.ufont'
TEXT_FONT = 'ITCKleptoPro-Regular'
OTHER_FONTS = {'ar': 'OT_Farah_Regular', 'ja': 'DS-type7', 'ko': 'AsiaKBB-M',
               'zh-Hans': 'DFPHannotateW7-GB', 'zh-Hant': 'DFPHannotateW7-B5'}
PUNCTUATION = "-=[];',./\\`?"
# On a grid 4 wide and 6 high.
ARROWS = {'←': ((4.2, 3, -.2, 3), (1.6, 4.8, -.2, 3, 1.6, 1.2)), '→': ((-.2, 3, 4.2, 3), (2.4, 4.8, 4.2, 3, 2.4, 1.2)),
          '↑': ((2, .6, 2, 5.4), (.2, 3.6, 2, 5.4, 3.8, 3.6)), '↓': ((2, 5.4, 2, .6), (.2, 2.4, 2, .6, 3.8, 2.4))}


def local_letter(key):
    """The letter on that key in the keyboard's layout (Windows): the runtime reads keys by place."""
    if os.name != 'nt' or key not in SCANCODES:
        return key
    try:
        import ctypes
        code = ctypes.windll.user32.MapVirtualKeyW(SCANCODES[key], 1)  # scan code to virtual key
    except (OSError, AttributeError):
        return key
    letter = chr(code) if code < 0x80 else ''
    return letter if re.fullmatch('[A-Z0-9]', letter) else key


def key_label(name, letter=local_letter):
    """What a key shows, from its SDL name."""
    name = name.strip()
    known = {k.casefold(): v for k, v in SHORT.items()}
    if name.casefold() in known:
        return known[name.casefold()]
    text = re.sub(r'^(left|right) (?=\w)', '', name, flags=re.I).upper()
    text = text.replace('KEYPAD ', 'N')
    if len(text) == 1:
        return letter(text) if re.fullmatch('[A-Z0-9]', letter(text)) or text in PUNCTUATION else '?'
    return re.sub('[^A-Z0-9]', '', text)[:6] or '?'


def labels(key_map='', mouse=False, language='', letter=local_letter):
    """What each button's prompt shows: a key's text, or 'mouse' with its button ('mouse:l')."""
    keys = dict(KEYS)
    for item in (key_map or '').split(','):
        button, equals, name = item.partition('=')
        button = button.strip().lower()
        if equals and name.strip() and button in keys:
            keys[button] = name
    words = WORDS.get(language, {})
    shown = {button: key_label(name, letter) for button, name in keys.items()}
    shown = {button: words.get(label, label) for button, label in shown.items()}
    shown['dpad'] = shown['up'] + shown['left'] + shown['down'] + shown['right']
    if len(shown['dpad']) > 4:  # keys with longer names: they would not fit in one
        shown['dpad'] = shown['up']
    shown['stick_l'] = ''.join(letter(k) for k in 'WASD')
    shown['stick_r'] = '←↑↓→'
    if mouse:  # runtime_pad.c: the left button is R2, the right one L2, and the camera follows it
        shown.update(stick_r='mouse:', l2='mouse:r', r2='mouse:l')
    return shown


# --- The drawings: closed outlines, filled where they wind around a point (as fonts are) ---

class Letters:
    """The outlines of a TrueType font of the game."""
    def __init__(self, data):
        self.data = data
        if data[:4] != b'\0\1\0\0':
            raise ValueError('unknown text font')
        self.tables = {data[12 + 16 * i:16 + 16 * i]: struct.unpack_from('>I', data, 20 + 16 * i)[0]
                       for i in range(struct.unpack_from('>H', data, 4)[0])}
        self.long, = struct.unpack_from('>h', data, self.tables[b'head'] + 50)
        self.metrics, = struct.unpack_from('>H', data, self.tables[b'hhea'] + 34)

    def glyph(self, char):
        glyph = cmap_glyphs(self.data[self.tables[b'cmap']:], [ord(char)]).get(ord(char), 0)
        if not glyph:
            raise ValueError(f'the text font has no {char}')
        return glyph

    def outlines(self, glyph, depth=0):
        """Closed lists of points."""
        loca, data = self.tables[b'loca'], self.data
        start, end = struct.unpack_from('>II', data, loca + 4 * glyph) if self.long else \
            (2 * n for n in struct.unpack_from('>HH', data, loca + 2 * glyph))
        if start == end:
            return []
        at = self.tables[b'glyf'] + start
        count, = struct.unpack_from('>h', data, at)
        at += 10
        if count < 0:  # made of others: a letter and its accent
            found, flags = [], 0x20
            while flags & 0x20 and depth < 4:
                flags, other = struct.unpack_from('>HH', data, at)
                x, y = struct.unpack_from('>hh' if flags & 1 else '>bb', data, at + 4)
                at += 8 if flags & 1 else 6
                a, b, c, d = 1.0, 0.0, 0.0, 1.0
                for flag, form in ((8, '>h'), (0x40, '>hh'), (0x80, '>hhhh')):
                    if flags & flag:
                        n = [v / 16384 for v in struct.unpack_from(form, data, at)]
                        a, b, c, d = n if len(n) == 4 else (n[0], 0.0, 0.0, n[-1])
                        at += 2 * len(n)
                if not flags & 2:
                    x = y = 0
                found += [[(a * px + c * py + x, b * px + d * py + y) for px, py in points]
                          for points in self.outlines(other, depth + 1)]
            return found
        ends = struct.unpack_from(f'>{count}H', data, at)
        at += 2 * count
        at += 2 + struct.unpack_from('>H', data, at)[0]
        flags = []
        while len(flags) <= ends[-1]:
            flags.append(data[at])
            at += 1
            if flags[-1] & 8:
                flags += [flags[-1]] * data[at]
                at += 1
        axes = []
        for short, same in ((2, 16), (4, 32)):
            value, values = 0, []
            for flag in flags:
                if flag & short:
                    value += data[at] if flag & same else -data[at]
                    at += 1
                elif not flag & same:
                    value += struct.unpack_from('>h', data, at)[0]
                    at += 2
                values.append(value)
            axes.append(values)
        found, first = [], 0
        for end in ends:
            points = [(axes[0][i], axes[1][i], flags[i] & 1) for i in range(first, end + 1)]
            first = end + 1
            full = []
            for (x0, y0, on0), (x1, y1, on1) in zip(points, points[1:] + points[:1]):
                full.append((x0, y0, on0))
                if not on0 and not on1:
                    full.append(((x0 + x1) / 2, (y0 + y1) / 2, 1))
            start = next((i for i, point in enumerate(full) if point[2]), None)
            if start is None:
                continue
            full = full[start:] + full[:start + 1]
            line = [full[0][:2]]
            for i in range(1, len(full)):
                if full[i][2]:
                    line.append(full[i][:2])
                else:
                    (ax, ay), (bx, by), (cx, cy) = line[-1], full[i][:2], full[i + 1][:2]
                    line += [((1 - t) ** 2 * ax + 2 * t * (1 - t) * bx + t * t * cx,
                              (1 - t) ** 2 * ay + 2 * t * (1 - t) * by + t * t * cy) for t in (.33, .67)]
            found.append(line[:-1])
        return found

    def text(self, label):
        """(outlines, height of the capitals or of the text) from the baseline at 0."""
        found, x = [], 0
        order = label[::-1] if '\ufb50' <= label[0] <= '\ufeff' else label  # Arabic runs to the left
        for char in order:
            glyph = self.glyph(char)
            found += [[(px + x, py) for px, py in points] for points in self.outlines(glyph)]
            x += struct.unpack_from('>H', self.data, self.tables[b'hmtx'] + 4 * min(glyph, self.metrics - 1))[0]
        if label[0] < '\u0590':
            return found, 0, max(y for points in self.outlines(self.glyph('H')) for _, y in points)
        heights = [y for points in found for _, y in points]
        return found, min(heights), max(heights)


def noise(rng, count, closed):
    """A slowly changing value around 0 for each of `count` points."""
    waves = [(rng.uniform(.3, 1), rng.randint(1, 5) if closed else rng.uniform(.5, 4), rng.uniform(0, 6.3))
             for _ in range(4)]
    return [sum(a * math.sin(2 * math.pi * f * i / max(1, count) + p) for a, f, p in waves) / 2 for i in range(count)]


def brush(points, width, rng, closed=False, shake=5):
    """The outlines of a brush line through the points: neither straight nor even."""
    path = []
    for (x0, y0), (x1, y1) in zip(points, points[1:] + points[:1] if closed else points[1:]):
        steps = max(1, round(math.hypot(x1 - x0, y1 - y0) / 24))
        path += [(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps) for i in range(steps)]
    if not closed:
        path.append(points[-1])
    count = len(path)
    aside, thick = noise(rng, count, closed), noise(rng, count, closed)
    left, right = [], []
    for i, (x, y) in enumerate(path):
        before = path[i - 1] if i or closed else path[i]
        after = path[(i + 1) % count] if i + 1 < count or closed else path[i]
        dx, dy = after[0] - before[0], after[1] - before[1]
        length = math.hypot(dx, dy) or 1
        nx, ny = -dy / length, dx / length
        half = width / 2 * (1 + .16 * thick[i])
        if not closed:  # the brush comes down and lifts
            half *= min(1, .72 + .28 * min(i, count - 1 - i))
        for side, sign in ((left, 1), (right, -1)):
            at = shake * aside[i] + sign * (half + rng.uniform(-.04, .04) * width)
            side.append((x + nx * at, y + ny * at))
    return [left, right[::-1]] if closed else [left + right[::-1]]


def rounded(x0, y0, x1, y1, radius):
    return [(cx + radius * math.cos(math.radians(start + a)), cy + radius * math.sin(math.radians(start + a)))
            for cx, cy, start in ((x1 - radius, y1 - radius, 0), (x0 + radius, y1 - radius, 90),
                                  (x0 + radius, y0 + radius, 180), (x1 - radius, y0 + radius, 270))
            for a in (0, 30, 60, 90)]


def ring(x0, y0, x1, y1, radius, width, rng):
    """A closed line in a few strokes, with gaps between them here and there."""
    found = []
    for inset, part in ((.27, .55), (.72, .56)):
        d = width * inset
        found += brush(rounded(x0 + d, y0 + d, x1 - d, y1 - d, max(8, radius - d)), width * part, rng, True, 6)
    return found


def draw(label, letters, longest=None):
    """(width, outlines of the key, outlines of its text) of a prompt 700 high, from (0, 0).
    `longest` narrows the text of a key that would be wider."""
    height, rng = 700, random.Random(label)
    if label.startswith('mouse:'):
        width, button = 500, label[6:]
        key = ring(0, 0, width, height, 225, 62, rng)
        key += brush([(40, 405), (width / 2, 395), (width - 40, 408)], 42, rng)
        key += brush([(width / 2, 400), (width / 2 + 4, height - 40)], 42, rng)
        text = []
        if button:
            x = 148 if button == 'l' else width - 148
            text = brush([(x, 455), (x, 590)], 118, rng, shake=3)
        return width, key, text
    lip, side = 92, 125  # the front of the key, as on the game's L1 and R1
    if label[0] in ARROWS:
        size = 64 if len(label) == 1 else 50
        text = [outline for i, char in enumerate(label) for line in ARROWS[char] for outline in
                brush([(x * size + i * size * 5.6, y * size) for x, y in zip(line[::2], line[1::2])], size, rng, shake=3)]
        low, high = 0, 6 * size
    else:
        text, low, high = letters(label)
        scale = (370 if len(label) == 1 else 330) / (high - low)
        text = [[(x * scale, y * scale) for x, y in points] for points in text]
        low, high = min(low * scale, *(.9 * y for points in text for _, y in points)), high * scale  # Q, Ç
    start = min(x for points in text for x, _ in points)
    wide = max(x for points in text for x, _ in points) - start
    width, squeeze = max(height, wide + 2 * side), 1
    if longest and width > longest:
        width, squeeze = longest, (longest - 2 * side + 40) / wide
    left, up = (width - wide * squeeze) / 2, (height + lip - high - low) / 2
    text = [[((x - start) * squeeze + left, y + up) for x, y in points] for points in text]
    key = ring(0, 0, width, height, 75, 58, rng)
    key += brush([(38, lip + 48), (80, lip + 14), (width / 2, lip + 6), (width - 80, lip + 14), (width - 38, lip + 48)],
                 40, rng, shake=4)
    return width, key, text


# --- The font (OpenType with a CFF table) ---

def index_read(data, at):
    count, = struct.unpack_from('>H', data, at)
    if not count:
        return [], at + 2
    size = data[at + 2]
    offsets = [int.from_bytes(data[at + 3 + size * i:at + 3 + size * (i + 1)], 'big') for i in range(count + 1)]
    base = at + 2 + size * (count + 1)
    return [data[base + a:base + b] for a, b in zip(offsets, offsets[1:])], base + offsets[-1]


def index_write(items):
    offsets, total = [1], 1
    for item in items:
        total += len(item)
        offsets.append(total)
    return struct.pack('>HB', len(items), 4) + b''.join(struct.pack('>I', o) for o in offsets) + b''.join(items)


def dict_read(data):
    """[(operator, [operands as written])] of a CFF DICT."""
    found, operands, at = [], [], 0
    while at < len(data):
        b, start = data[at], at
        if b <= 21:
            at += 2 if b == 12 else 1
            found.append((data[start:at], operands))
            operands = []
            continue
        if b == 30:
            at += 1
            while data[at] & 15 != 15:
                at += 1
            at += 1
        else:
            at += 3 if b == 28 else 5 if b == 29 else 1 if b <= 246 else 2
        operands.append(data[start:at])
    return found


def dict_number(data):
    b = data[0]
    if b == 28:
        return struct.unpack_from('>h', data, 1)[0]
    if b == 29:
        return struct.unpack_from('>i', data, 1)[0]
    if b == 30:
        raise ValueError('real number where a whole one belongs')
    return b - 139 if b <= 246 else (b - 247) * 256 + data[1] + 108 if b <= 250 else -(b - 251) * 256 - data[1] - 108


def charstring(outlines, width, x, y):
    """Type 2 charstring; `width` is relative to the font's nominalWidthX."""
    def number(n):
        return b'\x1c' + struct.pack('>h', n)
    out, at, first = b'', (0, 0), number(width)
    for outline in outlines:
        points = [(round(px + x), round(py + y)) for px, py in outline]
        out += first + number(points[0][0] - at[0]) + number(points[0][1] - at[1]) + b'\x15'  # rmoveto
        first, at = b'', points[0]
        for point in points[1:]:
            if point != at:
                out += number(point[0] - at[0]) + number(point[1] - at[1]) + b'\x05'  # rlineto
                at = point
    return out + b'\x0e'  # endchar


def cmap_glyphs(cmap, codes):
    """{code: glyph} of the codes in a font's cmap (format 4)."""
    glyphs = {}
    for i in range(struct.unpack_from('>H', cmap, 2)[0]):
        base = struct.unpack_from('>HHI', cmap, 4 + 8 * i)[2]
        if struct.unpack_from('>H', cmap, base)[0] != 4:
            continue
        count = struct.unpack_from('>H', cmap, base + 6)[0] // 2
        for k in range(count):
            end, = struct.unpack_from('>H', cmap, base + 14 + 2 * k)
            start, delta = (struct.unpack_from('>H', cmap, base + 16 + 2 * (n * count + k))[0] for n in (1, 2))
            ranges = base + 16 + 2 * (3 * count + k)
            shift, = struct.unpack_from('>H', cmap, ranges)
            for code in codes:
                if start <= code <= end:
                    glyph = struct.unpack_from('>H', cmap, ranges + shift + 2 * (code - start))[0] if shift else code
                    glyphs[code] = (glyph + delta) & 0xFFFF
    return glyphs


def new_font(data, shown, letters):
    if data[:4] != b'OTTO':
        raise ValueError('unknown font format')
    records = [struct.unpack_from('>4sIII', data, 12 + 16 * i) for i in range(struct.unpack_from('>H', data, 4)[0])]
    tables = {tag: bytearray(data[at:at + size]) for tag, _, at, size in records}
    glyphs = cmap_glyphs(tables[b'cmap'], GLYPHS)
    if set(glyphs) != set(GLYPHS):
        raise ValueError('the font has other buttons')
    metrics = struct.unpack_from('>H', tables[b'hhea'], 34)[0]

    cff = bytes(tables[b'CFF '])
    _, top_at = index_read(cff, cff[2])
    (top, ), after = index_read(cff, top_at)
    entries = dict_read(top)
    values = {op: [dict_number(o) for o in operands] for op, operands in entries
              if op in (b'\x0f', b'\x10', b'\x11', b'\x12')}
    chars, _ = index_read(cff, values[b'\x11'][0])
    size, private = values[b'\x12']
    nominal = next((dict_number(v[0]) for op, v in dict_read(cff[private:private + size]) if op == b'\x15'), 0)
    for code, glyph in glyphs.items():
        width, key, text = draw(shown[GLYPHS[code]], letters)
        advance = round(width) + 100
        if glyph >= metrics or glyph >= len(chars):
            raise ValueError('the font has other buttons')
        chars[glyph] = charstring(key + text, advance - nominal, 50, -50)
        struct.pack_into('>Hh', tables[b'hmtx'], 4 * glyph, advance, 50)

    def top_dict(moved, chars_at):
        out = b''
        for op, operands in entries:
            if op in values:
                new = list(values[op])
                if op == b'\x11':
                    new = [chars_at]
                elif op == b'\x12' or new[0] > 2:  # 0-2: the standard charsets and encodings
                    new[-1] += moved
                operands = [b'\x1d' + struct.pack('>i', n) for n in new]
            out += b''.join(operands) + op
        return index_write([out])
    moved = len(top_dict(0, 0)) - (after - top_at)
    tables[b'CFF '] = cff[:top_at] + top_dict(moved, len(cff) + moved) + cff[after:] + index_write(chars)

    out, body, at = bytearray(data[:12]), bytearray(), 12 + 16 * len(records)
    struct.pack_into('>I', tables[b'head'], 8, 0)
    for tag, *_ in records:
        table = bytes(tables[tag])
        padded = table + bytes(-len(table) % 4)
        total = sum(struct.unpack(f'>{len(padded) // 4}I', padded)) & 0xFFFFFFFF
        if tag == b'head':
            head = at + len(body)
        out += struct.pack('>4sIII', tag, total, at + len(body), len(table))
        body += padded
    out += body
    total = sum(struct.unpack(f'>{len(out) // 4}I', out)) & 0xFFFFFFFF
    struct.pack_into('>I', out, head + 8, (0xB1B0AFBA - total) & 0xFFFFFFFF)
    return bytes(out)


# --- The textures (BC4 or DXT5, tiled in 8x8 blocks as the PS4 has them) ---

def fill(outlines, size, scale, left, bottom):
    """Coverage 0-1 of `size`x`size` pixels, from the top, by the inside of the outlines."""
    rows, fine = [[0.0] * size for _ in range(size)], 4
    crossings = [[] for _ in range(size * fine)]
    for outline in outlines:
        points = [((x + left) / scale, (size - (y + bottom) / scale) * fine) for x, y in outline]
        for (x0, y0), (x1, y1) in zip(points, points[1:] + points[:1]):
            way = 1 if y1 > y0 else -1
            if y1 < y0:
                x0, y0, x1, y1 = x1, y1, x0, y0
            for line in range(max(0, math.ceil(y0 - .5)), min(len(crossings), math.ceil(y1 - .5))):
                crossings[line].append((x0 + (x1 - x0) * (line + .5 - y0) / (y1 - y0), way))
    for line, found in enumerate(crossings):
        row, winding, start = rows[line // fine], 0, 0.0
        for x, way in sorted(found):
            if winding == 0:
                start = x
            winding += way
            if winding == 0:
                for pixel in range(max(0, int(start)), min(size, int(x) + 1)):
                    row[pixel] += max(0.0, min(x, pixel + 1) - max(start, pixel)) / fine
    return rows


def picture(label, size, letters):
    """`size`x`size` rows of (alpha 0-255, whether the pixel is of the text)."""
    width, key, text = draw(label, letters, longest=1080)
    scale = max(width, 700) / (size * .97)
    left, bottom = (size * scale - width) / 2, (size * scale - 700) / 2
    keys, texts = (fill(part, size, scale, left, bottom) for part in (key, text))
    return [(round(255 * min(1, a + b)), int(b > a)) for one, two in zip(keys, texts) for a, b in zip(one, two)]


def smaller(pixels, size):
    half = size // 2
    out = []
    for y in range(half):
        for x in range(half):
            four = [pixels[(2 * y + j) * size + 2 * x + i] for j in (0, 1) for i in (0, 1)]
            out.append((sum(a for a, _ in four) // 4, max(four)[1]))
    return out


def alpha_block(values):
    high, low = max(values), min(values)
    if high == low:
        return bytes((high, low)) + bytes(6)
    bits = 0
    for i, value in enumerate(values):
        level = round(7 * (high - value) / (high - low))  # 0: high ... 7: low
        bits |= (0 if level == 0 else 1 if level == 7 else level + 1) << (3 * i)
    return bytes((high, low)) + bits.to_bytes(6, 'little')


def encode(pixels, size, color, length):
    """The blocks of one mip in the PS4's order."""
    blocks = max(1, size // 4)
    block_size = 16 if color else 8
    out = bytearray(length)
    for by in range(blocks):
        for bx in range(blocks):
            texels = [pixels[min(by * 4 + j, size - 1) * size + min(bx * 4 + i, size - 1)] for j in range(4) for i in range(4)]
            block = alpha_block([a for a, _ in texels])
            if color:
                r, g, b = color
                block += struct.pack('<HHI', 0xFFFF, r >> 3 << 11 | g >> 2 << 5 | b >> 3,
                                     sum(part << (2 * i) for i, (_, part) in enumerate(texels)))
            at = swizzle(bx, by, blocks) * block_size
            out[at:at + block_size] = block
    return out


def new_texture(body, bulk, label, color, letters):
    """The texture's .uexp and .ubulk with the key drawn in every mip."""
    found = re.search(rb'\x07\0\0\0PF_BC4\0|\x08\0\0\0PF_DXT5\0', body)
    if not found or (b'DXT5' in found.group()) != bool(color):
        raise ValueError('unknown texture format')
    size = struct.unpack_from('<ii', body, found.start() - 12)
    if size != (128, 128):
        raise ValueError(f'unknown texture size {size}')
    body, bulk = bytearray(body), bytearray(bulk or b'')
    at = found.end()
    count, = struct.unpack_from('<i', body, at + 4)
    at += 8
    pixels, size, used = picture(label, 128, letters), 128, 0
    for _ in range(count):
        _, flags, _, length, _ = struct.unpack_from('<iIiiq', body, at)
        at += 24
        data = encode(pixels, size, color, length)
        if len(data) != length:
            raise ValueError('unknown texture layout')
        if flags & 0x40:  # in the .uexp
            body[at:at + length] = data
            at += length
        else:
            bulk[used:used + length] = data
            used += length
        at += 8
        if size > 1:
            pixels, size = smaller(pixels, size), size // 2
    if used != len(bulk) or at + 12 != len(body):
        raise ValueError('unknown texture layout')
    return bytes(body), bytes(bulk)


# --- The pictures with a button in them ---

def swizzle(x, y, blocks):
    """The place of a block in a mip `blocks` wide."""
    return ((y // 8) * ((blocks + 7) // 8) + x // 8) * 64 + \
        sum((x >> n & 1) << (2 * n) | (y >> n & 1) << (2 * n + 1) for n in range(3))


def color_565(n):
    return (n >> 11) * 255 // 31, (n >> 5 & 63) * 255 // 63, (n & 31) * 255 // 31


def between(a, b):
    return [a, b, tuple((2 * x + y) // 3 for x, y in zip(a, b)), tuple((x + 2 * y) // 3 for x, y in zip(a, b))]


def decode_block(block):
    """The 16 (r, g, b, a) of a DXT5 block."""
    a, b = block[:2]
    levels = [a, b] + ([((7 - i) * a + i * b) // 7 for i in range(1, 7)] if a > b else
                       [((5 - i) * a + i * b) // 5 for i in range(1, 5)] + [0, 255])
    alphas = int.from_bytes(block[2:8], 'little')
    c0, c1, picks = struct.unpack_from('<HHI', block, 8)
    colors = between(color_565(c0), color_565(c1))
    return [(*colors[picks >> (2 * i) & 3], levels[alphas >> (3 * i) & 7]) for i in range(16)]


def encode_block(texels):
    seen = [t for t in texels if t[3] > 8] or texels
    light = [(2 * r + 5 * g + b, (r, g, b)) for r, g, b, _ in seen]
    c0, c1 = (r >> 3 << 11 | g >> 2 << 5 | b >> 3 for r, g, b in (max(light)[1], min(light)[1]))
    colors = between(color_565(c0), color_565(c1))
    picks = 0
    for i, texel in enumerate(texels):
        picks |= min(range(4), key=lambda k: sum((x - y) ** 2 for x, y in zip(colors[k], texel))) << (2 * i)
    return alpha_block([t[3] for t in texels]) + struct.pack('<HHI', c0, c1, picks)


def repaint(pixels, size, label, place, ink, letters):
    """Takes the painted button out of the picture and paints the key in its place."""
    x0, y0, x1, y1 = place
    if ink:
        (r, g, b), far = ink
        painted = {(x, y) for y in range(y0, y1) for x in range(x0, x1) for p in [pixels[y * size + x]]
                   if p[3] > 40 and math.dist(p[:3], (r, g, b)) < far}
    else:
        painted = {(x, y) for y in range(y0, y1) for x in range(x0, x1) if sum(pixels[y * size + x][:3]) < 330}
    if len(painted) < 100:
        raise ValueError('the picture has another button')
    left = {(x + i, y + j) for x, y in painted for i in (-2, -1, 0, 1, 2) for j in (-2, -1, 0, 1, 2)}
    while left:  # from its edges inwards, with what is around it
        filled = {}
        for x, y in left:
            near = [pixels[b * size + a] for a in range(x - 2, x + 3) for b in range(y - 2, y + 3) if (a, b) not in left]
            if near:
                filled[x, y] = tuple(sum(p[i] for p in near) // len(near) for i in range(4))
        for (x, y), pixel in filled.items():
            pixels[y * size + x] = pixel
        left -= set(filled)
    width, key, text = draw(label, letters)
    low, high, outlines, color = 0, 700, key + text, (16, 13, 8)
    if ink:  # inside its ring: the letters alone
        xs, ys = ([point[i] for outline in text for point in outline] for i in (0, 1))
        width, low, high, color = max(xs) - min(xs), min(ys), max(ys), ink[0]
        outlines = [[(x - min(xs), y) for x, y in outline] for outline in text]
        if width > 1.6 * (high - low):
            narrow = max(.6, 1.6 * (high - low) / width)
            outlines, width = [[(x * narrow, y) for x, y in outline] for outline in outlines], width * narrow
    scale = max(width / (x1 - x0), (high - low) / (y1 - y0) * (1.25 if ink else 1))
    cover = fill(outlines, size, scale, (x0 + x1) / 2 * scale - width / 2, (size - (y0 + y1) / 2) * scale - (low + high) / 2)
    for y, row in enumerate(cover):
        for x, a in enumerate(row):
            if a > 0:
                a = min(1, a)
                old = pixels[y * size + x]
                back = old[3] / 255 * (1 - a)
                pixels[y * size + x] = (*(round((c * a + o * back) / (a + back)) for c, o in zip(color, old)),
                                        round(255 * (a + back)))


def new_picture(body, bulk, label, place, ink, letters):
    """As new_texture, for a picture where only the button changes."""
    found = re.search(rb'\x08\0\0\0PF_DXT5\0', body)
    if not found:
        raise ValueError('unknown texture format')
    size, high = struct.unpack_from('<ii', body, found.start() - 12)
    if size != high or size not in (128, 256):
        raise ValueError(f'unknown texture size {size}x{high}')
    body, bulk = bytearray(body), bytearray(bulk or b'')
    at = found.end()
    count, = struct.unpack_from('<i', body, at + 4)
    at += 8
    pixels, used, old = None, 0, None
    for _ in range(count):
        _, flags, _, length, _ = struct.unpack_from('<iIiiq', body, at)
        at += 24
        data, start = (body, at) if flags & 0x40 else (bulk, used)
        blocks = max(1, size // 4)
        if length < blocks * blocks * 16 or start + length > len(data):
            raise ValueError('unknown texture layout')
        if pixels is None:
            pixels = [None] * (size * size)
            for by in range(blocks):
                for bx in range(blocks):
                    place_at = start + 16 * swizzle(bx, by, blocks)
                    for i, texel in enumerate(decode_block(data[place_at:place_at + 16])):
                        pixels[(by * 4 + i // 4) * size + bx * 4 + i % 4] = texel
            old = list(pixels)
            repaint(pixels, size, label, place, ink, letters)
        for by in range(blocks):
            for bx in range(blocks):
                spots = [min(by * 4 + j, size - 1) * size + min(bx * 4 + i, size - 1) for j in range(4) for i in range(4)]
                texels = [pixels[n] for n in spots]
                if texels != [old[n] for n in spots]:  # the rest stays as it was
                    place_at = start + 16 * swizzle(bx, by, blocks)
                    data[place_at:place_at + 16] = encode_block(texels)
        if flags & 0x40:
            at += length
        else:
            used += length
        at += 8
        if size > 1:
            pixels, old, size = half_size(pixels, size), half_size(old, size), size // 2
    if used != len(bulk) or at + 12 != len(body):
        raise ValueError('unknown texture layout')
    return bytes(body), bytes(bulk)


def half_size(pixels, size):
    out = []
    for y in range(0, size, 2):
        for x in range(0, size, 2):
            four = [pixels[(y + j) * size + x + i] for j in (0, 1) for i in (0, 1)]
            weight = sum(p[3] for p in four)
            out.append((*(sum(p[i] * p[3] for p in four) // weight if weight else four[0][i] for i in range(3)),
                        weight // 4))
    return out


def build(game, out, key_map='', mouse=False, language=''):
    """The game with the patch pak over it: <out>/keys-game, kept between starts."""
    game, out = Path(game), Path(out).resolve()
    folder = ue4_override.paks_dir(game)
    own = [p for p in folder.glob('*.pak') if re.search(r'-ps4(_\d+_p)?\.pak$', p.name.lower())]
    own.sort(key=lambda p: p.name.lower().endswith('_p.pak'), reverse=True)
    shown = labels(key_map, mouse, language)
    source = out / 'key-prompts'
    target = source / folder.relative_to(game)
    marker = out / 'key-prompts.source'
    stamp = '\n'.join([str(VERSION), language, repr(sorted(shown.items()))] +
                      [f'{p.name} {p.stat().st_size} {p.stat().st_mtime_ns}' for p in own])
    if not ((target / PAK).is_file() and marker.is_file() and marker.read_text(encoding='utf-8') == stamp):
        paks = [(p, ue4_override.read_index(p)) for p in own]

        def read(name):
            for pak, entries in paks:
                if name in entries:
                    return ue4_override.read_entry(pak, entries[name])
            return None
        fonts = {}

        def letters(label):
            # The game's text font; the language's own when that one lacks the letters.
            name = TEXT_FONT if label[0] < '\u0590' else OTHER_FONTS[language]
            if name not in fonts:
                fonts[name] = Letters(read(FONTS % name) or b'')
            return fonts[name].text(label)
        files = {}
        for name, make in [(FONT, None)] + [(TEXTURES + n, n) for n in IMAGES] + [(PICTURES + n, n) for n in PAINTED]:
            try:
                if not make:
                    drawn = {name: new_font(read(name) or b'', shown, letters)}
                    others = ('.uasset', '.uexp')
                else:
                    old = read(name + '.uexp') or b'', read(name + '.ubulk')
                    if make in PAINTED:
                        button, place, ink = PAINTED[make]
                        body, bulk = new_picture(*old, shown[button], place, ink, letters)
                    else:
                        body, bulk = new_texture(*old, shown[IMAGES[make]], COLORS.get(make), letters)
                    drawn = {name + '.uexp': body}
                    if bulk:
                        drawn[name + '.ubulk'] = bulk
                    others = ('.uasset', )
                # The game takes a package's other files from the pak its header is in.
                for ending in others:
                    same = name.removesuffix('.ufont') + ending
                    drawn[same] = read(same)
                    if drawn[same] is None:
                        raise ValueError(f'no {ending}')
                files.update(drawn)
            except (ValueError, KeyError, IndexError, struct.error) as error:
                print(f'Key prompts: {name.rsplit("/", 1)[1]} unchanged ({error})', file=sys.stderr)
        if not files:
            return game
        target.mkdir(parents=True, exist_ok=True)
        marker.unlink(missing_ok=True)
        ue4_override.write_pak(target / PAK, files, version=ue4_override.pak_version(game))
        marker.write_text(stamp, encoding='utf-8')
    return mods.update_view(game, out, source, name='keys-game')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('game', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--keys', default='', help='as GOW3_KEY_MAP')
    parser.add_argument('--mouse', action='store_true')
    parser.add_argument('--language', default='', help='as cgps4.ini language')
    args = parser.parse_args()
    print(build(args.game, args.out, args.keys, args.mouse, args.language))
