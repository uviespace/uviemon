# SPDX-License-Identifier: ESA-PL-2.5
# Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>

CC=gcc
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
MANDIR ?= $(PREFIX)/share/man/man1
DOCDIR ?= $(PREFIX)/share/doc/uviemon
DESTDIR ?=

FTDI_DIR ?= ../libd2xx/ftdi
D2XX ?= 0

LUA ?= auto

ifeq ($(LUA),0)
LUA_ENABLED := 0
else
LUA_PKG := $(firstword $(foreach p,lua5.5 lua-5.5 lua5.4 lua-5.4 lua5.3 lua-5.3,$(shell pkg-config --exists $(p) 2>/dev/null && echo $(p))))
ifeq ($(LUA),1)
ifeq ($(LUA_PKG),)
$(error Lua support requested but no lua5.5, lua-5.5, lua5.4, lua-5.4, lua5.3 or lua-5.3 pkg-config package was found)
endif
LUA_ENABLED := 1
else
ifeq ($(LUA_PKG),)
LUA_ENABLED := 0
else
LUA_ENABLED := 1
endif
endif
endif

SRC=$(wildcard *.c)
VERB_SRC=$(wildcard verbs/*.c)
LUA_SRC=lua_script.c lua_capture.c lua_api.c
LUA_VERB_SRC=verbs/lua.c verbs/import.c
LUA_OBJ=obj/lua_script.o obj/lua_capture.o obj/lua_api.o obj/verbs/lua.o obj/verbs/import.o

CFLAGS=-Wall -std=gnu99 -Wdeclaration-after-statement -Iinclude
LFLAGS=-lreadline -lm
LFLAGS += -lftdi1 -lusb-1.0

ifeq ($(D2XX),1)
CFLAGS += -I$(FTDI_DIR) -DUVIEMON_D2XX
LFLAGS += -L$(FTDI_DIR)/build -lftd2xx
LFLAGS += -Wl,-rpath,$(abspath $(FTDI_DIR)/build)
else
SRC := $(filter-out backend_d2xx.c,$(SRC))
endif

ifeq ($(LUA_ENABLED),1)
CFLAGS += $(shell pkg-config --cflags $(LUA_PKG)) -DUVIEMON_LUA
LFLAGS += $(shell pkg-config --libs $(LUA_PKG))
else
SRC := $(filter-out $(LUA_SRC),$(SRC))
VERB_SRC := $(filter-out $(LUA_VERB_SRC),$(VERB_SRC))
endif

OBJ=$(addprefix obj/, $(SRC:.c=.o))
VERB_OBJ=$(addprefix obj/verbs/, $(notdir $(VERB_SRC:.c=.o)))
DEP=$(OBJ:.o=.d) $(VERB_OBJ:.o=.d)

all: uviemon

uviemon: $(OBJ) $(VERB_OBJ)
	@echo "Link $@"
	$(CC) $(OBJ) $(VERB_OBJ) $(LFLAGS) $(CFLAGS) -o uviemon

obj/%.o: %.c obj/lua.flags | obj
	@echo "CC $<"
	$(CC) $< -c $(CFLAGS) -MMD -MP -o $@

obj/verbs/%.o: verbs/%.c obj/lua.flags | obj/verbs
	@echo "CC $<"
	$(CC) $< -c $(CFLAGS) -MMD -MP -o $@

obj/lua.flags: FORCE | obj
	@printf '%s\n' '$(LUA_ENABLED):$(LUA_PKG)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv $@.tmp $@; fi

obj:
	mkdir obj

obj/verbs:
	mkdir obj/verbs

FORCE:

-include $(DEP)

install: uviemon
	install -D -m 0755 uviemon $(DESTDIR)$(BINDIR)/uviemon
	install -D -m 0644 ../docs/man/uviemon.1 $(DESTDIR)$(MANDIR)/uviemon.1
	install -D -m 0644 ../docs/usermanual/UVIEMON-UVIE-UM-001.pdf $(DESTDIR)$(DOCDIR)/UVIEMON-UVIE-UM-001.pdf

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/uviemon
	rm -f $(DESTDIR)$(MANDIR)/uviemon.1
	rm -f $(DESTDIR)$(DOCDIR)/UVIEMON-UVIE-UM-001.pdf

clean:
	rm -f $(OBJ) $(VERB_OBJ) $(DEP) $(LUA_OBJ) $(LUA_OBJ:.o=.d) uviemon
	rm -rf obj

$(V).SILENT:
