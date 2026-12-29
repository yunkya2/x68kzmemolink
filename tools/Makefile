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

CROSS = m68k-xelf-
CC = $(CROSS)gcc

AS = $(CROSS)gcc
LD = $(CROSS)gcc

GIT_REPO_VERSION = $(shell git describe --tags --always)

CFLAGS = -g -m68000 -Os -Wall
CFLAGS += -I. -I../include -I../driver -I../driver/include
CFLAGS += -DGIT_REPO_VERSION=\"$(GIT_REPO_VERSION)\"
CFLAGS += -finput-charset=utf-8 -fexec-charset=cp932
CFLAGS += $(CFLAGS_XTEST)
LDFLAGS += -specs=nano.specs

TARGETS = zremote.x
BOOTTARGETS = settingui.bin settingui.inc

# zremote.x binds the launcher, the command line tool and the setting UI.
# The launcher runs the command line tool if it has arguments, or the setting UI.
all: $(TARGETS) $(BOOTTARGETS) zinetd

zinetd:
	$(MAKE) -C zinetd

zremote.x: zremote0.x zremotecli.x settingui.x bind.py
	python3 bind.py $@ zremote0.x zremotecli.x settingui.x

zremote0.x: zremote0.o Makefile
	$(LD) $(LDFLAGS) -o $@ $(filter %.o,$^) -s -nostartfiles

zremotecli.x: zremotecli.o zremotecomm.o transport.o transport_zusb.o Makefile
	$(LD) $(LDFLAGS) -o $@ $(filter %.o,$^) -s

settingui.x: settingui.o settinguisub.o zremotecomm.o transport.o transport_zusb.o Makefile
	$(LD) $(LDFLAGS) -o $@ $(filter %.o,$^) -s

# The setting UI that does not depend on Human68k (for the boot loader)
settingui.bin: settingui_boot.o settinguisub.o zremotecomm_boot.o transport_boot.o Makefile
	$(LD) $(LDFLAGS) -o $@ $(filter %.o,$^) -Ttext=0x6800 -s -specs=x68knodos.specs

settingui.inc: settingui.bin ../driver/bindump.py
	python3 ../driver/bindump.py $< $(basename $@) > $@

# Test the screen layout of the setting UI without the service
uitest:
	$(MAKE) CFLAGS_XTEST=-DXTEST clean settingui.x

settingui_boot.o: settingui.c
	$(CC) $(CFLAGS) -c -o $@ $< -DBOOTSETTING

zremotecomm_boot.o: zremotecomm.c
	$(CC) $(CFLAGS) -c -o $@ $< -DBOOTSETTING

transport_boot.o: ../transport/transport.c
	$(CC) $(CFLAGS) -c -o $@ $< -DBOOTSETTING

transport.o: ../transport/transport.c
	$(CC) $(CFLAGS) -c -o $@ $<

transport_zusb.o: ../transport/zusbcomm.c
	$(CC) $(CFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

%.o: %.S
	$(AS) $(CFLAGS) -c -o $@ $<

settingui.o settingui_boot.o settinguisub.o: ../include/config.h ../include/vd_command.h settinguipat.h settinguisub.h zremotecomm.h
zremotecli.o zremotecomm.o zremotecomm_boot.o: ../include/config.h ../include/vd_command.h ../include/vd_service.h zremotecomm.h

clean:
	$(MAKE) -C zinetd clean
	-rm -f $(TARGETS) $(BOOTTARGETS) *.x *.x.elf *.o *.bin

.PHONY: all clean zinetd uitest
