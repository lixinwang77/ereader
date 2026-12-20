# Host tests for the 传书 screen and the reading menu screens (no ESP-IDF needed):
#   make -C firmware/components/ui/test_host
# Each runs with test fonts at the native sizes and again without font files.
#
# Screenshots with real glyphs (the QR code is a same-size placeholder):
#   make -C firmware/components/ui/test_host test_transfer test_menu
#   cd DIR_WITH_fonts_SUBDIR && /path/to/test_transfer fonts --out /abs/prefix
#   cd DIR_WITH_fonts_SUBDIR && /path/to/test_menu fonts --out /abs/prefix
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

MENU_SRCS := test_menu.c ../ui_menu.c $(COMPONENTS)/font/font.c \
             $(COMPONENTS)/font/font_data.c $(COMPONENTS)/gfx/gfx.c \
             stubs/qrcode_host.c stubs/epd_host.c
MENU_DEPS := $(MENU_SRCS) $(wildcard ../*.h stubs/*.h $(COMPONENTS)/font/include/*.h \
             $(COMPONENTS)/gfx/include/*.h)
MENU_WRAP := -Wl,--wrap=font_draw_text -Wl,--wrap=font_draw_text_right

BM_SRCS := test_bookmarks.c ../ui_bookmarks.c
FONT_RESET_SRCS := test_font_reset.c $(COMPONENTS)/font/font.c $(COMPONENTS)/font/font_data.c \
                   $(COMPONENTS)/gfx/gfx.c stubs/qrcode_host.c stubs/epd_host.c

all: run

test_bookmarks: $(BM_SRCS) ../ui_bookmarks.h
	$(CC) $(CFLAGS) $(SAN) -I.. -o $@ $(BM_SRCS)

test_font_reset: $(FONT_RESET_SRCS) $(COMPONENTS)/font/include/font.h
	$(CC) $(CFLAGS) $(SAN) $(DEFS) $(INCLUDES) -o $@ $(FONT_RESET_SRCS)

test_transfer: $(DEPS)
	$(CC) $(CFLAGS) $(SAN) $(DEFS) $(INCLUDES) -o $@ $(SRCS) $(WRAP)

test_menu: $(MENU_DEPS)
	$(CC) $(CFLAGS) $(SAN) $(DEFS) $(INCLUDES) -o $@ $(MENU_SRCS) $(MENU_WRAP)

run: test_transfer test_menu test_bookmarks test_font_reset
	./test_bookmarks
	./test_font_reset
	./test_transfer block
	./test_transfer fallback
	./test_menu block
	./test_menu fallback

clean:
	rm -f test_transfer test_menu test_bookmarks test_font_reset

.PHONY: all run clean
