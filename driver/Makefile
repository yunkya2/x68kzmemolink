#
# Copyright (c) 2023 Yuichi Nakamura (@yunkya2)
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
OBJCOPY = $(CROSS)objcopy

GIT_REPO_VERSION=$(shell git describe --tags --always)

RMTINC = ../external/x68kserremote/include
RMTSRC = ../external/x68kserremote/driver

vpath %.h $(RMTINC):$(RMTSRC)
vpath %.c $(RMTSRC)

CFLAGS = -g -m68000
CFLAGS += -I. -I../include -Iinclude
CFLAGS += -I $(RMTINC)
CFLAGS += -I $(RMTSRC)
CFLAGS +=  -Os -DGIT_REPO_VERSION=\"$(GIT_REPO_VERSION)\"
CFLAGS += -finput-charset=utf-8 -fexec-charset=cp932
ASFLAGS = -m68000 -I. -I../include

# Generate header dependency files (*.d) as a side effect of compiling
DEPFLAGS = -MMD -MP
CFLAGS += $(DEPFLAGS)
ASFLAGS += $(DEPFLAGS)

ifneq ($(DEBUG),)
CFLAGS += -DDEBUG
endif

all: scsiremote.inc bootloader.inc

scsiremote.inc: scsiremote.bin
	./bindump.py $< scsiremote > $@

scsiremote.bin: scsiremote.sys
	./fixupsys.py $< $@

bootloader.bin: bootloader.o
	$(OBJCOPY) -O binary $< $@

bootloader.inc: bootloader.bin
	./bindump.py $< bootloader > $@

OBJS = head.o remotedrv.o scsiremote.o transport.o transport_zusb.o

scsiremote.sys: $(OBJS) Makefile
	$(LD) $(LDFLAGS) -specs=nano.specs -o $@ $(OBJS) -nostartfiles -s

transport.o: ../transport/transport.c
	$(CC) $(CFLAGS) -c -o $@ $<

transport_zusb.o: ../transport/zusbcomm.c
	$(CC) $(CFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

%.o: %.S
	$(AS) $(ASFLAGS) -c -o $@ $<

clean:
	-rm -f $(OBJS) $(OBJS:.o=.d) scsiremote.sys \
		scsiremote.sys.elf scsiremote.bin scsiremote.inc \
		bootloader.o bootloader.d bootloader.bin bootloader.inc

-include $(OBJS:.o=.d) bootloader.d

.PHONY: all clean
