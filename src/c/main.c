/*
 * main.c — Zmanim Pebble App (Redesigned)
 *
 * UI features:
 *   - Header: current time (large) + next upcoming zman name & time
 *   - Scrollable MenuLayer below header with tighter rows
 *   - Past zmanim dimmed (gray on aplite, GColorLightGray on color)
 *   - Next upcoming zman row highlighted (inverted colors)
 *   - Per-zman icons loaded from project resources
 *   - SELECT pins/unpins a zman to the Rebble Timeline
 *   - Minute tick handler keeps header current
 *
 * Icon resources — add these 1-bit 16x16 PNG files to your CloudPebble
 * project under Resources, type "bitmap", with these exact names:
 *
 *   IMG_ICON_DAWN        — crescent / dark sky  (alot, misheyakir x2)
 *   IMG_ICON_SUNRISE     — sun rising           (netz)
 *   IMG_ICON_CLOCK       — clock face           (sof zman shema/tfilla x4)
 *   IMG_ICON_MIDDAY      — full sun             (chatzot)
 *   IMG_ICON_PRAYER      — hands / minaret      (mincha gedola/ketana, plag)
 *   IMG_ICON_SUNSET      — sun setting          (shkia)
 *   IMG_ICON_TWILIGHT    — partial moon         (bein hashmashot)
 *   IMG_ICON_STARS       — stars                (tzeit x5)
 *
 * Build target: Pebble SDK 4.x (aplite, basalt, chalk, diorite, emery)
 */

#include <pebble.h>

/* -------------------------------------------------------------------------
 * Constants
 * ---------------------------------------------------------------------- */

#define NUM_ZMANIM         20
#define HEADER_HEIGHT      42    /* px: clock line + next-zman line + padding */
#define ROW_HEIGHT         34    /* px: tighter than default 44              */
#define MSG_BUF_SIZE       512

#define PERSIST_LAT        1
#define PERSIST_LON        2
#define PERSIST_PINS       3
#define PERSIST_TZEIT      4
#define PERSIST_ZMAN_BASE  5

#define TIME_STR_LEN       6     /* "HH:MM\0" */
#define COORD_STR_LEN      12

/* Tzeit opinions */
#define TZEIT_7083         0
#define TZEIT_8500         1
#define TZEIT_42MIN        2
#define TZEIT_50MIN        3
#define TZEIT_72MIN        4

/* AppMessage keys — must match CloudPebble message key order */
typedef enum {
  KEY_FETCH_ZMANIM        = 0,
  KEY_LATITUDE            = 1,
  KEY_LONGITUDE           = 2,
  KEY_USE_GPS             = 3,
  KEY_TZEIT_OPINION       = 4,
  KEY_ALOT_HASHACHAR      = 5,
  KEY_MISHEYAKIR          = 6,
  KEY_MISHEYAKIR_MACHMIR  = 7,
  KEY_SUNRISE             = 8,
  KEY_SOF_ZMAN_SHMA_GRA   = 9,
  KEY_SOF_ZMAN_SHMA_MGA   = 10,
  KEY_SOF_ZMAN_TFILLA_GRA = 11,
  KEY_SOF_ZMAN_TFILLA_MGA = 12,
  KEY_CHATZOT             = 13,
  KEY_MINCHA_GEDOLA       = 14,
  KEY_MINCHA_KETANA       = 15,
  KEY_PLAG_HAMINCHA       = 16,
  KEY_SUNSET              = 17,
  KEY_BEIN_HASHMASHOT     = 18,
  KEY_TZEIT               = 19,
  KEY_PIN_ACTION          = 20,
  KEY_PIN_KEY             = 21,
  KEY_PIN_ISO_TIME        = 22,
  KEY_PIN_NAME            = 23,
} AppMessageKey;

/* -------------------------------------------------------------------------
 * Zmanim metadata
 * ---------------------------------------------------------------------- */

/*
 * Icon resource IDs — index into s_icons[].
 * Each entry maps to one of the IMG_ICON_* resources.
 */
typedef enum {
  ICON_DAWN = 0,
  ICON_SUNRISE,
  ICON_CLOCK,
  ICON_MIDDAY,
  ICON_PRAYER,
  ICON_SUNSET,
  ICON_TWILIGHT,
  ICON_STARS,
  ICON_COUNT   /* total number of distinct icons */
} ZmanIconId;

typedef struct {
  const char  *display_name;
  const char  *api_key;
  ZmanIconId   icon_id;
} ZmanInfo;

