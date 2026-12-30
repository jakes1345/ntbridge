CC       ?= gcc
MINGW_CC ?= x86_64-w64-mingw32-gcc
PYTEST   ?= pytest
PREFIX   ?= /usr/local

CFLAGS   := -O2 -Wall -Wextra -Wno-unused-parameter -std=gnu11
LDFLAGS  := -lpthread -lm

SRCS        := $(wildcard src/*.c)
HDRS        := $(wildcard src/*.h)
NTRUN       := build/ntrun
WIN_RUNNER  := build/ntbridge-win-runner.exe
PARSER_TEST := build/test_handoff_parser

TEST_SRCS := tests/hello.c tests/fileio.c tests/threads.c tests/memory.c tests/unimpl.c
TEST_EXES := $(patsubst tests/%.c,build/tests/%.exe,$(TEST_SRCS)) build/tests/win32_raw.exe
DEMO_EXES := build/demos/bench.exe

.PHONY: all tests check install clean

all: $(NTRUN) $(WIN_RUNNER) $(PARSER_TEST)

$(NTRUN): $(SRCS) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

$(WIN_RUNNER): switcher/windows/runner.c switcher/windows/handoff_parser.c switcher/windows/handoff_parser.h
	@mkdir -p build
	$(MINGW_CC) -O2 -Wall -Wextra -Wno-unused-parameter -o $@ switcher/windows/runner.c switcher/windows/handoff_parser.c -lkernel32 -luser32 -ladvapi32 -lshell32

$(PARSER_TEST): switcher/tests/test_handoff_parser.c switcher/windows/handoff_parser.c switcher/windows/handoff_parser.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ switcher/tests/test_handoff_parser.c switcher/windows/handoff_parser.c

tests: $(TEST_EXES) $(DEMO_EXES)

build/tests/win32_raw.exe: tests/win32_raw.c
	@mkdir -p build/tests
	$(MINGW_CC) -O2 -Wall -nostdlib -e mainCRTStartup -o $@ $< -lkernel32 -luser32

build/tests/unimpl.exe: tests/unimpl.c
	@mkdir -p build/tests
	$(MINGW_CC) -O2 -Wall -nostdlib -e mainCRTStartup -o $@ $< -lkernel32

build/tests/%.exe: tests/%.c
	@mkdir -p build/tests
	$(MINGW_CC) -O2 -Wall -o $@ $< -ladvapi32 -luser32 -lkernel32 -lm

build/demos/bench.exe: demos/bench.c
	@mkdir -p build/demos
	$(MINGW_CC) -O2 -Wall -o $@ $< -lkernel32 -lm

check: all tests
	./tests/run_tests.sh
	./$(PARSER_TEST)
	./$(NTRUN) ./$(WIN_RUNNER) --self-test
	$(PYTEST) -v switcher/tests/

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -d $(DESTDIR)$(PREFIX)/libexec
	install -d $(DESTDIR)$(PREFIX)/lib/ntbridge/ntswitch
	install -d $(DESTDIR)$(PREFIX)/share/ntbridge/windows-scripts
	install -d $(DESTDIR)$(PREFIX)/share/polkit-1/actions
	install -m 0755 $(NTRUN) $(DESTDIR)$(PREFIX)/bin/ntrun
	install -m 0644 switcher/linux/ntswitch/*.py $(DESTDIR)$(PREFIX)/lib/ntbridge/ntswitch/
	install -m 0755 os/files/usr/bin/ntswitch $(DESTDIR)$(PREFIX)/bin/ntswitch
	install -m 0755 os/files/usr/bin/ntbridge-oobe $(DESTDIR)$(PREFIX)/bin/ntbridge-oobe
	install -m 0755 os/files/usr/bin/ntbridge-gamepass $(DESTDIR)$(PREFIX)/bin/ntbridge-gamepass
	install -m 0755 os/files/usr/bin/ntbridge-binfmt $(DESTDIR)$(PREFIX)/bin/ntbridge-binfmt
	install -m 0755 os/files/usr/bin/ntbridge-vm-check $(DESTDIR)$(PREFIX)/bin/ntbridge-vm-check
	install -m 0755 os/files/usr/bin/ntbridge-setup $(DESTDIR)$(PREFIX)/bin/ntbridge-setup
	install -m 0755 os/files/usr/libexec/ntbridge-privileged $(DESTDIR)$(PREFIX)/libexec/ntbridge-privileged
	install -m 0644 os/files/usr/share/polkit-1/actions/org.ntbridge.switch.policy $(DESTDIR)$(PREFIX)/share/polkit-1/actions/org.ntbridge.switch.policy
	install -m 0644 $(WIN_RUNNER) $(DESTDIR)$(PREFIX)/share/ntbridge/ntbridge-win-runner.exe
	install -m 0644 switcher/windows/scripts/*.ps1 $(DESTDIR)$(PREFIX)/share/ntbridge/windows-scripts/

clean:
	rm -rf build
