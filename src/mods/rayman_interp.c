/* Rayman (SLUS-00005) frame interpolation.
 *
 * Levels run at 60 frames per second, with double buffering: the game finishes
 * frame B while frame A is on screen. Each finished ordering table is recorded
 * here as quads that know where they were in the previous frame. On displays
 * faster than 60 Hz the render thread then draws extra images between A and B
 * from that geometry. The game's own images are never replaced or delayed, so
 * this adds no input latency, and nothing here writes guest state. */
#include "rayman_view.h"

#include "cpu_state.h"
#include "gpu.h"
#include "gpu_gl_renderer.h"
#include "gpu_render.h"
#include "mod_plugins.h"
#include "presentation_gpu.h"
#include "presentation_wide.h"
#include "../src/gpu_uv.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_QUADS 3072
#define MAX_TRIS  (MAX_QUADS * 2)
#define SLOTS     6
#define CAMERA_CUT 40
#define OBJECT_STEP 40.0

enum { Q_TEX = 1, Q_RAW = 2, Q_DITHER = 4, Q_FOND = 8, Q_COVER = 16, Q_TRI = 32, Q_EXACT = 64 };

typedef struct Quad {
    float x[4], y[4];          /* output columns; lines relative to the buffer top */
    float ox[4], oy[4];        /* the same corners in the previous frame */
    int16_t u[4], v[4];
    uint32_t color[4];
    int16_t clip[4];           /* output columns, buffer-relative lines */
    uint32_t window;
    uint16_t texpage, clut;
    int8_t semi;
    uint8_t flags;
    uint64_t key;              /* 0: no identity of its own */
    uint32_t anim;             /* a character's part: which animation, and which way round */
    int16_t obj_x, obj_y;      /* and where its character stands on the screen */
} Quad;

typedef struct Frame {
    uint64_t seq;
    int valid, paired;         /* paired: ox/oy describe the frame before */
    int native_x, native_y, prev_native_x, prev_native_y;
    int xmap, ymap, width;
    int world, level;
    PsxPresentationWideLayout wide;
    RvFrameInfo info;
    uint64_t fond_version;
    uint32_t count;
    Quad quads[MAX_QUADS];
} Frame;

enum { SLOT_FREE, SLOT_BUILDING, SLOT_SUBMITTED, SLOT_READY };
typedef struct Slot {
    _Atomic int state;
    int pinned;
    uint64_t version;
    Frame *frame;
} Slot;

static Slot s_slots[SLOTS];
static Frame *s_previous;      /* emulation thread's copy of the last record */
static int s_enabled;
static uint64_t s_seq = 1;
static uint32_t s_fond_serial;
static uint64_t s_fond_version;

static int s_latch = -1, s_latch_x, s_latch_y;
static PsxPresentationTriangle *s_tris;
static PsxPresentationMaterial *s_mats;

/* Object identity of each POLY_FT4 in the frame under construction. */
static uint64_t s_poly_key[RM_POLY_MAX];
static uint32_t s_object, s_part;
static uint32_t s_poly_anim[RM_POLY_MAX];
static int16_t s_poly_x[RM_POLY_MAX], s_poly_y[RM_POLY_MAX];

static _Atomic uint64_t st_frames, st_refused, st_pairs, st_built, st_failed, st_presents,
    st_latched, st_quads, st_matched, st_last_op;

static uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }
static int32_t sext11(uint32_t v) { return ((int32_t)(v << 21)) >> 21; }

/* ---- Object identity ---- */

/* Called by the widescreen mod's display2 hook: the runtime keeps one callback
 * per plugin and address, so a second registration here would never run. */
void rv_interp_object(uint32_t object) {
    if (s_object != object) s_part = 0;
    s_object = object;
}
static void on_fixed(struct CPUState *cpu, uint32_t a) { (void)cpu; (void)a; s_object = 0; }

static void on_sprite(struct CPUState *cpu, uint32_t a) {
    (void)a;
    const uint32_t i = psx_mod_read_half(RM_POLY_COUNT);
    if (i >= RM_POLY_MAX || !s_object) return;
    if (s_poly_key[i]) return;
    /* An animation has a fixed list of parts, and display2 skips the empty ones:
     * counting what it draws would give a hand the number of a foot one frame
     * later. Its own loop counter (s5) names the part. */
    const uint32_t from = cpu->gpr[31];
    const uint32_t part = from > RM_DISPLAY2 && from < RM_DISPLAY2_END ? cpu->gpr[21] & 0x7FFu : 0x800u | (++s_part & 0x7FFu);
    s_poly_key[i] = 0x100000000000ull | ((uint64_t)s_object << 12) | part;
    s_poly_anim[i] = (psx_mod_read_word(s_object + RM_OBJ_ANIMATIONS) << 8) ^
                     (psx_mod_read_word(s_object + RM_OBJ_FLAGS) << 17 & 0x80000000u) ^ psx_mod_read_byte(s_object + RM_OBJ_ANIM);
    s_poly_x[i] = (int16_t)psx_mod_read_half(s_object + RM_OBJ_SCREEN_X);
    s_poly_y[i] = (int16_t)psx_mod_read_half(s_object + RM_OBJ_SCREEN_Y);
}

/* ---- Previous-frame lookup ---- */