static const ZmanInfo ZMAN_INFO[NUM_ZMANIM] = {
  { "Alot HaShachar",        "alotHaShachar",    ICON_DAWN    },
  { "Misheyakir",            "misheyakir",        ICON_DAWN    },
  { "Misheyakir Machmir",    "misheyakirMachmir", ICON_DAWN    },
  { "Netz (Sunrise)",        "sunrise",           ICON_SUNRISE },
  { "Sof Zman Shema (Gra)",  "sofZmanShma",       ICON_CLOCK   },
  { "Sof Zman Shema (MGA)",  "sofZmanShmaMGA",    ICON_CLOCK   },
  { "Sof Zman Tfilla (Gra)", "sofZmanTfilla",     ICON_CLOCK   },
  { "Sof Zman Tfilla (MGA)", "sofZmanTfillaMGA",  ICON_CLOCK   },
  { "Chatzot",               "chatzot",           ICON_MIDDAY  },
  { "Mincha Gedola",         "minchaGedola",      ICON_PRAYER  },
  { "Mincha Ketana",         "minchaKetana",      ICON_PRAYER  },
  { "Plag HaMincha",         "plagHaMincha",      ICON_PRAYER  },
  { "Shkia (Sunset)",        "sunset",            ICON_SUNSET  },
  { "Bein Hashmashot",       "beinHaShmashos",    ICON_TWILIGHT},
  { "Tzeit 7.083\xc2\xb0",  "tzeit7083deg",      ICON_STARS   },
  { "Tzeit 8.5\xc2\xb0",    "tzeit85deg",        ICON_STARS   },
  { "Tzeit 42 min",          "tzeit42min",        ICON_STARS   },
  { "Tzeit 50 min",          "tzeit50min",        ICON_STARS   },
  { "Tzeit 72 min",          "tzeit72min",        ICON_STARS   },
  { "Shabat / YT End",       "tzeit72min",        ICON_STARS   },
};

/* Resource IDs for each icon — must match ZMAN_INFO icon_id order */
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

/* -------------------------------------------------------------------------
 * App state
 * ---------------------------------------------------------------------- */

static char     s_zman_times[NUM_ZMANIM][TIME_STR_LEN];
static uint32_t s_pin_mask      = 0;
static uint8_t  s_tzeit_opinion = TZEIT_7083;
static char     s_latitude[COORD_STR_LEN]  = "";
static char     s_longitude[COORD_STR_LEN] = "";

/* Index of the next upcoming zman (-1 if none found yet) */
static int      s_next_zman_idx = -1;

/* Loaded icon bitmaps */
static GBitmap *s_icons[ICON_COUNT];

/* UI handles */
static Window    *s_main_window;
static Layer     *s_header_layer;
static MenuLayer *s_menu_layer;

/* Round UI handles — only used when PBL_ROUND is defined, but declared
 * here so prv_inbox_received and prv_tick_handler can reference them
 * without being inside the #ifdef PBL_ROUND block. */
static Layer *s_round_layer    = NULL;
static int    s_round_selected = 0;

/*
 * Marquee (text scroll) state.
 * When a row is selected, we wait MARQUEE_DELAY_MS then scroll the
 * name text left by MARQUEE_STEP_PX every MARQUEE_INTERVAL_MS.
 */
#define MARQUEE_DELAY_MS     2000
#define MARQUEE_INTERVAL_MS  50
#define MARQUEE_STEP_PX      2

static int        s_marquee_row     = -1;
static int        s_marquee_offset  = 0;
static AppTimer  *s_marquee_timer   = NULL;
static bool       s_marquee_started = false;

/* -------------------------------------------------------------------------
 * Time helpers
 * ---------------------------------------------------------------------- */

/*
 * Parse "HH:MM" string into minutes-since-midnight.
 * Returns -1 if the string is "--:--" or malformed.
 */
static int prv_hhmm_to_minutes(const char *hhmm) {
  /* Manual parse of "HH:MM" — avoids sscanf and pulling in libc */
  if (!hhmm || hhmm[0] == '-' || hhmm[0] == '\0') { return -1; }
  if (hhmm[2] != ':') { return -1; }
  int h = (hhmm[0] - '0') * 10 + (hhmm[1] - '0');
  int m = (hhmm[3] - '0') * 10 + (hhmm[4] - '0');
  if (h < 0 || h > 23 || m < 0 || m > 59) { return -1; }
  return h * 60 + m;
}

/* Returns current time as minutes-since-midnight */
static int prv_now_minutes(void) {
  time_t now = time(NULL);
  struct tm *t = localtime(&now);
  return t->tm_hour * 60 + t->tm_min;
}

