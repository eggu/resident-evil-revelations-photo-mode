#!/bin/sh
# Builds dist/RERev.PhotoMode.asi (x86, MinGW) after the unit tests; prints its SHA-256.
set -eu
cd "$(dirname "$0")"
mkdir -p build/obj build/tests dist

for test in tests/*.cpp; do
    name=$(basename "$test" .cpp)
    c++ -std=c++17 -O1 -Wall -Wextra -o "build/tests/$name" "$test"
    "build/tests/$name" >/dev/null || { echo "test failed: $name"; exit 1; }
done
echo "unit tests passed"

# The recorded shutter (assets/, CC0, see THIRD_PARTY_LICENSES.txt) is compiled in as bytes.
python3 -c "import sys; d=open('assets/shutter-olympus-e1.wav','rb').read(); open('build/shutter_olympus.inc','w').write(','.join(map(str,d))+'\\n')"
# Hangul used by the panel (ImGui ranges: first, last, ..., 0).
python3 - <<'PY'
from pathlib import Path
glyphs = sorted({ord(c) for f in Path('src').iterdir() for c in f.read_text(encoding='utf-8') if ord(c) > 0x7f})
Path('build/ko_glyphs.h').write_text('static const ImWchar kKoGlyphs[] = {0x20, 0x7e, ' + ''.join(f'{g:#x}, {g:#x}, ' for g in glyphs) + '0};\n')
PY

mini=vendor/minhook
imgui=vendor/imgui
objects=
for source in $mini/src/buffer.c $mini/src/hook.c $mini/src/trampoline.c $mini/src/hde/hde32.c; do
    object=build/obj/$(basename "$source" .c).o
    i686-w64-mingw32-gcc -O2 -I$mini/include -c "$source" -o "$object"
    objects="$objects $object"
done
# shellcheck disable=SC2086
i686-w64-mingw32-g++ "$@" -std=c++17 -O2 -Wall -Wextra -mstackrealign -msse2 -mfpmath=sse \
    -shared -static -s -Wl,--no-insert-timestamp -ffile-prefix-map="$PWD"=. \
    -I$imgui -I$imgui/backends -I$mini/include -Ibuild \
    -o dist/RERev.PhotoMode.asi src/main.cpp src/game.cpp src/engine.cpp src/panel.cpp src/panel_ui.cpp src/panel_capture.cpp \
    src/panel_dof.cpp src/tile_capture.cpp src/capture_dx9.cpp src/grade_dx9.cpp src/accum_dx9.cpp \
    $imgui/imgui.cpp $imgui/imgui_draw.cpp $imgui/imgui_tables.cpp $imgui/imgui_widgets.cpp \
    $imgui/backends/imgui_impl_dx9.cpp $imgui/backends/imgui_impl_win32.cpp $objects \
    -ld3d9 -ldinput8 -ldxguid -ldwmapi -limm32 -lgdi32 -lole32 -lshell32 -luuid -lwindowscodecs -ladvapi32 -lpsapi -lwinmm
cp RERev.PhotoMode.ini dist/
shasum -a 256 dist/RERev.PhotoMode.asi