#define TABLE 8192u
static uint64_t s_table_key[TABLE];
static uint16_t s_table_quad[TABLE];

static uint32_t slot_of(uint64_t k) {
    k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33;
    return (uint32_t)k & (TABLE - 1u);
}
static void index_previous(const Frame *f) {
    memset(s_table_key, 0, sizeof s_table_key);
    for (uint32_t i = 0; i < f->count; ++i) {
        if (!f->quads[i].key) continue;
        uint32_t h = slot_of(f->quads[i].key);
        while (s_table_key[h] && s_table_key[h] != f->quads[i].key) h = (h + 1u) & (TABLE - 1u);
        s_table_key[h] = f->quads[i].key;
        s_table_quad[h] = (uint16_t)i;
    }
}
static const Quad *find_previous(const Frame *f, uint64_t key) {
    if (!key) return NULL;
    for (uint32_t h = slot_of(key); s_table_key[h]; h = (h + 1u) & (TABLE - 1u))
        if (s_table_key[h] == key) return &f->quads[s_table_quad[h]];
    return NULL;
}

/* ---- Recording ---- */

enum { MOVE_STILL, MOVE_CAMERA, MOVE_KEY, MOVE_LAST, MOVE_FOND };

typedef struct Recorder {
    Frame *f;
    const Frame *old;          /* NULL when this frame cannot pair */
    uint32_t e1, e2;
    int clip[4], ofs_x, ofs_y;
    int base;                  /* output column of native column 0 */
    double cam_x, cam_y;       /* previous minus current, output space */
    double last_x, last_y;     /* motion of the last ordinary quad */
    double view_x;             /* the part of cam_x that is the view sliding */
    uint32_t anim;             /* of the node being read, with its character's place */
    int obj_x, obj_y;
} Recorder;

static void shift_quad(Quad *q, double dx, double dy) {
    for (int i = 0; i < 4; ++i) { q->ox[i] = q->x[i] + (float)dx; q->oy[i] = q->y[i] + (float)dy; }
}

static Quad *new_quad(Recorder *r) {
    if (r->f->count >= MAX_QUADS) return NULL;
    Quad *q = &r->f->quads[r->f->count++];
    memset(q, 0, sizeof *q);
    q->semi = -1;
    return q;
}

static void set_clip(const Recorder *r, Quad *q) {
    const Frame *f = r->f;
    int c0 = r->clip[0] - f->native_x, c2 = r->clip[2] - f->native_x;
    if (f->wide.active && c0 <= 0 && c2 >= RM_SCREEN_W - 1) {
        c0 = f->wide.pad_left;
        c2 = f->wide.width - f->wide.pad_right - 1;
    } else {
        c0 += r->base; c2 += r->base;
    }
    q->clip[0] = (int16_t)(c0 < 0 ? 0 : c0);
    q->clip[2] = (int16_t)(c2 > 1023 ? 1023 : c2);
    q->clip[1] = (int16_t)(r->clip[1] - f->native_y < 0 ? 0 : r->clip[1] - f->native_y);
    q->clip[3] = (int16_t)(r->clip[3] - f->native_y);
}

static int same_picture(const Quad *a, const Quad *b) {
    return a->texpage == b->texpage && a->clut == b->clut &&
           !memcmp(a->u, b->u, sizeof a->u) && !memcmp(a->v, b->v, sizeof a->v);
}

/* The part this one was in the previous frame. While an animation runs that is
 * the part with its number. In another animation, or turned round, the numbers
 * mean something else: then it is the same character's part with the same
 * picture, the nearest one if there are two. `body` is a part of the character
 * in the previous frame, whichever, or NULL. */
static const Quad *previous_part(const Recorder *r, const Quad *q, const Quad **body) {
    const Quad *p = find_previous(r->old, q->key);
    *body = p;
    if (!q->anim || (p && p->anim == q->anim)) return p;
    const Quad *best = NULL;
    double least = 1e9;
    for (uint32_t i = 0; i < r->old->count; ++i) {
        const Quad *o = &r->old->quads[i];
        if (!o->key || (o->key ^ q->key) >> 12) continue;
        *body = o;
        if (!same_picture(o, q)) continue;
        const double far = fabs(o->x[0] - q->x[0] - (o->obj_x - q->obj_x)) + fabs(o->y[0] - q->y[0] - (o->obj_y - q->obj_y));
        if (far < least) { least = far; best = o; }
    }
    return best;
}

