#!/bin/sh
# Hardware-free checks: core logic, renderer and board helpers for both boards, and release
# packaging.
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags="-std=c++17 -Wall -Wextra -Werror -Iinclude"
check() {
    name=$1
    shift
    c++ $flags "$@" -o "$out/$name"
    "$out/$name"
}
check_board() {
    echo "Checking $1"
    shift
    check core "$@" src/model.cpp src/protocol.cpp src/demo.cpp tests/core_test.cpp
    check render "$@" src/model.cpp src/protocol.cpp src/render.cpp tests/render_check.cpp
    check layout "$@" src/model.cpp src/render.cpp tests/layout_check.cpp
    check frames "$@" -Imain src/model.cpp src/protocol.cpp src/demo.cpp src/render.cpp \
        tests/frame_check.cpp
    check hardware "$@" -Imain tests/hardware_check.cpp
}
check_board esp32-2432s028r
check_board es3c40p -DPIPKIN_BOARD_ES3C40P=1 -DPIPKIN_DISPLAY_480X320=1
python3 -B -m unittest discover -s tests -p '*_test.py'
