/*
 * main.c — Zmanim Pebble App
 *
 * Displays halachic times fetched from the Hebcal API via the JS layer.
 * Users can pin/unpin zmanim to the Rebble Timeline.
 * Settings (location, tzeit opinion) are handled via Clay on the phone.
 *
 * Build target: Pebble SDK 3.x (aplite, basalt, chalk, diorite, emery)
 */

#include <pebble.h>

/* -------------------------------------------------------------------------
 * Constants
 * ---------------------------------------------------------------------- */

#define NUM_ZMANIM        20    /* total zmanim rows in the menu            */
#define PERSIST_LAT       1     /* persist key: latitude string             */
#define PERSIST_LON       2     /* persist key: longitude string            */
#define PERSIST_PINS      3     /* persist key: pin bitmask (u32)           */
#define PERSIST_TZEIT     4     /* persist key: tzeit opinion (u8)          */
#define PERSIST_ZMAN_BASE 5     /* persist keys 5–24: cached HH:MM strings  */

#define MSG_BUF_SIZE      512   /* AppMessage inbound buffer size           */
#define TIME_STR_LEN      6     /* "HH:MM" + null terminator                */
#define COORD_STR_LEN     12   /* "-XXX.XXXXXX" + null terminator          */

/* Tzeit opinion values (stored in persist key 4) */
#define TZEIT_7083        0     /* default: 7.083° — 3 medium stars         */
#define TZEIT_8500        1     /* 8.5°                                     */
#define TZEIT_42MIN       2     /* 42 minutes after sunset                  */
#define TZEIT_50MIN       3     /* 50 minutes after sunset                  */
#define TZEIT_72MIN       4     /* 72 min after sunset (Rabbeinu Tam)       */

/* AppMessage keys — must match appinfo.json "appKeys" exactly */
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

/* Maps zman index → display name and Hebcal API field name */
typedef struct {
  const char *display_name;   /* shown in the MenuLayer row  */
  const char *api_key;        /* sent to JS for pin messages */
} ZmanInfo;

static const ZmanInfo ZMAN_INFO[NUM_ZMANIM] = {
  { "Alot HaShachar",         "alotHaShachar"      },
  { "Misheyakir",             "misheyakir"          },
  { "Misheyakir Machmir",     "misheyakirMachmir"   },
  { "Netz (Sunrise)",         "sunrise"             },
  { "Sof Zman Shema (Gra)",   "sofZmanShma"         },
  { "Sof Zman Shema (MGA)",   "sofZmanShmaMGA"      },
  { "Sof Zman Tfilla (Gra)",  "sofZmanTfilla"       },
  { "Sof Zman Tfilla (MGA)",  "sofZmanTfillaMGA"    },
  { "Chatzot",                "chatzot"             },
  { "Mincha Gedola",          "minchaGedola"        },
  { "Mincha Ketana",          "minchaKetana"        },
  { "Plag HaMincha",          "plagHaMincha"        },
  { "Shkia (Sunset)",         "sunset"              },
  { "Bein Hashmashot",        "beinHaShmashos"      },
  { "Tzeit 7.083\xc2\xb0",   "tzeit7083deg"        },  /* UTF-8 degree sign */
  { "Tzeit 8.5\xc2\xb0",     "tzeit85deg"          },
  { "Tzeit 42 min",           "tzeit42min"          },
  { "Tzeit 50 min",           "tzeit50min"          },
  { "Tzeit 72 min",           "tzeit72min"          },
  { "Shabat / YT End",        "tzeit72min"          },  /* placeholder row  */
};

/* -------------------------------------------------------------------------
 * App state
 * ---------------------------------------------------------------------- */

/* In-memory zman time strings, e.g. "06:03" or "--:--" if not yet fetched */
static char s_zman_times[NUM_ZMANIM][TIME_STR_LEN];

/* Bitmask: bit N set means zman N is pinned to the timeline */
static uint32_t s_pin_mask = 0;

/* Tzeit opinion currently in use */
static uint8_t s_tzeit_opinion = TZEIT_7083;

/* Saved location strings */
static char s_latitude[COORD_STR_LEN]  = "";
static char s_longitude[COORD_STR_LEN] = "";

/* UI handles */
static Window    *s_main_window;
static MenuLayer *s_menu_layer;
static TextLayer *s_status_layer;   /* shows "Loading…" or error messages  */

/* -------------------------------------------------------------------------
 * Persist helpers
 * ---------------------------------------------------------------------- */