static void set_motion(Recorder *r, Quad *q, int move) {
    double dx = 0, dy = 0;
    if (r->old) {
        if (move == MOVE_CAMERA) { dx = r->cam_x; dy = r->cam_y; }
        else if (move == MOVE_LAST) { dx = r->last_x; dy = r->last_y; }
        else if (move == MOVE_FOND) {
            /* A repeating sprite jumps by a whole background when it wraps. */
            const Quad *p = find_previous(r->old, q->key);
            const int width = r->f->info.fond_width;
            if (p && !memcmp(p->u, q->u, sizeof p->u) && !memcmp(p->v, q->v, sizeof p->v)) {
                double mx = p->x[0] - q->x[0], my = p->y[0] - q->y[0];
                const int height = r->f->info.fond_height;
                if (width > 0) mx -= width * floor(mx / width + 0.5);
                if (height > 100) my -= height * floor(my / height + 0.5);
                if (fabs(mx) <= OBJECT_STEP && fabs(my) <= OBJECT_STEP) { dx = mx; dy = my; }
            }
        }
        else if (move == MOVE_KEY) {
            const Quad *body, *p = previous_part(r, q, &body);
            dx = r->cam_x; dy = r->cam_y;
            if (!p && body && body->anim) {      /* new in this picture: it comes along with its body */
                const double mx = body->obj_x - q->obj_x + r->view_x, my = body->obj_y - q->obj_y;
                if (fabs(mx - dx) <= OBJECT_STEP && fabs(my - dy) <= OBJECT_STEP) { dx = mx; dy = my; }
            }
            if (p && ((p->flags ^ q->flags) & (Q_TEX | Q_COVER)) == 0) {
                const double mx = (p->x[0] + p->x[3] - q->x[0] - q->x[3]) * 0.5;
                const double my = (p->y[0] + p->y[3] - q->y[0] - q->y[3]) * 0.5;
                /* Judge the step against the scenery: a fast scroll is not a
                 * teleport, and a reused slot far away is not a movement. */
                if (fabs(mx - dx) <= OBJECT_STEP && fabs(my - dy) <= OBJECT_STEP) {
                    atomic_fetch_add(&st_matched, 1);
                    dx = mx; dy = my;
                    if (same_picture(p, q)) {
                        /* Same picture: scaling sprites change size smoothly too. */
                        memcpy(q->ox, p->x, sizeof q->ox);
                        memcpy(q->oy, p->y, sizeof q->oy);
                        r->last_x = dx; r->last_y = dy;
                        return;
                    }
                }
            }
        }
    }
    if (move != MOVE_LAST) { r->last_x = dx; r->last_y = dy; }
    shift_quad(q, dx, dy);
}

/* A full-width TILE stays put sideways. The dark cave's strips above and below
 * the light must still follow it up and down, or an uncovered row of scenery
 * flashes across the screen between them and the light. */
static void set_cover_motion(Recorder *r, Quad *q, int move) {
    shift_quad(q, 0, 0);
    if (!(q->flags & Q_EXACT) || !r->old || move != MOVE_KEY) return;
    const Quad *p = find_previous(r->old, q->key);
    if (p && (p->flags & Q_COVER)) memcpy(q->oy, p->y, sizeof q->oy);
}

static int is_dark(uint64_t key) { return (key & 0x400000000000ull) != 0; }

/* The dark TILEs beside the light end at its edge, however wide they are. */
static int is_dark_side(uint64_t key) {
    return key == (0x400000000000ull | RM_D_DARK_LEFT) || key == (0x400000000000ull | RM_D_DARK_RIGHT);
}

static int cover(Recorder *r, Quad *q) {
    float x0 = q->x[0], x1 = x0, y0 = q->y[0], y1 = y0;
    for (int i = 1; i < 4; ++i) {
        if (q->x[i] < x0) x0 = q->x[i]; if (q->x[i] > x1) x1 = q->x[i];
        if (q->y[i] < y0) y0 = q->y[i]; if (q->y[i] > y1) y1 = q->y[i];
    }
    if (!r->f->wide.active || x0 > r->base || x1 < r->base + RM_SCREEN_W) return 0;
    const float w = (float)r->f->wide.width;
    const float nx[4] = { 0, w, 0, w }, ny[4] = { y0, y0, y1, y1 };
    memcpy(q->x, nx, sizeof nx); memcpy(q->y, ny, sizeof ny);
    q->clip[0] = 0; q->clip[2] = (int16_t)(r->f->wide.width - 1);
    q->flags |= Q_COVER;
    return 1;
}

static void record_background(Recorder *r) {
    Frame *f = r->f;
    const RvFrameInfo *in = &f->info;
    const int width = in->fond_width;
    if (!f->fond_version || width < 64) return;
    for (int b = 0; b < in->nbands; ++b) {
        const RvBand *band = &in->bands[b];
        double dx = 0, dy = 0;
        if (r->old && b < r->old->info.nbands && r->old->info.fond_serial == in->fond_serial) {
            const RvBand *was = &r->old->info.bands[b];
            int d = (band->phase - was->phase) % width;
            if (d > width / 2) d -= width;
            if (d < -width / 2) d += width;
            int t = (was->y - was->row) - (band->y - band->row);
            if (band->wrap && in->fond_height > 0) {
                t %= in->fond_height;
                if (t > in->fond_height / 2) t -= in->fond_height;
                if (t < -in->fond_height / 2) t += in->fond_height;
            }
            if (abs(d) <= CAMERA_CUT) dx = d + (r->old->wide.view_shift - f->wide.view_shift);
            if (abs(t) <= CAMERA_CUT) dy = t;
        }
        int y0 = band->y, y1 = band->y + band->h, row = band->row;
        const int up = (int)ceil(fabs(dy)) + 1;
        if (band->wrap) { y0 -= up; row -= up; y1 += up; }
        else if (y0 == 0) { const int k = up < row ? up : row; y0 -= k; row -= k; }
        if (!band->wrap && y1 >= RM_SCREEN_H) {
            const int spare = in->fond_height - (row + (y1 - y0));
            y1 += spare < 0 ? 0 : up < spare ? up : spare;
        }
        const int reach = (int)ceil(fabs(dx)) + 1;
        const int left = -in->left - reach, right = RM_SCREEN_W + in->right + reach;
        for (int x = left - (((band->phase + left) % 64) + 64) % 64; x < right; x += 64) {
            const int image = (((band->phase + x) % width + width) % width) / 64;
            if (!(band->images >> image & 1)) continue;
            for (int y = y0; y < y1;) {
                int at = 0;
                const int h = rv_band_span(band, in->fond_height, row + (y - y0), y1 - y, &at);
                if (!h) break;
                Quad *q = new_quad(r);
                if (!q) return;
                const int v0 = at & 255, v1 = h == 1 ? v0 : v0 + h;
                for (int i = 0; i < 4; ++i) {
                    q->x[i] = (float)(r->base + x + (i & 1) * 64);
                    q->y[i] = (float)(y + (i >> 1) * h);
                    q->u[i] = (int16_t)((i & 1) * 64);
                    q->v[i] = (int16_t)((i >> 1) ? v1 : v0);
                    q->color[i] = 0x808080u;
                }
                q->flags = Q_TEX | Q_RAW | Q_FOND;
                q->texpage = (uint16_t)(image | (at >= 256 ? 0x10 : 0) | 0x100);
                set_clip(r, q);
                shift_quad(q, dx, dy);
                y += h;
            }
        }
    }
}

