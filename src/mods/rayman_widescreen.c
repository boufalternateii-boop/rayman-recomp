/* Rayman (SLUS-00005) widescreen.
 *
 * The game draws a 320 px view: 16 px map tiles, object sprites as POLY_FT4,
 * and parallax backgrounds uploaded from RAM straight into the framebuffer.
 * Just before the game submits its finished ordering table this module links
 * extra packets into it:
 *   - map tiles around the 320x240 window, from the level's own tile map;
 *   - the background, redrawn from the same source images over the full view;
 *   - copies of repeating background sprites and weather in the margins;
 * and moves HUD sprites to the real screen edges. Camera, physics, collision
 * and object activation are untouched (objects already wake 124 px beyond the
 * right edge and 284 px beyond the left one). */
#include "rayman_view.h"
#include "cdrom.h"

#include "cpu_state.h"
#include "gpu.h"
#include "mod_plugins.h"
#include "ws_view_anchor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLUGIN  RV_PLUGIN
#define PKG     RV_PKG
#define FEATURE RV_FEATURE

#define SPRITE_SLICE (64u * 1024u)
#define BANK_SLICE   (64u * 1024u)
#define BANK_FIRST   0x5201u
#define BANK_IDS     32u

typedef struct CPUState Cpu;

static int s_active;        /* base services running */
static int s_wide;          /* widescreen feature selected */
static int s_level;         /* the level loop owns the screen */
static int s_leaving;       /* it no longer does, but its last picture is still shown */
static uint32_t s_left_at;
static uint32_t s_sprite_arena, s_bank_arena;

/* ---- Background art ---- */
static uint16_t *s_fond;    /* RV_FOND_TEX_W x RV_FOND_TEX_H */
static uint32_t s_fond_serial, s_fond_key, s_fond_probe;
static uint16_t s_fond_bank;
static int s_fond_dirty = 1, s_fond_ok, s_fond_images;

typedef struct Upload { int16_t x, y, w, h; uint32_t source; } Upload;
static Upload s_uploads[256];
static int s_upload_count, s_uploading;
static uint32_t s_fond_poly;   /* first POLY_FT4 the background itself used */

/* ---- Sprite roles, by POLY_FT4 index ---- */
enum { ROLE_WORLD, ROLE_HUD, ROLE_CENTER, ROLE_CLING };
typedef struct RoleMark { uint32_t first; int role; } RoleMark;
static RoleMark s_roles[32];
static int s_role_count;

/* ---- Weather, by TILE_1 / SPRT_8 packet order ---- */
typedef struct PolyRange { uint32_t first, end; } PolyRange;
static PolyRange s_water[16]; /* polygons of the rising water, per piece */
static int s_water_count, s_water_open;

static int s_weather;       /* flakes are being generated */
static uint32_t s_tile1_first[2], s_tile1_end[2];

static int32_t rd16(uint32_t a) { return (int16_t)psx_mod_read_half(a); }
static uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }

const uint16_t *rv_fond_pixels(void) { return s_fond; }
int rv_in_level(void) { return s_level; }

uint32_t rv_poly_address(uint32_t display, uint32_t index) {
    if (index < 200u) return display + RM_D_POLY + index * 40u;
    return (display == RM_DISPLAYS ? RM_POLY_SPILL_0 : RM_POLY_SPILL_1) + index * 40u;
}

int rv_poly_index(uint32_t display, uint32_t physical) {
    const uint32_t d = phys(display);
    if (physical >= d + RM_D_POLY && physical < d + RM_D_POLYEND)
        return (int)((physical - d - RM_D_POLY) / 40u);
    const uint32_t s = phys(display == RM_DISPLAYS ? RM_POLY_SPILL_0 : RM_POLY_SPILL_1);
    if (physical >= s + 200u * 40u && physical < s + RM_POLY_MAX * 40u)
        return (int)((physical - s) / 40u);
    return -1;
}

int rv_poly_is_fixed(uint32_t index) {
    int role = ROLE_WORLD;
    for (int m = 0; m < s_role_count && s_roles[m].first <= index; ++m) role = s_roles[m].role;
    return role == ROLE_HUD || role == ROLE_CENTER;
}

/* ---- Linked-list helpers ---- */

/* Insert the chain [first..last] directly after an existing node. */
static void link_after(uint32_t node, uint32_t first, uint32_t last, uint32_t last_words) {
    const uint32_t tag = psx_mod_read_word(node);
    const uint32_t end = (last_words << 24) | (tag & 0xFFFFFFu);
    (void)psx_mod_write_gpu_draw_memory(last, &end, 4u);
    psx_mod_write_word(node, (tag & 0xFF000000u) | (first & 0xFFFFFFu));
}

typedef struct Arena { uint32_t base, used, size; } Arena;

static uint32_t arena_put(Arena *a, const uint32_t *words, uint32_t count) {
    const uint32_t bytes = count * 4u, at = a->base + a->used;
    if (a->used + bytes > a->size) return 0;
    if (!psx_mod_write_gpu_draw_memory(at, words, bytes)) return 0;
    a->used += bytes;
    return at;
}

typedef struct Chain { uint32_t first, last, last_words; } Chain;

/* words[0] is the packet tag; it is rewritten when the next one is added. */
static int chain_add(Chain *c, Arena *a, uint32_t *words, uint32_t count) {
    words[0] = ((count - 1u) << 24) | 0xFFFFFFu;
    const uint32_t at = arena_put(a, words, count);
    if (!at) { psx_mod_counter_add("rayman_ws_arena_full", 1); return 0; }
    if (c->last) {
        const uint32_t tag = (c->last_words << 24) | (at & 0xFFFFFFu);
        (void)psx_mod_write_gpu_draw_memory(c->last, &tag, 4u);
    } else {
        c->first = at;
    }
    c->last = at;
    c->last_words = count - 1u;
    return 1;
}

static uint32_t pack_xy(int x, int y) {
    return ((uint32_t)(uint16_t)(int16_t)y << 16) | (uint16_t)(int16_t)x;
}

