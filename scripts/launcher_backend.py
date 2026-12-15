#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Work the PS4-style launcher (launcher_ps4/) hands to Python, one command per run.

  inspect <pkg>                 one line of JSON: title, title_id, category, app_ver, content_id
  check <pkg> <games_dir>       one line of JSON: inspect's fields plus what the player should know
                                before installing: verdict (ok / warn / refuse) and issues, each
                                {"code": ..., "args": [...]} (the launcher words them in its language)
  check <pkg> <games_dir> --menu  the same as lines for the launcher: @info kind|app_ver|size|installed|
                                title_id|title, @issue <code>|<args...>, @verdict <ok / warn / refuse>
  install <pkg> <games_dir>     unpacks the PKG where run.py looks for it, printing for the menu:
                                  @step <kind>|<version>|<title>, @progress <done> <total>, @done <folder>,
                                  @warn <code>|<args...> (after unpacking), @error <code>|<args...>

Where a PKG goes, by its param.sfo CATEGORY:
  gd (the game)          <games_dir>/<TITLE_ID>
  gp (a game update)     <games_dir>/<TITLE_ID>-UPDATE   (laid over the game by run.py)
  ac (additional content) <games_dir>/<TITLE_ID>-DLC/<content label>
"""
import json
import os
from pathlib import Path
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pkg_extract  # noqa: E402

KINDS = {'gd': 'game', 'gp': 'update', 'ac': 'dlc'}

# What this port was made and tested with: Concrete Genie for America and for Europe (the same
# 01.00 eboot.bin and paks), the game 01.00 and its 01.07 update (the eboot.bin of each is checked
# against scripts/patches.py after unpacking).
TITLE_IDS = ('CUSA11834', 'CUSA11875')
GAME_NAME = 'concrete genie'
TESTED = {'game': '01.00', 'update': '01.07'}
NOTES = {'replaces_game', 'same_update'}   # told to the player, but nothing wrong with the package


class Refused(ValueError):
    """A package the launcher will not install: code and its arguments, for the menu's words."""
    def __init__(self, code, *args):
        super().__init__(code)
        self.code, self.args_ = code, [str(a) for a in args]

    def line(self):
        return '|'.join([self.code] + self.args_)


def say(*parts):
    print(*parts, flush=True)


def describe(pkg):
    entry = next((e for e in pkg.entries if e['id'] == 0x1000), None)   # param.sfo
    sfo = pkg_extract.parse_sfo(pkg.entry_data(entry)) if entry else {}
    category = str(sfo.get('CATEGORY', '')).strip()
    return {
        'title': sfo.get('TITLE', ''),
        'title_id': sfo.get('TITLE_ID', ''),
        'category': category,
        'kind': KINDS.get(category, 'unknown'),
        'app_ver': sfo.get('APP_VER', ''),
        'content_id': sfo.get('CONTENT_ID', '') or pkg.content_id,
        'size': os.path.getsize(pkg.path),
    }


def open_pkg(path):
    """The PKG, or Refused with why it cannot be read (not a PKG, cut short, damaged)."""
    try:
        size = os.path.getsize(path)
        with open(path, 'rb') as f:
            head = f.read(0x438)
    except OSError as e:
        raise Refused('unreadable', e.strerror or e)
    if len(head) < 0x438 or head[:4] != b'\x7fCNT':
        raise Refused('not_pkg')
    declared = int.from_bytes(head[0x430:0x438], 'big')   # the whole package's size
    if declared and size < declared:
        raise Refused('incomplete', size, declared)
    try:
        pkg = pkg_extract.Pkg(path)
        info = describe(pkg)
    except Exception:   # a damaged or unsupported (not fake-signed) package: anything can fail inside
        raise Refused('damaged')
    return pkg, info


def version_key(v):
    try:
        return tuple(int(x) for x in str(v).split('.'))
    except ValueError:
        return ()


def read_sfo(folder):
    try:
        return pkg_extract.parse_sfo((Path(folder) / 'sce_sys' / 'param.sfo').read_bytes())
    except (OSError, ValueError):
        return {}


def free_space(folder):
    folder = Path(folder)
    while not folder.exists() and folder.parent != folder:
        folder = folder.parent
    try:
        return shutil.disk_usage(folder).free
    except OSError:
        return None


def folder_size(folder):
    total = 0
    for root, _dirs, files in os.walk(folder):
        for name in files:
            try:
                total += os.path.getsize(os.path.join(root, name))
            except OSError:
                pass
    return total


