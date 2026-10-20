/*
 * index.js — Zmanim Pebble App (Phone / PebbleKit JS layer)
 *
 * Responsibilities:
 *   1. Clay configuration page
 *   2. Own the settings (read from Clay's saved settings) and the location
 *   3. Fetch zmanim from Hebcal and send them to the watch
 *   4. Push / delete Rebble Timeline pins
 *
 * Message keys are referenced by NAME (they must be declared in
 * package.json under pebble.messageKeys). Never use raw key numbers.
 *
 * ES5 only: no arrow functions, no const/let, no template literals.
 */

/* -------------------------------------------------------------------------
 * Clay configuration
 * ---------------------------------------------------------------------- */

var Clay = require('@rebble/clay');

var clayConfig = [
  {
    "type": "heading",
    "defaultValue": "Zmanim Settings"
  },
  {
    "type": "section",
    "items": [
      {
        "type": "heading",
        "defaultValue": "Location",
        "size": 4
      },
      {
        "type": "toggle",
        "messageKey": "USE_GPS",
        "label": "Use Phone GPS",
        "defaultValue": true,
        "description": "Automatically detect your location. Turn off to enter coordinates manually."
      },
      {
        "type": "input",
        "messageKey": "LATITUDE",
        "label": "Latitude",
        "defaultValue": "",
        "attributes": {
          "placeholder": "e.g. 40.8568",
          "type": "number",
          "step": "0.0001"
        },
        "description": "Decimal degrees, -90 to 90. Positive = North."
      },
      {
        "type": "input",
        "messageKey": "LONGITUDE",
        "label": "Longitude",
        "defaultValue": "",
        "attributes": {
          "placeholder": "e.g. -74.1286",
          "type": "number",
          "step": "0.0001"
        },
        "description": "Decimal degrees, -180 to 180. Negative = West."
      }
    ]
  },
  {
    "type": "section",
    "items": [
      {
        "type": "heading",
        "defaultValue": "Tzeit Opinion",
        "size": 4
      },
      {
        "type": "radiogroup",
        "messageKey": "TZEIT_OPINION",
        "label": "Nightfall (Tzeit)",
        "defaultValue": "0",
        "description": "Used for the \"Shabat / YT End\" row.",
        "options": [
          { "label": "7.083\u00b0 \u2014 3 medium stars (default)", "value": "0" },
          { "label": "8.5\u00b0 \u2014 3 small stars",               "value": "1" },
          { "label": "42 minutes after sunset",                     "value": "2" },
          { "label": "50 minutes after sunset",                     "value": "3" },
          { "label": "72 minutes \u2014 Rabbeinu Tam",              "value": "4" }
        ]
      }
    ]
  },
  {
    "type": "submit",
    "defaultValue": "Save Settings"
  }
];

/*
 * Runs inside the settings page itself, so it must be self-contained.
 * Greys out the manual coordinate fields while "Use Phone GPS" is on.
 */
function clayCustom() {
  var page = this;

  function sync() {
    var gps = page.getItemByMessageKey('USE_GPS');
    var lat = page.getItemByMessageKey('LATITUDE');
    var lon = page.getItemByMessageKey('LONGITUDE');
    if (gps.get()) {
      lat.disable();
      lon.disable();
    } else {
      lat.enable();
      lon.enable();
    }
  }

  page.on(page.EVENTS.AFTER_BUILD, function() {
    page.getItemByMessageKey('USE_GPS').on('change', sync);
    sync();
  });
}

/* Handles showConfiguration / webviewclosed automatically */
var clay = new Clay(clayConfig, clayCustom);

/* -------------------------------------------------------------------------
 * Constants
 * ---------------------------------------------------------------------- */

var HEBCAL_URL   = 'https://www.hebcal.com/zmanim';
var TIMELINE_API = 'https://timeline-api.rebble.io/v1/user/pins/';

var MAX_FETCH_RETRIES = 2;   /* retries after the first attempt */
var MAX_SEND_ATTEMPTS = 3;
var FETCH_TIMEOUT_MS  = 15000;

