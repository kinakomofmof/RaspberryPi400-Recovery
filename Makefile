CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic
LDFLAGS ?= -static

all: recovery-panel

VTERM = vendor/libvterm
VTERM_SRC = $(wildcard $(VTERM)/src/*.c)
VTERM_HDR = $(wildcard $(VTERM)/include/*.h $(VTERM)/src/*.h $(VTERM)/src/*.inc $(VTERM)/src/encoding/*.inc)

recovery-panel: panel.c windows.h typeface.h mono-typeface.h terminal.h ime.h tools.h tool-data.h tool-editor.h tool-backup.h tool-ui.h jp-font.S jp-font.bin jp-font-map.h $(VTERM_SRC) $(VTERM_HDR)
	$(CC) $(CFLAGS) -I$(VTERM)/include -o $@ panel.c jp-font.S $(VTERM_SRC) $(LDFLAGS)

verify: recovery-panel
	file recovery-panel
	! readelf -l recovery-panel | grep -q INTERP
	! readelf -d recovery-panel | grep -q NEEDED
	test "$$(wc -c < recovery-panel)" -lt 500000000

test: panel-test.c recovery-panel
	$(CC) $(CFLAGS) -I$(VTERM)/include -o panel-test panel-test.c jp-font.S $(VTERM_SRC) $(LDFLAGS)
	./panel-test

clean:
	rm -f recovery-panel

.PHONY: all verify clean test
