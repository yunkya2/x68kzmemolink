#!/bin/sh
#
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
cd "$(dirname "$0")/.."
output=$(mktemp /tmp/memolink-net-test.XXXXXX)
stubs=$(mktemp -d /tmp/memolink-net-sdk.XXXXXX)
trap 'rm -f "$output"; rm -rf "$stubs"' EXIT
mkdir -p "$stubs/pico" "$stubs/lwip" "$stubs/x68k"
for header in FreeRTOS.h queue.h semphr.h task.h pico/cyw43_arch.h lwip/sockets.h lwip/netif.h lwip/dns.h; do
    printf '#include "net_sdk_stubs.h"\n' > "$stubs/$header"
done
for board in 0 1; do
    tls_flags=-DMEMOLINK_NO_TLS
    tls_source=
    if [ "$board" = 1 ]; then
        tls_flags=
        tls_source=tests/net_tls_stubs.c
    fi
    cc -std=c11 -D_DEFAULT_SOURCE -DPICO_RP2350=$board $tls_flags -Wall -Wextra -Werror \
        -pthread -fsanitize=address,undefined -fno-omit-frame-pointer -g \
        -I"$stubs" -Itests -Isrc -Iinclude \
        src/net_service.c src/net_worker.c $tls_source tests/net_rtos_stubs.c tests/test_net_service.c -o "$output"
    timeout 20 "$output"
done
cat > "$stubs/x68k/iocs.h" <<'EOF'
#ifndef TEST_IOCS_H
#define TEST_IOCS_H
struct iocs_time { int sec; int day; };
struct iocs_time _iocs_ontime(void);
#endif
EOF
cat > "$stubs/x68k/dos.h" <<'EOF'
#ifndef TEST_DOS_H
#define TEST_DOS_H
struct dos_mep { struct dos_mep *prev_mp; void *parent_mp; };
struct dos_psp { char exe_path[256]; };
struct dos_psp *_dos_getpdb(void);
int _dos_print(const char *);
int _dos_super(int);
int _dos_keysns(void);
void *_dos_intvcg(int);
void *_dos_intvcs(int, void *);
int _dos_mfree(void *);
void _dos_keeppr(int, int) __attribute__((noreturn));
#endif
EOF
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -Wno-unused-parameter -Wno-sign-compare \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$stubs" -Iinclude -Itools/zinetd \
    tools/zinetd/inetdns.c tests/test_zinetd_dns.c -o "$output"
"$output"
cc -std=c11 -D_DEFAULT_SOURCE -Dmain=zinetd_main -Wall -Wextra -Werror \
    -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast \
    -ffunction-sections -fdata-sections -I"$stubs" -Iinclude -Itools/zinetd \
    -fsanitize=address,undefined -g -c tools/zinetd/zinetd.c -o "$stubs/zinetd.o"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -Wl,--gc-sections -Iinclude -Itools/zinetd \
    "$stubs/zinetd.o" tests/test_zinetd_unload.c -o "$output"
"$output"

cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -Wno-unused-parameter -Wno-sign-compare \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$stubs" -Iinclude -Itools/zinetd \
    tools/zinetd/inetcmd.c tests/test_zinetd_sockets.c -o "$output"
"$output"
