# Host unit tests for components/storage (no ESP-IDF needed):
#   make -C firmware/components/storage/test_host
# Builds with AddressSanitizer + UBSan; `make SAN=` builds without them.

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Wextra -Werror
SRCS := test_sd_hotplug.c ../sd_hotplug.c
FONT_SRCS := test_font_file.c ../font_file.c
# storage.c itself on plain folders (tmp_storage_test/, recreated on every run)
STORAGE_SRCS := test_storage.c ../storage.c ../font_file.c
STORAGE_DEFS := -DWEB_BASE='"tmp_storage_test/www"' -DLFS_BOOKS_BASE='"tmp_storage_test/storage"' \
                -DSD_BASE='"tmp_storage_test/sdcard"'

all: run

test_sd_hotplug: $(SRCS) ../sd_hotplug.h
	$(CC) $(CFLAGS) $(SAN) -I.. -o $@ $(SRCS)

test_font_file: $(FONT_SRCS) ../font_file.h
	$(CC) $(CFLAGS) $(SAN) -I.. -o $@ $(FONT_SRCS)

test_storage: $(STORAGE_SRCS) ../include/storage.h $(wildcard stubs/*.h)
	$(CC) $(CFLAGS) -Wno-unused-parameter $(SAN) $(STORAGE_DEFS) -Istubs -I.. -I../include -o $@ $(STORAGE_SRCS)

run: test_sd_hotplug test_font_file test_storage
	./test_sd_hotplug
	./test_font_file
	rm -rf tmp_storage_test
	mkdir -p tmp_storage_test/www tmp_storage_test/storage
	./test_storage

clean:
	rm -f test_sd_hotplug test_font_file test_storage
	rm -rf tmp_storage_test

.PHONY: all run clean