/* Decode one ordering-table node. Returns zero for anything not understood. */
static int record_node(Recorder *r, const uint32_t *w, unsigned n, int move, uint64_t key) {
    for (unsigned i = 0; i < n;) {
        const uint32_t *c = w + i;
        const unsigned op = c[0] >> 24, left = n - i;
        if (op >= 0xE0u) {
            if (op == 0xE1u) r->e1 = c[0] & 0x7FFu;
            else if (op == 0xE2u) r->e2 = c[0] & 0xFFFFFu;
            else if (op == 0xE3u) { r->clip[0] = c[0] & 1023; r->clip[1] = (c[0] >> 10) & 511; }
            else if (op == 0xE4u) { r->clip[2] = c[0] & 1023; r->clip[3] = (c[0] >> 10) & 511; }
            else if (op == 0xE5u) { r->ofs_x = sext11(c[0] & 0x7FFu); r->ofs_y = sext11((c[0] >> 11) & 0x7FFu); }
            ++i;
        } else if (op < 2u) {
            ++i;
        } else if (op >= 0x20u && op < 0x40u) {
            const unsigned tex = (op >> 2) & 1u, count = (op & 8u) ? 4u : 3u, gouraud = (op >> 4) & 1u;
            const unsigned need = count * (1u + tex) + (gouraud ? count : 1u);
            if (left < need) return 0;
            Quad *q = new_quad(r);
            if (!q) return 0;
            unsigned k = 0;
            uint32_t color = 0;
            for (unsigned v = 0; v < count; ++v) {
                if (!v || gouraud) color = c[k++] & 0xFFFFFFu;
                q->color[v] = color;
                q->x[v] = (float)(sext11(c[k] & 0x7FFu) + r->ofs_x - r->f->native_x + r->base);
                q->y[v] = (float)(sext11((c[k] >> 16) & 0x7FFu) + r->ofs_y - r->f->native_y);
                ++k;
                if (tex) {
                    q->u[v] = (int16_t)(c[k] & 255u); q->v[v] = (int16_t)((c[k] >> 8) & 255u);
                    if (v == 0) q->clut = (uint16_t)(c[k] >> 16);
                    if (v == 1) { q->texpage = (uint16_t)((c[k] >> 16) & 0x1FFu); r->e1 = (r->e1 & ~0x1FFu) | q->texpage; }
                    ++k;
                }
            }
            if (count == 3u) { q->flags |= Q_TRI; q->x[3] = q->x[2]; q->y[3] = q->y[2]; }
            if (tex) q->flags |= Q_TEX | ((op & 1u) ? Q_RAW : 0);
            if (op & 2u) q->semi = (int8_t)((r->e1 >> 5) & 3u);
            if ((r->e1 & 0x200u) && (gouraud || (tex && !(op & 1u)))) q->flags |= Q_DITHER;
            q->window = r->e2;
            q->key = key ? key + ((uint64_t)i << 48) : 0;
            q->anim = r->anim; q->obj_x = (int16_t)r->obj_x; q->obj_y = (int16_t)r->obj_y;
            set_clip(r, q);
            if (is_dark(key)) q->flags |= Q_EXACT;
            if (!tex && count == 4u && !is_dark(key) && cover(r, q)) set_cover_motion(r, q, move);
            else set_motion(r, q, move);
            i += need;
        } else if (op >= 0x60u && op < 0x80u) {
            const unsigned tex = (op >> 2) & 1u, size = (op >> 3) & 3u, need = 2u + tex + (size == 0);
            if (left < need) return 0;
            const int sizes[4] = { 0, 1, 8, 16 };
            int rw = sizes[size], rh = rw;
            if (!size) { rw = (int)(c[2 + tex] & 0x3FFu); rh = (int)((c[2 + tex] >> 16) & 0x1FFu); }
            i += need;
            if (rw <= 0 || rh <= 0) continue;
            Quad *q = new_quad(r);
            if (!q) return 0;
            const int x = sext11(c[1] & 0x7FFu) + r->ofs_x - r->f->native_x + r->base;
            const int y = sext11((c[1] >> 16) & 0x7FFu) + r->ofs_y - r->f->native_y;
            const int u = tex ? (int)(c[2] & 255u) : 0, v = tex ? (int)((c[2] >> 8) & 255u) : 0;
            for (int p = 0; p < 4; ++p) {
                q->x[p] = (float)(x + (p & 1) * rw); q->y[p] = (float)(y + (p >> 1) * rh);
                if (tex) { q->u[p] = (int16_t)(u + (p & 1) * rw); q->v[p] = (int16_t)(v + (p >> 1) * rh); }
                q->color[p] = c[0] & 0xFFFFFFu;
            }
            if (tex) {
                q->flags = (uint8_t)(Q_TEX | ((op & 1u) ? Q_RAW : 0));
                q->clut = (uint16_t)(c[2] >> 16);
                q->texpage = (uint16_t)(r->e1 & 0x1FFu);
            }
            if (op & 2u) q->semi = (int8_t)((r->e1 >> 5) & 3u);
            q->window = r->e2;
            q->key = key;
            set_clip(r, q);
            if (is_dark(key)) q->flags |= Q_EXACT;
            if (!tex && !is_dark_side(key) && cover(r, q)) set_cover_motion(r, q, move);
            else set_motion(r, q, move);
        } else {
            atomic_store(&st_last_op, op);
            return 0;              /* lines, fills, transfers: native images only */
        }
    }
    return 1;
}

