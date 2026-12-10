CROSS_COMPILE ?=
CC = $(CROSS_COMPILE)gcc
AR = $(CROSS_COMPILE)ar
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror
OBJECTS = userspace/ttp_batch.o userspace/ttp_bulk_sender.o

.PHONY: all clean test kernel-check
all: libttp_bulk.a

libttp_bulk.a: $(OBJECTS)
	$(AR) rcs $@ $^

userspace/%.o: userspace/%.c userspace/ttp_batch.h userspace/ttp_bulk_sender.h ttp_fifo_uapi.h
	$(CC) $(CFLAGS) -c $< -o $@

test:
	sh tests/run_tests.sh

# Supply the matching, configured BSP kernel build tree for the real device.
kernel-check:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)/kernel" modules

clean:
	rm -f $(OBJECTS) libttp_bulk.a
	rm -rf tests/build