/*
 * Find and cache the index of the next upcoming zman.
 * Called on every tick and after new zmanim arrive.
 */
static void prv_update_next_zman(void) {
  int now = prv_now_minutes();
  s_next_zman_idx = -1;
  for (int i = 0; i < NUM_ZMANIM; i++) {
    int t = prv_hhmm_to_minutes(s_zman_times[i]);
    if (t > now) {
      s_next_zman_idx = i;
      break;
    }
  }
}

/*
 * Returns true if zman i has already passed today.
 */
static bool prv_zman_passed(int i) {
  int t = prv_hhmm_to_minutes(s_zman_times[i]);
  if (t < 0) { return false; }
  return t < prv_now_minutes();
}

/* -------------------------------------------------------------------------
 * Persist helpers
 * ---------------------------------------------------------------------- */

static void prv_load_persist(void) {
  if (persist_exists(PERSIST_PINS))  { s_pin_mask      = persist_read_int(PERSIST_PINS);  }
  if (persist_exists(PERSIST_TZEIT)) { s_tzeit_opinion = (uint8_t)persist_read_int(PERSIST_TZEIT); }
  if (persist_exists(PERSIST_LAT))   { persist_read_string(PERSIST_LAT, s_latitude,  sizeof(s_latitude));  }
  if (persist_exists(PERSIST_LON))   { persist_read_string(PERSIST_LON, s_longitude, sizeof(s_longitude)); }

  for (int i = 0; i < NUM_ZMANIM; i++) {
    if (persist_exists(PERSIST_ZMAN_BASE + i)) {
      persist_read_string(PERSIST_ZMAN_BASE + i, s_zman_times[i], TIME_STR_LEN);
    } else {
      strncpy(s_zman_times[i], "--:--", TIME_STR_LEN);
    }
  }
}

static void prv_save_pins(void)                         { persist_write_int(PERSIST_PINS, s_pin_mask); }
static void prv_save_zman(int i, const char *t)         { persist_write_string(PERSIST_ZMAN_BASE + i, t); }

/* -------------------------------------------------------------------------
 * Pin helpers
 * ---------------------------------------------------------------------- */

static bool prv_is_pinned(int i)            { return (s_pin_mask & (1u << i)) != 0; }
static void prv_set_pinned(int i, bool pin) {
  if (pin) { s_pin_mask |=  (1u << i); }
  else     { s_pin_mask &= ~(1u << i); }
  prv_save_pins();
}

/* -------------------------------------------------------------------------
 * AppMessage — outbound
 * ---------------------------------------------------------------------- */

static void prv_request_zmanim(void) {
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) { return; }
  dict_write_uint8(iter, KEY_TZEIT_OPINION, s_tzeit_opinion);
  if (s_latitude[0] != '\0' && s_longitude[0] != '\0') {
    dict_write_cstring(iter, KEY_LATITUDE,  s_latitude);
    dict_write_cstring(iter, KEY_LONGITUDE, s_longitude);
    dict_write_uint8(iter, KEY_FETCH_ZMANIM, 1);
  } else {
    dict_write_uint8(iter, KEY_USE_GPS, 1);
    dict_write_uint8(iter, KEY_FETCH_ZMANIM, 1);
  }
  app_message_outbox_send();
}

static void prv_send_pin_action(int i, bool pin) {
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) { return; }
  dict_write_uint8(iter,   KEY_PIN_ACTION,  pin ? 1 : 0);
  dict_write_cstring(iter, KEY_PIN_KEY,     ZMAN_INFO[i].api_key);
  dict_write_cstring(iter, KEY_PIN_NAME,    ZMAN_INFO[i].display_name);
  dict_write_cstring(iter, KEY_PIN_ISO_TIME, s_zman_times[i]);
  app_message_outbox_send();
}

