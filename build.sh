#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
panel="${PANEL_FOUNDRY_DIR:-../panel-foundry}"
game="${1:-${WRSR_GAME_DIR:-$HOME/.local/share/Steam/steamapps/common/SovietRepublic}}"
mkdir -p build
python3 "$panel/tools/extract_gui.py" --game "$game" --header build/gui_profile.h --report build/gui_profile.json
PYTHONPATH="$panel/tools" python3 extract_search.py "$game" build/search_profile.h
llvm-dlltool -m i386:x86-64 -d kernel32.def -l build/kernel32.lib
llvm-dlltool -m i386:x86-64 -d user32.def -l build/user32.lib
clang++ --target=x86_64-pc-windows-msvc -std=c++17 -Ibuild -I"$panel" -O2 -Wall -Wextra -Werror \
    -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector \
    -c search.cpp -o build/search.obj
lld-link /dll /noentry /nodefaultlib /machine:x64 /out:build/republic_search.dll \
    build/search.obj build/kernel32.lib build/user32.lib
