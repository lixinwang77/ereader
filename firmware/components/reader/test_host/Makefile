# Host unit tests for components/reader (no ESP-IDF needed):
#   make -C firmware/components/reader/test_host
# Builds with AddressSanitizer + UBSan; `make SAN=` builds without them.

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Werror
COMPONENTS := ../..
INCLUDES := -Istubs -I../include -I.. \
            -I$(COMPONENTS)/storage/include \
            -I$(COMPONENTS)/font/include \
            -I$(COMPONENTS)/gfx/include \
            -I$(COMPONENTS)/epd_driver/include
SRCS := test_reader.c ../reader.c ../reader_layout.c ../reader_toc.c

all: run

test_reader: $(SRCS) $(wildcard ../*.h ../include/*.h stubs/*.h stubs/freertos/*.h)
	$(CC) $(CFLAGS) $(SAN) $(INCLUDES) -o $@ $(SRCS)

run: test_reader
	./test_reader

clean:
	rm -f test_reader

.PHONY: all run clean
