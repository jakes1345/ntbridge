CC       ?= gcc
MINGW_CC ?= x86_64-w64-mingw32-gcc
PREFIX   ?= /usr/local

CFLAGS   := -O2 -Wall -Wextra -Wno-unused-parameter -std=gnu11
LDFLAGS  := -lpthread -lm

SRCS     := $(wildcard src/*.c)
HDRS     := $(wildcard src/*.h)
NTRUN    := build/ntrun

TEST_SRCS := tests/hello.c tests/fileio.c tests/threads.c tests/memory.c tests/unimpl.c
TEST_EXES := $(patsubst tests/%.c,build/tests/%.exe,$(TEST_SRCS)) build/tests/win32_raw.exe
DEMO_EXES := build/demos/bench.exe

.PHONY: all tests check install clean

all: $(NTRUN)

$(NTRUN): $(SRCS) $(HDRS)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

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

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(NTRUN) $(DESTDIR)$(PREFIX)/bin/ntrun

clean:
	rm -rf build