def check(path, games_dir, slot=None):
    """What installing this PKG would do, and what the player should know first.
    slot: the game's folder name, whatever its region (RecompLauncher's fixed paths), instead of
    its title ID."""
    issues = []

    def issue(code, *args):
        issues.append({'code': code, 'args': [str(a) for a in args]})

    pkg, info = open_pkg(path)
    pkg.f.close()
    kind = info['kind']
    same_game = info['title_id'] in TITLE_IDS
    game_dir = Path(games_dir) / (slot or info['title_id'])
    present = (game_dir / 'eboot.bin').is_file()
    named_like = GAME_NAME in str(info['title']).lower()
    if kind == 'unknown':
        raise Refused('unknown_kind', info['category'] or '?', info['title'])
    if not same_game and kind != 'game' and not present:
        # Another game's update or add-on: there is nothing here for it to go with.
        raise Refused('other_game', info['title'], info['title_id'])
    if not same_game and not named_like:
        raise Refused('other_game', info['title'], info['title_id'])
    if not same_game:
        issue('other_region', info['title_id'], ' / '.join(TITLE_IDS))   # Concrete Genie, another region's
    if kind != 'game':
        # An update or add-on goes with the game of its own region only.
        there = read_sfo(game_dir).get('TITLE_ID', '') if present else next(
            (t for t in TITLE_IDS if same_game and not slot and (Path(games_dir) / t / 'eboot.bin').is_file()), '')
        if there and there != info['title_id']:
            raise Refused('region_mismatch', info['title_id'], there)
        if not present:
            raise Refused('needs_game', kind)
    if kind in TESTED and same_game and info['app_ver'] != TESTED[kind]:
        issue('untested_version', kind, info['app_ver'], TESTED[kind])
    target = target_of(info, games_dir, slot)
    info['target'] = str(target)
    info['installed'] = pkg_extract.is_extracted(path, target)
    if kind == 'update':
        installed = read_sfo(target).get('APP_VER', '') if target.exists() else ''
        info['installed_version'] = installed
        if installed and version_key(info['app_ver']) < version_key(installed):
            issue('older_update', info['app_ver'], installed)
        elif installed and installed == info['app_ver'] and not info['installed']:
            issue('same_update', installed)
    elif kind == 'game' and target.exists() and not info['installed']:
        old = read_sfo(target).get('APP_VER', '')
        if old:
            issue('replaces_game', old)
    if not info['installed']:
        # The unpacked files take about the package's size (it is stored uncompressed or close);
        # a replaced update frees its own folder first.
        need = int(info['size'] * 1.02) + (256 << 20)
        freed = folder_size(target) if kind == 'update' and target.exists() else 0
        free = free_space(games_dir)
        info['need'], info['free'] = need, free
        if free is not None and free + freed < need:
            raise Refused('no_space', need, free + freed, str(Path(games_dir).anchor or games_dir))
    info['issues'] = issues
    # Reinstalling what is there is only worth a note; the rest is a package the port was not made for.
    info['verdict'] = 'warn' if any(i['code'] not in NOTES for i in issues) else 'ok'
    return info


def known_build(folder, kind, version):
    """None if the port has no reference for it, else whether its eboot.bin is the analysed one."""
    try:
        import patches
        profile = patches.game_profile(TITLE_IDS[0], version)
        if not profile:
            return None
        return patches.eboot_matches(folder, profile)
    except Exception:
        return None


def target_of(info, games_dir, slot=None):
    games_dir = Path(games_dir)
    name = slot or info['title_id']
    if info['kind'] == 'game':
        return games_dir / name
    if info['kind'] == 'update':
        return games_dir / f"{name}-UPDATE"
    if info['kind'] == 'dlc':
        label = info['content_id'].split('-')[-1] or 'content'
        return games_dir / f"{name}-DLC" / label
    raise ValueError(f"unsupported package type '{info['category']}'")


def install(path, games_dir):
    info = check(path, games_dir)   # what the launcher showed the player; refusals stop here too
    pkg, _ = open_pkg(path)
    target = Path(info['target'])
    if pkg_extract.is_extracted(path, target):
        say('@done', target)
        return
    if info['kind'] == 'update' and target.exists():
        # Another update was there: the new one replaces it (an update is complete in itself).
        shutil.rmtree(target)
    # kind|version|title: the launcher words it in its menu language.
    say('@step', f"{info['kind']}|{info['app_ver']}|{info['title']}")
    last = [-1]

    def progress(done, total, rate):
        step = done * 1000 // max(total, 1)
        if step != last[0]:
            last[0] = step
            say('@progress', done, total)
    pkg_extract.extract(pkg, target, progress)
    if info['kind'] in TESTED and info['title_id'] in TITLE_IDS:
        if known_build(target, info['kind'], info['app_ver']) is False:
            # The same version number, another build: the port's patches are left off for it.
            say('@warn', f"unknown_build|{info['kind']}|{info['app_ver']}")
    say('@done', target)


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('inspect', 'check', 'install'):
        say(__doc__)
        return 2
    try:
        if sys.argv[1] == 'inspect':
            say(json.dumps(describe(pkg_extract.Pkg(sys.argv[2]))))
        elif sys.argv[1] == 'check':
            if len(sys.argv) < 4:
                raise ValueError('check needs the games folder')
            menu = '--menu' in sys.argv[4:]
            try:
                info = check(sys.argv[2], sys.argv[3])
            except Refused as r:
                info = {'verdict': 'refuse', 'issues': [{'code': r.code, 'args': r.args_}]}
            if not menu:
                say(json.dumps(info))
            else:
                if 'kind' in info:
                    say('@info', '|'.join(str(v) for v in (info['kind'], info['app_ver'], info['size'],
                                                            int(info['installed']), info['title_id'], info['title'])))
                for i in info['issues']:
                    say('@issue', '|'.join([i['code']] + i['args']))
                say('@verdict', info['verdict'])
        else:
            if len(sys.argv) < 4:
                raise ValueError('install needs the games folder')
            install(sys.argv[2], sys.argv[3])
    except Refused as r:
        say('@error', r.line())
        return 1
    except (OSError, ValueError, KeyError) as error:
        say('@error', error)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