/* -------------------------------------------------------------------------
 * AppMessage — inbound
 * ---------------------------------------------------------------------- */

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *t = dict_read_first(iter);
  bool got_zman = false;

  while (t) {
    if (t->key >= KEY_ALOT_HASHACHAR && t->key <= KEY_TZEIT) {
      int idx = (int)(t->key - KEY_ALOT_HASHACHAR);
      strncpy(s_zman_times[idx], t->value->cstring, TIME_STR_LEN);
      s_zman_times[idx][TIME_STR_LEN - 1] = '\0';
      prv_save_zman(idx, s_zman_times[idx]);
      got_zman = true;
    } else if (t->key == KEY_LATITUDE) {
      strncpy(s_latitude, t->value->cstring, COORD_STR_LEN);
      persist_write_string(PERSIST_LAT, s_latitude);
    } else if (t->key == KEY_LONGITUDE) {
      strncpy(s_longitude, t->value->cstring, COORD_STR_LEN);
      persist_write_string(PERSIST_LON, s_longitude);
    } else if (t->key == KEY_TZEIT_OPINION) {
      s_tzeit_opinion = (uint8_t)t->value->uint8;
      persist_write_int(PERSIST_TZEIT, s_tzeit_opinion);
    }
    t = dict_read_next(iter);
  }

  if (got_zman) {
    prv_update_next_zman();
#ifdef PBL_ROUND
    /* Start on next upcoming zman when data first arrives */
    if (s_next_zman_idx >= 0) { s_round_selected = s_next_zman_idx; }
    if (s_round_layer)  { layer_mark_dirty(s_round_layer); }
#else
    if (s_header_layer) { layer_mark_dirty(s_header_layer); }
    if (s_menu_layer)   { menu_layer_reload_data(s_menu_layer); }
#endif
  }
}

static void prv_inbox_dropped(AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "inbox dropped: %d", (int)reason);
}

static void prv_outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *ctx) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "outbox failed: %d", (int)reason);
}

/* -------------------------------------------------------------------------
 * Header layer drawing
 * ---------------------------------------------------------------------- */

static void prv_header_draw(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);

  /* Background */
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);
  /* --- Current time (large, top line) --- */
  time_t now     = time(NULL);
  struct tm *lt  = localtime(&now);
  char time_buf[8];
  strftime(time_buf, sizeof(time_buf), "%H:%M", lt);

  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, time_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
    GRect(4, 2, bounds.size.w - 8, 28),
    GTextOverflowModeTrailingEllipsis,
    GTextAlignmentLeft,
    NULL);

  /* --- Next zman line (smaller, bottom of header) --- */
  char next_buf[32];
  if (s_next_zman_idx >= 0) {
    snprintf(next_buf, sizeof(next_buf), "Next: %s %s",
             ZMAN_INFO[s_next_zman_idx].display_name,
             s_zman_times[s_next_zman_idx]);
  } else {
    snprintf(next_buf, sizeof(next_buf), "No more zmanim today");
  }

  graphics_context_set_text_color(ctx, GColorLightGray);
  graphics_draw_text(ctx, next_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_14),
    GRect(4, 26, bounds.size.w - 8, 16),
    GTextOverflowModeTrailingEllipsis,
    GTextAlignmentLeft,
    NULL);

  /* Thin separator line at the bottom of the header */
  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_draw_line(ctx,
    GPoint(0, bounds.size.h - 1),
    GPoint(bounds.size.w, bounds.size.h - 1));
}

/* -------------------------------------------------------------------------
 * MenuLayer callbacks
 * ---------------------------------------------------------------------- */

/* -------------------------------------------------------------------------
 * Marquee helpers
 * ---------------------------------------------------------------------- */

static void prv_marquee_stop(void) {
  if (s_marquee_timer) {
    app_timer_cancel(s_marquee_timer);
    s_marquee_timer = NULL;
  }
  s_marquee_row     = -1;
  s_marquee_offset  = 0;
  s_marquee_started = false;
}

static void prv_marquee_tick(void *context);

static void prv_marquee_schedule(uint32_t delay_ms) {
  if (s_marquee_timer) { app_timer_cancel(s_marquee_timer); }
  s_marquee_timer = app_timer_register(delay_ms, prv_marquee_tick, NULL);
}

static void prv_marquee_tick(void *context) {
  s_marquee_timer = NULL;
  if (s_marquee_row < 0 || !s_menu_layer) { return; }

  if (!s_marquee_started) {
    /* Delay elapsed — start scrolling */
    s_marquee_started = true;
  }

  s_marquee_offset += MARQUEE_STEP_PX;

  /* Redraw just the selected row */
  layer_mark_dirty(menu_layer_get_layer(s_menu_layer));

  /* Schedule next tick */
  prv_marquee_schedule(MARQUEE_INTERVAL_MS);
}