static void read_environment(Recorder *r, uint32_t env) {
    const int x = (int16_t)psx_mod_read_half(env), y = (int16_t)psx_mod_read_half(env + 2u);
    r->f->native_x = x; r->f->native_y = y;
    r->clip[0] = x; r->clip[1] = y;
    r->clip[2] = x + (int16_t)psx_mod_read_half(env + 4u) - 1;
    r->clip[3] = y + (int16_t)psx_mod_read_half(env + 6u) - 1;
    r->ofs_x = (int16_t)psx_mod_read_half(env + 8u);
    r->ofs_y = (int16_t)psx_mod_read_half(env + 10u);
    r->e1 = (psx_mod_read_half(env + 20u) & 0x1FFu) | (psx_mod_read_byte(env + 22u) ? 0x200u : 0u);
    r->e2 = 0;
}

static int record(Frame *f, const RvFrameInfo *info, uint32_t ot) {
    Recorder r;
    memset(&r, 0, sizeof r);
    r.f = f;
    f->count = 0;
    f->info = *info;
    f->xmap = info->xmap; f->ymap = info->ymap;
    f->fond_version = s_fond_version;
    f->world = psx_mod_read_half(RM_NUM_WORLD); f->level = psx_mod_read_half(RM_NUM_LEVEL);
    read_environment(&r, info->display + RM_D_DRAWENV);
    gpu_ws_presentation_layout(f->native_x, RM_SCREEN_W, &f->wide);
    r.base = f->wide.active ? f->wide.offset + f->wide.view_shift : 0;
    f->width = f->wide.active ? f->wide.width : RM_SCREEN_W;

    const Frame *old = s_previous;
    const int dx = info->xmap - old->xmap, dy = info->ymap - old->ymap;
    if (old->valid && old->seq + 1u == f->seq && abs(dx) <= CAMERA_CUT && abs(dy) <= CAMERA_CUT &&
        old->world == f->world && old->level == f->level && old->info.fond_serial == info->fond_serial &&
        old->native_y != f->native_y && psx_presentation_wide_compatible(&old->wide, &f->wide)) {
        r.old = old;
        f->paired = 1;
        f->prev_native_x = old->native_x; f->prev_native_y = old->native_y;
        r.view_x = old->wide.view_shift - f->wide.view_shift;
        r.cam_x = dx + r.view_x;
        r.cam_y = dy;
        index_previous(old);
    } else {
        f->paired = 0;
    }

    const uint32_t d = phys(info->display);
    const uint32_t sprites = info->sprite_arena & 0xFFFFFFu, banks = info->bank_arena & 0xFFFFFFu;
    int background_done = 0;
    uint32_t node = ot & 0x1FFFFFu, words[64];
    for (int guard = 0;; ++guard) {
        if (guard > 8192) return 0;
        const uint32_t a = 0x80000000u | node, tag = psx_mod_read_word(a);
        const unsigned n = tag >> 24;
        const int in_bank = node >= banks && node < banks + info->bank_bytes;
        if (in_bank) {
            if (!background_done) record_background(&r);
            background_done = 1;
        } else if (n) {
            if (n > 64u) return 0;
            for (unsigned i = 0; i < n; ++i) words[i] = psx_mod_read_word(a + 4u + i * 4u);
            int move = MOVE_CAMERA;
            uint64_t key = 0;
            const int poly = rv_poly_index(info->display, node);
            r.anim = 0;
            if (poly >= 0) {
                if ((uint32_t)poly >= info->mosaic_first && (uint32_t)poly < info->mosaic_end) {
                    move = MOVE_FOND; /* scrolls slower than the scenery */
                    key = 0x800000000000ull | ((uint32_t)poly - info->mosaic_first);
                }
                else if (rv_poly_is_fixed((uint32_t)poly)) move = MOVE_STILL;
                else if (s_poly_key[poly]) {
                    move = MOVE_KEY; key = s_poly_key[poly];
                    r.anim = s_poly_anim[poly] | 1u << 30; r.obj_x = s_poly_x[poly]; r.obj_y = s_poly_y[poly];
                }
            } else if (node >= sprites && node < sprites + info->sprite_bytes) {
                move = (words[0] >> 24) == 0x7Du ? MOVE_CAMERA : (words[0] >> 24) == 0x60u ? MOVE_STILL : MOVE_LAST;
            } else if (node >= d + RM_D_DARK && node < d + RM_DISPLAY_STRIDE) {
                move = MOVE_KEY;       /* the light follows Rayman, not the scenery */
                key = 0x400000000000ull | (node - d);
            } else if (node >= d + RM_D_SPRT8 && node < d + RM_D_POLY) {
                move = node >= d + RM_D_SPRT ? MOVE_FOND : MOVE_KEY; /* background sprites; weather, sparks */
                key = 0x200000000000ull | (node - d);
            }
            if (!record_node(&r, words, n, move, key)) return 0;
        }
        node = tag & 0xFFFFFFu;
        if (node == 0xFFFFFFu) break;
    }
    /* Art without retained background pixels would leave a hole. */
    if (!background_done && info->nbands) return 0;
    if (info->nbands && !f->fond_version) return 0;
    atomic_store(&st_quads, f->count);
    return 1;
}

