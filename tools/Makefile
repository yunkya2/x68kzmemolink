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

CFLAGS = -g -m68000 -Os -Wall -Wextra
CFLAGS += -I../include -I../driver -I../driver/include
CFLAGS += -finput-charset=utf-8 -fexec-charset=cp932

TARGETS = zremotecli.x

all: $(TARGETS)

zremotecli.x: zremotecli.c ../driver/zusbcomm.c ../driver/zusbcomm.h ../include/vd_command.h ../include/vd_service.h
	$(CC) $(CFLAGS) -o $@ zremotecli.c ../driver/zusbcomm.c

clean:
	-rm -f $(TARGETS) $(TARGETS:.x=.x.elf)

.PHONY: all clean