/* ---- Map tiles ---- */

static void add_map_tiles(uint32_t display, const RvFrameInfo *info, Arena *arena) {
    const int width = rd16(RM_MAP_WIDTH), height = rd16(RM_MAP_HEIGHT);
    const uint32_t tiles = psx_mod_read_word(RM_MAP_TILES);
    if (width <= 0 || height <= 0 || phys(tiles) >= 0x200000u) return;
    const int page_base = psx_mod_read_byte(RM_TILESET_A), row_base = psx_mod_read_byte(RM_TILESET_B);
    const int fine_x = info->xmap % 16, fine_y = info->ymap % 16;
    const int col0 = info->xmap / 16, row0 = info->ymap / 16;
    const int lines = rd16(display + 26u);
    Chain chain[4];
    memset(chain, 0, sizeof chain);
    /* One tile more than visible on every side: in-between images shift the
     * whole map by up to one frame of camera motion. */
    const int first_col = -(info->left + fine_x + 15) / 16 - 1;
    const int last_col = (RM_SCREEN_W + info->right + fine_x) / 16 + 1;
    const int last_row = (lines + fine_y) / 16 + 1;
    for (int r = -1; r <= last_row; ++r) {
        const int y = r * 16 - fine_y, map_y = row0 + r;
        if (map_y < 0 || map_y >= height) continue;
        const int native_row = r >= 0 && y < lines;
        for (int c = first_col; c <= last_col; ++c) {
            const int x = c * 16 - fine_x, map_x = col0 + c;
            if (map_x < 0 || map_x >= width) continue;
            if (native_row && c >= 0 && x < RM_SCREEN_W) continue; /* drawn by the game */
            const uint32_t id = psx_mod_read_half(tiles + 2u * (uint32_t)(map_x + map_y * width)) & 0x3FFu;
            if (!id) continue;
            const uint32_t clut = psx_mod_read_byte(RM_TILE_CLUT + id);
            if (clut == 0xFFu) continue;
            /* PS1_GetTileU / PS1_GetTileV / 0x80137998 */
            int v = (int16_t)(row_base + ((page_base - 8) << 8) + (int)(id & ~15u));
            if (page_base < 10 && v >= 480) v += 32;
            const int page = ((v >> 8) + 8) & 0xFF;
            if (page < 8 || page > 11) continue;
            uint32_t w[4];
            w[1] = 0x7D808080u;
            w[2] = pack_xy(x, y);
            w[3] = ((((clut + 504u) << 6) | 0x30u) << 16) | ((uint32_t)(v & 0xF0) << 8) | ((id & 15u) << 4);
            if (!chain_add(&chain[page - 8], arena, w, 4u)) goto done;
        }
    }
done:
    for (uint32_t p = 0; p < 4; ++p)   /* after the page's DR_ENV */
        if (chain[p].first)
            link_after(display + RM_D_MAPENV + 64u * p, chain[p].first, chain[p].last, chain[p].last_words);
}

/* ---- Background images ---- */

static int fond_source(uint32_t source, int *image, int *row) {
    const uint32_t a = phys(source);
    const int height = rd16(RM_FOND_HEIGHT);
    for (int i = 0; i < s_fond_images; ++i) {
        const uint32_t base = phys(psx_mod_read_word(RM_FOND_IMAGES + 4u * (uint32_t)i));
        if (a >= base && a < base + (uint32_t)height * 128u && ((a - base) & 127u) == 0) {
            *image = i;
            *row = (int)((a - base) / 128u);
            return 1;
        }
    }
    return 0;
}

/* A sparse checksum notices art that is replaced or faded in place. */
static uint32_t fond_probe(int count, int height, uint32_t *key) {
    uint32_t h = 2166136261u, k = 2166136261u;
    for (int i = 0; i < count; ++i) {
        const uint32_t base = psx_mod_read_word(RM_FOND_IMAGES + 4u * (uint32_t)i);
        k = (k ^ base) * 16777619u;
        if (phys(base) >= 0x200000u) return 0;
        for (int r = i & 7; r < height; r += 8)
            h = (h ^ psx_mod_read_word(base + (uint32_t)r * 128u + (((uint32_t)r * 37u + (uint32_t)i * 13u) & 124u))) * 16777619u;
    }
    *key = (k ^ (uint32_t)height) * 16777619u;
    return h;
}

static int fond_resolve(uint16_t id) {
    /* A restored state may still reference a bank from another session. */
    if (id < BANK_FIRST || id >= BANK_FIRST + BANK_IDS || !s_fond_ok) return 0;
    return psx_mod_define_texture_bank(id, RV_FOND_TEX_W, RV_FOND_TEX_H, s_fond);
}

static void fond_refresh(void) {
    const int count = rd16(RM_FOND_COUNT), height = rd16(RM_FOND_HEIGHT);
    s_fond_images = 0;
    if (count <= 0 || count > RV_FOND_TEX_W / 64 || height <= 0 || height > RV_FOND_TEX_H) {
        s_fond_ok = 0;
        return;
    }
    uint32_t key = 0;
    const uint32_t probe = fond_probe(count, height, &key);
    s_fond_images = count;
    if (s_fond_ok && !s_fond_dirty && key == s_fond_key && probe == s_fond_probe) return;
    memset(s_fond, 0, RV_FOND_TEX_W * RV_FOND_TEX_H * sizeof *s_fond);
    for (int i = 0; i < count; ++i) {
        const uint32_t base = psx_mod_read_word(RM_FOND_IMAGES + 4u * (uint32_t)i);
        for (int r = 0; r < height; ++r) {
            uint16_t *out = s_fond + r * RV_FOND_TEX_W + i * 64;
            for (int x = 0; x < 64; x += 2) {
                const uint32_t w = psx_mod_read_word(base + (uint32_t)r * 128u + (uint32_t)x * 2u);
                /* The game copies these pixels; a textured polygon would skip
                 * pure black (0) and show the previous frame through it. */
                const uint16_t lo = (uint16_t)w, hi = (uint16_t)(w >> 16);
                out[x] = lo ? lo : 0x8000u;
                out[x + 1] = hi ? hi : 0x8000u;
            }
        }
    }
    s_fond_dirty = 0;
    s_fond_key = key;
    s_fond_probe = probe;
    ++s_fond_serial;
    s_fond_ok = 1;
    if (psx_mod_texture_banks_supported()) {
        const uint16_t next = (uint16_t)(BANK_FIRST + s_fond_serial % BANK_IDS);
        (void)psx_mod_forget_texture_bank_range(next, 1u);
        s_fond_bank = psx_mod_define_texture_bank(next, RV_FOND_TEX_W, RV_FOND_TEX_H, s_fond) ? next : 0;
    } else {
        s_fond_bank = 0;
    }
    psx_mod_counter_add("rayman_ws_fond_loads", 1);
}

