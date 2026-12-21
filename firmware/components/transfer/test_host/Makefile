# Host unit tests for the captive portal helpers (no ESP-IDF needed):
#   make -C firmware/components/transfer/test_host
# Builds with AddressSanitizer + UBSan; `make SAN=` builds without them.

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Wextra -Werror
INCLUDES := -I..
SRCS := test_captive.c ../captive.c

all: run

test_captive: $(SRCS) ../captive.h
	$(CC) $(CFLAGS) $(SAN) $(INCLUDES) -o $@ $(SRCS)

run: test_captive
	./test_captive

clean:
	rm -f test_captive

.PHONY: all run clean