static void prv_menu_selection_changed(MenuLayer *ml,
                                        MenuIndex  new_idx,
                                        MenuIndex  old_idx,
                                        void      *ctx) {
  /* Reset marquee whenever selection moves */
  prv_marquee_stop();
  s_marquee_row = (int)new_idx.row;
  /* Start delay before scrolling begins */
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

  /* --- Background --- */
  if (is_next && !is_selected) {
    /* Highlight the next upcoming zman with a subtle dark background */
    graphics_context_set_fill_color(ctx, GColorDarkGray);
    graphics_fill_rect(ctx, bounds, 0, GCornerNone);
  }

  /* --- Icon (left side, 16x16, vertically centered) --- */
  /* Skip drawing icon for passed zmanim — dimming is carried by text color */
  GBitmap *icon = s_icons[ZMAN_INFO[i].icon_id];
  if (icon && (!passed || is_selected)) {
    int icon_y = (ROW_HEIGHT - 16) / 2;
    /* GCompOpAnd on white background: black pixels show, white becomes transparent */
    graphics_context_set_compositing_mode(ctx, GCompOpAnd);
    graphics_draw_bitmap_in_rect(ctx, icon, GRect(4, icon_y, 16, 16));
  }

  /* --- Zman name (left, after icon) --- */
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

  /* Name: scrolls when this row is the active marquee row */
  {
    int name_x = 24;
    int name_w = bounds.size.w - 76;
    int text_y = (ROW_HEIGHT - 16) / 2;

    if (is_selected && s_marquee_started && i == s_marquee_row) {
      /* Clip to the name area then draw offset to the left */
      graphics_draw_text(ctx,
        ZMAN_INFO[i].display_name,
        fonts_get_system_font(FONT_KEY_GOTHIC_14),
        GRect(name_x - s_marquee_offset, text_y, name_w + s_marquee_offset, 16),
        GTextOverflowModeTrailingEllipsis,
        GTextAlignmentLeft,
        NULL);
    } else {
      graphics_draw_text(ctx,
        ZMAN_INFO[i].display_name,
        fonts_get_system_font(FONT_KEY_GOTHIC_14),
        GRect(name_x, text_y, name_w, 16),
        GTextOverflowModeTrailingEllipsis,
        GTextAlignmentLeft,
        NULL);
    }
  }

  /* --- Time + pin indicator (right-aligned) --- */
  char right_buf[12];
  if (prv_is_pinned(i)) {
    snprintf(right_buf, sizeof(right_buf), "%s \xe2\x98\x85", s_zman_times[i]);
  } else {
    snprintf(right_buf, sizeof(right_buf), "%s", s_zman_times[i]);
  }

  graphics_draw_text(ctx,
    right_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD),
    GRect(bounds.size.w - 56, (ROW_HEIGHT - 16) / 2, 52, 16),
    GTextOverflowModeTrailingEllipsis,
    GTextAlignmentRight,
    NULL);
}

static void prv_menu_select(MenuLayer *ml, MenuIndex *idx, void *ctx) {
  int i = idx->row;
  bool now_pinned = !prv_is_pinned(i);
  prv_set_pinned(i, now_pinned);
  prv_send_pin_action(i, now_pinned);
  menu_layer_reload_data(ml);
}

/* -------------------------------------------------------------------------
 * Tick handler — update header every minute
 * ---------------------------------------------------------------------- */

static void prv_tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  prv_update_next_zman();
#ifdef PBL_ROUND
  if (s_round_layer)  { layer_mark_dirty(s_round_layer); }
#else
  if (s_header_layer) { layer_mark_dirty(s_header_layer); }
  if (s_menu_layer)   { layer_mark_dirty(menu_layer_get_layer(s_menu_layer)); }
#endif
}

/* -------------------------------------------------------------------------
 * Icon loading / unloading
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


#ifdef PBL_ROUND
/* =========================================================================
 * ROUND UI (chalk / gabbro)
 *
 * Primary navigation: UP/DOWN moves the selector dot around the arc.
 * The arc represents the halachic day from alot hashachar → tzeit.
 * The selected zman's icon, name, and time are displayed in the center.
 * A progress arc fills from alot to the current time.
 * SELECT pins/unpins the selected zman.
 * ========================================================================= */

/* -------------------------------------------------------------------------
 * Round UI state
 * ---------------------------------------------------------------------- */
 /* s_round_layer and s_round_selected declared in shared state above */

/*
 * Arc geometry.
 * The day arc sweeps ARC_SWEEP degrees starting at ARC_START_ANGLE.
 * Angles in Pebble are in degrees * TRIG_MAX_ANGLE / 360.
 * 0 = 12 o'clock, clockwise positive.
 *
 * We start at ~210° (7 o'clock) and sweep 300° clockwise to ~150° (5 o'clock),
 * leaving a 60° gap at the bottom so alot and tzeit don't merge.
 */
