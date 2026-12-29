#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""RecompLauncher's setup step (recomplauncher.json "prepare"): puts the player's copy where run.py
reads it, with no window and nothing asked. Not used by the port's own launcher.

  recomplauncher_setup.py --data=<dir> [--game=<pkg or folder>] [--update=<pkg or folder>]
                          [--dlc=<pkg or folder>]

The layout the PS4-style launcher uses, under <data>/games:
  CUSA11834              the game: its PKG unpacked there, or a link to the game folder picked
  CUSA11834-UPDATE       the update, the same way (run.py: GOW3_UPDATE_DIR)
  CUSA11834-DLC/<label>  the add-on (run.py: GOW3_ADDONS_DIR)
The European game (CUSA11875) goes into these same folders: recomplauncher.json's paths are fixed.
Prints "progress <0-1> <text>" lines. A file that is not what its row asks for:
"wrong-input <id> <reason>" and exit code 1. What is already in place is only checked, so a run
after a new release (or without the copy, which RecompLauncher then leaves out) is quick.
"""
import os
from pathlib import Path
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import launcher_backend as backend  # noqa: E402
import pkg_extract  # noqa: E402

SLOT = 'CUSA11834'
ROWS = {'game': 'game', 'update': 'update', 'dlc': 'dlc'}   # input id -> package kind
NAMES = {'game': 'the game', 'update': 'the update', 'dlc': 'the DLC'}


class WrongInput(Exception):
    def __init__(self, row, reason):
        super().__init__(reason)
        self.row, self.reason = row, reason


def say(*parts):
    print(*parts, flush=True)


def gb(n):
    return f'{int(n) / (1 << 30):.1f} GB'


def refused_words(r):
    """The player's words for launcher_backend's refusal codes."""
    a = r.args_ + [''] * 3
    if r.code == 'incomplete':
        return f'That package is incomplete ({gb(a[0])} of {gb(a[1])}). Copy or download it again.'
    return {
        'unreadable': f'That file can\'t be read ({a[0]}).',
        'not_pkg': 'That isn\'t a PS4 package (.pkg).',
        'damaged': 'That package can\'t be read: it is damaged, or it isn\'t a fake-signed (decrypted) package.',
        'unknown_kind': 'That package isn\'t a game, a game update or DLC.',
        'other_game': f'That is another game\'s package ({a[0]}, {a[1]}), not Concrete Genie.',
        'region_mismatch': f'That is for the {a[0]} version of the game and yours is {a[1]}: the update and '
                           'the DLC have to be from the same region as the game.',
        'needs_game': 'Concrete Genie itself has to be set up first.',
    }.get(r.code, r.code)


def check_kind(row, kind, title_id, title):
    want = ROWS[row]
    if kind != want:
        what = {'game': 'the game itself', 'update': 'a game update', 'dlc': 'DLC'}.get(kind, 'something else')
        raise WrongInput(row, f'That is {what}, not {NAMES[row]}. Choose {NAMES[row]} for this row.')
    if title_id not in backend.TITLE_IDS and backend.GAME_NAME not in str(title).lower():
        raise WrongInput(row, f'That is another game ({title or "?"}, {title_id or "?"}), not Concrete Genie.')


def is_link(p):
    return os.path.islink(p) or (hasattr(os.path, 'isjunction') and os.path.isjunction(p))


def clear(target):
    """Takes away what an earlier setup put at `target`: a link (never what it points to) or an unpack."""
    if is_link(target):
        try:
            os.rmdir(target)        # a junction: only the link goes
        except OSError:
            os.unlink(target)       # a symbolic link
    elif target.exists():
        shutil.rmtree(target)


def other_region(games, title_id):
    """Whether the game set up before is another region's."""
    old = backend.read_sfo(games / SLOT).get('TITLE_ID', '')
    return bool(old) and old != title_id


def clear_region(games):
    """Takes away the other region's game with its update and DLC: they don't go with the new one."""
    dlc = games / f'{SLOT}-DLC'
    if not is_link(dlc) and dlc.is_dir():
        for label in list(dlc.iterdir()):
            clear(label)
    for name in (SLOT, f'{SLOT}-UPDATE', f'{SLOT}-DLC'):
        clear(games / name)