/* A band goes up as 64 px columns. The game parks the partly visible first and
 * last column 100 px to the side, inside the screen, and then copies them into
 * place; the rest agree on the band's scroll, so the majority wins. */
static void collect_bands(uint32_t display, RvFrameInfo *info) {
    int phases[RV_MAX_BANDS][8], votes[RV_MAX_BANDS][8];
    const int ox = rd16(display + RM_D_DRAWENV), oy = rd16(display + RM_D_DRAWENV + 2u);
    const int width = info->fond_width;
    memset(votes, 0, sizeof votes);
    for (int i = 0; i < s_upload_count; ++i) {
        const Upload *u = &s_uploads[i];
        const int y = u->y - oy;
        int image, row, b = 0;
        if (u->w != 64 || u->h <= 0 || y < 0 || y + u->h > RM_SCREEN_H) continue;
        if (!fond_source(u->source, &image, &row)) continue;
        while (b < info->nbands && (info->bands[b].y != y || info->bands[b].h != u->h)) ++b;
        if (b == RV_MAX_BANDS) continue;
        if (b == info->nbands) info->bands[info->nbands++] = (RvBand){ (int16_t)y, u->h, (int16_t)row, 0, 0xFFFFu, 0 };
        int phase = (image * 64 - (u->x - ox)) % width;
        if (phase < 0) phase += width;
        for (int k = 0; k < 8; ++k) {
            if (votes[b][k] && phases[b][k] != phase) continue;
            phases[b][k] = phase;
            ++votes[b][k];
            break;
        }
    }
    for (int b = 0; b < info->nbands; ++b) {
        int best = 0;
        for (int k = 1; k < 8; ++k)
            if (votes[b][k] > votes[b][best]) best = k;
        info->bands[b].phase = phases[b][best];
    }
}

/* Rising water (Swamps of Forgetfulness): neighbouring groups of columns scroll
 * up and down at their own speed, each wrapping around the artwork. The strips
 * found above mix the groups, so rebuild them from the game's own table. */
static int s_fond_ymap;
static void column_bands(RvFrameInfo *info) {
    if (!info->nbands || psx_mod_read_byte(RM_FOND_TYPE) != RM_FOND_COLUMNS || info->fond_height < RM_SCREEN_H) return;
    const int32_t phase = info->bands[0].phase;
    const int groups = psx_mod_read_byte(RM_FOND_BAND_COUNT);
    int image = 0, n = 0;
    for (int g = 0; g < groups && g < RV_MAX_BANDS && image < s_fond_images; ++g) {
        const uint32_t entry = RM_FOND_BANDS + 4u * (uint32_t)g;
        const int count = rd16(entry), divisor = psx_mod_read_byte(entry + 2u);
        if (count <= 0 || !divisor) continue;
        unsigned images = 0;
        for (int i = 0; i < count && image < s_fond_images; ++i) images |= 1u << image++;
        info->bands[n++] = (RvBand){ 0, RM_SCREEN_H, (int16_t)(s_fond_ymap / divisor % info->fond_height), phase,
                                     (uint16_t)images, 1 };
    }
    if (n) info->nbands = n;
}

static int bank_quad(Chain *c, Arena *a, int x, int y, int h, int image, int row) {
    const uint32_t page = (uint32_t)image | (row >= 256 ? 0x10u : 0u) | 0x100u;
    const int v0 = row & 255;
    const int v1 = h == 1 ? v0 : v0 + h; /* v1 <= 255 by construction */
    const uint32_t lo = (uint32_t)(s_fond_bank & 0xFFu) << 24, hi = (uint32_t)(s_fond_bank >> 8) << 24;
    const uint32_t xy[4] = { pack_xy(x, y), pack_xy(x + 64, y), pack_xy(x, y + h), pack_xy(x + 64, y + h) };
    const uint32_t uv[4] = { (uint32_t)v0 << 8, ((uint32_t)v0 << 8) | 64u,
                             (uint32_t)v1 << 8, ((uint32_t)v1 << 8) | 64u };
    for (int t = 0; t < 2; ++t) {
        uint32_t w[10];
        w[1] = 0x35808080u;       w[2] = xy[t];     w[3] = uv[t];
        w[4] = 0x808080u | lo;    w[5] = xy[t + 1]; w[6] = uv[t + 1] | (page << 16);
        w[7] = 0x808080u | hi;    w[8] = xy[t + 2]; w[9] = uv[t + 2];
        if (!chain_add(c, a, w, 10u)) return 0;
    }
    return 1;
}

/* Where the artwork is shorter than the scroll range the game clears a strip
 * above or below it, 320 px wide, in the artwork's first or last colour. Cover
 * the whole view; the strip reaches under the artwork, which is drawn later. */