#define ARC_START_DEG   210   /* degrees: alot hashachar position   */
#define ARC_SWEEP_DEG   300   /* degrees: total arc span            */
#define DOT_RADIUS_SM   4     /* px: normal zman dot                */
#define DOT_RADIUS_LG   7     /* px: selected zman dot              */
#define DOT_RADIUS_NEXT 5     /* px: next upcoming zman dot         */

/* -------------------------------------------------------------------------
 * Angle / geometry helpers
 * ---------------------------------------------------------------------- */

/*
 * Convert a zman index to an angle in degrees (0 = 12 o'clock, CW).
 * Uses the times of zman 0 (alot) and zman 18 (tzeit 7.083 default)
 * as the day boundaries. Falls back to proportional index if times
 * are not yet loaded.
 */
static int prv_round_zman_angle_deg(int idx) {
  int day_start = prv_hhmm_to_minutes(s_zman_times[0]);   /* alot       */
  int day_end   = prv_hhmm_to_minutes(s_zman_times[18]);  /* tzeit      */
  int zman_t    = prv_hhmm_to_minutes(s_zman_times[idx]);

  float frac;
  if (day_start < 0 || day_end <= day_start || zman_t < 0) {
    /* Times not loaded yet — spread evenly */
    frac = (float)idx / (float)(NUM_ZMANIM - 1);
  } else {
    frac = (float)(zman_t - day_start) / (float)(day_end - day_start);
    if (frac < 0.0f) { frac = 0.0f; }
    if (frac > 1.0f) { frac = 1.0f; }
  }
  return ARC_START_DEG + (int)(frac * ARC_SWEEP_DEG);
}

/*
 * Convert degrees to a GPoint on the arc at the given radius from center.
 */
static GPoint prv_round_angle_to_point(int deg, int radius, GPoint center) {
  /* Pebble trig: sin/cos take angle in TRIG_MAX_ANGLE units (0x10000 = 360°) */
  int32_t angle = (int32_t)deg * TRIG_MAX_ANGLE / 360;
  int x = center.x + (int)(radius * sin_lookup(angle) / TRIG_MAX_RATIO);
  int y = center.y - (int)(radius * cos_lookup(angle) / TRIG_MAX_RATIO);
  return GPoint(x, y);
}

/* -------------------------------------------------------------------------
 * Round layer drawing
 * ---------------------------------------------------------------------- */