/* Load all persisted state into memory */
static void prv_load_persist(void) {
  /* Pin bitmask */
  if (persist_exists(PERSIST_PINS)) {
    s_pin_mask = persist_read_int(PERSIST_PINS);
  }

  /* Tzeit opinion */
  if (persist_exists(PERSIST_TZEIT)) {
    s_tzeit_opinion = (uint8_t)persist_read_int(PERSIST_TZEIT);
  }

  /* Location strings */
  if (persist_exists(PERSIST_LAT)) {
    persist_read_string(PERSIST_LAT, s_latitude, sizeof(s_latitude));
  }
  if (persist_exists(PERSIST_LON)) {
    persist_read_string(PERSIST_LON, s_longitude, sizeof(s_longitude));
  }

  /* Cached zman time strings */
  for (int i = 0; i < NUM_ZMANIM; i++) {
    if (persist_exists(PERSIST_ZMAN_BASE + i)) {
      persist_read_string(PERSIST_ZMAN_BASE + i,
                          s_zman_times[i],
                          TIME_STR_LEN);
    } else {
      strncpy(s_zman_times[i], "--:--", TIME_STR_LEN);
    }
  }
}

/* Save pin bitmask to persist */
static void prv_save_pins(void) {
  persist_write_int(PERSIST_PINS, s_pin_mask);
}

/* Save a single zman time string to persist */
static void prv_save_zman_time(int index, const char *time_str) {
  persist_write_string(PERSIST_ZMAN_BASE + index, time_str);
}

/* -------------------------------------------------------------------------
 * Pin helpers
 * ---------------------------------------------------------------------- */

static bool prv_is_pinned(int index) {
  return (s_pin_mask & (1u << index)) != 0;
}

static void prv_set_pinned(int index, bool pinned) {
  if (pinned) {
    s_pin_mask |= (1u << index);
  } else {
    s_pin_mask &= ~(1u << index);
  }
  prv_save_pins();
}

/* -------------------------------------------------------------------------
 * AppMessage — outbound (watch → phone)
 * ---------------------------------------------------------------------- */

/* Request the JS layer to fetch zmanim for the saved location */
static void prv_request_zmanim(void) {
  DictionaryIterator *iter;
  AppMessageResult result = app_message_outbox_begin(&iter);
  if (result != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "outbox_begin failed: %d", (int)result);
    return;
  }

  /* Tell JS which tzeit opinion to use */
  dict_write_uint8(iter, KEY_TZEIT_OPINION, s_tzeit_opinion);

  /* Send location if we have it; otherwise request GPS */
  if (s_latitude[0] != '\0' && s_longitude[0] != '\0') {
    dict_write_cstring(iter, KEY_LATITUDE,  s_latitude);
    dict_write_cstring(iter, KEY_LONGITUDE, s_longitude);
    dict_write_uint8(iter, KEY_FETCH_ZMANIM, 1);
  } else {
    /* No saved location — ask JS to use GPS */
    dict_write_uint8(iter, KEY_USE_GPS, 1);
    dict_write_uint8(iter, KEY_FETCH_ZMANIM, 1);
  }

  app_message_outbox_send();
}

/* Send a pin or unpin action to the JS layer */
static void prv_send_pin_action(int index, bool pin) {
  /* We need the ISO time from the JS side to actually push a pin.
   * Here we send the action + zman key + display time.
   * The JS layer must look up the full ISO timestamp it fetched earlier. */
  DictionaryIterator *iter;
  AppMessageResult result = app_message_outbox_begin(&iter);
  if (result != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "pin outbox_begin failed: %d", (int)result);
    return;
  }

  dict_write_uint8(iter,   KEY_PIN_ACTION,  pin ? 1 : 0);
  dict_write_cstring(iter, KEY_PIN_KEY,     ZMAN_INFO[index].api_key);
  dict_write_cstring(iter, KEY_PIN_NAME,    ZMAN_INFO[index].display_name);
  dict_write_cstring(iter, KEY_PIN_ISO_TIME, s_zman_times[index]);

  app_message_outbox_send();
}

/* -------------------------------------------------------------------------
 * AppMessage — inbound callbacks (phone → watch)
 * ---------------------------------------------------------------------- */

/*
 * Map an AppMessage key value to a zman index.
 * Returns -1 if the key is not a zman time key.
 */
static int prv_key_to_zman_index(uint32_t key) {
  /* Zman keys are KEY_ALOT_HASHACHAR (5) through KEY_TZEIT (19) */
  if (key >= KEY_ALOT_HASHACHAR && key <= KEY_TZEIT) {
    return (int)(key - KEY_ALOT_HASHACHAR);
  }
  return -1;
}

static void prv_inbox_received(DictionaryIterator *iter, void *context) {
  Tuple *t = dict_read_first(iter);
  bool   got_zman = false;

  while (t != NULL) {
    int zman_idx = prv_key_to_zman_index(t->key);

    if (zman_idx >= 0 && zman_idx < NUM_ZMANIM) {
      /* It's a zman time string */
      strncpy(s_zman_times[zman_idx], t->value->cstring, TIME_STR_LEN);
      s_zman_times[zman_idx][TIME_STR_LEN - 1] = '\0';
      prv_save_zman_time(zman_idx, s_zman_times[zman_idx]);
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

  /* Refresh the menu if we received any zman data */
  if (got_zman && s_menu_layer) {
    layer_mark_dirty(menu_layer_get_layer(s_menu_layer));

    /* Hide the "Loading…" status layer once data arrives */
    if (s_status_layer) {
      layer_set_hidden(text_layer_get_layer(s_status_layer), true);
    }
  }
}

static void prv_inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "inbox dropped: %d", (int)reason);
}