/*
 * Hebcal field -> AppMessage key NAME, in the same order as the rows on the
 * watch. The selected tzeit opinion is sent separately under TZEIT.
 */
var ZMAN_FIELDS = [
  { field: 'alotHaShachar',     key: 'ALOT_HASHACHAR'      },
  { field: 'misheyakir',        key: 'MISHEYAKIR'          },
  { field: 'misheyakirMachmir', key: 'MISHEYAKIR_MACHMIR'  },
  { field: 'sunrise',           key: 'SUNRISE'             },
  { field: 'sofZmanShma',       key: 'SOF_ZMAN_SHMA_GRA'   },
  { field: 'sofZmanShmaMGA',    key: 'SOF_ZMAN_SHMA_MGA'   },
  { field: 'sofZmanTfilla',     key: 'SOF_ZMAN_TFILLA_GRA' },
  { field: 'sofZmanTfillaMGA',  key: 'SOF_ZMAN_TFILLA_MGA' },
  { field: 'chatzot',           key: 'CHATZOT'             },
  { field: 'minchaGedola',      key: 'MINCHA_GEDOLA'       },
  { field: 'minchaKetana',      key: 'MINCHA_KETANA'       },
  { field: 'plagHaMincha',      key: 'PLAG_HAMINCHA'       },
  { field: 'sunset',            key: 'SUNSET'              },
  { field: 'beinHaShmashos',    key: 'BEIN_HASHMASHOT'     },
  { field: 'tzeit7083deg',      key: 'TZEIT_7083'          },
  { field: 'tzeit85deg',        key: 'TZEIT_8500'          },
  { field: 'tzeit42min',        key: 'TZEIT_42MIN'         },
  { field: 'tzeit50min',        key: 'TZEIT_50MIN'         },
  { field: 'tzeit72min',        key: 'TZEIT_72MIN'         }
];

/* Tzeit opinion index (from settings) -> Hebcal field */
var TZEIT_FIELDS = [
  'tzeit7083deg',
  'tzeit85deg',
  'tzeit42min',
  'tzeit50min',
  'tzeit72min'
];

/* The watch's "Shabat / YT End" row uses this pin key; it follows the setting */
var TZEIT_SELECTED_KEY = 'tzeitSelected';

/* -------------------------------------------------------------------------
 * State
 * ---------------------------------------------------------------------- */

/* Full ISO timestamps from the latest Hebcal fetch, keyed by Hebcal field */
var isoTimes = {};

/* Incremented on every refresh so stale responses can be ignored */
var currentRequestId = 0;

/* -------------------------------------------------------------------------
 * Utilities
 * ---------------------------------------------------------------------- */

function pad2(n) {
  return ('0' + n).slice(-2);
}

/* Today's date as YYYY-MM-DD in phone-local time */
function todayDateString() {
  var d = new Date();
  return d.getFullYear() + '-' + pad2(d.getMonth() + 1) + '-' + pad2(d.getDate());
}

/*
 * ISO timestamp (with UTC offset) -> "HH:MM" in the PHONE's time zone, which
 * is the zone the watch displays. Returns "--:--" if the time is missing, so
 * the watch never keeps a stale value.
 */
function isoToLocalHHMM(isoStr) {
  if (!isoStr || typeof isoStr !== 'string') { return '--:--'; }
  var d = new Date(isoStr);
  if (isNaN(d.getTime())) {
    var m = isoStr.match(/T(\d{2}:\d{2})/);
    return m ? m[1] : '--:--';
  }
  return pad2(d.getHours()) + ':' + pad2(d.getMinutes());
}

/* Best-effort IANA time zone of the phone, for the Hebcal request */
function guessTzid() {
  try {
    if (typeof Intl !== 'undefined' && Intl.DateTimeFormat) {
      var tz = Intl.DateTimeFormat().resolvedOptions().timeZone;
      if (tz) { return tz; }
    }
  } catch (e) { /* fall through */ }

  var offsetMin = -new Date().getTimezoneOffset();   /* minutes east of UTC */
  if (offsetMin % 60 === 0) {
    var h = offsetMin / 60;
    if (h === 0) { return 'UTC'; }
    /* Etc/GMT zones have inverted signs: UTC+5 is "Etc/GMT-5" */
    return 'Etc/GMT' + (h > 0 ? '-' : '+') + Math.abs(h);
  }
  return 'UTC';
}