static void on_snapshot(void *user, uint64_t version);

void rv_interp_frame(const RvFrameInfo *info, uint32_t ot) {
    if (!s_enabled) return;
    if (info->fond_serial != s_fond_serial) {
        if (s_fond_version) psx_presentation_gpu_release(s_fond_version);
        s_fond_version = psx_presentation_gpu_upload(rv_fond_pixels());
        if (s_fond_version) s_fond_serial = info->fond_serial;
    }
    int slot = -1;
    for (int i = 0; i < SLOTS && slot < 0; ++i) {
        int expected = SLOT_FREE;
        if (atomic_compare_exchange_strong(&s_slots[i].state, &expected, SLOT_BUILDING)) slot = i;
    }
    if (slot >= 0) {
        Frame *f = s_slots[slot].frame;
        f->seq = s_seq;
        f->valid = record(f, info, ot);
        if (!f->valid) { f->paired = 0; atomic_fetch_add(&st_refused, 1); }
        if (f->paired) atomic_fetch_add(&st_pairs, 1);
        /* Keep an own copy: the slot belongs to the render thread from here. */
        memcpy(s_previous, f, offsetof(Frame, quads) + (f->valid ? f->count : 0) * sizeof(Quad));
        atomic_store(&s_slots[slot].state, SLOT_SUBMITTED);
        /* An unusable record still goes through in order, so that an older
         * pair can never be mistaken for the newest one. */
        if (!psx_presentation_gpu_snapshot_async(on_snapshot, &s_slots[slot]))
            atomic_store(&s_slots[slot].state, SLOT_FREE);
    } else {
        s_previous->valid = 0;
    }
    ++s_seq;
    atomic_fetch_add(&st_frames, 1);
    memset(s_poly_key, 0, sizeof s_poly_key);
    s_object = s_part = 0;
}

/* ---- Render thread ---- */

static void free_slot(int i) {
    psx_presentation_gpu_release(s_slots[i].version);
    s_slots[i].version = 0;
    atomic_store(&s_slots[i].state, SLOT_FREE);
}

static int newest_ready(void) {
    int best = -1;
    for (int i = 0; i < SLOTS; ++i)
        if (atomic_load(&s_slots[i].state) == SLOT_READY &&
            (best < 0 || s_slots[i].frame->seq > s_slots[best].frame->seq)) best = i;
    return best;
}

static void prune(void) {
    const int keep = newest_ready();
    for (int i = 0; i < SLOTS; ++i)
        if (i != keep && !s_slots[i].pinned && atomic_load(&s_slots[i].state) == SLOT_READY) free_slot(i);
}

static void on_snapshot(void *user, uint64_t version) {
    Slot *slot = (Slot *)user;
    if (!version) { atomic_store(&slot->state, SLOT_FREE); return; }
    slot->version = version;
    slot->pinned = 0;
    atomic_store(&slot->state, SLOT_READY);
    prune();
}

/* Called as a native image is presented. It always stays the shown image;
 * this only remembers which finished frame follows it. */
