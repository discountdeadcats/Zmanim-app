/*
 * main.c — Zmanim Pebble App
 *
 * The phone (src/pkjs/index.js) owns all settings and location logic. It
 * fetches zmanim itself on startup, after the settings page closes, and when
 * the watch asks for a refresh (at midnight). The watch only displays data,
 * persists it for the current day, and sends pin / unpin requests.
 *
 * Message keys come from package.json (pebble.messageKeys) and are used here
 * as MESSAGE_KEY_*. Never hard-code key numbers.
 *
 * Icon resources: see the IMG_ICON_* entries in package.json.
 */

#include <pebble.h>
#include "message_keys.auto.h"

/* -------------------------------------------------------------------------
 * Constants
 * ---------------------------------------------------------------------- */

#define NUM_ZMANIM         20
#define IDX_DAY_START      0     /* Alot HaShachar                          */
#define IDX_DAY_END        19    /* "Shabat / YT End" = the selected tzeit  */
#define HEADER_HEIGHT      42
#define ROW_HEIGHT         34
#define MSG_BUF_SIZE       512

#define PERSIST_PINS       3
#define PERSIST_ZMAN_BASE  5     /* keys 5..24 */
#define PERSIST_DATE       100   /* yyyymmdd the stored times belong to */

#define TIME_STR_LEN       6     /* "HH:MM\0" */

/* Row layout (rectangular platforms) */
#define NAME_X             24
#define TIME_W             48
#define PIN_MARGIN         8

/* -------------------------------------------------------------------------
 * Zmanim metadata
 * ---------------------------------------------------------------------- */

typedef enum {
  ICON_DAWN = 0,
  ICON_SUNRISE,
  ICON_CLOCK,
  ICON_MIDDAY,
  ICON_PRAYER,
  ICON_SUNSET,
  ICON_TWILIGHT,
  ICON_STARS,
  ICON_COUNT
} ZmanIconId;

typedef struct {
  const char  *display_name;
  const char  *api_key;      /* sent to the phone for pinning; must be unique */
  ZmanIconId   icon_id;
} ZmanInfo;

static const ZmanInfo ZMAN_INFO[NUM_ZMANIM] = {
  { "Alot HaShachar",        "alotHaShachar",    ICON_DAWN     },
  { "Misheyakir",            "misheyakir",        ICON_DAWN     },
  { "Misheyakir Machmir",    "misheyakirMachmir", ICON_DAWN     },
  { "Netz (Sunrise)",        "sunrise",           ICON_SUNRISE  },
  { "Sof Zman Shema (Gra)",  "sofZmanShma",       ICON_CLOCK    },
  { "Sof Zman Shema (MGA)",  "sofZmanShmaMGA",    ICON_CLOCK    },
  { "Sof Zman Tfilla (Gra)", "sofZmanTfilla",     ICON_CLOCK    },
  { "Sof Zman Tfilla (MGA)", "sofZmanTfillaMGA",  ICON_CLOCK    },
  { "Chatzot",               "chatzot",           ICON_MIDDAY   },
  { "Mincha Gedola",         "minchaGedola",      ICON_PRAYER   },
  { "Mincha Ketana",         "minchaKetana",      ICON_PRAYER   },
  { "Plag HaMincha",         "plagHaMincha",      ICON_PRAYER   },
  { "Shkia (Sunset)",        "sunset",            ICON_SUNSET   },
  { "Bein Hashmashot",       "beinHaShmashos",    ICON_TWILIGHT },
  { "Tzeit 7.083\xc2\xb0",   "tzeit7083deg",      ICON_STARS    },
  { "Tzeit 8.5\xc2\xb0",     "tzeit85deg",        ICON_STARS    },
  { "Tzeit 42 min",          "tzeit42min",        ICON_STARS    },
  { "Tzeit 50 min",          "tzeit50min",        ICON_STARS    },
  { "Tzeit 72 min",          "tzeit72min",        ICON_STARS    },
  { "Shabat / YT End",       "tzeitSelected",     ICON_STARS    },
};

static const uint32_t ICON_RESOURCE_IDS[ICON_COUNT] = {
  RESOURCE_ID_IMG_ICON_DAWN,
  RESOURCE_ID_IMG_ICON_SUNRISE,
  RESOURCE_ID_IMG_ICON_CLOCK,
  RESOURCE_ID_IMG_ICON_MIDDAY,
  RESOURCE_ID_IMG_ICON_PRAYER,
  RESOURCE_ID_IMG_ICON_SUNSET,
  RESOURCE_ID_IMG_ICON_TWILIGHT,
  RESOURCE_ID_IMG_ICON_STARS,
};