def link_folder(row, folder, target, lo, hi):
    """The game folder the player picked, linked at `target` (copied where links can't be made)."""
    folder = Path(folder).resolve()
    if is_link(target) and os.path.normcase(os.path.realpath(target)) == os.path.normcase(str(folder)):
        say(f'progress {hi:.3f} {NAMES[row].capitalize()} is in place')
        return
    clear(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    say(f'progress {lo:.3f} Linking {NAMES[row]} from {folder}')
    try:
        if os.name == 'nt':
            import _winapi
            _winapi.CreateJunction(str(folder), str(target))
        else:
            os.symlink(folder, target, target_is_directory=True)
        return
    except OSError as error:
        say(f'Could not link the folder ({error}); copying it instead.')
    total = max(backend.folder_size(folder), 1)
    done, last = [0], [None]

    def copy(src, dst):
        shutil.copy2(src, dst)
        done[0] += os.path.getsize(src)
        value = f'{lo + (hi - lo) * done[0] / total:.3f}'
        if value != last[0]:
            last[0] = value
            say(f'progress {value} Copying {NAMES[row]}: {done[0] >> 20} of {total >> 20} MB')
    tmp = target.with_name(target.name + '.copying')
    shutil.rmtree(tmp, ignore_errors=True)
    shutil.copytree(folder, tmp, copy_function=copy)
    tmp.rename(target)


def mark_linked(data, games):
    """Makes <data>/linked while the game, the update or the DLC is a link to a folder the player
    picked. recomplauncher.json looks for it, so RecompLauncher doesn't offer to delete that folder."""
    marker = data / 'linked'
    targets = [games / SLOT, games / f'{SLOT}-UPDATE', *games.glob(f'{SLOT}-DLC/*')]
    if any(is_link(t) for t in targets):
        marker.mkdir(exist_ok=True)
    elif marker.is_dir():
        marker.rmdir()


def place_folder(row, folder, games, lo, hi):
    folder = Path(folder)
    sfo = backend.read_sfo(folder)
    if not sfo:
        raise WrongInput(row, 'That folder has no sce_sys/param.sfo. Choose the folder your PS4 copy was dumped to.')
    kind = backend.KINDS.get(str(sfo.get('CATEGORY', '')).strip(), 'unknown')
    check_kind(row, kind, sfo.get('TITLE_ID', ''), sfo.get('TITLE', ''))
    if kind in ('game', 'update') and not (folder / 'eboot.bin').is_file():
        raise WrongInput(row, 'That folder has no eboot.bin. Choose the folder your PS4 copy was dumped to.')
    info = {'kind': kind, 'title_id': sfo.get('TITLE_ID', ''), 'category': sfo.get('CATEGORY', ''),
            'content_id': sfo.get('CONTENT_ID', '')}
    different = other_region(games, info['title_id'])
    if kind == 'game' and different:
        clear_region(games)
    elif different:
        raise WrongInput(row, refused_words(backend.Refused(
            'region_mismatch', info['title_id'], backend.read_sfo(games / SLOT).get('TITLE_ID', ''))))
    link_folder(row, folder, backend.target_of(info, games, SLOT), lo, hi)


def place_pkg(row, pkg_path, games, lo, hi):
    try:
        info = backend.check(pkg_path, games, SLOT)
    except backend.Refused as r:
        if r.code == 'no_space':
            need, free, drive = (r.args_ + ['', '', ''])[:3]
            raise SystemExit(f'Not enough free space on {drive}: {gb(need)} needed, {gb(free)} free. '
                             'Free some space, then set the game up again.')
        raise WrongInput(row, refused_words(r))
    check_kind(row, info['kind'], info['title_id'], info['title'])
    for issue in info['issues']:
        if issue['code'] == 'untested_version':
            say(f'Note: this port was made for {issue["args"][0]} {issue["args"][2]}; this one is '
                f'{issue["args"][1]}. It may not work as well.')
        elif issue['code'] == 'other_region':
            say(f'Note: this port was made for {issue["args"][1]}; this copy is {issue["args"][0]}.')
    target = Path(info['target'])
    version = f' {info["app_ver"]}' if info['app_ver'] else ''
    if info['installed'] and not is_link(target):
        say(f'progress {hi:.3f} {NAMES[row].capitalize()}{version} is in place')
        return
    if info['kind'] == 'game' and other_region(games, info['title_id']):
        clear_region(games)
    elif is_link(target) or (info['kind'] == 'update' and target.exists()):
        clear(target)   # an earlier pick: a linked folder, or another update (complete in itself)
    pkg, _ = backend.open_pkg(pkg_path)
    what = f'Unpacking {NAMES[row]}{version}'
    last = [None]

    def progress(done, total, rate):
        value = f'{lo + (hi - lo) * done / max(total, 1):.3f}'
        if value != last[0]:
            last[0] = value
            say(f'progress {value} {what}: {done >> 20} of {total >> 20} MB')
    say(f'progress {lo:.3f} {what}')
    pkg_extract.extract(pkg, target, progress)
    if info['kind'] in backend.TESTED and info['title_id'] in backend.TITLE_IDS:
        if backend.known_build(target, info['kind'], info['app_ver']) is False:
            say(f'Note: this {info["kind"]} {info["app_ver"]} is another build than the one this port '
                'was made with: its patches are left off.')


def main(argv):
    args = {}
    for a in argv:
        if a.startswith('--') and '=' in a:
            key, value = a[2:].split('=', 1)
            args[key] = value
    if not args.get('data'):
        say('Usage: recomplauncher_setup.py --data=<dir> [--game=<pkg or folder>] [--update=...] [--dlc=...]')
        return 2
    games = Path(args['data']) / 'games'
    games.mkdir(parents=True, exist_ok=True)
    try:
        steps = [('game', 0.0, 0.8), ('update', 0.8, 0.98), ('dlc', 0.98, 1.0)]
        for row, lo, hi in steps:
            path = args.get(row)
            if not path:
                continue
            if not os.path.exists(path):
                raise WrongInput(row, f'{path} isn\'t there any more. Choose it again.')
            (place_folder if os.path.isdir(path) else place_pkg)(row, path, games, lo, hi)
        if not (games / SLOT / 'eboot.bin').is_file():
            # Run without the copy (RecompLauncher's keeps_copy) and nothing kept: it's needed again.
            raise WrongInput('game', 'The game set up before is gone (a linked folder that was moved or '
                                     'deleted?). Choose your copy of Concrete Genie again.')
        mark_linked(Path(args['data']), games)
    except WrongInput as w:
        say(f'wrong-input {w.row} {w.reason}')
        return 1
    except (OSError, ValueError) as error:
        say(f'Setup failed: {error}')
        return 1
    say('progress 1 Concrete Genie is set up')
    return 0


if __name__ == '__main__':
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sys.exit(main(sys.argv[1:]))
