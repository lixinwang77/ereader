# Host unit tests for components/storage (no ESP-IDF needed):
#   make -C firmware/components/storage/test_host
# Builds with AddressSanitizer + UBSan; `make SAN=` builds without them.

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Wextra -Werror
SRCS := test_sd_hotplug.c ../sd_hotplug.c

all: run

test_sd_hotplug: $(SRCS) ../sd_hotplug.h
	$(CC) $(CFLAGS) $(SAN) -I.. -o $@ $(SRCS)

run: test_sd_hotplug
	./test_sd_hotplug

clean:
	rm -f test_sd_hotplug

.PHONY: all run clean