static void prv_outbox_failed(DictionaryIterator *iter,
                               AppMessageResult    reason,
                               void               *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "outbox failed: %d", (int)reason);
}

/* -------------------------------------------------------------------------
 * MenuLayer callbacks
 * ---------------------------------------------------------------------- */

static uint16_t prv_menu_num_sections(MenuLayer *ml,
                                       void      *context) {
  return 1;
}

static uint16_t prv_menu_num_rows(MenuLayer *ml,
                                   uint16_t   section,
                                   void      *context) {
  return NUM_ZMANIM;
}

static int16_t prv_menu_row_height(MenuLayer        *ml,
                                    MenuIndex        *index,
                                    void             *context) {
  /* Slightly taller rows to fit both name and time comfortably */
  return 44;
}

static void prv_menu_draw_row(GContext   *ctx,
                               const Layer *cell_layer,
                               MenuIndex   *index,
                               void        *context) {
  int i = index->row;

  /* Build subtitle: time + pin indicator */
  char subtitle[16];
  if (prv_is_pinned(i)) {
    snprintf(subtitle, sizeof(subtitle), "%s  \xe2\x98\x85",
             s_zman_times[i]);   /* UTF-8 star ★ */
  } else {
    snprintf(subtitle, sizeof(subtitle), "%s", s_zman_times[i]);
  }

  menu_cell_basic_draw(ctx, cell_layer,
                       ZMAN_INFO[i].display_name,
                       subtitle,
                       NULL);
}

static void prv_menu_select(MenuLayer *ml,
                             MenuIndex *index,
                             void      *context) {
  int i = index->row;

  /* Toggle pin state */
  bool now_pinned = !prv_is_pinned(i);
  prv_set_pinned(i, now_pinned);

  /* Notify JS layer to push or delete the timeline pin */
  prv_send_pin_action(i, now_pinned);

  /* Redraw this row to update the star indicator */
  menu_layer_reload_data(ml);
}

/* -------------------------------------------------------------------------
 * Window lifecycle
 * ---------------------------------------------------------------------- */

static void prv_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect  bounds = layer_get_bounds(root);

  /* --- Status / loading text layer (shown until data arrives) --- */
  s_status_layer = text_layer_create(
    GRect(0, bounds.size.h / 2 - 20, bounds.size.w, 40));
  text_layer_set_text(s_status_layer, "Loading zmanim...");
  text_layer_set_text_alignment(s_status_layer, GTextAlignmentCenter);
  text_layer_set_font(s_status_layer,
                      fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  layer_add_child(root, text_layer_get_layer(s_status_layer));

  /* --- MenuLayer — full screen --- */
  s_menu_layer = menu_layer_create(bounds);
  menu_layer_set_callbacks(s_menu_layer, NULL, (MenuLayerCallbacks){
    .get_num_sections = prv_menu_num_sections,
    .get_num_rows     = prv_menu_num_rows,
    .get_cell_height  = prv_menu_row_height,
    .draw_row         = prv_menu_draw_row,
    .select_click     = prv_menu_select,
  });
  menu_layer_set_click_config_onto_window(s_menu_layer, window);
  layer_add_child(root, menu_layer_get_layer(s_menu_layer));

  /*
   * If we have cached data from persist, show it immediately and hide
   * the status layer. Otherwise leave "Loading zmanim..." visible.
   */
  bool have_cache = persist_exists(PERSIST_ZMAN_BASE); /* key 5 = first zman */
  if (have_cache) {
    layer_set_hidden(text_layer_get_layer(s_status_layer), true);
  } else {
    /* Menu is behind the status layer until data arrives */
    layer_set_hidden(menu_layer_get_layer(s_menu_layer), true);
  }
}

static void prv_window_unload(Window *window) {
  menu_layer_destroy(s_menu_layer);
  text_layer_destroy(s_status_layer);
  s_menu_layer   = NULL;
  s_status_layer = NULL;
}

/* -------------------------------------------------------------------------
 * App lifecycle
 * ---------------------------------------------------------------------- */

static void prv_init(void) {
  /* Load persisted state first so the UI has data immediately */
  prv_load_persist();

  /* Open AppMessage channel */
  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  app_message_register_outbox_failed(prv_outbox_failed);
  app_message_open(MSG_BUF_SIZE, MSG_BUF_SIZE);

  /* Create and push the main window */
  s_main_window = window_create();
  window_set_window_handlers(s_main_window, (WindowHandlers){
    .load   = prv_window_load,
    .unload = prv_window_unload,
  });
  window_stack_push(s_main_window, true /* animated */);

  /*
   * Request fresh zmanim from the phone.
   * If no location is saved, JS will use GPS (Clay will prompt on first
   * open and save coords back via AppMessage).
   */
  prv_request_zmanim();
}

static void prv_deinit(void) {
  window_destroy(s_main_window);
}

int main(void) {
  prv_init();
  app_event_loop();
  prv_deinit();
  return 0;
}