"""Concrete Genie in ultrawide: the game's black covers reach the sides of the picture.

The game hides loading and fades behind a black image of 1920x1080, the whole screen of a PS4. With a
picture wider than 16:9 (src/runtime_camera.c) the sides stay uncovered: the title's scene shows there
before its fade, and a level before it is ready. This writes a small patch pak with the game's own
widgets (read from the player's paks) where only those images got a RenderTransform, three times as
wide, and lays it over the game through links (mods.build_overlay). The game's files stay untouched.
"""
import argparse
import re
import struct
import sys
from pathlib import Path

import mods
import ue4_override

# Widget -> its black full-screen image.
COVERS = {'ConcreteGenie/Content/UI/StartHUD/StartHUD': 'Image_0',
          'ConcreteGenie/Content/UI/LoadingScreen/LoadingScreenWidget': 'Image_0',
          'ConcreteGenie/Content/UI/LoadingScreen/LoadingScreenBlackWidget': 'Image_0',
          'ConcreteGenie/Content/UI/StartMenu/Credits': 'Image_0',
          'ConcreteGenie/Content/Temp/Jitesh/UI/FadeBlack': 'BlackBackground'}
WIDER = 3.0  # 5.33:1
PAK = 'zz_ultrawide-ps4_9_p.pak'  # mounts over the game's own patch pak (..._0_p.pak)
# The names the property needs and their two 16-bit hashes, as cooked packages store them.
NAMES = {'RenderTransform': 'eb5eca7e', 'WidgetTransform': '4be69b57', 'Scale': 'cb4ea376',
         'Vector2D': '55306c09', 'StructProperty': '30009cfc'}


class Package:
    """The tables of a cooked UE 4.17 package (.uasset) that an edit of its exports changes."""
    def __init__(self, header, body):
        self.header, self.body = bytearray(header), bytearray(body)
        tag, legacy = struct.unpack_from('<Ii', header, 0)
        self.size_at = 24
        self.size, folder = struct.unpack_from('<ii', header, 24)
        if tag != 0x9E2A83C1 or legacy != -7 or self.size != len(header) or struct.unpack_from('<i', header, 20)[0]:
            raise ValueError('unknown package format')
        p = 32 + folder + 4
        self.summary = p
        (self.name_count, self.name_offset, _, _, self.export_count, self.export_offset, self.import_count,
         self.import_offset) = struct.unpack_from('<8i', header, p)
        self.generation = p + 52 + 16
        generations, = struct.unpack_from('<i', header, self.generation)
        # Two engine versions without a branch name, compression flags, chunks, source, extra packages.
        self.tail = self.generation + 4 + 8 * generations + 28 + 16
        self.names = []
        p = self.name_offset
        for _ in range(self.name_count):
            n, = struct.unpack_from('<i', header, p)
            if n < 0:
                self.names.append(header[p + 4:p + 2 - 2 * n].decode('utf-16le'))
                p += 4 - 2 * n + 4
            else:
                self.names.append(header[p + 4:p + 3 + n].decode('latin1'))
                p += 4 + n + 4
        self.names_end = p
        bulk, = struct.unpack_from('<q', header, self.tail + 4)
        if bulk != len(header) + len(body) - 4:
            raise ValueError('unknown package summary')

    def export(self, index):
        """(record position, class index, name, size, position in the body)"""
        at = self.export_offset + 104 * index
        record = struct.unpack_from('<iiiiiiIqq', self.header, at)
        name = self.names[record[4]] + (f'_{record[5] - 1}' if record[5] else '')
        return at, record[0], name, record[7], record[8] - self.size

    def class_name(self, index):
        if index >= 0:
            return ''
        return self.names[struct.unpack_from('<7i', self.header, self.import_offset + 28 * (-index - 1))[5]]

    def insert(self, export, data, offset=0):
        """Puts `data` in front of the export's properties, or `offset` bytes into them."""
        at, _, _, size, position = self.export(export)
        position += offset
        self.body[position:position] = data
        struct.pack_into('<q', self.header, at + 28, size + len(data))
        for i in range(self.export_count):
            other = self.export(i)
            if i != export and other[4] >= position:
                struct.pack_into('<q', self.header, other[0] + 36, other[4] + self.size + len(data))
        self.add(self.tail + 4, '<q', len(data))

    def add(self, at, kind, value):
        struct.pack_into(kind, self.header, at, struct.unpack_from(kind, self.header, at)[0] + value)

    def add_names(self, names):
        """`names`: {name: its hashes}"""
        new = [n for n in names if n not in self.names]
        data = b''.join(ue4_override.fstring(n) + bytes.fromhex(names[n]) for n in new)
        if not data:
            return
        grow = len(data)
        s = self.summary
        # Offsets behind the names: gatherable text, exports, imports, depends, soft references,
        # searchable names, thumbnails; then asset registry, world tile and preload dependencies.
        for at in (s + 12, s + 20, s + 28, s + 32, s + 40, s + 44, s + 48, self.tail, self.tail + 12, self.tail + 24):
            if struct.unpack_from('<i', self.header, at)[0] >= self.names_end:
                self.add(at, '<i', grow)
        self.add(self.tail + 4, '<q', grow)
        self.add(self.size_at, '<i', grow)
        for i in range(self.export_count):
            self.add(self.export_offset + 104 * i + 36, '<q', grow)
        generations, = struct.unpack_from('<i', self.header, self.generation)
        self.add(self.generation + 4 + 8 * (generations - 1) + 4, '<i', len(new))
        self.add(s, '<i', len(new))
        self.header[self.names_end:self.names_end] = data
        self.names += new
        self.names_end += grow
        self.name_count += len(new)
        self.export_offset += grow
        self.import_offset += grow
        self.size += grow

    def name(self, text):
        return struct.pack('<ii', self.names.index(text), 0)

    def struct_property(self, name, kind, value):
        return self.name(name) + self.name('StructProperty') + struct.pack('<ii', len(value), 0) + \
            self.name(kind) + bytes(17) + value