/*
 * Inbound message key for each zman, same order as ZMAN_INFO. Filled at
 * runtime because MESSAGE_KEY_* may be variables rather than constants.
 */
static uint32_t s_zman_keys[NUM_ZMANIM];

static void prv_init_keys(void) {
  s_zman_keys[0]  = MESSAGE_KEY_ALOT_HASHACHAR;
  s_zman_keys[1]  = MESSAGE_KEY_MISHEYAKIR;
  s_zman_keys[2]  = MESSAGE_KEY_MISHEYAKIR_MACHMIR;
  s_zman_keys[3]  = MESSAGE_KEY_SUNRISE;
  s_zman_keys[4]  = MESSAGE_KEY_SOF_ZMAN_SHMA_GRA;
  s_zman_keys[5]  = MESSAGE_KEY_SOF_ZMAN_SHMA_MGA;
  s_zman_keys[6]  = MESSAGE_KEY_SOF_ZMAN_TFILLA_GRA;
  s_zman_keys[7]  = MESSAGE_KEY_SOF_ZMAN_TFILLA_MGA;
  s_zman_keys[8]  = MESSAGE_KEY_CHATZOT;
  s_zman_keys[9]  = MESSAGE_KEY_MINCHA_GEDOLA;
  s_zman_keys[10] = MESSAGE_KEY_MINCHA_KETANA;
  s_zman_keys[11] = MESSAGE_KEY_PLAG_HAMINCHA;
  s_zman_keys[12] = MESSAGE_KEY_SUNSET;
  s_zman_keys[13] = MESSAGE_KEY_BEIN_HASHMASHOT;
  s_zman_keys[14] = MESSAGE_KEY_TZEIT_7083;
  s_zman_keys[15] = MESSAGE_KEY_TZEIT_8500;
  s_zman_keys[16] = MESSAGE_KEY_TZEIT_42MIN;
  s_zman_keys[17] = MESSAGE_KEY_TZEIT_50MIN;
  s_zman_keys[18] = MESSAGE_KEY_TZEIT_72MIN;
  s_zman_keys[19] = MESSAGE_KEY_TZEIT;
}

/* -------------------------------------------------------------------------
 * App state
 * ---------------------------------------------------------------------- */

static char     s_zman_times[NUM_ZMANIM][TIME_STR_LEN];
static uint32_t s_pin_mask = 0;

/* Index of the next upcoming zman (-1 if none) */
static int      s_next_zman_idx = -1;

/* True once the selection has been moved to the next zman after data loaded */
static bool     s_selection_initialized = false;

static GBitmap *s_icons[ICON_COUNT];

static Window *s_main_window;

#ifdef PBL_ROUND
static Layer *s_round_layer    = NULL;
static int    s_round_selected = 0;
#else
static Layer     *s_header_layer = NULL;
static MenuLayer *s_menu_layer   = NULL;

#define MARQUEE_DELAY_MS     2000
#define MARQUEE_INTERVAL_MS  50
#define MARQUEE_STEP_PX      2

static int       s_marquee_row     = -1;
static int       s_marquee_offset  = 0;
static AppTimer *s_marquee_timer   = NULL;
static bool      s_marquee_started = false;
static bool      s_marquee_at_end  = false;
#endif

static void prv_refresh_ui(void) {
#ifdef PBL_ROUND
  if (s_round_layer) { layer_mark_dirty(s_round_layer); }
#else
  if (s_header_layer) { layer_mark_dirty(s_header_layer); }
  if (s_menu_layer)   { menu_layer_reload_data(s_menu_layer); }
#endif
}

/* -------------------------------------------------------------------------
 * Time helpers
 * ---------------------------------------------------------------------- */

static bool prv_is_digit(char c) { return c >= '0' && c <= '9'; }

/* "HH:MM" -> minutes since midnight, or -1 for "--:--" / malformed */
static int prv_hhmm_to_minutes(const char *s) {
  if (!s || !prv_is_digit(s[0]) || !prv_is_digit(s[1]) || s[2] != ':' ||
      !prv_is_digit(s[3]) || !prv_is_digit(s[4])) {
    return -1;
  }
  int h = (s[0] - '0') * 10 + (s[1] - '0');
  int m = (s[3] - '0') * 10 + (s[4] - '0');
  if (h > 23 || m > 59) { return -1; }
  return h * 60 + m;
}

static int prv_now_minutes(void) {
  time_t now = time(NULL);
  struct tm *t = localtime(&now);
  return t->tm_hour * 60 + t->tm_min;
}

static int prv_today_code(void) {
  time_t now = time(NULL);
  struct tm *t = localtime(&now);
  return (t->tm_year + 1900) * 10000 + (t->tm_mon + 1) * 100 + t->tm_mday;
}

