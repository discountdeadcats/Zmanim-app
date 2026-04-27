/*
 * index.js — Zmanim Pebble App (Phone/JS Layer)
 *
 * Responsibilities:
 *   1. Clay configuration page (settings UI on phone)
 *   2. Fetch zmanim from Hebcal API using saved or GPS location
 *   3. Relay zmanim to watch via AppMessage
 *   4. Push / delete Rebble Timeline pins directly (no backend needed)
 *
 * Runs in PebbleKit JS on the phone. ES5 only — no arrow functions,
 * no const/let, no template literals, no destructuring.
 */

/* -------------------------------------------------------------------------
 * Clay configuration
 * ---------------------------------------------------------------------- */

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
        "defaultValue": false,
        "description": "Automatically detect your location. Disable to enter coordinates manually."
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
        "description": "Decimal degrees. Positive = North."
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
        "description": "Decimal degrees. Negative = West."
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

/* Initialise Clay — handles showConfiguration and webviewclosed automatically */
var Clay = require('@rebble/clay');
var clay = new Clay(clayConfig);

/* -------------------------------------------------------------------------
 * AppMessage key numbers — must match CloudPebble message key order exactly
 * ---------------------------------------------------------------------- */

var KEY_FETCH_ZMANIM        = 0;
var KEY_LATITUDE            = 1;
var KEY_LONGITUDE           = 2;
var KEY_USE_GPS             = 3;
var KEY_TZEIT_OPINION       = 4;
var KEY_ALOT_HASHACHAR      = 5;
var KEY_MISHEYAKIR          = 6;
var KEY_MISHEYAKIR_MACHMIR  = 7;
var KEY_SUNRISE             = 8;
var KEY_SOF_ZMAN_SHMA_GRA   = 9;
var KEY_SOF_ZMAN_SHMA_MGA   = 10;
var KEY_SOF_ZMAN_TFILLA_GRA = 11;
var KEY_SOF_ZMAN_TFILLA_MGA = 12;
var KEY_CHATZOT             = 13;
var KEY_MINCHA_GEDOLA       = 14;
var KEY_MINCHA_KETANA       = 15;
var KEY_PLAG_HAMINCHA       = 16;
var KEY_SUNSET              = 17;
var KEY_BEIN_HASHMASHOT     = 18;
var KEY_TZEIT               = 19;
var KEY_PIN_ACTION          = 20;
var KEY_PIN_KEY             = 21;
var KEY_PIN_ISO_TIME        = 22;
var KEY_PIN_NAME            = 23;

/* -------------------------------------------------------------------------
 * Zmanim field mapping
 * ---------------------------------------------------------------------- */

/*
 * Ordered list of Hebcal fields to send to the watch, paired with their
 * AppMessage key number. Tzeit is handled separately.
 */
var ZMAN_FIELDS = [
  { field: 'alotHaShachar',    key: KEY_ALOT_HASHACHAR      },
  { field: 'misheyakir',       key: KEY_MISHEYAKIR          },
  { field: 'misheyakirMachmir',key: KEY_MISHEYAKIR_MACHMIR  },
  { field: 'sunrise',          key: KEY_SUNRISE             },
  { field: 'sofZmanShma',      key: KEY_SOF_ZMAN_SHMA_GRA  },
  { field: 'sofZmanShmaMGA',   key: KEY_SOF_ZMAN_SHMA_MGA  },
  { field: 'sofZmanTfilla',    key: KEY_SOF_ZMAN_TFILLA_GRA },
  { field: 'sofZmanTfillaMGA', key: KEY_SOF_ZMAN_TFILLA_MGA },
  { field: 'chatzot',          key: KEY_CHATZOT             },
  { field: 'minchaGedola',     key: KEY_MINCHA_GEDOLA       },
  { field: 'minchaKetana',     key: KEY_MINCHA_KETANA       },
  { field: 'plagHaMincha',     key: KEY_PLAG_HAMINCHA       },
  { field: 'sunset',           key: KEY_SUNSET              },
  { field: 'beinHaShmashos',   key: KEY_BEIN_HASHMASHOT     }
];

/*
 * Maps tzeit opinion index → Hebcal API field name.
 * Must match TZEIT_* constants in main.c.
 */