static void add_strip(Chain *c, Arena *a, const RvFrameInfo *info, int y0, int y1, uint16_t color) {
    if (y0 < 0) y0 = 0;
    if (y1 > RM_SCREEN_H) y1 = RM_SCREEN_H;
    if (y1 <= y0) return;
    uint32_t w[4];
    w[1] = 0x60000000u | (color & 31u) << 3 | (uint32_t)(color >> 5 & 31) << 11 | (uint32_t)(color >> 10 & 31) << 19;
    w[2] = pack_xy(-info->left, y0);
    w[3] = pack_xy(RM_SCREEN_W + info->left + info->right, y1 - y0);
    (void)chain_add(c, a, w, 4u);
}

static void add_background(uint32_t display, const RvFrameInfo *info, Arena *bank, Arena *sprite) {
    if (!info->nbands || !s_fond_bank) return;
    /* The bank arena holds GT3 packets only; mode words live in the other. */
    const uint32_t env = display + RM_D_DRAWENV;
    const uint32_t mode = (psx_mod_read_half(env + 20u) & 0x1FFu) |
        (psx_mod_read_byte(env + 23u) ? 0x400u : 0u);
    const uint32_t dither = psx_mod_read_byte(env + 22u) ? 0x200u : 0u;
    Chain head = { 0 }, quads = { 0 }, tail = { 0 };
    uint32_t off[2] = { 0, 0xE1000000u | mode }, on[2] = { 0, 0xE1000000u | mode | dither };
    if (!chain_add(&head, sprite, off, 2u) || !chain_add(&tail, sprite, on, 2u)) return;
    int top = RM_SCREEN_H, bottom = 0;
    for (int b = 0; b < info->nbands; ++b) {
        const RvBand *band = &info->bands[b];
        if (band->y < top) top = band->y;
        if (band->y + band->h > bottom) bottom = band->y + band->h;
    }
    if (top > 0)
        add_strip(&head, sprite, info, 0, top + 8, psx_mod_read_half(psx_mod_read_word(RM_FOND_IMAGES)));
    if (bottom < RM_SCREEN_H)
        add_strip(&head, sprite, info, bottom - 8, RM_SCREEN_H,
                  psx_mod_read_half(psx_mod_read_word(RM_FOND_IMAGES + 4u) - 2u));
    const int width = info->fond_width;
    for (int b = 0; b < info->nbands; ++b) {
        const RvBand *band = &info->bands[b];
        for (int x = -info->left - ((band->phase - info->left) % 64 + 64) % 64;
             x < RM_SCREEN_W + info->right; x += 64) {
            const int source = ((band->phase + x) % width + width) % width;
            if (!(band->images >> (source / 64) & 1)) continue;
            for (int done = 0; done < band->h;) {
                int row = 0;
                const int h = rv_band_span(band, info->fond_height, band->row + done, band->h - done, &row);
                if (!h || !bank_quad(&quads, bank, x, band->y + done, h, source / 64, row)) break;
                done += h;
            }
        }
    }
    if (!quads.first) return;
    const uint32_t ot = display + RM_D_OT;
    link_after(ot, tail.first, tail.last, tail.last_words);
    link_after(ot, quads.first, quads.last, quads.last_words);
    link_after(ot, head.first, head.last, head.last_words);
}

/* ---- Repeating sprites in the margins ---- */

static void move_poly(uint32_t a, int dx) {
    for (uint32_t v = 0; v < 4; ++v)
        psx_mod_write_half(a + 8u + v * 8u, (uint16_t)(rd16(a + 8u + v * 8u) + dx));
}

#define MAX_RECTS 640
typedef struct Rect { uint32_t node; int x, y, w, h, front; uint32_t texel; } Rect;

static void add_repeats(uint32_t display, const RvFrameInfo *info, Arena *arena, int shift) {
    static Rect rects[MAX_RECTS];
    static uint32_t dots[MAX_RECTS];
    int nrects = 0, ndots = 0, front = 0;
    const uint32_t d = phys(display);
    const int repeating = psx_mod_read_byte(RM_FOND_TYPE) == 6u;
    const int front_period = rd16(RM_FOND_FRONT_PERIOD);
    uint32_t node = d + RM_D_OT;
    for (int guard = 0; guard < 8192; ++guard) {
        const uint32_t tag = psx_mod_read_word(0x80000000u | node);
        if (node == d + RM_D_OT_FRONT) front = 1;
        else if (node > d + RM_D_OT_FRONT && node < d + RM_D_OT + 44u) front = 0;
        if (node >= d + RM_D_SPRT && node < d + RM_D_POLY && nrects < MAX_RECTS) {
            const uint32_t a = 0x80000000u | node;
            if (shift) psx_mod_write_half(a + 8u, (uint16_t)(rd16(a + 8u) + shift));
            rects[nrects++] = (Rect){ a, rd16(a + 8u), rd16(a + 10u), rd16(a + 16u), rd16(a + 18u),
                                      front, psx_mod_read_word(a + 12u) };
        } else if (ndots < MAX_RECTS && node >= d + RM_D_TILE1 && node < d + RM_D_SPRT) {
            const uint32_t index = (node - d - RM_D_TILE1) / 12u;
            for (int k = 0; k < 2; ++k)
                if (index >= s_tile1_first[k] && index < s_tile1_end[k]) { dots[ndots++] = 0x80000000u | node; break; }
        }
        node = tag & 0xFFFFFFu;
        if (node == 0xFFFFFFu) break;
        if (node >= 0x200000u) { /* our own arena: follow it */
            uint32_t at = 0x80000000u | node;
            while ((at & 0xFFFFFFu) >= 0x200000u && (at & 0xFFFFFFu) != 0xFFFFFFu)
                at = 0x80000000u | (psx_mod_read_word(at) & 0xFFFFFFu);
            node = at & 0xFFFFFFu;
            if (node == 0xFFFFFFu) break;
        }
    }
    if (shift) /* a mosaic background made of polygons */
        for (uint32_t i = s_fond_poly, n = psx_mod_read_half(RM_POLY_COUNT); i < n && i < RM_POLY_MAX; ++i)
            move_poly(rv_poly_address(display, i), shift);
    for (int i = 0; repeating && i < nrects; ++i) {
        const Rect *o = &rects[i];
        const int period = o->front ? front_period : info->fond_width;
        int original = 1;
        if (period < 64 || o->w <= 0 || o->h <= 0) continue;
        for (int j = 0; j < i; ++j)
            if (rects[j].texel == o->texel && rects[j].y == o->y && rects[j].front == o->front &&
                (rects[j].x - o->x) % period == 0) original = 0;
        if (!original) continue;
        Chain chain = { 0 };
        for (int k = -4; k <= 4; ++k) {
            const int x = o->x + k * period;
            int present = 0;
            if (x + o->w <= -info->left - 16 || x >= RM_SCREEN_W + info->right + 16) continue;
            for (int j = 0; j < nrects; ++j)
                if (rects[j].texel == o->texel && rects[j].y == o->y && rects[j].front == o->front &&
                    rects[j].x == x) present = 1;
            if (present) continue;
            uint32_t w[5] = { 0, psx_mod_read_word(o->node + 4u), pack_xy(x, o->y), o->texel,
                              psx_mod_read_word(o->node + 16u) };
            if (!chain_add(&chain, arena, w, 5u)) return;
        }
        if (chain.first) link_after(o->node, chain.first, chain.last, chain.last_words);
    }
    for (int i = 0; i < ndots; ++i) {
        const int x = rd16(dots[i] + 8u), y = rd16(dots[i] + 10u);
        Chain chain = { 0 };
        for (int k = -1; k <= 1; k += 2) {
            const int at = x + k * RM_SCREEN_W;
            if (at < -info->left || at >= RM_SCREEN_W + info->right || (at >= 0 && at < RM_SCREEN_W)) continue;
            uint32_t w[3] = { 0, psx_mod_read_word(dots[i] + 4u), pack_xy(at, y) };
            if (!chain_add(&chain, arena, w, 3u)) return;
        }
        if (chain.first) link_after(dots[i], chain.first, chain.last, chain.last_words);
    }
}