static void prv_round_layer_draw(Layer *layer, GContext *ctx) {
  GRect   bounds  = layer_get_bounds(layer);
  GPoint  center  = grect_center_point(&bounds);
  int     radius  = (bounds.size.w / 2) - 10;  /* arc inset from edge */

  /* --- Black background --- */
  graphics_context_set_fill_color(ctx, GColorCyan);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  /* --- Base track arc (full day arc, dark gray) --- */
  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_context_set_stroke_width(ctx, 3);

  int32_t start_angle = (int32_t)ARC_START_DEG * TRIG_MAX_ANGLE / 360;
  int32_t end_angle   = (int32_t)(ARC_START_DEG + ARC_SWEEP_DEG)
                        * TRIG_MAX_ANGLE / 360;
  GRect arc_rect = GRect(center.x - radius, center.y - radius,
                          radius * 2,        radius * 2);
  graphics_draw_arc(ctx, arc_rect, GOvalScaleModeFitCircle,
                    start_angle, end_angle);

  /* --- Progress arc (alot → now, filled in white) --- */
  int now_min   = prv_now_minutes();
  int day_start = prv_hhmm_to_minutes(s_zman_times[0]);
  int day_end   = prv_hhmm_to_minutes(s_zman_times[18]);

  if (day_start >= 0 && day_end > day_start && now_min >= day_start) {
    float progress = (float)(now_min - day_start) / (float)(day_end - day_start);
    if (progress > 1.0f) { progress = 1.0f; }
    int progress_deg = (int)(progress * ARC_SWEEP_DEG);

    int32_t prog_end = (int32_t)(ARC_START_DEG + progress_deg)
                       * TRIG_MAX_ANGLE / 360;

    graphics_context_set_stroke_color(ctx, GColorWhite);
    graphics_context_set_stroke_width(ctx, 3);
    graphics_draw_arc(ctx, arc_rect, GOvalScaleModeFitCircle,
                      start_angle, prog_end);
  }

  /* --- Zman dots on the arc --- */
  for (int i = 0; i < NUM_ZMANIM; i++) {
    int   deg  = prv_round_zman_angle_deg(i);
    GPoint pt  = prv_round_angle_to_point(deg, radius, center);
    bool passed = prv_zman_passed(i);
    bool is_sel = (i == s_round_selected);
    bool is_nxt = (i == s_next_zman_idx);

    if (is_sel) {
      /* Selected: large filled blue dot */
      graphics_context_set_fill_color(ctx, GColorBlack);
      graphics_fill_circle(ctx, pt, DOT_RADIUS_LG);
      graphics_context_set_stroke_color(ctx, GColorWhite);
      graphics_context_set_stroke_width(ctx, 1);
      graphics_draw_circle(ctx, pt, DOT_RADIUS_LG);
    } else if (is_nxt) {
      /* Next upcoming: medium white dot */
      graphics_context_set_fill_color(ctx, GColorWhite);
      graphics_fill_circle(ctx, pt, DOT_RADIUS_NEXT);
    } else if (passed) {
      /* Passed: small dark dot */
      graphics_context_set_fill_color(ctx, GColorDarkGray);
      graphics_fill_circle(ctx, pt, DOT_RADIUS_SM);
    } else {
      /* Future: small light gray dot */
      graphics_context_set_fill_color(ctx, GColorLightGray);
      graphics_fill_circle(ctx, pt, DOT_RADIUS_SM);
    }

    /* Pin indicator: tiny star above the dot */
    if (prv_is_pinned(i) && !is_sel) {
      graphics_context_set_text_color(ctx, GColorYellow);
      graphics_draw_text(ctx, "\xe2\x98\x85",
        fonts_get_system_font(FONT_KEY_GOTHIC_14),
        GRect(pt.x - 6, pt.y - 18, 12, 14),
        GTextOverflowModeTrailingEllipsis,
        GTextAlignmentCenter, NULL);
    }
  }

  /* --- Center display --- */
  int sel = s_round_selected;

  /* Icon: draw a white circle behind it so the black outline is visible
   * against the black background, then draw the icon on top with GCompOpAnd
   * so the white fill becomes transparent (ANDed with white background). */
  GBitmap *icon = s_icons[ZMAN_INFO[sel].icon_id];
  if (icon) {
    /* White backing circle */
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_circle(ctx, GPoint(center.x, center.y - 30), 12);
    /* Icon drawn on top — GCompOpAnd keeps black pixels, clears white */
    graphics_context_set_compositing_mode(ctx, GCompOpAnd);
    graphics_draw_bitmap_in_rect(ctx, icon,
      GRect(center.x - 8, center.y - 38, 16, 16));
  }

  /* Zman name */
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx,
    ZMAN_INFO[sel].display_name,
    fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
    GRect(center.x - 70, center.y - 10, 140, 22),
    GTextOverflowModeTrailingEllipsis,
    GTextAlignmentCenter, NULL);

  /* Time */
  GColor time_color = prv_zman_passed(sel) ? GColorLightGray : GColorWhite;
  graphics_context_set_text_color(ctx, time_color);
  graphics_draw_text(ctx,
    s_zman_times[sel],
    fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
    GRect(center.x - 50, center.y + 12, 100, 28),
    GTextOverflowModeTrailingEllipsis,
    GTextAlignmentCenter, NULL);

  /* Pin indicator in center */
  if (prv_is_pinned(sel)) {
    graphics_context_set_text_color(ctx, GColorYellow);
    graphics_draw_text(ctx, "\xe2\x98\x85 Pinned",
      fonts_get_system_font(FONT_KEY_GOTHIC_14),
      GRect(center.x - 40, center.y + 40, 80, 16),
      GTextOverflowModeTrailingEllipsis,
      GTextAlignmentCenter, NULL);
  }

  /* Current time — small, top of screen */
  time_t now_t   = time(NULL);
  struct tm *lt  = localtime(&now_t);
  char time_buf[8];
  strftime(time_buf, sizeof(time_buf), "%H:%M", lt);
  graphics_context_set_text_color(ctx, GColorLightGray);
  graphics_draw_text(ctx, time_buf,
    fonts_get_system_font(FONT_KEY_GOTHIC_14),
    GRect(center.x - 30, 6, 60, 16),
    GTextOverflowModeTrailingEllipsis,
    GTextAlignmentCenter, NULL);
}

/* -------------------------------------------------------------------------
 * Round click handlers
 * ---------------------------------------------------------------------- */

static void prv_round_up_click(ClickRecognizerRef recognizer, void *ctx) {
  s_round_selected = (s_round_selected - 1 + NUM_ZMANIM) % NUM_ZMANIM;
  if (s_round_layer) { layer_mark_dirty(s_round_layer); }
}

