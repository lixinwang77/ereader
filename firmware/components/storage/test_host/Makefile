# Host unit tests for components/storage (no ESP-IDF needed):
#   make -C firmware/components/storage/test_host
# Builds with AddressSanitizer + UBSan; `make SAN=` builds without them.

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Wextra -Werror
SRCS := test_sd_hotplug.c ../sd_hotplug.c
FONT_SRCS := test_font_file.c ../font_file.c

all: run

test_sd_hotplug: $(SRCS) ../sd_hotplug.h
	$(CC) $(CFLAGS) $(SAN) -I.. -o $@ $(SRCS)

test_font_file: $(FONT_SRCS) ../font_file.h
	$(CC) $(CFLAGS) $(SAN) -I.. -o $@ $(FONT_SRCS)

run: test_sd_hotplug test_font_file
	./test_sd_hotplug
	./test_font_file

clean:
	rm -f test_sd_hotplug test_font_file

.PHONY: all run clean
