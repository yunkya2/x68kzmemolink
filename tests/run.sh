#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
# FatFs is staged by CMake; build the firmware (or run cmake) first.
fatfs=${FATFS_DIR:-build/fatfs}
[ -f "$fatfs/ff.c" ] || { echo "$fatfs/ff.c not found: run cmake first" >&2; exit 1; }
output=$(mktemp /tmp/memolink-test.XXXXXX)
trap 'rm -f "$output"' EXIT
cc -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -Isrc -I"$fatfs" -Idriver -Iinclude \
    -Iexternal/x68kserremote/include \
    src/volume.c src/debug_log.c src/remote_disk.c src/service.c "$fatfs/ff.c" "$fatfs/ffunicode.c" \
    tests/test_volume.c -o "$output"
"$output"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -Isrc \
    src/zusb_frame.c tests/test_zusb.c -o "$output"
"$output"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -Isrc -Idriver -Iinclude \
    -Iexternal/x68kserremote/include \
    src/config_store.c tests/test_config.c -o "$output"
"$output"