static void prv_clear_times(void) {
  for (int i = 0; i < NUM_ZMANIM; i++) {
    memcpy(s_zman_times[i], "--:--", TIME_STR_LEN);  /* 5 chars + NUL */
  }
}

#ifndef PBL_ROUND
static bool prv_any_loaded(void) {
  for (int i = 0; i < NUM_ZMANIM; i++) {
    if (prv_hhmm_to_minutes(s_zman_times[i]) >= 0) { return true; }
  }
  return false;
}
#endif

/*
 * Next upcoming zman = the one with the smallest time later than now.
 * The list is not in chronological order (e.g. MGA times come before Gra),
 * so scanning for the first match would be wrong.
 */
static void prv_update_next_zman(void) {
  int now  = prv_now_minutes();
  int best = 24 * 60;
  s_next_zman_idx = -1;
  for (int i = 0; i < NUM_ZMANIM; i++) {
    int t = prv_hhmm_to_minutes(s_zman_times[i]);
    if (t > now && t < best) {
      best = t;
      s_next_zman_idx = i;
    }
  }
}

static bool prv_zman_passed(int i) {
  int t = prv_hhmm_to_minutes(s_zman_times[i]);
  if (t < 0) { return false; }
  return t <= prv_now_minutes();
}

/* Move the selection to the next zman, once, after data is available */
static void prv_select_next_once(void) {
  if (s_selection_initialized || s_next_zman_idx < 0) { return; }
#ifdef PBL_ROUND
  s_round_selected = s_next_zman_idx;
  s_selection_initialized = true;
#else
  if (s_menu_layer) {
    menu_layer_set_selected_index(s_menu_layer, MenuIndex(0, s_next_zman_idx),
                                  MenuRowAlignCenter, false);
    s_selection_initialized = true;
  }
#endif
}

/* -------------------------------------------------------------------------
 * Persistence
 * ---------------------------------------------------------------------- */

static void prv_load_persist(void) {
  prv_clear_times();

  if (persist_exists(PERSIST_PINS)) {
    s_pin_mask = (uint32_t)persist_read_int(PERSIST_PINS);
  }

  /* Stored times are only valid on the day they were fetched */
  if (persist_exists(PERSIST_DATE) &&
      persist_read_int(PERSIST_DATE) == prv_today_code()) {
    for (int i = 0; i < NUM_ZMANIM; i++) {
      if (persist_exists(PERSIST_ZMAN_BASE + i)) {
        persist_read_string(PERSIST_ZMAN_BASE + i, s_zman_times[i], TIME_STR_LEN);
        s_zman_times[i][TIME_STR_LEN - 1] = '\0';
      }
    }
  }
}

static void prv_save_zman(int i) {
  persist_write_string(PERSIST_ZMAN_BASE + i, s_zman_times[i]);
}

/* -------------------------------------------------------------------------
 * Pin helpers
 * ---------------------------------------------------------------------- */

static bool prv_is_pinned(int i) { return (s_pin_mask & (1u << i)) != 0; }

static void prv_set_pinned(int i, bool pin) {
  if (pin) { s_pin_mask |=  (1u << i); }
  else     { s_pin_mask &= ~(1u << i); }
  persist_write_int(PERSIST_PINS, (int32_t)s_pin_mask);
}

/* -------------------------------------------------------------------------
 * AppMessage — outbound
 * ---------------------------------------------------------------------- */

/* Ask the phone to refetch. It uses its own saved settings and location. */
static void prv_request_zmanim(void) {
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) { return; }
  dict_write_uint8(iter, MESSAGE_KEY_FETCH_ZMANIM, 1);
  app_message_outbox_send();
}

/* Returns true only if the message was queued for sending */
static bool prv_send_pin_action(int i, bool pin) {
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) { return false; }
  dict_write_uint8(iter,   MESSAGE_KEY_PIN_ACTION, pin ? 1 : 0);
  dict_write_cstring(iter, MESSAGE_KEY_PIN_KEY,    ZMAN_INFO[i].api_key);
  dict_write_cstring(iter, MESSAGE_KEY_PIN_NAME,   ZMAN_INFO[i].display_name);
  return app_message_outbox_send() == APP_MSG_OK;
}

static void prv_toggle_pin(int i) {
  /* Nothing to pin if this zman has no time yet */
  if (prv_hhmm_to_minutes(s_zman_times[i]) < 0) {
    vibes_short_pulse();
    return;
  }
  bool now_pinned = !prv_is_pinned(i);
  if (!prv_send_pin_action(i, now_pinned)) {
    vibes_short_pulse();   /* outbox busy; state unchanged */
    return;
  }
  prv_set_pinned(i, now_pinned);
  prv_refresh_ui();
}

