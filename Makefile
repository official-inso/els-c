# ELS C SDK — build static + shared library, examples, tests.
#
#   make            # build lib + examples into build/
#   make test       # build & run the test suite (with AddressSanitizer)
#   make leakcheck  # run the test suite under macOS `leaks`
#   make clean

CC ?= cc
AR ?= ar
CURL_CFLAGS := $(shell curl-config --cflags 2>/dev/null)
CURL_LIBS   := $(shell curl-config --libs 2>/dev/null)
ifeq ($(strip $(CURL_LIBS)),)
CURL_LIBS := -lcurl
endif

CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Iinclude $(CURL_CFLAGS)
LDLIBS  := $(CURL_LIBS) -lpthread

SRC := src/json.c src/queue.c src/transport.c src/worker.c src/els.c
OBJ := $(SRC:src/%.c=build/%.o)

EXAMPLES := basic message_levels high_throughput graceful_shutdown \
            sync_critical health_and_stats user_context custom_config

.PHONY: all lib examples test leakcheck clean

all: lib examples

lib: build/libels.a build/libels.so

build:
	mkdir -p build

build/%.o: src/%.c include/els.h src/els_internal.h | build
	$(CC) $(CFLAGS) -c $< -o $@

build/libels.a: $(OBJ)
	$(AR) rcs $@ $(OBJ)

build/libels.so: $(SRC) include/els.h src/els_internal.h | build
	$(CC) $(CFLAGS) -fPIC -shared $(SRC) -o $@ $(LDLIBS)

examples: $(EXAMPLES:%=build/example_%)

build/example_%: examples/%.c build/libels.a
	$(CC) $(CFLAGS) $< build/libels.a -o $@ $(LDLIBS)

# Tests with AddressSanitizer + UBSan (memory errors; LSan leak detection on
# Linux — macOS reports leaks via the separate `make leakcheck` target).
test: | build
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer \
		tests/test_els.c $(SRC) -o build/test_els $(LDLIBS)
	build/test_els

# macOS leak check (valgrind is unavailable on arm64).
leakcheck: | build
	$(CC) $(CFLAGS) tests/test_els.c $(SRC) -o build/test_els_plain $(LDLIBS)
	MallocStackLogging=1 leaks --atExit -- build/test_els_plain

clean:
	rm -rf build