def widened(header, body, image):
    package = Package(header, body)
    if 'RenderTransform' in package.names:
        raise ValueError('the widget already has a transform')
    package.add_names(NAMES)
    scale = package.struct_property('Scale', 'Vector2D', struct.pack('<2f', WIDER, 1.0)) + package.name('None')
    transform = package.struct_property('RenderTransform', 'WidgetTransform', scale)
    found = [i for i in range(package.export_count)
             if package.export(i)[2] == image and package.class_name(package.export(i)[1]) == 'Image']
    if not found:
        raise ValueError(f'no image {image}')
    for i in found:
        package.insert(i, transform)
    return bytes(package.header), bytes(package.body)


def read_game_file(paks, name):
    """A game file as the game sees it: its patch pak first."""
    for pak, entries in paks:
        if name in entries:
            return ue4_override.read_entry(pak, entries[name])
    raise FileNotFoundError(name)


def build(game, out):
    """The game with the patch pak over it: <out>/wide-game, kept between starts."""
    game, out = Path(game), Path(out).resolve()
    folder = ue4_override.paks_dir(game)
    own = [p for p in folder.glob('*.pak') if re.search(r'-ps4(_\d+_p)?\.pak$', p.name.lower())]
    own.sort(key=lambda p: p.name.lower().endswith('_p.pak'), reverse=True)
    paks = [(p, ue4_override.read_index(p)) for p in own]
    files = {}
    for name, image in COVERS.items():
        try:
            header, body = widened(read_game_file(paks, name + '.uasset'), read_game_file(paks, name + '.uexp'), image)
        except (ValueError, FileNotFoundError, struct.error, IndexError) as error:
            print(f'Ultrawide: {name.rsplit("/", 1)[1]} unchanged ({error})', file=sys.stderr)
            continue
        files[name + '.uasset'], files[name + '.uexp'] = header, body
    if not files:
        return game
    source = out / 'ultrawide'
    target = source / folder.relative_to(game)
    target.mkdir(parents=True, exist_ok=True)
    ue4_override.write_pak(target / PAK, files, version=ue4_override.pak_version(game))
    return mods.update_view(game, out, source, name='wide-game')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('game', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    print(build(args.game, args.out))