/* Continues polygons first..end-1 into the margins with copies `period` pixels
 * apart, leaving out those the game already drew. */
static int repeat_polys(uint32_t display, const RvFrameInfo *info, Arena *arena,
                        uint32_t first, uint32_t end, int period, int check) {
    for (uint32_t i = first; i < end; ++i) {
        const uint32_t a = rv_poly_address(display, i);
        const int x = rd16(a + 8u), y = rd16(a + 10u), w = rd16(a + 16u) - x;
        Chain chain = { 0 };
        if (w <= 0 || w > 256) continue;
        for (int k = -3; k <= 3; ++k) {
            const int dx = k * period;
            int present = !k;
            if (x + dx + w <= -info->left - 16 || x + dx >= RM_SCREEN_W + info->right + 16) continue;
            for (uint32_t j = first; check && j < end && !present; ++j) {
                const uint32_t b = rv_poly_address(display, j);
                present = rd16(b + 8u) == x + dx && rd16(b + 10u) == y;
            }
            if (present) continue;
            uint32_t p[10] = { 0 };
            for (uint32_t n = 1; n < 10u; ++n) p[n] = psx_mod_read_word(a + 4u * n);
            for (uint32_t v = 2; v < 10u; v += 2u)
                p[v] = (p[v] & 0xFFFF0000u) | (uint16_t)((int16_t)(uint16_t)p[v] + dx);
            if (!chain_add(&chain, arena, p, 10u)) return 0;
        }
        if (chain.first) link_after(a, chain.first, chain.last, chain.last_words);
    }
    return 1;
}

/* The cave wall (type 12) is only as wide as the original screen, and the five
 * pieces of rising water are recycled for that width; both simply repeat. */
static void add_mosaic(uint32_t display, const RvFrameInfo *info, Arena *arena) {
    if (!repeat_polys(display, info, arena, info->mosaic_first, info->mosaic_end, RM_MOSAIC_PERIOD, 1)) return;
    for (int i = 0; i < s_water_count; ++i)
        if (!repeat_polys(display, info, arena, s_water[i].first, s_water[i].end, RM_WATER_PERIOD, 0)) return;
}

/* ---- HUD ---- */

static void place_hud(uint32_t display, int left, int right) {
    const uint32_t total = psx_mod_read_half(RM_POLY_COUNT);
    if (!left && !right) return;
    for (int m = 0; m < s_role_count; ++m) {
        const uint32_t end = m + 1 < s_role_count ? s_roles[m + 1].first : total;
        const int role = s_roles[m].role;
        if (role == ROLE_WORLD) continue;
        for (uint32_t i = s_roles[m].first; i < end && i < RM_POLY_MAX; ++i) {
            const uint32_t a = rv_poly_address(display, i);
            const int center = (rd16(a + 8u) + rd16(a + 32u)) / 2;
            int dx = (right - left) / 2;
            if (role == ROLE_HUD) {
                if (center < 120) dx = -left;
                else if (center > 200) dx = right;
            } else if (role == ROLE_CLING) {
                /* Flies from the world to the counter in the left corner. */
                dx = center <= 60 ? -left : center >= 200 ? 0 : -left * (200 - center) / 140;
            }
            move_poly(a, dx);
        }
    }
}

/* ---- Game hooks ---- */

static void mark_role(int role) {
    const uint32_t first = psx_mod_read_half(RM_POLY_COUNT);
    if (s_role_count && s_roles[s_role_count - 1].first == first) { s_roles[s_role_count - 1].role = role; return; }
    if (s_role_count < (int)(sizeof s_roles / sizeof s_roles[0]))
        s_roles[s_role_count++] = (RoleMark){ first, role };
}

static void on_center(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; mark_role(ROLE_CENTER); }
static void on_hud(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; mark_role(ROLE_HUD); }
static void on_cling(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; mark_role(ROLE_CLING); }

