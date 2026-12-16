# SPDX-License-Identifier: ESA-PL-2.5
# Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>

PREFIX ?= /usr/local
DESTDIR ?=

.PHONY: all docs install uninstall clean

all:
	$(MAKE) -C src

docs:
	$(MAKE) -C docs/usermanual

install: all
	$(MAKE) -C src install PREFIX="$(PREFIX)" DESTDIR="$(DESTDIR)"

uninstall:
	$(MAKE) -C src uninstall PREFIX="$(PREFIX)" DESTDIR="$(DESTDIR)"

clean:
	$(MAKE) -C src clean
	$(MAKE) -C docs/usermanual clean