static int on_present(void *user, int x, int y, int w, int h, int repeated, int crop[4]) {
    static uint64_t last_newest;
    static int last_advanced;
    (void)user; (void)repeated; (void)crop; (void)h;
    if (s_latch >= 0) s_slots[s_latch].pinned = 0;
    s_latch = -1;
    atomic_fetch_add(&st_presents, 1);
    const int i = newest_ready();
    const uint64_t newest = i >= 0 ? s_slots[i].frame->seq : 0;
    /* Only while the game shows a new image every refresh. */
    const int advanced = newest && newest == last_newest + 1u, steady = advanced && last_advanced;
    last_advanced = advanced;
    last_newest = newest;
    if (i < 0 || !steady) return 0;
    const Frame *f = s_slots[i].frame;
    if (!f->valid || !f->paired || f->width != w || f->prev_native_y != y ||
        (!f->wide.active && f->prev_native_x != x)) return 0;
    s_latch = i;
    s_slots[i].pinned = 1;
    s_latch_x = f->wide.active ? 0 : x;
    s_latch_y = y;
    atomic_fetch_add(&st_latched, 1);
    return 0;
}

static uint64_t on_prepare(void *user, double alpha) {
    (void)user;
    if (s_latch < 0 || atomic_load(&s_slots[s_latch].state) != SLOT_READY) return 0;
    const Slot *slot = &s_slots[s_latch];
    const Frame *f = slot->frame;
    double t = 2.0 * alpha - 1.0;      /* 0: image on screen, 1: the next one */
    if (t < 0) t = 0; if (t > 1) t = 1;
    const int scale = gr_scale() > 0 ? gr_scale() : 1;
    int filter = gr_texture_filter();
    if (filter < 0 || filter > 3 || filter == 2) filter = 0;
    uint32_t tris = 0, mats = 0;
    for (uint32_t i = 0; i < f->count; ++i) {
        const Quad *q = &f->quads[i];
        double x[4], y[4];
        int ix[4], iy[4];
        /* Whole output pixels: neighbours that move together stay joined. */
        const double sx = floor((q->ox[0] - q->x[0]) * (1.0 - t) * scale + 0.5) / scale;
        const double sy = floor((q->oy[0] - q->y[0]) * (1.0 - t) * scale + 0.5) / scale;
        for (int k = 0; k < 4; ++k) {
            const double ex = (q->ox[k] - q->x[k]) - (q->ox[0] - q->x[0]);
            const double ey = (q->oy[k] - q->y[k]) - (q->oy[0] - q->y[0]);
            x[k] = q->x[k] + sx + floor(ex * (1.0 - t) * scale + 0.5) / scale + s_latch_x;
            y[k] = q->y[k] + sy + floor(ey * (1.0 - t) * scale + 0.5) / scale + s_latch_y;
            if (q->flags & Q_EXACT) {   /* corners shared by differently moving pieces must agree */
                x[k] = floor((q->x[k] + (q->ox[k] - q->x[k]) * (1.0 - t)) * scale + 0.5) / scale + s_latch_x;
                y[k] = floor((q->y[k] + (q->oy[k] - q->y[k]) * (1.0 - t)) * scale + 0.5) / scale + s_latch_y;
            }
            ix[k] = (int)lround(q->x[k]); iy[k] = (int)lround(q->y[k]);
        }
        PsxPresentationMaterial m;
        memset(&m, 0, sizeof m);
        m.semi = q->semi;
        m.clip[0] = (int16_t)(q->clip[0] + s_latch_x); m.clip[2] = (int16_t)(q->clip[2] + s_latch_x);
        m.clip[1] = (int16_t)(q->clip[1] + s_latch_y); m.clip[3] = (int16_t)(q->clip[3] + s_latch_y);
        if (m.clip[3] > 511) m.clip[3] = 511;
        if (m.clip[2] > 1023) m.clip[2] = 1023;
        m.texture_window = q->window;
        m.texture_version = (q->flags & Q_FOND) ? f->fond_version : slot->version;
        if (q->flags & Q_DITHER) m.flags |= PSX_PRESENTATION_DITHER;
        if (q->flags & Q_TEX) {
            uint32_t tp = q->texpage & 0x1FFu;
            if (((tp >> 7) & 3u) == 3u) tp = (tp & ~0x180u) | 0x100u;
            m.flags |= PSX_PRESENTATION_TEXTURED | ((q->flags & Q_RAW) ? PSX_PRESENTATION_RAW_TEXTURE : 0);
            m.texpage = (uint16_t)tp;
            m.clut_x = (uint16_t)((q->clut & 0x3Fu) * 16u);
            m.clut_y = (uint16_t)((q->clut >> 6) & 0x1FFu);
            m.filter = (uint8_t)filter;
        }
        for (int p = 0; p < ((q->flags & Q_TRI) ? 1 : 2); ++p) {
            if (tris >= MAX_TRIS) return 0;
            int tx[3], ty[3], tu[3], tv[3], lim[4] = { 0, 0, 255, 255 };
            for (int k = 0; k < 3; ++k) {
                tx[k] = ix[p + k]; ty[k] = iy[p + k]; tu[k] = q->u[p + k]; tv[k] = q->v[p + k];
            }
            if (q->flags & Q_TEX) psx_uv_tri_center_sample(tx, ty, tu, tv, 0, lim);
            for (int k = 0; k < 4; ++k) m.uv_limits[k] = (uint16_t)(lim[k] < 0 ? 0 : lim[k] > 255 ? 255 : lim[k]);
            if (!mats || memcmp(&s_mats[mats - 1], &m, sizeof m)) s_mats[mats++] = m;
            PsxPresentationTriangle *o = &s_tris[tris++];
            memset(o, 0, sizeof *o);
            o->identity = tris;
            o->resource = mats - 1;
            o->flags = PSX_PRESENTATION_AFFINE_UV;
            for (int k = 0; k < 3; ++k) {
                PsxPresentationDrawVertex *v = &o->vertices[k];
                v->x = x[p + k]; v->y = y[p + k]; v->reciprocal_z = 1;
                v->uv[0] = (float)tu[k]; v->uv[1] = (float)tv[k];
                const uint32_t c = q->color[p + k] & ((q->flags & Q_COVER) ? 0xF8F8F8u : 0xFFFFFFu);
                v->color[0] = (float)(c & 255u) / 255.0f;
                v->color[1] = (float)((c >> 8) & 255u) / 255.0f;
                v->color[2] = (float)((c >> 16) & 255u) / 255.0f;
                v->color[3] = 1.0f;
            }
        }
    }
    if (!psx_presentation_gpu_render(s_tris, tris, s_mats, mats)) { atomic_fetch_add(&st_failed, 1); return 0; }
    atomic_fetch_add(&st_built, 1);
    return psx_presentation_gpu_output_version();
}