static void prv_round_down_click(ClickRecognizerRef recognizer, void *ctx) {
  s_round_selected = (s_round_selected + 1) % NUM_ZMANIM;
  if (s_round_layer) { layer_mark_dirty(s_round_layer); }
}

static void prv_round_select_click(ClickRecognizerRef recognizer, void *ctx) {
  int i = s_round_selected;
  bool now_pinned = !prv_is_pinned(i);
  prv_set_pinned(i, now_pinned);
  prv_send_pin_action(i, now_pinned);
  if (s_round_layer) { layer_mark_dirty(s_round_layer); }
}

static void prv_round_click_config(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_UP,     prv_round_up_click);
  window_single_click_subscribe(BUTTON_ID_DOWN,   prv_round_down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_round_select_click);
  /* Hold UP/DOWN for fast scrolling */
  window_single_repeating_click_subscribe(BUTTON_ID_UP,   200, prv_round_up_click);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 200, prv_round_down_click);
}

/* -------------------------------------------------------------------------
 * Round window lifecycle
 * ---------------------------------------------------------------------- */

static void prv_round_window_load(Window *window) {
  Layer *root  = window_get_root_layer(window);
  GRect  bounds = layer_get_bounds(root);

  s_round_layer = layer_create(bounds);
  layer_set_update_proc(s_round_layer, prv_round_layer_draw);
  layer_add_child(root, s_round_layer);

  window_set_click_config_provider(window, prv_round_click_config);

  prv_load_icons();

  /* Start selection on the next upcoming zman */
  prv_update_next_zman();
  if (s_next_zman_idx >= 0) { s_round_selected = s_next_zman_idx; }
}

static void prv_round_window_unload(Window *window) {
  prv_unload_icons();
  layer_destroy(s_round_layer);
  s_round_layer = NULL;
}

#endif /* PBL_ROUND */

/* -------------------------------------------------------------------------
 * Window lifecycle (rectangular platforms only)
 * ---------------------------------------------------------------------- */

#ifndef PBL_ROUND
static void prv_window_load(Window *window) {
  Layer *root   = window_get_root_layer(window);
  GRect  bounds = layer_get_bounds(root);

  /* --- Header layer (top HEADER_HEIGHT px) --- */
  s_header_layer = layer_create(GRect(0, 0, bounds.size.w, HEADER_HEIGHT));
  layer_set_update_proc(s_header_layer, prv_header_draw);
  layer_add_child(root, s_header_layer);

  /* --- MenuLayer (remaining screen below header) --- */
  GRect menu_bounds = GRect(0, HEADER_HEIGHT,
                             bounds.size.w,
                             bounds.size.h - HEADER_HEIGHT);
  s_menu_layer = menu_layer_create(menu_bounds);
  menu_layer_set_callbacks(s_menu_layer, NULL, (MenuLayerCallbacks){
    .get_num_sections = prv_menu_num_sections,
    .get_num_rows     = prv_menu_num_rows,
    .get_cell_height  = prv_menu_row_height,
    .draw_row         = prv_menu_draw_row,
    .select_click       = prv_menu_select,
    .selection_changed  = prv_menu_selection_changed,
  });
  menu_layer_set_click_config_onto_window(s_menu_layer, window);

#ifdef PBL_COLOR
  menu_layer_set_normal_colors(s_menu_layer,  GColorWhite,    GColorBlack);
  menu_layer_set_highlight_colors(s_menu_layer, GColorBlue,   GColorWhite);
#endif

  layer_add_child(root, menu_layer_get_layer(s_menu_layer));

  prv_load_icons();
  prv_update_next_zman();
}

static void prv_window_unload(Window *window) {
  prv_marquee_stop();
  prv_unload_icons();
  menu_layer_destroy(s_menu_layer);
  layer_destroy(s_header_layer);
  s_menu_layer   = NULL;
  s_header_layer = NULL;
}
#endif /* !PBL_ROUND */

/* -------------------------------------------------------------------------
 * App lifecycle
 * ---------------------------------------------------------------------- */

static void prv_init(void) {
  prv_load_persist();

  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  app_message_register_outbox_failed(prv_outbox_failed);
  app_message_open(MSG_BUF_SIZE, MSG_BUF_SIZE);

  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_handler);

  s_main_window = window_create();
  window_set_background_color(s_main_window, GColorBlack);


#ifdef PBL_ROUND
  window_set_background_color(s_main_window, GColorBlue);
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
  prv_request_zmanim();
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