static void weather_begin(int k) {
    s_weather = k + 1;
    s_tile1_first[k] = s_tile1_end[k] = psx_mod_read_half(RM_TILE1_COUNT);
}
static void weather_end(void) {
    if (s_weather) s_tile1_end[s_weather - 1] = psx_mod_read_half(RM_TILE1_COUNT);
    s_weather = 0;
}

static void water_end(void) {
    const uint32_t end = psx_mod_read_half(RM_POLY_COUNT);
    if (s_water_open) s_water[s_water_count - 1].end = end < RM_POLY_MAX ? end : RM_POLY_MAX;
    s_water_open = 0;
}
static void on_object(Cpu *cpu, uint32_t a) {
    (void)a;
    rv_interp_object(cpu->gpr[4]);
    water_end();
    if (psx_mod_read_byte(cpu->gpr[4] + RM_OBJ_TYPE) != RM_TYPE_WATER || s_water_count >= 16) return;
    s_water[s_water_count].first = s_water[s_water_count].end = psx_mod_read_half(RM_POLY_COUNT);
    ++s_water_count;
    s_water_open = 1;
}

static void on_flakes_behind(Cpu *cpu, uint32_t a) {
    (void)cpu; (void)a;
    mark_role(ROLE_WORLD);
    s_tile1_first[1] = s_tile1_end[1] = 0;
    weather_begin(0);
}
static void on_objects(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; weather_end(); }
static void on_flakes_before(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; water_end(); weather_begin(1); }
static void on_fixed(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; weather_end(); water_end(); mark_role(ROLE_HUD); }
static void on_fairy_text(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; weather_end(); mark_role(ROLE_CENTER); }

/* Camera the game placed its own tiles and sprites with. */
static int s_map_x, s_map_y;
static void on_draw_map(Cpu *cpu, uint32_t a) {
    s_map_x = rd16(RM_XMAP);
    s_map_y = rd16(RM_YMAP);
    (void)cpu; (void)a;
    mark_role(ROLE_WORLD);
    s_leaving = 0;
    s_level = 1; /* before this frame's first GP0 word */
}
/* The next screen is drawn while the level's last picture is shown. That
 * picture stays wide until the second drawing, when the first one appears. */
static void leave_level(void) {
    if (!s_level) return;
    s_level = 0;
    s_leaving = 2;
    s_left_at = psx_mod_read_word(RM_VSYNC_COUNT);
}
static void on_menu_loop(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; leave_level(); }

static void on_load_fond(Cpu *cpu, uint32_t a) { (void)cpu; (void)a; s_fond_dirty = 1; }

/* The wide view of this frame. It stops at the map edges while the game's own
 * camera keeps moving for the last columns. */
static WsViewAnchor s_view;
static int s_view_extra;
static int s_camera, s_camera_moved;

static void restore_camera(void) {
    if (s_camera_moved) psx_mod_write_half(RM_XMAP, (uint16_t)s_camera);
    s_camera_moved = 0;
}

/* Every background type derives its scroll from the camera. While it is drawn
 * the camera is the left edge of the wide view, so parallax layers stop when
 * the view stops; the result is then moved to that edge (place_background).
 * The original value returns before the frame's DrawOTag. */
static void on_display_fond(Cpu *cpu, uint32_t a) {
    (void)a;
    s_uploading = 1;
    s_upload_count = 0;
    s_fond_ymap = rd16(RM_YMAP);
    s_fond_poly = psx_mod_read_half(RM_POLY_COUNT);
    s_view_extra = s_wide && s_level ? psx_mod_widescreen_view_x_margin() : 0;
    if (s_view_extra <= 0 || cpu->gpr[31] != RM_LEVEL_FOND_RETURN || !psx_mod_texture_banks_supported()) return;
    const int camera = rd16(RM_XMAP) > 0 ? rd16(RM_XMAP) : 0, limit = rd16(RM_XMAPMAX);
    s_view = ws_view_anchor(s_view_extra, camera, 0, limit > camera ? limit : camera);
    s_camera = rd16(RM_XMAP);
    s_camera_moved = 1;
    psx_mod_write_half(RM_XMAP, (uint16_t)(camera - s_view.left));
}
static void on_load_image(Cpu *cpu, uint32_t a) {
    (void)a;
    if (!s_uploading || s_upload_count >= (int)(sizeof s_uploads / sizeof s_uploads[0])) return;
    const uint32_t r = cpu->gpr[4];
    s_uploads[s_upload_count++] = (Upload){ (int16_t)rd16(r), (int16_t)rd16(r + 2u), (int16_t)rd16(r + 4u),
                                            (int16_t)rd16(r + 6u), cpu->gpr[5] };
}

/* Test aid: "rayman_ws" with a bit mask of layers to leave out
 * (1 background, 2 tiles, 4 repeats, 8 HUD); replies with the bands. */
static int s_skip;
static RvFrameInfo s_last_info;
static int layers_command(const char *args, char *reply, int cap) {
    if (args && *args) s_skip = atoi(args);
    const RvFrameInfo *f = &s_last_info;
    int n = snprintf(reply, (size_t)cap, "skip=%d map=%d,%d view=%d,%d fond=%dx%d uploads=%d bands:", s_skip,
        f->xmap, f->ymap, f->left, f->right, f->fond_width, f->fond_height, s_upload_count);
    for (int b = 0; b < f->nbands && n < cap - 48; ++b)
        n += snprintf(reply + n, (size_t)(cap - n), " y%d+%d row%d ph%d;", f->bands[b].y, f->bands[b].h,
                      f->bands[b].row, f->bands[b].phase);
    return n > 0;
}

/* The dark cave: the light is a square of soft pieces around the firefly, and
 * four black TILEs fill the screen around it. The upper and lower ones span the
 * screen and are widened as such; the side ones stop at its edges. */
