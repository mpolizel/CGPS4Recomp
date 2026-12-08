#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Work the PS4-style launcher (launcher_ps4/) hands to Python, one command per run.

  inspect <pkg>                 one line of JSON: title, title_id, category, app_ver, content_id
  install <pkg> <games_dir>     unpacks the PKG where run.py looks for it, printing for the menu:
                                  @step <kind>|<version>|<title>, @progress <done> <total>, @done <folder>,
                                  @error <text>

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


def target_of(info, games_dir):
    games_dir = Path(games_dir)
    if info['kind'] == 'game':
        return games_dir / info['title_id']
    if info['kind'] == 'update':
        return games_dir / f"{info['title_id']}-UPDATE"
    if info['kind'] == 'dlc':
        label = info['content_id'].split('-')[-1] or 'content'
        return games_dir / f"{info['title_id']}-DLC" / label
    raise ValueError(f"unsupported package type '{info['category']}'")


def install(path, games_dir):
    pkg = pkg_extract.Pkg(path)
    info = describe(pkg)
    if info['kind'] != 'game' and not (Path(games_dir) / info['title_id'] / 'eboot.bin').is_file():
        raise ValueError(f"install the game ({info['title_id']}) before its {info['kind']}")
    target = target_of(info, games_dir)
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
    say('@done', target)


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('inspect', 'install'):
        say(__doc__)
        return 2
    try:
        if sys.argv[1] == 'inspect':
            say(json.dumps(describe(pkg_extract.Pkg(sys.argv[2]))))
        else:
            if len(sys.argv) < 4:
                raise ValueError('install needs the games folder')
            install(sys.argv[2], sys.argv[3])
    except (OSError, ValueError, KeyError) as error:
        say('@error', error)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
