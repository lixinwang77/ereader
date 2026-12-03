#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define FONT_GLYPH_BYTES_MAX 32
typedef struct {
    uint32_t cp;
    uint8_t bits[FONT_GLYPH_BYTES_MAX];
} font_glyph_t;
extern const uint16_t FONT_GLYPH_PX;
extern const uint16_t FONT_GLYPH_BYTES;
extern const uint32_t FONT_GLYPH_COUNT;
extern const font_glyph_t FONT_GLYPHS[];
#ifdef __cplusplus
}
#endif