function parseCoord(value, min, max) {
  var n = parseFloat(value);
  if (isNaN(n) || n < min || n > max) { return null; }
  return n;
}

/* Settings are saved by Clay in localStorage; fall back to defaults */
function loadSettings() {
  var s = { USE_GPS: true, LATITUDE: '', LONGITUDE: '', TZEIT_OPINION: 0 };
  try {
    var raw = localStorage.getItem('clay-settings');
    if (raw) {
      var saved = JSON.parse(raw);
      if (saved.USE_GPS !== undefined)   { s.USE_GPS   = !!saved.USE_GPS; }
      if (saved.LATITUDE !== undefined)  { s.LATITUDE  = saved.LATITUDE; }
      if (saved.LONGITUDE !== undefined) { s.LONGITUDE = saved.LONGITUDE; }
      if (saved.TZEIT_OPINION !== undefined) {
        var o = parseInt(saved.TZEIT_OPINION, 10);
        if (o >= 0 && o < TZEIT_FIELDS.length) { s.TZEIT_OPINION = o; }
      }
    }
  } catch (e) {
    console.log('[Zmanim] could not read saved settings: ' + e);
  }
  return s;
}

function saveLastCoords(lat, lng) {
  try {
    localStorage.setItem('lastCoords', JSON.stringify({ lat: lat, lng: lng }));
  } catch (e) { /* ignore */ }
}

function loadLastCoords() {
  try {
    var raw = localStorage.getItem('lastCoords');
    if (raw) {
      var c = JSON.parse(raw);
      if (c && c.lat && c.lng) { return c; }
    }
  } catch (e) { /* ignore */ }
  return null;
}

/* Pin key from the watch -> Hebcal field (handles the "selected tzeit" row) */
function resolveField(apiKey) {
  if (apiKey === TZEIT_SELECTED_KEY) {
    return TZEIT_FIELDS[loadSettings().TZEIT_OPINION];
  }
  return apiKey;
}

/*
 * Unique pin ID. Date.now() is included so re-pinning the same zman on the
 * same day gets a fresh ID (the timeline API rejects reuse of deleted IDs).
 */
function buildPinId(apiKey) {
  return 'zmanim-' + apiKey + '-' + todayDateString() + '-' + Date.now();
}

/* ISO string 15 minutes before the zman, or null if that is already past */
function reminderTime(isoStr) {
  var d = new Date(isoStr);
  if (isNaN(d.getTime())) { return null; }
  d.setMinutes(d.getMinutes() - 15);
  if (d.getTime() <= new Date().getTime()) { return null; }
  return d.toISOString();
}

/* -------------------------------------------------------------------------
 * Messaging to the watch
 * ---------------------------------------------------------------------- */

function sendToWatch(payload, attempt) {
  Pebble.sendAppMessage(
    payload,
    function() {
      console.log('[Zmanim] send OK');
    },
    function(e) {
      console.log('[Zmanim] send failed (attempt ' + (attempt + 1) + ')');
      if (attempt + 1 < MAX_SEND_ATTEMPTS) {
        setTimeout(function() { sendToWatch(payload, attempt + 1); },
                   1000 * (attempt + 1));
      }
    }
  );
}

/* -------------------------------------------------------------------------
 * Hebcal fetch
 * ---------------------------------------------------------------------- */

