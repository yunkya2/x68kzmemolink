#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
# FatFs is staged by CMake; build the firmware (or run cmake) first.
fatfs=${FATFS_DIR:-build/fatfs}
[ -f "$fatfs/ff.c" ] || { echo "$fatfs/ff.c not found: run cmake first" >&2; exit 1; }
tools_assets=${TOOLS_ASSET_DIR:-$(dirname "$fatfs")}
[ -f "$tools_assets/tools_files.inc" ] || { echo "$tools_assets/tools_files.inc not found: build the firmware first" >&2; exit 1; }
output=$(mktemp /tmp/memolink-test.XXXXXX)
sdk_stubs=$(mktemp -d /tmp/memolink-sdk-stubs.XXXXXX)
trap 'rm -f "$output"; rm -rf "$sdk_stubs"' EXIT
cc -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -Isrc -I"$fatfs" -Idriver -Itools -Iinclude \
    -Iexternal/x68kserremote/include \
    src/volume.c src/debug_log.c src/remote_disk.c src/service.c "$fatfs/ff.c" "$fatfs/ffunicode.c" \
    tests/test_volume.c -o "$output"
"$output"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -Isrc -I"$tools_assets" -Idriver -Iinclude -Iexternal/x68kserremote/include \
    src/tools_drive.c src/remote_service.c src/config_store.c tests/test_tools_drive.c -o "$output"
if [ -f tools/zinetd/Makefile ]; then
    "$output" tools/zinetd/zinetd.x
else
    "$output"
fi
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -Isrc \
    src/zusb_frame.c tests/test_zusb.c -o "$output"
"$output"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -Isrc -Idriver -Iinclude \
    -Iexternal/x68kserremote/include \
    src/config_store.c tests/test_config.c -o "$output"
"$output"

# Only Pico SDK calls are substituted; compile the actual runtime settings layer.
mkdir -p "$sdk_stubs/hardware" "$sdk_stubs/pico"
for header in FreeRTOS.h semphr.h hardware/flash.h hardware/watchdog.h pico/flash.h pico/stdlib.h; do
    printf '#include "config_sdk_stubs.h"\n' > "$sdk_stubs/$header"
done
cc -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -I"$sdk_stubs" -Itests -Isrc -Idriver -Iinclude \
    -Iexternal/x68kserremote/include \
    src/config_file.c src/config_store.c tests/test_config_runtime.c -o "$output"
"$output"

# The actual CLI uses mocked Human68k calls and service 0 transport.
mkdir -p "$sdk_stubs/x68k"
cat > "$sdk_stubs/x68k/iocs.h" <<'EOF'
int _iocs_b_super(int);
int _iocs_b_keyinp(void);
int _iocs_timebcd(int);
int _iocs_bindatebcd(int);
void _iocs_timeset(int);
void _iocs_bindateset(int);
int _iocs_b_print(const char *);
int _iocs_b_putc(int);
EOF
cat > "$sdk_stubs/x68k/dos.h" <<'EOF'
#pragma once
#include <stdint.h>
struct dos_dpbptr { intptr_t driver; unsigned char unit; };
int _dos_getdpb(int, struct dos_dpbptr *);
int _dos_drvctrl(int, int);
void _dos_fflush(void);
EOF
cc -std=c11 -Wall -Wextra -Werror -Wno-int-to-pointer-cast -Wno-type-limits -Wno-sign-compare -Wno-unused-parameter \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -I"$sdk_stubs" -Iinclude -Idriver \
    -Itools tests/test_zremotecli.c -o "$output"
"$output"

# Compile the actual network status reader with a zero-success transport stub.
cc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$sdk_stubs" -Iinclude -Itools/zinetd \
    tools/zinetd/inetiface.c tests/test_zinetd.c -o "$output"
"$output"

# The full erase is simulated; the real SRAM callback runs against ROM stubs.
(
    reset_sdk_stubs=$(mktemp -d /tmp/memolink-reset-sdk.XXXXXX)
    trap 'rm -rf "$reset_sdk_stubs"' EXIT
    mkdir -p "$reset_sdk_stubs/pico" "$reset_sdk_stubs/boot"
    printf '#include "flash_reset_sdk_stubs.h"\n' > "$reset_sdk_stubs/boot/picoboot_constants.h"
    for header in stdlib.h bootrom.h flash.h; do
        printf '#include "flash_reset_sdk_stubs.h"\n' > "$reset_sdk_stubs/pico/$header"
    done
    for rp2350 in 0 1; do
        cc -std=c11 -Wall -Wextra -Werror -DPICO_RP2350=$rp2350 \
            -fsanitize=address,undefined -fno-omit-frame-pointer -g \
            -I"$reset_sdk_stubs" -Itests -Isrc \
            src/flash_reset.c tests/test_flash_reset.c -o "$output"
        "$output"
    done
)

sh tests/run_network.sh

python3 tests/check_lwip_errno.py "$tools_assets/compile_commands.json"
