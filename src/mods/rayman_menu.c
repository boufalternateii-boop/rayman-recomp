/* Rayman's rows in the in-game menu (F10, or Select + L3): the wider view and
 * the in-between images, both changed while playing. */
#include "rayman_view.h"

#include <stdatomic.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("recomp_ui_psx_menu.h") && __has_include("psx_menu_host.h")
#define RV_HAS_MENU 1
#endif
#endif

#if defined(RV_HAS_MENU)
#include "psx_menu_host.h"
#include "recomp_ui_psx_menu.h"

static const char *const k_aspects[] = { "Fit to screen", "16:9", "21:9", "4:3 original" };
static const char *const k_aspect_values[] = { "adaptive", "16:9", "21:9", "4:3" };
static const char *const k_rates[] = { "Off", "120", "144", "165", "240", "Display rate" };
static const char *const k_rate_values[] = { "off", "120", "144", "165", "240", "display" };
static const char *const k_discs[] = { "Original", "Fast" };
static const char *const k_disc_values[] = { "original", "fast" };

static const RecompRuntimeUiItem k_rows[] = {
    { "aspect", "Display", "Widescreen", "How much of each level you see.",
      RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, k_aspects, 4, NULL },
    { "frame-rate", "Display", "Smooth motion", "Extra images between the game's own 60 per second.",
      RECOMP_RUNTIME_UI_CHOICE, 0, 5, 1, k_rates, 6, NULL },
    { "disc-speed", "System", "Disc speed", "A faster drive shortens loading. Music and videos keep their speed.",
      RECOMP_RUNTIME_UI_CHOICE, 0, 1, 1, k_discs, 2, NULL },
};
static const struct Choice { const char *option; const char *const *values; int count; } k_choices[] = {
    { "aspect", k_aspect_values, 4 },
    { "frame-rate", k_rate_values, 6 },
    { "disc-speed", k_disc_values, 2 },
};
enum { ROWS = 3 };
static atomic_int s_value[ROWS], s_ready;

static int row_of(const char *key) {
    for (int i = 0; i < ROWS; ++i)
        if (!strcmp(k_choices[i].option, key)) return i;
    return -1;
}

static int row_get(const char *key, int *value) {
    const int row = row_of(key);
    if (row < 0) return 0;
    *value = atomic_load(&s_value[row]);
    return 1;
}

static int row_set(const struct PsxMenuHost *host, const char *key, int value) {
    const int row = row_of(key);
    if (row < 0 || value < 0 || value >= k_choices[row].count || !host->mod_set) return 0;
    if (!host->mod_set(RV_PKG, RV_FEATURE, key, k_choices[row].values[value])) return 0;
    atomic_store(&s_value[row], value);
    return 1;
}

static int row_enabled(const char *key) { (void)key; return atomic_load(&s_ready); }

static const RecompUiPsxMenuTitle k_menu = { "Settings", k_rows, ROWS, row_get, row_set, row_enabled };

void rv_menu_register(void) {
    recomp_ui_psx_menu_set_title(&k_menu);
    (void)psx_menu_set_provider(recomp_ui_psx_menu_provider());
}
void rv_menu_ready(int ready) { atomic_store(&s_ready, ready); }
void rv_menu_note(const char *option, const char *value) {
    const int row = row_of(option);
    for (int i = 0; row >= 0 && i < k_choices[row].count; ++i)
        if (!strcmp(k_choices[row].values[i], value)) atomic_store(&s_value[row], i);
}
#else
void rv_menu_register(void) {}
void rv_menu_ready(int ready) { (void)ready; }
void rv_menu_note(const char *option, const char *value) { (void)option; (void)value; }
#endif
