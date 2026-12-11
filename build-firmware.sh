#!/bin/sh
# Copyright (c) 2026 Yuichi Nakamura (@yunkya2)
#
# The MIT License (MIT)
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.

set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

version=$(git -C "$root" describe --tags 2>/dev/null || echo unknown)

# The X68000 tools generate files in the source tree, so build sequentially.
for board in pico2_w pico_w; do
  case "$board" in
    pico2_w) build_dir="$root/build" ;;
    pico_w)  build_dir="$root/build-pico-w" ;;
  esac
  cmake -S "$root" -B "$build_dir" -G Ninja "$@" "-DPICO_BOARD=$board"
  cmake --build "$build_dir" --parallel
  cp "$build_dir/memolink.uf2" "$build_dir/memolink-$board-$version.uf2"
done

printf '\nPico 2 W: %s/build/memolink-pico2_w-%s.uf2\nPico W:   %s/build-pico-w/memolink-pico_w-%s.uf2\n' "$root" "$version" "$root" "$version"