/* -------------------------------------------------------------------------
 * AppMessage — inbound
 * ---------------------------------------------------------------------- */

/* Read a numeric tuple regardless of the width the phone used */
static int32_t prv_tuple_to_int(const Tuple *t) {
  switch (t->length) {
    case 1:  return (t->type == TUPLE_INT) ? t->value->int8  : t->value->uint8;
    case 2:  return (t->type == TUPLE_INT) ? t->value->int16 : t->value->uint16;
    default: return (t->type == TUPLE_INT) ? t->value->int32
                                           : (int32_t)t->value->uint32;
  }
}

static int prv_zman_index_for_key(uint32_t key) {
  for (int i = 0; i < NUM_ZMANIM; i++) {
    if (s_zman_keys[i] == key) { return i; }
  }
  return -1;
}

static int prv_zman_index_for_api_key(const char *api_key) {
  for (int i = 0; i < NUM_ZMANIM; i++) {
    if (strcmp(ZMAN_INFO[i].api_key, api_key) == 0) { return i; }
  }
  return -1;
}

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  /*
   * The phone reports a failed pin / unpin: roll back the toggle we made when
   * we queued the request.
   */
  Tuple *res_t = dict_find(iter, MESSAGE_KEY_PIN_RESULT);
  Tuple *key_t = dict_find(iter, MESSAGE_KEY_PIN_KEY);
  Tuple *act_t = dict_find(iter, MESSAGE_KEY_PIN_ACTION);
  if (res_t && key_t && act_t && key_t->type == TUPLE_CSTRING &&
      prv_tuple_to_int(res_t) == 0) {
    int idx = prv_zman_index_for_api_key(key_t->value->cstring);
    if (idx >= 0) {
      bool attempted_pin = (prv_tuple_to_int(act_t) == 1);
      prv_set_pinned(idx, !attempted_pin);
      vibes_short_pulse();
      prv_refresh_ui();
    }
    return;
  }

  /* Zmanim times */
  bool got_zman = false;
  for (Tuple *t = dict_read_first(iter); t; t = dict_read_next(iter)) {
    int idx = prv_zman_index_for_key(t->key);
    if (idx < 0 || t->type != TUPLE_CSTRING) { continue; }
    strncpy(s_zman_times[idx], t->value->cstring, TIME_STR_LEN - 1);
    s_zman_times[idx][TIME_STR_LEN - 1] = '\0';
    prv_save_zman(idx);
    got_zman = true;
  }

  if (got_zman) {
    persist_write_int(PERSIST_DATE, prv_today_code());
    prv_update_next_zman();
    prv_select_next_once();
    prv_refresh_ui();
  }
}

static void prv_inbox_dropped(AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "inbox dropped: %d", (int)reason);
}

static void prv_outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "outbox failed: %d", (int)reason);
}

/* -------------------------------------------------------------------------
 * Icons
 * ---------------------------------------------------------------------- */

static void prv_load_icons(void) {
  for (int i = 0; i < ICON_COUNT; i++) {
    s_icons[i] = gbitmap_create_with_resource(ICON_RESOURCE_IDS[i]);
  }
}

static void prv_unload_icons(void) {
  for (int i = 0; i < ICON_COUNT; i++) {
    if (s_icons[i]) {
      gbitmap_destroy(s_icons[i]);
      s_icons[i] = NULL;
    }
  }
}

#ifndef PBL_ROUND
/* =========================================================================
 * RECTANGULAR UI (aplite, basalt, diorite, emery, flint)
 * ========================================================================= */

static int prv_name_width(int total_width) {
  return total_width - NAME_X - TIME_W - PIN_MARGIN;
}

static GColor prv_row_bg(bool selected, bool is_next) {
  if (selected) {
#ifdef PBL_COLOR
    return GColorBlue;
#else
    return GColorBlack;
#endif
  }
  return is_next ? GColorDarkGray : GColorWhite;
}

/* ---- Header ---- */

static void prv_header_draw(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);

  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  time_t now    = time(NULL);
  struct tm *lt = localtime(&now);
  char time_buf[8];
  strftime(time_buf, sizeof(time_buf), clock_is_24h_style() ? "%H:%M" : "%l:%M", lt);

  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, time_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
    GRect(4, 2, bounds.size.w - 8, 28),
    GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  char next_buf[48];
  if (s_next_zman_idx >= 0) {
    snprintf(next_buf, sizeof(next_buf), "Next: %s %s",
             ZMAN_INFO[s_next_zman_idx].display_name,
             s_zman_times[s_next_zman_idx]);
  } else if (!prv_any_loaded()) {
    snprintf(next_buf, sizeof(next_buf), "Fetching zmanim...");
  } else {
    snprintf(next_buf, sizeof(next_buf), "No more zmanim today");
  }

  graphics_context_set_text_color(ctx, GColorLightGray);
  graphics_draw_text(ctx, next_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_14),
    GRect(4, 26, bounds.size.w - 8, 16),
    GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_draw_line(ctx, GPoint(0, bounds.size.h - 1),
                          GPoint(bounds.size.w, bounds.size.h - 1));
}

