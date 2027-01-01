/* Rayman (SLUS-00005): shared facts for the widescreen and frame
 * interpolation mods. Addresses come from the retail US executable. */
#ifndef RAYMAN_VIEW_H
#define RAYMAN_VIEW_H

#include <stdint.h>

/* ---- Guest globals ---- */
#define RM_FAST_DISC 8u            /* times the speed of the original drive */
#define RM_VSYNC_COUNT 0x801CF2CCu /* PsyQ VSync count */
#define RM_CURRENT_DISPLAY 0x801CEE7Cu
#define RM_DISPLAYS        0x801E6520u
#define RM_DISPLAY_STRIDE  27836u
#define RM_NUM_WORLD       0x801FA688u
#define RM_NUM_LEVEL       0x801F9A68u
#define RM_OBJ_SCREEN_X    34u /* inside one Obj */
#define RM_OBJ_SCREEN_Y    36u
#define RM_OBJ_ANIMATIONS  4u
#define RM_OBJ_ANIM        84u
#define RM_OBJ_FLAGS       108u /* bit 14: drawn mirrored */
#define RM_DISPLAY2        0x8013A49Cu
#define RM_DISPLAY2_END    0x8013A770u
#define RM_OBJ_TYPE        99u
#define RM_TYPE_WATER      157u /* one of five pieces of rising water */
#define RM_WATER_PERIOD    505
#define RM_XMAP            0x801F84B8u
#define RM_YMAP            0x801F84C0u
#define RM_XMAPMAX         0x801F5150u
#define RM_YMAPMAX         0x801F5168u
#define RM_MAP_WIDTH       0x801F4430u
#define RM_MAP_HEIGHT      0x801F4432u
#define RM_MAP_TILES       0x801F4438u
#define RM_TILE_CLUT       0x801F4A40u
#define RM_TILESET_A       0x801F5440u /* low byte: base page */
#define RM_TILESET_B       0x801F55D8u /* low byte: base row */
#define RM_FOND_WIDTH      0x801F8490u
#define RM_FOND_HEIGHT     0x801F8160u
#define RM_FOND_COUNT      0x801F8458u
#define RM_FOND_TYPE       0x801F7AA0u
#define RM_FOND_IMAGES     0x801D7820u
#define RM_FOND_BANDS      0x801F8008u /* 4 bytes each; type 7: s16 images, u8 divisor */
#define RM_FOND_BAND_COUNT 0x801F5600u /* u8 */
#define RM_FOND_MOSAIC     12u /* background type: cave wall built from polygons */
#define RM_MOSAIC_PERIOD   212 /* its pieces repeat after this many pixels */
#define RM_FOND_COLUMNS    7u /* background type: groups of columns scroll up and down */
#define RM_FOND_FRONT_PERIOD 0x801E63F8u
#define RM_POLY_COUNT      0x801F59D8u
#define RM_TILE1_COUNT     0x801FA690u
#define RM_FLIP_15FPS      0x801CF0DBu

/* ---- Offsets inside one Display ---- */
#define RM_D_DRAWENV 20u
#define RM_D_MAPENV  112u  /* four 64-byte DR_ENV, texture pages 8..11 */
#define RM_D_TILES   2076u /* 360 SPRT_16, 16 bytes */
#define RM_D_SPRT8   7836u /* 312 SPRT_8, 16 bytes */
#define RM_D_TILE1   12828u /* 240 TILE_1, 12 bytes */
#define RM_D_SPRT    15708u /* 50 SPRT, 20 bytes */
#define RM_D_POLY    16708u /* 200 POLY_FT4, 40 bytes */
#define RM_D_POLYEND 24708u
#define RM_D_OT      2032u /* 11 forward-linked entries */
#define RM_D_OT_FRONT 2064u /* front parallax sprites */
#define RM_D_DARK    26332u /* the dark cave's TILEs and polygons, to the end */
#define RM_D_DARK_LEFT  26364u
#define RM_D_DARK_RIGHT 26380u
#define RM_LIGHT_LEFT 0x801CF418u /* left edge of the drawn light; stands still while Rayman dies */
#define RM_POLY_SPILL_0 0x800D772Cu
#define RM_POLY_SPILL_1 0x800E3F2Cu
#define RM_POLY_MAX  2048u

#define RM_SCREEN_W 320
#define RM_SCREEN_H 240
#define RM_LEVEL_FOND_RETURN  0x8012FAE0u
#define RM_LEVEL_DRAW_RETURN 0x8012FB20u /* DO_MAIN_LOOP after DrawOTag */

/* ---- State the widescreen pass hands to the interpolation pass ---- */
#define RV_MAX_BANDS 48
#define RV_FOND_TEX_W 1024
#define RV_FOND_TEX_H 512

typedef struct RvBand {
    int16_t y, h, row;   /* screen top, height, first source row */
    int32_t phase;       /* source x shown at native screen x 0 */
    uint16_t images;     /* bit i: image i belongs to this band */
    uint16_t wrap;       /* rows continue at the top of the artwork */
} RvBand;

typedef struct RvFrameInfo {
    uint32_t display;      /* guest Display this frame was built in */
    int xmap, ymap;
    int left, right;       /* visible world pixels beyond the native edges */
    int nbands;
    RvBand bands[RV_MAX_BANDS];
    int fond_width, fond_height;
    uint32_t mosaic_first, mosaic_end; /* POLY_FT4 range of the cave wall */
    uint32_t fond_serial;  /* changes whenever the background art changes */
    uint32_t sprite_arena, sprite_bytes; /* extra map tiles and copies */
    uint32_t bank_arena, bank_bytes;     /* background quads */
} RvFrameInfo;

int rv_poly_index(uint32_t display, uint32_t physical);
uint32_t rv_poly_address(uint32_t display, uint32_t index);
int rv_poly_is_fixed(uint32_t index); /* HUD or text; during rv_interp_frame */
/* 1024x512 PS1 pixels; image i occupies columns 64*i. */
const uint16_t *rv_fond_pixels(void);
int rv_in_level(void);

/* Rows of a band that one quad can show, starting `done` lines down: a quad
 * stays inside a texture page and inside the artwork. Zero: nothing left. */
static inline int rv_band_span(const RvBand *band, int height, int row, int rest, int *at) {
    if (band->wrap) row = (row % height + height) % height;
    if (row < 0 || row >= height) return 0;
    const int room = 255 - (row & 255);
    int h = room == 0 ? 1 : rest < room ? rest : room;
    if (band->wrap && h > height - row) h = height - row;
    *at = row;
    return h;
}

#define RV_PLUGIN  "rayman.view"
#define RV_PKG     "rayman.enhancement.view"
#define RV_FEATURE "view"

/* Frame interpolation (rayman_interp.c). frame() runs at the game's own
 * DrawOTag, after the extra packets were linked; info is valid for the call. */
/* ---- In-game menu (rayman_menu.c) ---- */
void rv_menu_register(void);
void rv_menu_ready(int ready);
void rv_menu_note(const char *option, const char *value);

void rv_interp_activate(void);
int rv_interp_set_rate(const char *value); /* "display", "off" or a number; while running */
void rv_interp_deactivate(void);
void rv_interp_restore(void);
void rv_interp_object(uint32_t object);     /* the game starts drawing this object */
void rv_interp_frame(const RvFrameInfo *info, uint32_t ot);

#endif
