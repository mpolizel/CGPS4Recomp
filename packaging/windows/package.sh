#!/usr/bin/env bash
# Builds dist/CGPS4Recomp-v<version>-Windows-x64.zip (RecompLauncher's naming: the system and the
# processor in the name), a ready-to-play folder with the launcher (Concrete Genie.exe), the runtime and the MSYS2 CLANG64 DLLs it loads (bin\), the preparation
# scripts with run.py, and a private Python (python\) so players need no Python installed.
# Run from an MSYS2 CLANG64 shell after `bash build.sh` and `sh launcher_ps4/build.sh`.
# The private Python is copied from a Windows Python 3 (python.org / Python install manager);
# WINPYTHON=path\to\python.exe picks one.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
source ./msys2-env.sh
[[ -f out/cgps4-runtime.exe && -f out/cgps4-gpu-check.exe && -f "Concrete Genie.exe" ]] ||
    { echo 'Build first: bash build.sh and sh launcher_ps4/build.sh' >&2; exit 1; }
version=$(sed -n 's/^static const wchar_t kVersion\[\] = L"\(.*\)";/\1/p' launcher_ps4/launcher.cpp)
[[ -n $version ]] || { echo 'No kVersion in launcher_ps4/launcher.cpp' >&2; exit 1; }
name=CGPS4Recomp

# A Windows Python (not MSYS2's): its interpreter, DLLs and standard library ship in python\.
python=${WINPYTHON:-}
if [[ -z $python ]]; then
    python=$(which -a python.exe 2>/dev/null | grep -v -i -e WindowsApps -e '^/clang64' -e '^/usr' -e msys64 | head -1 || true)
fi
[[ -n $python && -x $python ]] || { echo 'Need a Windows Python 3 or WINPYTHON=path\to\python.exe' >&2; exit 1; }
export USERPROFILE=${USERPROFILE:-$(cygpath -w "/c/Users/$(id -un)")}
home=$(cygpath -u "$("$python" -c 'import sys; print(sys.base_prefix)' | tr -d '\r')")
tag=$("$python" -c 'import sys; print(f"{sys.version_info[0]}{sys.version_info[1]}")' | tr -d '\r')
[[ -f $home/python$tag.dll ]] || { echo "No python$tag.dll in $home (a python.org-style Python is needed)" >&2; exit 1; }

stage=out/stage
dest=$stage/$name
rm -rf -- "$stage"
mkdir -p "$dest/bin" "$dest/python"

# The launcher and the executables without debug information (out/ keeps the symbols).
cp "Concrete Genie.exe" "$dest/"
for exe in cgps4-runtime.exe cgps4-gpu-check.exe; do
    llvm-strip --strip-debug -o "$dest/bin/$exe" "out/$exe"
done
# Every DLL they load from the CLANG64 tree (SDL3, FFmpeg, libc++, ...).
ldd "$dest/bin/cgps4-runtime.exe" "$dest/bin/cgps4-gpu-check.exe" "$dest/Concrete Genie.exe" |
    awk '/\/clang64\/bin\// {print $3}' | sort -u | while read -r dll; do
        cp -u "$dll" "$dest/bin/"
    done
# The launcher itself must start without the CLANG64 tree on PATH: nothing of it beside the exe.
if ldd "$dest/Concrete Genie.exe" | grep -q '/clang64/bin/'; then
    echo 'Concrete Genie.exe loads CLANG64 DLLs; link it statically (launcher_ps4/build.sh)' >&2; exit 1
fi
# NVIDIA DLSS: the bridge (gpu/dlss_bridge, ours, MIT; it holds NVIDIA's NGX SDK code) and
# NVIDIA's license. NVIDIA's DLSS library (nvngx_dlss.dll) never ships: on an RTX card the launcher
# downloads it from NVIDIA's repository after the player accepts that license.
for f in gow3_dlss.dll NVIDIA-DLSS-LICENSE.txt; do
    [[ -f out/$f ]] || { echo "out/$f is missing (packaging/windows/build_dlss.sh)" >&2; exit 1; }
    cp "out/$f" "$dest/bin/"