/* ---- Marquee (scroll long names on the selected row) ---- */

static void prv_marquee_stop(void) {
  if (s_marquee_timer) {
    app_timer_cancel(s_marquee_timer);
    s_marquee_timer = NULL;
  }
  s_marquee_row     = -1;
  s_marquee_offset  = 0;
  s_marquee_started = false;
  s_marquee_at_end  = false;
}

static void prv_marquee_tick(void *context);

static void prv_marquee_schedule(uint32_t delay_ms) {
  if (s_marquee_timer) { app_timer_cancel(s_marquee_timer); }
  s_marquee_timer = app_timer_register(delay_ms, prv_marquee_tick, NULL);
}

static void prv_marquee_tick(void *context) {
  s_marquee_timer = NULL;
  if (s_marquee_row < 0 || !s_menu_layer) { return; }

  Layer *menu_root = menu_layer_get_layer(s_menu_layer);

  if (s_marquee_at_end) {
    /* Held at the end long enough: jump back to the start and pause again */
    s_marquee_at_end  = false;
    s_marquee_started = false;
    s_marquee_offset  = 0;
    layer_mark_dirty(menu_root);
    prv_marquee_schedule(MARQUEE_DELAY_MS);
    return;
  }

  GRect mb = layer_get_bounds(menu_root);
  GSize sz = graphics_text_layout_get_content_size(
    ZMAN_INFO[s_marquee_row].display_name,
    fonts_get_system_font(FONT_KEY_GOTHIC_18),
    GRect(0, 0, 400, 24),
    GTextOverflowModeWordWrap, GTextAlignmentLeft);
  int max_offset = sz.w - prv_name_width(mb.size.w) + 4;

  /* Name fits: nothing to scroll, and no more timer wakeups */
  if (max_offset <= 0) { return; }

  s_marquee_started = true;
  s_marquee_offset += MARQUEE_STEP_PX;
  if (s_marquee_offset >= max_offset) {
    s_marquee_offset = max_offset;
    s_marquee_at_end = true;
    layer_mark_dirty(menu_root);
    prv_marquee_schedule(MARQUEE_DELAY_MS);
    return;
  }
  layer_mark_dirty(menu_root);
  prv_marquee_schedule(MARQUEE_INTERVAL_MS);
}

/* ---- MenuLayer callbacks ---- */

static void prv_menu_selection_changed(MenuLayer *ml, MenuIndex new_idx,
                                       MenuIndex old_idx, void *ctx) {
  prv_marquee_stop();
  s_marquee_row = (int)new_idx.row;
  prv_marquee_schedule(MARQUEE_DELAY_MS);
}

static uint16_t prv_menu_num_sections(MenuLayer *ml, void *ctx) { return 1; }

static uint16_t prv_menu_num_rows(MenuLayer *ml, uint16_t section, void *ctx) {
  return NUM_ZMANIM;
}

static int16_t prv_menu_row_height(MenuLayer *ml, MenuIndex *idx, void *ctx) {
  return ROW_HEIGHT;
}

