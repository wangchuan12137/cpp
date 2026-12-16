CC = gcc
AR = ar
CPPFLAGS += -Iconfig -Ivendor/libmodbus/src -Isrc -include config/config.h
CFLAGS += -std=gnu99 -O2 -g -Wall -Wextra
ifeq ($(TARGET),windows)
CPPFLAGS += -D_WIN32_WINNT=0x0601 -DWINVER=0x0601 -D__USE_MINGW_ANSI_STDIO=1
# GCC 14 promotes the pristine upstream Winsock pointer warnings to errors.
# GCC 8.1 also understands this option. Demo sources have no such warnings.
CFLAGS += -Wno-error=incompatible-pointer-types
LDLIBS += -lws2_32
LDFLAGS += -static -static-libgcc -Wl,--major-os-version,6,--minor-os-version,1,--major-subsystem-version,6,--minor-subsystem-version,1
EXE = .exe
else
CPPFLAGS += -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L
LDLIBS += -pthread
EXE =
endif

LIB_OBJECTS = build/modbus.o build/modbus-data.o build/modbus-tcp.o build/modbus-rtu.o
COMMON_OBJECTS = build/net.o build/protocol.o
PROGRAMS = bin/demo-server$(EXE) bin/demo-client$(EXE) bin/unit-test-server$(EXE) bin/unit-test-client$(EXE)
.PHONY: all clean check pristine
all: $(PROGRAMS)

build bin:
	mkdir -p $@

build/%.o: vendor/libmodbus/src/%.c config/config.h config/modbus-version.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/%.o: src/%.c src/net.h src/protocol.h src/settings.h src/modbus_codec.h src/fifo_reports.h src/capture.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/libmodbus.a: $(LIB_OBJECTS)
	$(AR) rcs $@ $^

bin/demo-server$(EXE): build/server.o build/modbus_codec.o $(COMMON_OBJECTS) build/libmodbus.a | bin
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

bin/demo-client$(EXE): build/client.o build/fifo_reports.o build/capture.o $(COMMON_OBJECTS) build/libmodbus.a | bin
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

bin/unit-test-server$(EXE): upstream-demo/unit-test-server.c build/libmodbus.a config/unit-test.h config/unit-port.h | bin
	$(CC) $(CPPFLAGS) $(CFLAGS) -include config/unit-port.h $< build/libmodbus.a $(LDFLAGS) $(LDLIBS) -o $@

bin/unit-test-client$(EXE): upstream-demo/unit-test-client.c build/libmodbus.a config/unit-test.h | bin
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libmodbus.a $(LDFLAGS) $(LDLIBS) -o $@

check: all
	python3 tests/integration.py
ifneq ($(TARGET),windows)
	python3 tests/recording.py
endif

pristine: bin/unit-test-client-pristine$(EXE) bin/unit-test-server$(EXE)

bin/unit-test-client-pristine$(EXE): vendor/libmodbus/tests/unit-test-client.c build/libmodbus.a config/unit-test.h | bin
	$(CC) $(CPPFLAGS) $(CFLAGS) $< build/libmodbus.a $(LDFLAGS) $(LDLIBS) -o $@

clean:
	rm -rf build bin