done
# Recomp Achievements (linked into cgps4-runtime.exe) and the two libraries it includes.
ach=third_party/RecompAchievements
cp "$ach/LICENSE" "$dest/bin/RecompAchievements-LICENSE.txt"
cp "$ach/sdk/third_party/rcheevos/LICENSE" "$dest/bin/rcheevos-LICENSE.txt"
cp "$ach/sdk/third_party/cjson/LICENSE" "$dest/bin/cJSON-LICENSE.txt"

# The private Python: the interpreter, its extension modules (no Tk, SQLite or SSL: the scripts
# use none) and the standard library compiled into python<tag>.zip. python<tag>._pth makes it
# ignore any installed Python, PYTHONPATH and user site-packages.
for f in python.exe pythonw.exe python3.dll "python$tag.dll" vcruntime140.dll vcruntime140_1.dll LICENSE.txt; do
    [[ -f $home/$f ]] && cp "$home/$f" "$dest/python/"
done
for f in "$home"/DLLs/*.pyd "$home"/DLLs/*.dll; do
    case ${f##*/} in
        _tkinter.pyd|tcl*.dll|tk*.dll|libtommath.dll|_sqlite3.pyd|sqlite3.dll|_ssl.pyd|libssl-*.dll) ;;
        *) cp "$f" "$dest/python/" ;;
    esac
done
"$python" - "$(cygpath -w "$home/Lib")" "$(cygpath -w "$dest/python/python$tag.zip")" <<'EOF'
import os, py_compile, sys, tempfile, zipfile
lib, out = sys.argv[1], sys.argv[2]
skip = {'test', 'tests', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip', 'site-packages',
        'lib2to3', 'venv', '__pycache__', 'sqlite3', '__phello__', 'pydoc_data'}
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z, tempfile.TemporaryDirectory() as tmp:
    for root, dirs, files in os.walk(lib):
        dirs[:] = [d for d in dirs if d not in skip]
        for f in files:
            if not f.endswith('.py'):
                continue
            src = os.path.join(root, f)
            rel = os.path.relpath(src, lib)
            pyc = os.path.join(tmp, 'm.pyc')
            try:
                py_compile.compile(src, pyc, dfile=rel, doraise=True, optimize=0)
            except py_compile.PyCompileError:
                continue
            z.write(pyc, rel[:-3].replace(os.sep, '/') + '.pyc')
EOF
# ..\scripts: the scripts import each other (a ._pth leaves the script's own folder off sys.path).
printf 'python%s.zip\r\n.\r\n..\\scripts\r\n' "$tag" > "$dest/python/python$tag._pth"

cp -r scripts patches "$dest/"
# recomplauncher.json: RecompLauncher reads it beside the program (its setup and start, see the file).
cp run.py recomplauncher.json LICENSE README.md packaging/windows/README-Windows.txt "$dest/"
find "$dest" -name __pycache__ -prune -exec rm -r {} +
# No game files and nothing a player made (saves, shader caches, settings, logs) may ship.
forbidden=$(find "$dest" \( -iname eboot.bin -o -iname sce_module -o -iname sce_sys -o -iname savedata \
    -o -iname user -o -iname cache -o -iname '*.log' -o -iname '*.ini' -o -iname 'nvngx*.dll' \
    -o -iname '*.spv' -o -iname '*.pkg' -o -iname '*.sprx' -o -iname '*.prx' -o -iname 'CUSA*' \) -print)
if [[ -n $forbidden ]]; then
    echo "Package holds files that must not ship:" >&2
    echo "$forbidden" >&2
    exit 1
fi
# The bundled Python must run on its own: no PATH, no installed Python.
(cd "$dest" && env -i SYSTEMROOT='C:\Windows' ./python/python.exe -c \
    'import sys, ctypes, hashlib, zlib, hmac, json, xml.etree.ElementTree, shutil, struct, argparse; assert "python" in sys.prefix.lower(); print("bundled Python", sys.version.split()[0])')

mkdir -p dist
zip=dist/$name-v$version-Windows-x64.zip
rm -f "$zip"
(cd "$stage" && powershell -NoProfile -Command "Compress-Archive -Path $name -DestinationPath ../../$zip")
du -sh "$dest" "$zip"