var TZEIT_FIELDS = [
  'tzeit7083deg',   /* 0 — default: 7.083 degrees */
  'tzeit85deg',     /* 1 — 8.5 degrees            */
  'tzeit42min',     /* 2 — 42 minutes             */
  'tzeit50min',     /* 3 — 50 minutes             */
  'tzeit72min'      /* 4 — 72 min / Rabbeinu Tam  */
];

/* -------------------------------------------------------------------------
 * Module-level state
 * ---------------------------------------------------------------------- */

/*
 * Full ISO timestamps from the most recent Hebcal fetch.
 * Keyed by Hebcal field name.
 * Required for building accurate timeline pin JSON.
 */
var isoTimes = {};

/* -------------------------------------------------------------------------
 * Utility functions
 * ---------------------------------------------------------------------- */

/* Extract HH:MM from an ISO 8601 timestamp string */
function isoToHHMM(isoStr) {
  if (!isoStr || typeof isoStr !== 'string') { return '--:--'; }
  var match = isoStr.match(/T(\d{2}:\d{2})/);
  return match ? match[1] : '--:--';
}

/* Build today's date string YYYY-MM-DD in local time */
function todayDateString() {
  var d  = new Date();
  var mm = ('0' + (d.getMonth() + 1)).slice(-2);
  var dd = ('0' + d.getDate()).slice(-2);
  return d.getFullYear() + '-' + mm + '-' + dd;
}

/*
 * Build a pin ID for a given zman.
 * Includes Date.now() so re-pinning the same zman on the same day
 * gets a fresh ID — the Rebble API rejects reuse of deleted pin IDs.
 */
function buildPinId(hebcalKey) {
  return 'zmanim-' + hebcalKey + '-' + todayDateString() + '-' + Date.now();
}

/* Build a 15-minute-early ISO string for the reminder */
function reminderTime(isoStr) {
  if (!isoStr) { return null; }
  var d = new Date(isoStr);
  if (isNaN(d.getTime())) { return null; }
  d.setMinutes(d.getMinutes() - 15);
  return d.toISOString();
}

/* -------------------------------------------------------------------------
 * Hebcal API fetch
 * ---------------------------------------------------------------------- */

function fetchZmanim(lat, lng, tzeitOpinion) {
  var tzeitField = TZEIT_FIELDS[tzeitOpinion] || TZEIT_FIELDS[0];

  var url = 'https://www.hebcal.com/zmanim?cfg=json' +
            '&latitude='  + encodeURIComponent(lat) +
            '&longitude=' + encodeURIComponent(lng) +
            '&tzid=America/New_York';

  console.log('[Zmanim] Fetching: ' + url);

  var xhr = new XMLHttpRequest();
  xhr.open('GET', url);

  xhr.onload = function() {
    if (xhr.status !== 200) {
      console.log('[Zmanim] Hebcal HTTP error: ' + xhr.status);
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

    /* Cache all ISO timestamps for use when building pin JSON */
    isoTimes = {};
    for (var field in data.times) {
      if (data.times.hasOwnProperty(field)) {
        isoTimes[field] = data.times[field];
      }
    }

    /* Build AppMessage payload */
    var payload = {};
    var i, entry;

    for (i = 0; i < ZMAN_FIELDS.length; i++) {
      entry = ZMAN_FIELDS[i];
      if (isoTimes[entry.field]) {
        payload[entry.key] = isoToHHMM(isoTimes[entry.field]);
      }
    }

    /* Send only the selected tzeit opinion as KEY_TZEIT */
    if (isoTimes[tzeitField]) {
      payload[KEY_TZEIT] = isoToHHMM(isoTimes[tzeitField]);
    }

    console.log('[Zmanim] Sending zmanim to watch');

    Pebble.sendAppMessage(
      payload,
      function() { console.log('[Zmanim] send OK'); },
      function(e) { console.log('[Zmanim] send FAIL: ' + JSON.stringify(e)); }
    );
  };

  xhr.onerror = function() {
    console.log('[Zmanim] XHR network error');
  };

  xhr.send();
}

/* -------------------------------------------------------------------------
 * GPS location
 * ---------------------------------------------------------------------- */

function fetchWithGPS(tzeitOpinion) {
  console.log('[Zmanim] Requesting GPS...');

  navigator.geolocation.getCurrentPosition(
    function(pos) {
      var lat = pos.coords.latitude.toFixed(4);
      var lng = pos.coords.longitude.toFixed(4);
      console.log('[Zmanim] GPS: ' + lat + ', ' + lng);

      /* Send coords back to watch for persist caching */
      var coordMsg = {};
      coordMsg[KEY_LATITUDE]  = lat;
      coordMsg[KEY_LONGITUDE] = lng;
      Pebble.sendAppMessage(coordMsg, function() {}, function() {});

      fetchZmanim(lat, lng, tzeitOpinion);
    },
    function(err) {
      console.log('[Zmanim] GPS error: ' + err.message);
    },
    { timeout: 15000, maximumAge: 300000 }
  );
}

/* -------------------------------------------------------------------------
 * Rebble Timeline — push / delete pins directly (no backend needed)
 * ---------------------------------------------------------------------- */

var TIMELINE_API = 'https://timeline-api.rebble.io/v1/user/pins/';

function pushPin(token, hebcalKey, name) {
  var isoStr = isoTimes[hebcalKey];
  if (!isoStr) {
    console.log('[Zmanim] No ISO time cached for: ' + hebcalKey);
    return;
  }

  var id      = buildPinId(hebcalKey);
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
  };
  xhr.onerror = function() {
    console.log('[Zmanim] pin push network error');
  };
  xhr.send(JSON.stringify(pin));
}