/* ---- Lifecycle ---- */

static int stats_command(const char *args, char *reply, int cap) {
    (void)args;
    return snprintf(reply, (size_t)cap,
        "frames=%llu refused=%llu pairs=%llu matched=%llu quads=%llu presents=%llu latched=%llu built=%llu failed=%llu last_op=%02llX",
        (unsigned long long)st_frames, (unsigned long long)st_refused, (unsigned long long)st_pairs,
        (unsigned long long)st_matched, (unsigned long long)st_quads, (unsigned long long)st_presents,
        (unsigned long long)st_latched, (unsigned long long)st_built, (unsigned long long)st_failed,
        (unsigned long long)st_last_op) > 0;
}

void rv_interp_deactivate(void) {
    if (!s_enabled) return;
    s_enabled = 0;
    psx_presentation_gpu_set_wide_display_rate(0);
    psx_presentation_gpu_set_native_display_rate(0);
    psx_presentation_gpu_set_display_rate(NULL);
    psx_presentation_gpu_set_provider(NULL, NULL);
    s_latch = -1;
    for (int i = 0; i < SLOTS; ++i) {
        if (atomic_load(&s_slots[i].state) == SLOT_READY) free_slot(i);
        s_slots[i].pinned = 0;
        atomic_store(&s_slots[i].state, SLOT_FREE);
    }
    if (s_fond_version) psx_presentation_gpu_release(s_fond_version);
    s_fond_version = 0;
    s_fond_serial = 0;
}

void rv_interp_restore(void) {
    s_seq += 2;                        /* never pair across a loaded state */
    if (s_previous) s_previous->valid = 0;
    memset(s_poly_key, 0, sizeof s_poly_key);
}

static int s_ready;   /* hooks and records exist */

/* Turns in-between images on or off, or changes their rate. */
int rv_interp_set_rate(const char *value) {
    if (!s_ready) return 0;
    if (!strcmp(value, "off")) {
        rv_interp_deactivate();
        return 1;
    }
    if (!s_enabled) {
        rv_interp_restore();
        s_enabled = 1;
        s_latch = -1;
        psx_presentation_gpu_set_provider(on_present, NULL);
        psx_presentation_gpu_set_display_rate(on_prepare);
        psx_presentation_gpu_set_native_display_rate(1);
        psx_presentation_gpu_set_wide_display_rate(1);
    }
    return psx_presentation_gpu_set_target_fps(strcmp(value, "display") ? atoi(value) : 0);
}

void rv_interp_activate(void) {
    static const uint32_t leaves[] = { 0x801397F4u, 0x80139B70u, 0x80139F04u };
    static const uint32_t fixed[] = { 0x8013AB14u, 0x8013E520u, 0x8013F1D8u, 0x8012ED60u, 0x8013E408u };
    char value[16];
    s_ready = 0;
    for (int i = 0; i < SLOTS; ++i)
        if (!s_slots[i].frame && !(s_slots[i].frame = (Frame *)calloc(1, sizeof(Frame)))) return;
    if (!s_previous) s_previous = (Frame *)calloc(1, sizeof(Frame));
    if (!s_tris) s_tris = (PsxPresentationTriangle *)calloc(MAX_TRIS, sizeof *s_tris);
    if (!s_mats) s_mats = (PsxPresentationMaterial *)calloc(MAX_TRIS, sizeof *s_mats);
    if (!s_previous || !s_tris || !s_mats) {
        fprintf(stderr, "rayman: frame interpolation could not allocate its records\n");
        return;
    }
    for (size_t i = 0; i < sizeof leaves / sizeof leaves[0]; ++i)
        (void)psx_mod_register_function_entry_plugin(RV_PLUGIN, leaves[i], on_sprite);
    for (size_t i = 0; i < sizeof fixed / sizeof fixed[0]; ++i)
        (void)psx_mod_register_function_entry_plugin(RV_PLUGIN, fixed[i], on_fixed);
    (void)psx_mod_register_command("rayman_interp", stats_command);
    s_ready = 1;
    if (!psx_mod_option_value(RV_PKG, RV_FEATURE, "frame-rate", value, sizeof value)) strcpy(value, "display");
    (void)rv_interp_set_rate(value);
}