static void prv_menu_draw_row(GContext *ctx, const Layer *cell, MenuIndex *idx, void *context) {
  int i = idx->row;
  GRect bounds = layer_get_bounds(cell);

  bool passed      = prv_zman_passed(i);
  bool is_next     = (i == s_next_zman_idx);
  bool is_selected = menu_layer_is_index_selected(s_menu_layer, idx);
  bool scrolling   = is_selected && s_marquee_started && (i == s_marquee_row);

  int name_w = prv_name_width(bounds.size.w);
  int text_y = (ROW_HEIGHT - 16) / 2;

  /* Background */
  if (is_next && !is_selected) {
    graphics_context_set_fill_color(ctx, GColorDarkGray);
    graphics_fill_rect(ctx, bounds, 0, GCornerNone);
  }

  /* Text color */
  GColor text_color;
  if (is_selected) {
    text_color = GColorWhite;
  } else if (passed) {
#ifdef PBL_COLOR
    text_color = GColorLightGray;
#else
    text_color = GColorDarkGray;
#endif
  } else if (is_next) {
    text_color = GColorWhite;
  } else {
    text_color = GColorBlack;
  }
  graphics_context_set_text_color(ctx, text_color);

  /* Name */
  if (scrolling) {
    graphics_draw_text(ctx, ZMAN_INFO[i].display_name,
      fonts_get_system_font(FONT_KEY_GOTHIC_18),
      GRect(NAME_X - s_marquee_offset, text_y, name_w + s_marquee_offset, 16),
      GTextOverflowModeFill, GTextAlignmentLeft, NULL);
    /* Cover the icon strip so scrolled text does not run under the icon */
    graphics_context_set_fill_color(ctx, prv_row_bg(is_selected, is_next));
    graphics_fill_rect(ctx, GRect(0, 0, NAME_X, ROW_HEIGHT), 0, GCornerNone);
  } else {
    graphics_draw_text(ctx, ZMAN_INFO[i].display_name,
      fonts_get_system_font(FONT_KEY_GOTHIC_18),
      GRect(NAME_X, text_y, name_w, 16),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  }

  /* Icon (skipped for passed zmanim unless selected) */
  GBitmap *icon = s_icons[ZMAN_INFO[i].icon_id];
  if (icon && (!passed || is_selected)) {
    graphics_context_set_compositing_mode(ctx, GCompOpAnd);
    graphics_draw_bitmap_in_rect(ctx, icon, GRect(4, (ROW_HEIGHT - 16) / 2, 16, 16));
    graphics_context_set_compositing_mode(ctx, GCompOpAssign);
  }

  /* Time */
  graphics_draw_text(ctx, s_zman_times[i],
    fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
    GRect(bounds.size.w - TIME_W - PIN_MARGIN, text_y, TIME_W, 16),
    GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);

  /* Pin indicator: small filled dot at the right edge */
  if (prv_is_pinned(i)) {
    graphics_context_set_fill_color(ctx, text_color);
    graphics_fill_circle(ctx, GPoint(bounds.size.w - 5, ROW_HEIGHT / 2), 3);
  }
}

static void prv_menu_select(MenuLayer *ml, MenuIndex *idx, void *ctx) {
  prv_toggle_pin(idx->row);
}

/* ---- Window lifecycle ---- */

static void prv_window_load(Window *window) {
  Layer *root   = window_get_root_layer(window);
  GRect  bounds = layer_get_bounds(root);

  s_header_layer = layer_create(GRect(0, 0, bounds.size.w, HEADER_HEIGHT));
  layer_set_update_proc(s_header_layer, prv_header_draw);
  layer_add_child(root, s_header_layer);

  s_menu_layer = menu_layer_create(GRect(0, HEADER_HEIGHT,
                                         bounds.size.w,
                                         bounds.size.h - HEADER_HEIGHT));
  menu_layer_set_callbacks(s_menu_layer, NULL, (MenuLayerCallbacks){
    .get_num_sections  = prv_menu_num_sections,
    .get_num_rows      = prv_menu_num_rows,
    .get_cell_height   = prv_menu_row_height,
    .draw_row          = prv_menu_draw_row,
    .select_click      = prv_menu_select,
    .selection_changed = prv_menu_selection_changed,
  });
  menu_layer_set_click_config_onto_window(s_menu_layer, window);

#ifdef PBL_COLOR
  menu_layer_set_normal_colors(s_menu_layer,    GColorWhite, GColorBlack);
  menu_layer_set_highlight_colors(s_menu_layer, GColorBlue,  GColorWhite);
#endif

  layer_add_child(root, menu_layer_get_layer(s_menu_layer));

  prv_load_icons();
  prv_update_next_zman();
  prv_select_next_once();
}

static void prv_window_unload(Window *window) {
  prv_marquee_stop();
  prv_unload_icons();
  menu_layer_destroy(s_menu_layer);
  layer_destroy(s_header_layer);
  s_menu_layer   = NULL;
  s_header_layer = NULL;
}

#else /* PBL_ROUND */
/* =========================================================================
 * ROUND UI (chalk / gabbro)
 *
 * UP/DOWN moves the selector around the arc. The arc spans the halachic day
 * from alot hashachar to the selected tzeit. The selected zman's icon, name
 * and time are shown in the centre. SELECT pins / unpins it.
 * ========================================================================= */

#define ARC_START_DEG   210   /* alot hashachar position */
#define ARC_SWEEP_DEG   300   /* total arc span          */
#define DOT_RADIUS_SM   4
#define DOT_RADIUS_LG   7
#define DOT_RADIUS_NEXT 5

/* Zman index -> angle in degrees (0 = 12 o'clock, clockwise) */
static int prv_round_zman_angle_deg(int idx) {
  int day_start = prv_hhmm_to_minutes(s_zman_times[IDX_DAY_START]);
  int day_end   = prv_hhmm_to_minutes(s_zman_times[IDX_DAY_END]);
  int zman_t    = prv_hhmm_to_minutes(s_zman_times[idx]);

  int sweep;
  if (day_start < 0 || day_end <= day_start || zman_t < 0) {
    sweep = idx * ARC_SWEEP_DEG / (NUM_ZMANIM - 1);   /* not loaded: spread evenly */
  } else {
    sweep = (zman_t - day_start) * ARC_SWEEP_DEG / (day_end - day_start);
    if (sweep < 0)             { sweep = 0; }
    if (sweep > ARC_SWEEP_DEG) { sweep = ARC_SWEEP_DEG; }
  }
  return ARC_START_DEG + sweep;
}

static GPoint prv_round_angle_to_point(int deg, int radius, GPoint center) {
  deg %= 360;
  int32_t angle = (int32_t)deg * TRIG_MAX_ANGLE / 360;
  int x = center.x + (int)(radius * sin_lookup(angle) / TRIG_MAX_RATIO);
  int y = center.y - (int)(radius * cos_lookup(angle) / TRIG_MAX_RATIO);
  return GPoint(x, y);
}

static void prv_round_layer_draw(Layer *layer, GContext *ctx) {
  GRect  bounds = layer_get_bounds(layer);
  GPoint center = grect_center_point(&bounds);
  int    radius = (bounds.size.w / 2) - 10;

  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  /* Base track */
  int32_t start_angle = (int32_t)ARC_START_DEG * TRIG_MAX_ANGLE / 360;
  int32_t end_angle   = (int32_t)(ARC_START_DEG + ARC_SWEEP_DEG) * TRIG_MAX_ANGLE / 360;
  GRect arc_rect = GRect(center.x - radius, center.y - radius, radius * 2, radius * 2);

  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_arc(ctx, arc_rect, GOvalScaleModeFitCircle, start_angle, end_angle);

  /* Progress arc: alot -> now */
  int now_min   = prv_now_minutes();
  int day_start = prv_hhmm_to_minutes(s_zman_times[IDX_DAY_START]);
  int day_end   = prv_hhmm_to_minutes(s_zman_times[IDX_DAY_END]);
  if (day_start >= 0 && day_end > day_start && now_min > day_start) {
    int progress_deg = (now_min - day_start) * ARC_SWEEP_DEG / (day_end - day_start);
    if (progress_deg > ARC_SWEEP_DEG) { progress_deg = ARC_SWEEP_DEG; }
    int32_t prog_end = (int32_t)(ARC_START_DEG + progress_deg) * TRIG_MAX_ANGLE / 360;

    graphics_context_set_stroke_color(ctx, GColorWhite);
    graphics_context_set_stroke_width(ctx, 3);
    graphics_draw_arc(ctx, arc_rect, GOvalScaleModeFitCircle, start_angle, prog_end);
  }

  /* Dots */
  for (int i = 0; i < NUM_ZMANIM; i++) {
    int    deg    = prv_round_zman_angle_deg(i);
    GPoint pt     = prv_round_angle_to_point(deg, radius, center);
    bool   passed = prv_zman_passed(i);
    bool   is_sel = (i == s_round_selected);
    bool   is_nxt = (i == s_next_zman_idx);
    int    dot_r;

    if (is_sel) {
      dot_r = DOT_RADIUS_LG;
      graphics_context_set_fill_color(ctx, GColorCyan);
      graphics_fill_circle(ctx, pt, dot_r);
      graphics_context_set_stroke_color(ctx, GColorWhite);
      graphics_context_set_stroke_width(ctx, 1);
      graphics_draw_circle(ctx, pt, dot_r);
    } else if (is_nxt) {
      dot_r = DOT_RADIUS_NEXT;
      graphics_context_set_fill_color(ctx, GColorWhite);
      graphics_fill_circle(ctx, pt, dot_r);
    } else if (passed) {
      dot_r = DOT_RADIUS_SM;
      graphics_context_set_fill_color(ctx, GColorDarkGray);
      graphics_fill_circle(ctx, pt, dot_r);
    } else {
      dot_r = DOT_RADIUS_SM;
      graphics_context_set_fill_color(ctx, GColorLightGray);
      graphics_fill_circle(ctx, pt, dot_r);
    }

    /* Pin indicator: yellow ring around the dot */
    if (prv_is_pinned(i)) {
      graphics_context_set_stroke_color(ctx, GColorYellow);
      graphics_context_set_stroke_width(ctx, 1);
      graphics_draw_circle(ctx, pt, dot_r + 3);
    }
  }

  /* Centre display */
  int sel = s_round_selected;

  GBitmap *icon = s_icons[ZMAN_INFO[sel].icon_id];
  if (icon) {
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_circle(ctx, GPoint(center.x, center.y - 30), 12);
    graphics_context_set_compositing_mode(ctx, GCompOpAnd);
    graphics_draw_bitmap_in_rect(ctx, icon, GRect(center.x - 8, center.y - 38, 16, 16));
    graphics_context_set_compositing_mode(ctx, GCompOpAssign);
  }

  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, ZMAN_INFO[sel].display_name,
    fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
    GRect(center.x - 70, center.y - 10, 140, 22),
    GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  graphics_context_set_text_color(ctx, prv_zman_passed(sel) ? GColorLightGray : GColorWhite);
  graphics_draw_text(ctx, s_zman_times[sel],
    fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
    GRect(center.x - 50, center.y + 12, 100, 28),
    GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  if (prv_is_pinned(sel)) {
    graphics_context_set_text_color(ctx, GColorYellow);
    graphics_draw_text(ctx, "Pinned",
      fonts_get_system_font(FONT_KEY_GOTHIC_14),
      GRect(center.x - 40, center.y + 40, 80, 16),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }

  /* Current time, top of screen */
  time_t now_t  = time(NULL);
  struct tm *lt = localtime(&now_t);
  char time_buf[8];
  strftime(time_buf, sizeof(time_buf), clock_is_24h_style() ? "%H:%M" : "%l:%M", lt);
  graphics_context_set_text_color(ctx, GColorLightGray);
  graphics_draw_text(ctx, time_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_14),
    GRect(center.x - 30, 6, 60, 16),
    GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
}

/* ---- Click handlers ---- */

static void prv_round_up_click(ClickRecognizerRef recognizer, void *ctx) {
  s_round_selected = (s_round_selected - 1 + NUM_ZMANIM) % NUM_ZMANIM;
  prv_refresh_ui();
}

static void prv_round_down_click(ClickRecognizerRef recognizer, void *ctx) {
  s_round_selected = (s_round_selected + 1) % NUM_ZMANIM;
  prv_refresh_ui();
}

static void prv_round_select_click(ClickRecognizerRef recognizer, void *ctx) {
  prv_toggle_pin(s_round_selected);
}

static void prv_round_click_config(void *ctx) {
  /* Repeating subscribe also fires on the first press, so hold-to-scroll
   * needs no separate single-click subscription. */
  window_single_repeating_click_subscribe(BUTTON_ID_UP,   200, prv_round_up_click);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 200, prv_round_down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_round_select_click);
}

/* ---- Window lifecycle ---- */

static void prv_round_window_load(Window *window) {
  Layer *root   = window_get_root_layer(window);
  GRect  bounds = layer_get_bounds(root);

  s_round_layer = layer_create(bounds);
  layer_set_update_proc(s_round_layer, prv_round_layer_draw);
  layer_add_child(root, s_round_layer);

  window_set_click_config_provider(window, prv_round_click_config);

  prv_load_icons();
  prv_update_next_zman();
  prv_select_next_once();
}

static void prv_round_window_unload(Window *window) {
  prv_unload_icons();
  layer_destroy(s_round_layer);
  s_round_layer = NULL;
}

#endif /* PBL_ROUND */

/* -------------------------------------------------------------------------
 * Tick handler
 * ---------------------------------------------------------------------- */

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  if (units_changed & DAY_UNIT) {
    /* New day: yesterday's times are wrong. Clear them and ask for fresh ones. */
    prv_clear_times();
    s_selection_initialized = false;
    prv_request_zmanim();
  }
  prv_update_next_zman();
  prv_refresh_ui();
}

/* -------------------------------------------------------------------------
 * App lifecycle
 * ---------------------------------------------------------------------- */

static void prv_init(void) {
  prv_init_keys();
  prv_load_persist();

  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  app_message_register_outbox_failed(prv_outbox_failed);
  app_message_open(MSG_BUF_SIZE, MSG_BUF_SIZE);

  tick_timer_service_subscribe(MINUTE_UNIT | DAY_UNIT, prv_tick_handler);

  s_main_window = window_create();
#ifdef PBL_ROUND
  window_set_background_color(s_main_window, GColorBlack);
  window_set_window_handlers(s_main_window, (WindowHandlers){
    .load   = prv_round_window_load,
    .unload = prv_round_window_unload,
  });
#else
  window_set_background_color(s_main_window, GColorWhite);
  window_set_window_handlers(s_main_window, (WindowHandlers){
    .load   = prv_window_load,
    .unload = prv_window_unload,
  });
#endif

  window_stack_push(s_main_window, true);
  /* No initial request here: the phone fetches as soon as its JS is ready. */
}

static void prv_deinit(void) {
  tick_timer_service_unsubscribe();
  window_destroy(s_main_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
  return 0;
}