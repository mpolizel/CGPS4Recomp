#!/bin/sh
# Builds the PS4-style launcher with MSYS2's CLANG64 toolchain, statically (no DLLs to ship),
# into the port folder as "Concrete Genie.exe".
set -e
cd "$(dirname "$0")"
export PATH=/c/msys64/clang64/bin:$PATH
windres launcher.rc -O coff -o launcher.res
clang++ -std=c++17 -O2 -municode -mwindows -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 \
    launcher.cpp launcher.res -o "../Concrete Genie.exe" -static \
    -ld2d1 -ldwrite -ldxgi -lwindowscodecs -lole32 -luuid -lshell32 -luser32 -lwinhttp -ldwmapi -lbcrypt
rm -f launcher.res
echo "built ../Concrete Genie.exe"
