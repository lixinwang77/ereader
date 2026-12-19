# Host unit tests for components/input (no ESP-IDF needed):
#   make -C firmware/components/input/test_host
# Builds with AddressSanitizer + UBSan; `make SAN=` builds without them.

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Wextra -Werror
INCLUDES := -Istubs -I../include -I..
SRCS := test_input.c ../input_fsm.c

all: run

test_input: $(SRCS) $(wildcard ../*.h ../include/*.h stubs/*.h)
	$(CC) $(CFLAGS) $(SAN) $(INCLUDES) -o $@ $(SRCS)

run: test_input
	./test_input

clean:
	rm -f test_input

.PHONY: all run clean