function fetchZmanim(lat, lng, tzeitOpinion, requestId, attempt) {
  var url = HEBCAL_URL + '?cfg=json' +
            '&latitude='  + encodeURIComponent(lat) +
            '&longitude=' + encodeURIComponent(lng) +
            '&tzid='      + encodeURIComponent(guessTzid()) +
            '&date='      + todayDateString();

  console.log('[Zmanim] Fetching zmanim (attempt ' + (attempt + 1) + ')');

  var xhr = new XMLHttpRequest();
  xhr.open('GET', url);
  xhr.timeout = FETCH_TIMEOUT_MS;

  var retried = false;
  function retry(reason) {
    if (retried) { return; }
    retried = true;
    console.log('[Zmanim] Hebcal fetch failed: ' + reason);
    if (attempt < MAX_FETCH_RETRIES) {
      setTimeout(function() {
        if (requestId === currentRequestId) {
          fetchZmanim(lat, lng, tzeitOpinion, requestId, attempt + 1);
        }
      }, 5000 * (attempt + 1));
    }
  }

  xhr.onload = function() {
    if (requestId !== currentRequestId) { return; }   /* superseded */

    if (xhr.status !== 200) {
      retry('HTTP ' + xhr.status);
      return;
    }

    var data;
    try {
      data = JSON.parse(xhr.responseText);
    } catch (e) {
      console.log('[Zmanim] JSON parse error: ' + e);
      return;
    }
    if (!data || !data.times) {
      console.log('[Zmanim] Unexpected Hebcal response shape');
      return;
    }

    /* Cache the full ISO timestamps for building pins */
    isoTimes = {};
    for (var field in data.times) {
      if (data.times.hasOwnProperty(field)) {
        isoTimes[field] = data.times[field];
      }
    }

    var payload = {};
    var i;
    for (i = 0; i < ZMAN_FIELDS.length; i++) {
      payload[ZMAN_FIELDS[i].key] = isoToLocalHHMM(isoTimes[ZMAN_FIELDS[i].field]);
      if (!isoTimes[ZMAN_FIELDS[i].field]) {
        console.log('[Zmanim] Hebcal returned no value for: ' + ZMAN_FIELDS[i].field);
      }
    }
    /* The selected tzeit feeds the "Shabat / YT End" row */
    payload.TZEIT = isoToLocalHHMM(isoTimes[TZEIT_FIELDS[tzeitOpinion]]);

    console.log('[Zmanim] Sending zmanim to watch');
    sendToWatch(payload, 0);
  };

  xhr.onerror   = function() { retry('network error'); };
  xhr.ontimeout = function() { retry('timeout'); };

  xhr.send();
}

/* -------------------------------------------------------------------------
 * Location
 * ---------------------------------------------------------------------- */

function fetchWithGPS(tzeitOpinion, requestId) {
  console.log('[Zmanim] Requesting GPS...');

  navigator.geolocation.getCurrentPosition(
    function(pos) {
      if (requestId !== currentRequestId) { return; }
      var lat = pos.coords.latitude.toFixed(4);
      var lng = pos.coords.longitude.toFixed(4);
      saveLastCoords(lat, lng);
      fetchZmanim(lat, lng, tzeitOpinion, requestId, 0);
    },
    function(err) {
      if (requestId !== currentRequestId) { return; }
      console.log('[Zmanim] GPS error: ' + err.message);
      var last = loadLastCoords();
      if (last) {
        console.log('[Zmanim] Using last known location');
        fetchZmanim(last.lat, last.lng, tzeitOpinion, requestId, 0);
      }
    },
    { timeout: 15000, maximumAge: 300000 }
  );
}

/*
 * Single entry point: read the saved settings, pick the location source, and
 * fetch. Called on startup, after the settings page closes, and when the
 * watch asks for a refresh.
 */
function refresh() {
  var requestId = ++currentRequestId;
  var s = loadSettings();

  if (!s.USE_GPS) {
    var lat = parseCoord(s.LATITUDE, -90, 90);
    var lng = parseCoord(s.LONGITUDE, -180, 180);
    if (lat !== null && lng !== null) {
      fetchZmanim(lat.toFixed(4), lng.toFixed(4), s.TZEIT_OPINION, requestId, 0);
      return;
    }
    console.log('[Zmanim] Manual coordinates missing or invalid; using GPS');
  }

  fetchWithGPS(s.TZEIT_OPINION, requestId);
}

/* -------------------------------------------------------------------------
 * Rebble Timeline pins
 * ---------------------------------------------------------------------- */