static void widen_darkness(uint32_t display, const RvFrameInfo *info) {
    if (psx_mod_read_half(RM_NUM_WORLD) != 5u || psx_mod_read_half(RM_NUM_LEVEL) != 4u) return;
    const uint32_t l = display + RM_D_DARK_LEFT, r = display + RM_D_DARK_RIGHT;
    const int size = rd16(l + 14u), spare = 48; /* spare: motion of in-between images */
    if (size <= 0 || size > 512) return;
    const int light = rd16(RM_LIGHT_LEFT);
    const int x0 = -info->left - spare, x1 = RM_SCREEN_W + info->right + spare;
    const int lw = light - x0, rx = light + size;
    psx_mod_write_half(l + 8u, (uint16_t)x0);
    psx_mod_write_half(l + 12u, (uint16_t)(lw > 0 ? lw : 0));
    psx_mod_write_half(r + 8u, (uint16_t)rx);
    psx_mod_write_half(r + 12u, (uint16_t)(x1 > rx ? x1 - rx : 0));
}

static void on_draw_otag(Cpu *cpu, uint32_t a) {
    (void)a;
    const uint32_t ot = cpu->gpr[4];
    const int moved = s_camera_moved;
    s_uploading = 0;
    water_end();
    restore_camera();
    if (cpu->gpr[31] != RM_LEVEL_DRAW_RETURN) {
        leave_level();
        if (s_leaving) --s_leaving;
        s_role_count = s_water_count = 0;
        return;
    }
    const uint32_t display = ot - RM_D_OT, slot = display == RM_DISPLAYS ? 0u : 1u;
    if (display != RM_DISPLAYS && display != RM_DISPLAYS + RM_DISPLAY_STRIDE) { s_role_count = s_water_count = 0; return; }

    RvFrameInfo info;
    memset(&info, 0, sizeof info);
    info.display = display;
    info.xmap = s_map_x;
    info.ymap = s_map_y;
    if (info.xmap < 0) info.xmap = 0;
    if (info.ymap < 0) info.ymap = 0;
    const int extra = s_wide ? psx_mod_widescreen_view_x_margin() : 0;
    int hud_left = 0, hud_right = 0;
    if (extra > 0) {
        const int limit = rd16(RM_XMAPMAX);
        const int avail_right = limit > info.xmap ? limit - info.xmap : 0;
        const WsViewAnchor view = ws_view_anchor(extra, info.xmap, 0, info.xmap + avail_right);
        psx_mod_set_widescreen_view_reveal(1, info.xmap, avail_right);
        info.left = view.left;
        info.right = view.right;
        hud_left = view.left;
        hud_right = view.right;
    }
    info.fond_width = rd16(RM_FOND_WIDTH);
    info.fond_height = rd16(RM_FOND_HEIGHT);
    fond_refresh();
    if (s_fond_ok) {
        info.fond_width = s_fond_images * 64;
        collect_bands(display, &info);
        column_bands(&info);
        for (int b = 0; moved && b < info.nbands; ++b)
            info.bands[b].phase = (info.bands[b].phase + info.left) % info.fond_width;
    }
    info.fond_serial = s_fond_serial;
    if (psx_mod_read_byte(RM_FOND_TYPE) == RM_FOND_MOSAIC) {
        const uint32_t end = psx_mod_read_half(RM_POLY_COUNT);
        info.mosaic_end = end < RM_POLY_MAX ? end : RM_POLY_MAX;
        info.mosaic_first = s_fond_poly < info.mosaic_end ? s_fond_poly : info.mosaic_end;
    }
    Arena sprite = { s_sprite_arena + slot * SPRITE_SLICE, 0, SPRITE_SLICE };
    Arena bank = { s_bank_arena + slot * BANK_SLICE, 0, BANK_SLICE };
    if (!(s_skip & 8)) place_hud(display, hud_left, hud_right);
    if (extra > 0) widen_darkness(display, &info);
    if (!(s_skip & 2)) add_map_tiles(display, &info, &sprite);
    if (extra > 0 && !(s_skip & 4)) {
        info.fond_width = rd16(RM_FOND_WIDTH) > 0 ? rd16(RM_FOND_WIDTH) : info.fond_width;
        add_repeats(display, &info, &sprite, moved ? -info.left : 0);
        add_mosaic(display, &info, &sprite);
        info.fond_width = s_fond_images * 64;
    }
    if (!(s_skip & 1)) add_background(display, &info, &bank, &sprite);
    s_last_info = info;
    info.sprite_arena = sprite.base; info.sprite_bytes = sprite.used;
    info.bank_arena = bank.base; info.bank_bytes = bank.used;
    psx_mod_counter_add("rayman_ws_frames", 1);
    if (!info.nbands) psx_mod_counter_add("rayman_ws_no_bands", 1);
    rv_interp_frame(&info, ot);
    s_role_count = s_water_count = 0;
}

/* display2: `sltiu v0,v0,641` keeps sprites whose origin is within 320 px of
 * either edge. Sprites start at their origin, so the right side needs the
 * revealed columns added; the left side already has room. */
static void on_cull(Cpu *cpu, uint32_t a) {
    (void)a;
    const int32_t reach = s_wide && s_level ? 2 * psx_mod_widescreen_view_x_margin() : 0;
    if (reach > 0 && cpu->gpr[2] > 640u && cpu->gpr[2] <= 640u + (uint32_t)reach) cpu->gpr[2] = 640u;
}

static int native_scene(void) {
    /* A screen that is not drawn (a video) shows up without the second drawing. */
    if (s_leaving && psx_mod_read_word(RM_VSYNC_COUNT) - s_left_at > 8u) s_leaving = 0;
    return !s_level && !s_leaving;
}

/* ---- Lifecycle ---- */

static void view_reset(void) {
    rv_menu_ready(0);
    rv_interp_deactivate();
    s_active = s_wide = s_level = s_leaving = 0;
    s_sprite_arena = s_bank_arena = 0;
    s_role_count = s_upload_count = s_uploading = s_camera_moved = s_water_count = s_water_open = 0;
    s_fond_ok = 0;
    s_fond_dirty = 1;
    s_fond_bank = 0;
}