function deletePin(token, hebcalKey) {
  /*
   * Because buildPinId() includes Date.now(), we store the last used pin ID
   * in localStorage so we can delete it accurately later.
   */
  var id = localStorage.getItem('pinId-' + hebcalKey);
  if (!id) {
    console.log('[Zmanim] No stored pin ID for: ' + hebcalKey);
    return;
  }

  var xhr = new XMLHttpRequest();
  xhr.open('DELETE', TIMELINE_API + encodeURIComponent(id));
  xhr.setRequestHeader('X-User-Token', token);
  xhr.onload = function() {
    console.log('[Zmanim] pin delete: ' + xhr.status);
    if (xhr.status === 200) {
      localStorage.removeItem('pinId-' + hebcalKey);
    }
  };
  xhr.onerror = function() {
    console.log('[Zmanim] pin delete network error');
  };
  xhr.send();
}

/* -------------------------------------------------------------------------
 * PebbleKit JS event handlers
 * ---------------------------------------------------------------------- */

Pebble.addEventListener('ready', function() {
  console.log('[Zmanim] JS layer ready');
});

Pebble.addEventListener('appmessage', function(e) {
  var msg = e.payload;
  console.log('[Zmanim] appmessage: ' + JSON.stringify(msg));

  /* Handle pin/unpin action */
  if (msg[KEY_PIN_ACTION] !== undefined && !msg[KEY_FETCH_ZMANIM]) {
    var action    = msg[KEY_PIN_ACTION];
    var hebcalKey = msg[KEY_PIN_KEY];
    var name      = msg[KEY_PIN_NAME];

    Pebble.getTimelineToken(
      function(token) {
        if (action === 1) {
          /* Store the pin ID before pushing so we can delete it later */
          var id = buildPinId(hebcalKey);
          localStorage.setItem('pinId-' + hebcalKey, id);
          pushPin(token, hebcalKey, name);
        } else {
          deletePin(token, hebcalKey);
        }
      },
      function(err) {
        console.log('[Zmanim] timeline token error: ' + err);
      }
    );
    return;
  }

  /* Handle zmanim fetch request */
  if (msg[KEY_FETCH_ZMANIM]) {
    var tzeitOpinion = (msg[KEY_TZEIT_OPINION] !== undefined)
      ? msg[KEY_TZEIT_OPINION]
      : 0;

    if (msg[KEY_USE_GPS] ||
        msg[KEY_LATITUDE] === undefined ||
        msg[KEY_LATITUDE] === '') {
      fetchWithGPS(tzeitOpinion);
    } else {
      fetchZmanim(
        String(msg[KEY_LATITUDE]),
        String(msg[KEY_LONGITUDE]),
        tzeitOpinion
      );
    }
  }
});