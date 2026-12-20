# Host test for the 传书 screen layout (no ESP-IDF needed):
#   make -C firmware/components/ui/test_host
# Runs with test fonts at the native sizes and again without font files.
#
# Screenshots with real glyphs (the QR code is a same-size placeholder):
#   make -C firmware/components/ui/test_host test_transfer
#   cd DIR_WITH_fonts_SUBDIR && /path/to/test_transfer fonts --out /abs/prefix
# where DIR_WITH_fonts_SUBDIR/fonts holds tools/gen_font_bin.py output (24 32 36 40).

CC ?= cc
SAN ?= -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS ?= -std=gnu11 -O1 -g -Wall -Werror
COMPONENTS := ../..
INCLUDES := -Istubs -I.. \
            -I$(COMPONENTS)/font/include \
            -I$(COMPONENTS)/gfx/include \
            -I$(COMPONENTS)/epd_driver/include \
            -I$(COMPONENTS)/transfer/include
DEFS := '-DFONT_EXT_ROOTS="fonts"'
WRAP := -Wl,--wrap=font_draw_text -Wl,--wrap=font_draw_text_right \
        -Wl,--wrap=gfx_draw_dashed_rect
SRCS := test_transfer.c ../ui_transfer.c $(COMPONENTS)/font/font.c \
        $(COMPONENTS)/font/font_data.c $(COMPONENTS)/gfx/gfx.c \
        stubs/qrcode_host.c stubs/epd_host.c
DEPS := $(SRCS) $(wildcard ../*.h stubs/*.h $(COMPONENTS)/font/include/*.h \
        $(COMPONENTS)/gfx/include/*.h $(COMPONENTS)/transfer/include/*.h)

all: run

test_transfer: $(DEPS)
	$(CC) $(CFLAGS) $(SAN) $(DEFS) $(INCLUDES) -o $@ $(SRCS) $(WRAP)

run: test_transfer
	./test_transfer block
	./test_transfer fallback

clean:
	rm -f test_transfer

.PHONY: all run clean