typedef struct Hook { uint32_t address; PSXModFunctionEntryCallback callback; } Hook;
static const Hook k_hooks[] = {
    { 0x8012ED60u, on_center },        /* DO_AFFICHE_PAUSE */
    { 0x8013B544u, on_flakes_behind }, /* display_flocons_behind */
    { 0x8013A49Cu, on_object },        /* display2 */
    { 0x8013C2BCu, on_objects },       /* DISPLAY_ALL_OBJECTS */
    { 0x8013BBD0u, on_flakes_before }, /* display_flocons_before */
    { 0x8013AB14u, on_fixed },         /* DISPLAY_FIXE */
    { 0x8013A7B8u, on_cling },         /* DISPLAY_CLING */
    { 0x8019B300u, on_center },        /* DO_DARK2_AFFICHE_TEXT */
    { 0x8013A880u, on_hud },           /* display_bar_boss */
    { 0x8013E520u, on_fairy_text },    /* DISPLAY_TEXT_FEE */
    { 0x8013F1D8u, on_center },        /* display_time */
    { 0x80137A58u, on_draw_map },      /* DRAW_MAP */
    { 0x801802E0u, on_menu_loop },     /* SYNCHRO_LOOP */
    { 0x80135930u, on_load_fond },     /* PS1_LoadFond */
    { 0x8013733Cu, on_display_fond },  /* PS1_DisplayFondSprites */
    { 0x801BD330u, on_load_image },    /* LoadImage */
    { 0x801BD524u, on_draw_otag },     /* DrawOTag */
};

static void base_activate(void) {
    if (!s_fond) s_fond = (uint16_t *)calloc(RV_FOND_TEX_W * RV_FOND_TEX_H, sizeof *s_fond);
    s_sprite_arena = psx_mod_alloc_gpu_dma_memory(2u * SPRITE_SLICE, 32u);
    s_bank_arena = psx_mod_alloc_texture_packet_memory(2u * BANK_SLICE, 32u);
    if (!s_fond || !s_sprite_arena || !s_bank_arena) {
        fprintf(stderr, "rayman: could not allocate the extra drawing memory\n");
        return;
    }
    (void)psx_mod_set_host_gpu_draw_range(0u, s_sprite_arena, 2u * SPRITE_SLICE);
    (void)psx_mod_set_host_gpu_draw_range(1u, s_bank_arena, 2u * BANK_SLICE);
    psx_mod_set_texture_bank_resolver(fond_resolve);
    s_active = 1;
}

/* Also runs from the in-game menu, on a level that is being played. */
static int set_aspect(const char *aspect) {
    if (!s_active) return 0;
    s_wide = strcmp(aspect, "4:3") != 0;
    s_fond_dirty = 1;
    if (!s_wide) return psx_mod_set_fixed_display_aspect(4u, 3u);
    gpu_ws_set_native_scene_predicate(native_scene);
    if (!psx_mod_set_fixed_display_aspect(!strcmp(aspect, "21:9") ? 21u : 16u, 9u)) return 0;
    return strcmp(aspect, "adaptive") || psx_mod_set_adaptive_display_aspect(21u, 9u);
}

/* A faster drive: each sector of data takes a fraction of its time and a seek
 * none, at the pace the game takes them. CD audio and videos keep theirs. */
static int s_disc = 1;
static int set_disc(const char *value) {
    s_disc = strcmp(value, "original") ? (int)RM_FAST_DISC : 1;
    cdrom_set_speed(s_disc);
    return 1;
}

static int on_option(const char *option, const char *value) {
    const int done = !strcmp(option, "aspect") ? set_aspect(value)
                   : !strcmp(option, "frame-rate") ? rv_interp_set_rate(value)
                   : !strcmp(option, "disc-speed") ? set_disc(value) : 0;
    if (done) rv_menu_note(option, value);
    return done;
}

static void view_activate(void) {
    char aspect[16], rate[16], disc[16];
    base_activate();
    if (!s_active) return;
    if (!psx_mod_option_value(PKG, FEATURE, "disc-speed", disc, sizeof disc)) strcpy(disc, "fast");
    s_disc = strcmp(disc, "original") ? (int)RM_FAST_DISC : 1;
    (void)psx_mod_set_disc_speed((uint32_t)s_disc, 32u);
    rv_menu_note("disc-speed", disc);
    for (size_t i = 0; i < sizeof k_hooks / sizeof k_hooks[0]; ++i)
        (void)psx_mod_register_function_entry_plugin(PLUGIN, k_hooks[i].address, k_hooks[i].callback);
    (void)psx_mod_register_instruction_plugin(PLUGIN, 0x8013A520u, 0x2C420281u, on_cull);
    if (!psx_mod_option_value(PKG, FEATURE, "aspect", aspect, sizeof aspect)) strcpy(aspect, "adaptive");
    if (strcmp(aspect, "4:3")) (void)set_aspect(aspect);
    if (!psx_mod_option_value(PKG, FEATURE, "frame-rate", rate, sizeof rate)) strcpy(rate, "display");
    rv_menu_note("aspect", aspect);
    rv_menu_note("frame-rate", rate);
    rv_menu_ready(1);
    (void)psx_mod_register_command("rayman_ws", layers_command);
    rv_interp_activate();
}

static void view_restore(void) {
    cdrom_set_speed(s_disc);     /* a saved state brings back the speed it was made with */
    s_camera_moved = 0;
    rv_interp_restore();
    s_fond_dirty = 1;
    s_role_count = s_upload_count = s_uploading = s_water_count = s_water_open = 0;
}

PSX_MOD_CONSTRUCTOR(rayman_register_view) {
    (void)psx_mod_register_activation_plugin(PLUGIN, view_activate);
    (void)psx_mod_register_session_reset_plugin(PLUGIN, view_reset);
    (void)psx_mod_register_savestate_plugin(PLUGIN, view_restore);
    (void)psx_mod_register_option_changed_plugin(PLUGIN, on_option);
    rv_menu_register();
}