/* Tell the watch a pin / unpin failed so it can roll back its toggle */
function pinFailed(action, apiKey) {
  var payload = { PIN_ACTION: action, PIN_KEY: apiKey, PIN_RESULT: 0 };
  sendToWatch(payload, 0);
}

function deletePinById(token, id, done) {
  var xhr = new XMLHttpRequest();
  xhr.open('DELETE', TIMELINE_API + encodeURIComponent(id));
  xhr.setRequestHeader('X-User-Token', token);
  xhr.onload = function() {
    console.log('[Zmanim] pin delete: ' + xhr.status);
    /* 404 means it is already gone, which is what we want */
    done((xhr.status >= 200 && xhr.status < 300) || xhr.status === 404);
  };
  xhr.onerror = function() {
    console.log('[Zmanim] pin delete network error');
    done(false);
  };
  xhr.send();
}

function pushPin(token, apiKey, name) {
  var isoStr = isoTimes[resolveField(apiKey)];
  if (!isoStr) {
    console.log('[Zmanim] No ISO time cached for: ' + apiKey);
    pinFailed(1, apiKey);
    return;
  }

  /* Remove any older pin we still have for this zman (best effort) */
  var oldId = localStorage.getItem('pinId-' + apiKey);
  if (oldId) {
    deletePinById(token, oldId, function() {});
  }

  /* One ID, used both for the PUT and for the later DELETE */
  var id      = buildPinId(apiKey);
  var remTime = reminderTime(isoStr);

  var pin = {
    id:   id,
    time: isoStr,
    layout: {
      type:     'genericPin',
      title:    name,
      subtitle: 'Halachic time',
      tinyIcon: 'system://images/ALARM_CLOCK'
    }
  };

  if (remTime) {
    pin.reminders = [{
      time: remTime,
      layout: {
        type:     'genericReminder',
        title:    name + ' in 15 min',
        tinyIcon: 'system://images/ALARM_CLOCK'
      }
    }];
  }

  var xhr = new XMLHttpRequest();
  xhr.open('PUT', TIMELINE_API + encodeURIComponent(id));
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.setRequestHeader('X-User-Token', token);
  xhr.onload = function() {
    console.log('[Zmanim] pin push: ' + xhr.status);
    if (xhr.status >= 200 && xhr.status < 300) {
      localStorage.setItem('pinId-' + apiKey, id);
    } else {
      pinFailed(1, apiKey);
    }
  };
  xhr.onerror = function() {
    console.log('[Zmanim] pin push network error');
    pinFailed(1, apiKey);
  };
  xhr.send(JSON.stringify(pin));
}

function deletePin(token, apiKey) {
  var id = localStorage.getItem('pinId-' + apiKey);
  if (!id) {
    console.log('[Zmanim] No stored pin ID for: ' + apiKey);
    return;   /* nothing exists to delete */
  }
  deletePinById(token, id, function(ok) {
    if (ok) {
      localStorage.removeItem('pinId-' + apiKey);
    } else {
      pinFailed(0, apiKey);
    }
  });
}

function handlePinRequest(action, apiKey, name) {
  Pebble.getTimelineToken(
    function(token) {
      if (action === 1) {
        pushPin(token, apiKey, name);
      } else {
        deletePin(token, apiKey);
      }
    },
    function(err) {
      console.log('[Zmanim] timeline token error: ' + err);
      pinFailed(action, apiKey);
    }
  );
}

/* -------------------------------------------------------------------------
 * PebbleKit JS events
 * ---------------------------------------------------------------------- */

Pebble.addEventListener('ready', function() {
  console.log('[Zmanim] JS layer ready');
  refresh();
});

/* Clay saves the new settings first (it registered its listener earlier) */
Pebble.addEventListener('webviewclosed', function(e) {
  if (e && e.response) {
    refresh();
  }
});

Pebble.addEventListener('appmessage', function(e) {
  var msg = e.payload;

  if (msg.PIN_ACTION !== undefined) {
    handlePinRequest(msg.PIN_ACTION, msg.PIN_KEY, msg.PIN_NAME);
    return;
  }

  if (msg.FETCH_ZMANIM) {
    refresh();
  }
});
