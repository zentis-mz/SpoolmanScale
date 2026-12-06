#include "services/label_printer.h"

#include <stdio.h>
#include <ctype.h>
#include <string.h>

#include "hardware/sd_logger.h"
#include "lang.h"
#include "services/brother_ql.h"
#include "services/niimbot.h"
#include "services/phomemo_m_series.h"
#include "services/prefs_store.h"
#include "services/tspl_printer.h"
#include "services/wifi_manager.h"

// The NVS keys. 15 characters at most, and never renamed: they sit in the
// NVS of every device that ever picked a printer.
#define LP_KEY_MODEL "printer_model"
#define LP_KEY_ADDR  "printer_addr"
#define LP_KEY_NAME  "printer_name"
#define LP_KEY_W     "printer_w"
#define LP_KEY_H     "printer_h"
#define LP_KEY_ASK   "printer_ask"
// The last unchecked size picked, which the print sheet's size button keeps
// in its round next to the checked ones (Nikolai, 18.11.2026).
#define LP_KEY_CUSTOM_W "printer_cw"
#define LP_KEY_CUSTOM_L "printer_cl"
// The offset belongs to one printer, not to the scale: "px" and the device's
// address without colons, 14 characters. A second printer starts at 0, and
// the first gets its own back when it is picked again (Nikolai, 30.09.2026).
#define LP_KEY_XOFF_PREFIX "px"
// The network printer's own settings, apart from the Bluetooth printer's, so
// each survives the other being chosen: its IPv4 address and its roll kind.
#define LP_KEY_HOST    "printer_ip"
#define LP_KEY_DIE_CUT "printer_diecut"

static const LabelPrinterProfile PROFILE_NONE = {};
// M220: 2 inch head, 576 dots, takes stock from 20 to 75 mm wide; the vendor
// app pads narrower rows to 576 and wider ones to 648. Hardware proven.
static const LabelPrinterProfile PROFILE_M220 = {
  LP_MODEL_M220, "Phomemo", "M220", 40, 30, 20, 75, 10, 150, 576, 648, false, true,
  203, LP_PROTO_PHOMEMO_M220
};
// M110: 48 mm head, 384 dots. Same transport, own preamble. A user printed
// with this profile on an M100 (09.2026), which proves the M110 bytes.
// Phomemo sells rolls from 20 to 50 mm for the M100, M110, M110S and M120;
// a 50 mm roll prints 48 mm of it, as on the NIIMBOT B1. Asked for by a
// user (05.12.2026); nobody has printed 50 mm on a Phomemo yet.
static const LabelPrinterProfile PROFILE_M110 = {
  LP_MODEL_M110, "Phomemo", "M110", 40, 30, 20, 50, 10, 150, 384, 384, false, true,
  203, LP_PROTO_PHOMEMO_M110
};
// M110S: the M110's bytes, but its roll runs against the right wall, and a
// 384 dot row lands about 1 mm left of it even with the label at the row's
// right end (issue #55). Phomemo's own app, and a USB tool written for this
// printer, send a row exactly as wide as the label and let the printer place
// it: a base width of 0 does that here, and leaves no offset to set. The
// reporter's calibration page sat centred on 40 x 30 with beta.63.
static const LabelPrinterProfile PROFILE_M110S = {
  LP_MODEL_M110S, "Phomemo", "M110S", 40, 30, 20, 50, 10, 150, 0, 384, false, true,
  203, LP_PROTO_PHOMEMO_M110
};
// M100: the M110's head and bytes under its own name, so a user finds it.
static const LabelPrinterProfile PROFILE_M100 = {
  LP_MODEL_M100, "Phomemo", "M100", 40, 30, 20, 50, 10, 150, 384, 384, false, true,
  203, LP_PROTO_PHOMEMO_M110
};
// The siblings Phomemo sells the same label rolls for. phomemo-tools shows
// the M120 speaking the M110 protocol; the M200 and M221 take the M220's
// 20 to 80 mm stock at 203 dpi. Experimental until a user has printed.
static const LabelPrinterProfile PROFILE_M120 = {
  LP_MODEL_M120, "Phomemo", "M120", 40, 30, 20, 50, 10, 150, 384, 384, true, true,
  203, LP_PROTO_PHOMEMO_M110
};
static const LabelPrinterProfile PROFILE_M200 = {
  LP_MODEL_M200, "Phomemo", "M200", 40, 30, 20, 75, 10, 150, 576, 648, true, true,
  203, LP_PROTO_PHOMEMO_M220
};
static const LabelPrinterProfile PROFILE_M221 = {
  LP_MODEL_M221, "Phomemo", "M221", 40, 30, 20, 75, 10, 150, 576, 648, true, true,
  203, LP_PROTO_PHOMEMO_M220
};

// PM241-BT and PM245-BT: a 4 x 6 inch shipping label printer, 203 dpi direct thermal, head
// 108 mm (864 dots), stock 25 to 117 mm wide. It speaks TSPL, and unlike the
// M-series it has no rolls held against a wall: the printer places the label
// from SIZE, so the row is as wide as the label and there is no offset to set
// (base width 0, as on the M110S). Reaches the scale over BLE only, the
// Phomemo ff00 service. A user printed on a PM245-BT (PR #80, 09.11.2026);
// the PM241-BT is the same class but has not been tried, so only it is
// marked untried, and the profile itself no longer experimental.
static const LabelPrinterProfile PROFILE_PM241 = {
  LP_MODEL_PM241, "Phomemo", "PM245-BT, PM241-BT", 40, 30, 25, 108, 10, 150, 0, 864, false, true,
  203, LP_PROTO_TSPL, "PM241-BT"
};

// NIIMBOT's 50 mm class: B1, B21, B21S and B21 C2B at 384 dots, the B203 at
// 400, all 203 dpi. The printer says which it is and the driver pads the
// row. Its standard roll is 50 x 30, of which the 48 mm head prints 48. The
// protocol is from niimbluelib. A user printed on a B1 several times, 40 x 30
// (14.10.2026); the B21 and B203 share the driver but have not been tried.
static const LabelPrinterProfile PROFILE_NIIMBOT_B = {
  LP_MODEL_NIIMBOT_B, "NIIMBOT", "B1, B21, B203", 50, 30, 20, 50, 10, 150, 384, 384, false, true,
  203, LP_PROTO_NIIMBOT
};
// NIIMBOT M2: 300 dpi, 567 dots, which is 71 bytes and so a 568 dot row.
// Prints through a ribbon, so the label survives the dryer. Same protocol,
// the B1's sequence. 50 x 30 is the first roll for it (Nikolai, 21.10.2026),
// of which the 48 mm head prints 48, as on the B1. Only 50 mm wide: NIIMBOT
// sells no 40 x 30 roll for it, and no layout of ours fits a narrower one.
// Hardware proven: Nikolai printed on it with the original white 50 x 30
// roll and black ribbon (22.10.2026).
static const LabelPrinterProfile PROFILE_NIIMBOT_M2 = {
  LP_MODEL_NIIMBOT_M2, "NIIMBOT", "M2", 50, 30, 50, 50, 10, 150, 568, 568, false, false,
  300, LP_PROTO_NIIMBOT
};
// NIIMBOT B1 Pro: model id 0x1001, 300 dpi, a 567 dot head, which is 71 bytes
// and so a 568 dot row, as on the M2. It prints by heat on the paper, no
// ribbon, so the label does not survive the dryer, and takes rolls from 20 to
// 50 mm wide like the B1. Its print sequence is the V4 task, the one the D110
// M has on protocol 4; the B1 Pro itself reports protocol 5. A user printed on
// one with this change on dev, v0.8.4-beta.69 (24.11.2026).
static const LabelPrinterProfile PROFILE_NIIMBOT_B1PRO = {
  LP_MODEL_NIIMBOT_B1PRO, "NIIMBOT", "B1 Pro", 50, 30, 20, 50, 10, 150, 568, 568, false, true,
  300, LP_PROTO_NIIMBOT
};

// NIIMBOT D110 and D110 M: 96 dots, 12 mm, 203 dpi, each on its task from
// niimbluelib (the D110 M on the V4 task from protocol 4 on). The roll runs
// lengthwise under the head, so a 12 x 40 label is 96 dots across and 320
// along the feed, and what is on it is drawn lying and turned
// (labelPrinterIsTape()). Only 12 x 40, the roll a D110 M reports as
// T12*40-160 (31.10.2026); 12 mm is all the head prints, a wider roll would
// print the same 12. A user printed a test and a spool label on a D110 M
// (01.11.2026); the D110 shares the renderer but has not been tried. The
// proven one comes first in the name.
static const LabelPrinterProfile PROFILE_NIIMBOT_D110 = {
  LP_MODEL_NIIMBOT_D110, "NIIMBOT", "D110 M, D110", 12, 40, 12, 12, 40, 40, 96, 96, false, true,
  203, LP_PROTO_NIIMBOT, "D110"
};

// Brother QL over WLAN (services/brother_ql.h): 300 dpi, a raw socket on port
// 9100, the label sizes from Brother's roll table rather than a free range
// (the range below only bounds it). The raster is as wide as the label
// (base width 0) and the driver puts it where the roll runs on the head, so
// there is no offset to set. The QL-810W/820NWB, 720 pins and up to 62 mm,
// printed DK-11209 in the Eifel-Joe fork of this firmware, where this
// integration comes from; the QL-1100/1110NWB, 1296 pins, follows Brother's
// QL-1100 raster reference. A QL-1110NWB printed
// 62 mm continuous tape, 30 mm long, from this firmware (06.12.2026), which
// puts the raster where the head's print area is; the QL-1100 is the same
// head but has not been tried, so only it is marked untried. Its rolls stop
// at 62 mm here: a 102 mm roll needs 1164 dots, past the 1024 a raster may be
// (LABEL_RASTER_MAX_W).
static const LabelPrinterProfile PROFILE_BROTHER_QL820 = {
  LP_MODEL_BROTHER_QL820, "Brother", "QL-820NWB, QL-810W", 62, 29, 12, 62,
  BROTHER_QL_CONT_MIN_MM, BROTHER_QL_CONT_MAX_MM, 0, 720, false, true, 300, LP_PROTO_BROTHER_QL
};
static const LabelPrinterProfile PROFILE_BROTHER_QL1110 = {
  LP_MODEL_BROTHER_QL1110, "Brother", "QL-1110NWB, QL-1100", 62, 29, 12, 62,
  BROTHER_QL_CONT_MIN_MM, BROTHER_QL_CONT_MAX_MM, 0, 696, false, true, 300, LP_PROTO_BROTHER_QL,
  "QL-1100"
};

const LabelPrinterModel LABEL_PRINTER_MODELS[] = {
  LP_MODEL_M220, LP_MODEL_NIIMBOT_M2, LP_MODEL_M110, LP_MODEL_M110S, LP_MODEL_M100,
  LP_MODEL_NIIMBOT_B, LP_MODEL_NIIMBOT_B1PRO, LP_MODEL_NIIMBOT_D110, LP_MODEL_M120,
  LP_MODEL_M200, LP_MODEL_M221,
  LP_MODEL_PM241,
  LP_MODEL_BROTHER_QL1110, LP_MODEL_BROTHER_QL820,
};
const int LABEL_PRINTER_MODEL_COUNT = sizeof(LABEL_PRINTER_MODELS) / sizeof(LABEL_PRINTER_MODELS[0]);

static LabelPrinterConfig s_config{};
static bool s_loaded = false;
// Whether "Print label" opens the print sheet first. Cached like the config.
static bool s_ask_first = true;
static bool s_ask_loaded = false;

// The roll kind of the network printer, cached like the config: the media
// checks ask it for any model, not only the one in the config.
static bool s_die_cut = false;

// The NVS key of a printer's offset; false for no printer, and for a network
// printer, which has no offset (its IP address would not fit a key either).
// A BLE address is 17 characters, six pairs of hex digits and five colons.
static bool offsetKey(LabelPrinterModel model, const char* address, char* key, size_t n) {
  if (!address || !address[0] || labelPrinterIsNetwork(model)) return false;
  size_t k = snprintf(key, n, "%s", LP_KEY_XOFF_PREFIX);
  for (const char* a = address; *a && k + 1 < n; a++)
    if (*a != ':') key[k++] = (char)tolower((unsigned char)*a);
  key[k] = '\0';
  return true;
}

static int16_t loadOffset(LabelPrinterModel model, const char* address) {
  char key[20];
  return offsetKey(model, address, key, sizeof(key)) ? (int16_t)prefsGetInt(key, 0) : 0;
}
// The label size the user picked, which is what NVS keeps. The config holds
// the size in effect: the picked one, or the model's default while the model
// cannot take it. Going M220 -> M110 -> M220 lost a picked 50 x 30 for good
// before this (30.09.2026): the M110 took 40 x 30 and that was saved.
static uint16_t s_want_w = 0, s_want_l = 0;

const LabelPrinterProfile& labelPrinterProfile(LabelPrinterModel model) {
  switch (model) {
    case LP_MODEL_M220: return PROFILE_M220;
    case LP_MODEL_M110: return PROFILE_M110;
    case LP_MODEL_M110S: return PROFILE_M110S;
    case LP_MODEL_M100: return PROFILE_M100;
    case LP_MODEL_M120: return PROFILE_M120;
    case LP_MODEL_M200: return PROFILE_M200;
    case LP_MODEL_M221: return PROFILE_M221;
    case LP_MODEL_PM241: return PROFILE_PM241;
    case LP_MODEL_NIIMBOT_B:  return PROFILE_NIIMBOT_B;
    case LP_MODEL_NIIMBOT_M2: return PROFILE_NIIMBOT_M2;
    case LP_MODEL_NIIMBOT_D110: return PROFILE_NIIMBOT_D110;
    case LP_MODEL_NIIMBOT_B1PRO: return PROFILE_NIIMBOT_B1PRO;
    case LP_MODEL_BROTHER_QL820:  return PROFILE_BROTHER_QL820;
    case LP_MODEL_BROTHER_QL1110: return PROFILE_BROTHER_QL1110;
    default:            return PROFILE_NONE;
  }
}

bool labelPrinterIsNetwork(LabelPrinterModel model) {
  return labelPrinterProfile(model).protocol == LP_PROTO_BROTHER_QL &&
         labelPrinterProfile(model).model != LP_MODEL_NONE;
}

// ---- A Brother's rolls -----------------------------------------------------

static BrotherQlModel brotherModel(LabelPrinterModel model) {
  return model == LP_MODEL_BROTHER_QL1110 ? BQL_MODEL_QL1110 : BQL_MODEL_QL820;
}

// The Brother's label for a size, with the roll kind set; false for one it
// does not take or a size past what the label code counts in (255 mm).
static bool brotherLabel(LabelPrinterModel model, uint16_t width_mm, uint16_t length_mm,
                         BrotherQlLabel* out) {
  if (width_mm > UINT8_MAX || length_mm > UINT8_MAX) return false;
  return brotherQlLabelFor(brotherModel(model), s_die_cut, (uint8_t)width_mm,
                           (uint8_t)length_mm, out);
}

// The printable dots across a roll of this width, 0 for none. Every width
// in the table has one count per roll kind, so any length of it says it.
static uint16_t brotherDotsAcross(LabelPrinterModel model, uint16_t width_mm) {
  const BrotherQlMedia* list = s_die_cut ? BROTHER_QL_DIE_CUT : BROTHER_QL_CONTINUOUS;
  const int count = s_die_cut ? BROTHER_QL_DIE_CUT_COUNT : BROTHER_QL_CONTINUOUS_COUNT;
  for (int i = 0; i < count; i++) {
    if (list[i].width_mm != width_mm) continue;
    const uint8_t len = s_die_cut ? list[i].length_mm : BROTHER_QL_CONT_MIN_MM;
    BrotherQlLabel l{};
    return brotherLabel(model, width_mm, len, &l) ? l.dots_w : 0;
  }
  return 0;
}

static LabelMediaStatus brotherMediaStatus(LabelPrinterModel model, uint16_t w, uint16_t h) {
  BrotherQlLabel l{};
  if (!brotherLabel(model, w, h, &l)) return LABEL_MEDIA_OUT_OF_RANGE;
  // The canvas is as wide as the print row, the label rounded up to bytes.
  const uint32_t row = (uint32_t(l.dots_w) + 7) & ~uint32_t(7);
  const uint32_t canvas = row * l.dots_h * LABEL_CANVAS_BYTES_PER_DOT;
  return canvas > LABEL_CANVAS_MAX_BYTES ? LABEL_MEDIA_TOO_LARGE : LABEL_MEDIA_UNCHECKED;
}

int labelPrinterBrotherSizes(LabelPrinterModel model, const uint8_t* lengths, int n_lengths,
                             LabelMediaSize* out, int cap) {
  if (!labelPrinterIsNetwork(model) || !out) return 0;
  int n = 0;
  if (s_die_cut) {
    for (int i = 0; i < BROTHER_QL_DIE_CUT_COUNT && n < cap; i++) {
      const BrotherQlMedia& m = BROTHER_QL_DIE_CUT[i];
      if (labelPrinterTakesMedia(model, m.width_mm, m.length_mm))
        out[n++] = LabelMediaSize{ m.width_mm, m.length_mm };
    }
    return n;
  }
  for (int i = 0; i < BROTHER_QL_CONTINUOUS_COUNT; i++) {
    for (int k = 0; k < n_lengths && n < cap; k++) {
      const uint8_t w = BROTHER_QL_CONTINUOUS[i].width_mm;
      if (labelPrinterTakesMedia(model, w, lengths[k])) out[n++] = LabelMediaSize{ w, lengths[k] };
    }
  }
  return n;
}

static LabelMediaRange rangeOf(const LabelPrinterProfile& p) {
  return LabelMediaRange{ p.min_width_mm, p.max_width_mm, p.min_length_mm, p.max_length_mm,
                          p.dpi, p.max_raster_width };
}

// In the profile's range and small enough for the canvas: a size kept from
// another model or an older firmware may be neither (a 50 x 100 from the B1
// is 1.3 MB at the M2's 300 dpi).
static bool mediaFits(const LabelPrinterProfile& p, uint16_t w, uint16_t h) {
  if (p.model == LP_MODEL_NONE) return false;
  const LabelMediaStatus s = labelPrinterMediaStatus(p.model, w, h);
  return s == LABEL_MEDIA_CHECKED || s == LABEL_MEDIA_UNCHECKED;
}

LabelMediaStatus labelPrinterMediaStatus(LabelPrinterModel model, uint16_t width_mm,
                                         uint16_t length_mm) {
  if (labelPrinterIsNetwork(model)) return brotherMediaStatus(model, width_mm, length_mm);
  return labelMediaStatus(rangeOf(labelPrinterProfile(model)), width_mm, length_mm);
}

bool labelPrinterTakesMedia(LabelPrinterModel model, uint16_t width_mm, uint16_t length_mm) {
  return mediaFits(labelPrinterProfile(model), width_mm, length_mm);
}

LabelMediaRange labelPrinterMediaRange(LabelPrinterModel model) {
  return rangeOf(labelPrinterProfile(model));
}

// What is stored is taken as it is, except for two things that would leave
// the printer unusable: no model becomes the M220, and a label size the model
// cannot take becomes the picked one where it fits, else the model's default.
static LabelPrinterConfig normalized(const LabelPrinterConfig& in) {
  LabelPrinterConfig c = in;
  const LabelPrinterProfile& p = labelPrinterProfile(c.model);
  const LabelPrinterProfile& use = p.model == LP_MODEL_NONE ? PROFILE_M220 : p;
  c.model = use.model;
  c.name[sizeof(c.name) - 1] = '\0';
  c.address[sizeof(c.address) - 1] = '\0';
  if (c.x_offset > LP_OFFSET_RIGHT) c.x_offset = LP_OFFSET_RIGHT;
  if (c.x_offset < LP_OFFSET_LEFT)  c.x_offset = LP_OFFSET_LEFT;
  if (mediaFits(use, s_want_w, s_want_l)) {
    c.media_width_mm  = s_want_w;
    c.media_length_mm = s_want_l;
  } else if (!mediaFits(use, c.media_width_mm, c.media_length_mm)) {
    c.media_width_mm  = use.default_width_mm;
    c.media_length_mm = use.default_length_mm;
  }
  return c;
}

// The address kept for the model's transport: the network printer's own
// key, or the Bluetooth device's address and name.
static void storedAddress(LabelPrinterModel model, LabelPrinterConfig* c) {
  if (labelPrinterIsNetwork(model)) {
    snprintf(c->address, sizeof(c->address), "%s", prefsGetString(LP_KEY_HOST, "").c_str());
    c->name[0] = '\0';
    return;
  }
  snprintf(c->name, sizeof(c->name), "%s", prefsGetString(LP_KEY_NAME, "").c_str());
  snprintf(c->address, sizeof(c->address), "%s", prefsGetString(LP_KEY_ADDR, "").c_str());
}

LabelPrinterConfig labelPrinterLoadConfig() {
  if (s_loaded) return s_config;
  LabelPrinterConfig c{};
  c.model = (LabelPrinterModel)prefsGetInt(LP_KEY_MODEL, LP_MODEL_M220);
  s_die_cut = prefsGetBool(LP_KEY_DIE_CUT, false);
  c.die_cut = s_die_cut;
  storedAddress(c.model, &c);
  c.media_width_mm  = prefsGetInt(LP_KEY_W, PROFILE_M220.default_width_mm);
  c.media_length_mm = prefsGetInt(LP_KEY_H, PROFILE_M220.default_length_mm);
  c.x_offset = loadOffset(c.model, c.address);
  s_want_w = c.media_width_mm;
  s_want_l = c.media_length_mm;
  s_config = normalized(c);
  s_loaded = true;
  return s_config;
}

// Where the save puts the address, and which one the config then holds.
// A model of the other transport than before brings its own kept address;
// a caller's address of the wrong kind for the model (a BLE device picked
// while a Brother is the model, or a Brother's IP carried to a Bluetooth
// model) goes to the key it belongs to, or nowhere, and the model's own
// stays. Returns false when a write failed.
static bool putAddress(const LabelPrinterConfig& before, const LabelPrinterConfig& in,
                       LabelPrinterConfig* c) {
  const bool net = labelPrinterIsNetwork(c->model);
  if (net != labelPrinterIsNetwork(before.model)) {
    storedAddress(c->model, c);
    return true;
  }
  const bool is_host = !in.address[0] || brotherQlHostValid(in.address);
  if (net && is_host) {
    c->name[0] = '\0';
    return prefsPutString(LP_KEY_HOST, in.address);
  }
  if (net) {
    logSDf("Printer: BLE device %s kept for a Bluetooth model, the Brother stays", in.address);
    storedAddress(c->model, c);
    return prefsPutString(LP_KEY_ADDR, in.address) && prefsPutString(LP_KEY_NAME, in.name);
  }
  if (in.address[0] && brotherQlHostValid(in.address)) {
    storedAddress(c->model, c);
    return true;
  }
  return prefsPutString(LP_KEY_ADDR, c->address) && prefsPutString(LP_KEY_NAME, c->name);
}

bool labelPrinterSaveConfig(const LabelPrinterConfig& in) {
  const LabelPrinterConfig before = labelPrinterLoadConfig();
  // A size other than the one in effect is a new pick; the same size with
  // another model is not, and leaves the picked one as it was.
  const uint16_t want_w = s_want_w, want_l = s_want_l;
  if (in.media_width_mm != before.media_width_mm ||
      in.media_length_mm != before.media_length_mm) {
    s_want_w = in.media_width_mm;
    s_want_l = in.media_length_mm;
  }
  LabelPrinterConfig c = normalized(in);
  c.die_cut = s_die_cut;
  bool ok = putAddress(before, in, &c);
  // Another device is another printer: its own offset, whatever the caller
  // carried over from the one before.
  if (strcmp(c.address, before.address) != 0) c.x_offset = loadOffset(c.model, c.address);
  ok = prefsPutInt(LP_KEY_MODEL, (int)c.model) && ok;
  ok = prefsPutInt(LP_KEY_W, s_want_w) && ok;
  ok = prefsPutInt(LP_KEY_H, s_want_l) && ok;
  char key[20];
  if (offsetKey(c.model, c.address, key, sizeof(key))) ok = prefsPutInt(key, c.x_offset) && ok;
  // Only a size typed in: a suggested roll has its own card and would push
  // the typed one out of the cards and the print sheet's round.
  if (!labelMediaChecked(s_want_w, s_want_l) && !labelMediaSuggested(s_want_w, s_want_l)) {
    ok = prefsPutInt(LP_KEY_CUSTOM_W, s_want_w) && ok;
    ok = prefsPutInt(LP_KEY_CUSTOM_L, s_want_l) && ok;
  }
  if (ok) { s_config = c; s_loaded = true; }
  else { s_want_w = want_w; s_want_l = want_l; }
  logSDf("Printer: config %s %s '%s' %ux%u mm offset %d (%d) %s",
         labelPrinterProfile(c.model).name, c.address[0] ? c.address : "-", c.name,
         (unsigned)c.media_width_mm, (unsigned)c.media_length_mm, (int)c.x_offset,
         (int)labelPrinterOffset(c), ok ? "saved" : "NOT saved");
  return ok;
}

bool labelPrinterConfigured(const LabelPrinterConfig& c) {
  if (labelPrinterIsNetwork(c.model)) return brotherQlHostValid(c.address);
  return c.address[0] != '\0';
}

LabelPrintResult labelPrinterReady(const LabelPrinterConfig& c) {
  if (labelPrinterProfile(c.model).model == LP_MODEL_NONE || !labelPrinterConfigured(c))
    return LP_NO_PRINTER;
  if (labelPrinterIsNetwork(c.model)) return wifiManagerIsConnected() ? LP_OK : LP_NET_NO_WIFI;
  return bleEnabled() ? LP_OK : LP_BLE_OFF;
}

bool labelPrinterSetHost(const char* host) {
  if (!host || (host[0] && !brotherQlHostValid(host))) {
    logSDf("Printer: Brother address '%s' is no IPv4 address, NOT saved", host ? host : "");
    return false;
  }
  const bool ok = prefsPutString(LP_KEY_HOST, host);
  if (ok && s_loaded && labelPrinterIsNetwork(s_config.model))
    snprintf(s_config.address, sizeof(s_config.address), "%s", host);
  logSDf("Printer: Brother address %s %s", host[0] ? host : "-", ok ? "saved" : "NOT saved");
  return ok;
}

bool labelPrinterSetDieCut(bool die_cut) {
  LabelPrinterConfig c = labelPrinterLoadConfig();
  const bool was = s_die_cut;
  if (!prefsPutBool(LP_KEY_DIE_CUT, die_cut)) {
    logSD("Printer: Brother roll kind NOT saved");
    return false;
  }
  s_die_cut = die_cut;
  logSDf("Printer: Brother roll %s -> %s", was ? "die-cut" : "continuous",
         die_cut ? "die-cut" : "continuous");
  // The size in effect may not exist on the other kind: the save falls back.
  return labelPrinterSaveConfig(c);
}

bool labelPrinterRecommended(LabelPrinterModel model) {
  return model == LP_MODEL_M220 || model == LP_MODEL_NIIMBOT_M2;
}

bool labelPrinterIsTape(LabelPrinterModel model) {
  return model == LP_MODEL_NIIMBOT_D110;
}

bool labelPrinterForget() {
  LabelPrinterConfig c = labelPrinterLoadConfig();
  c.address[0] = '\0';
  c.name[0] = '\0';
  return labelPrinterSaveConfig(c);
}

bool labelPrinterIsDevice(const char* address) {
  if (!address || !address[0]) return false;
  const LabelPrinterConfig c = labelPrinterLoadConfig();
  return c.address[0] && strcmp(c.address, address) == 0;
}

// As a ratio so the rounding stays exact: at 203 dpi this is the 8 dots to
// the millimetre the M220 was measured with, bit for bit.
uint16_t labelPrinterDotsForMm(LabelPrinterModel model, uint16_t mm) {
  const uint32_t dpi = labelPrinterProfile(model).dpi;
  return (uint32_t(mm) * dpi * 10 + 127) / 254;
}

// The label's dots across before the print row caps them: a Brother's from
// its roll table, any other's the plain conversion.
static uint16_t dotsAcross(LabelPrinterModel model, uint16_t media_width_mm) {
  return labelPrinterIsNetwork(model) ? brotherDotsAcross(model, media_width_mm)
                                      : labelPrinterDotsForMm(model, media_width_mm);
}

uint16_t labelPrinterRasterWidth(LabelPrinterModel model, uint16_t media_width_mm) {
  const LabelPrinterProfile& p = labelPrinterProfile(model);
  if (p.model == LP_MODEL_NONE) return 0;
  const uint16_t content = dotsAcross(model, media_width_mm);
  const uint16_t canvas = content > p.base_raster_width ? content : p.base_raster_width;
  const uint16_t width = (canvas + 7) & ~uint16_t(7);
  return width > p.max_raster_width ? p.max_raster_width : width;
}

// The plain conversion, cut to the row: a roll wider than the head prints
// what the head reaches, so a 50 mm roll on a 48 mm head prints 48 mm of it.
uint16_t labelPrinterContentWidth(LabelPrinterModel model, uint16_t media_width_mm) {
  const uint16_t dots = dotsAcross(model, media_width_mm);
  const uint16_t row = labelPrinterRasterWidth(model, media_width_mm);
  return dots > row ? row : dots;
}

uint16_t labelPrinterLengthDots(LabelPrinterModel model, uint16_t media_width_mm,
                                uint16_t media_length_mm) {
  if (!labelPrinterIsNetwork(model)) return labelPrinterDotsForMm(model, media_length_mm);
  BrotherQlLabel l{};
  return brotherLabel(model, media_width_mm, media_length_mm, &l) ? l.dots_h : 0;
}

// A ruler across the M220's 576 dots put Nikolai's 40 mm roll under dots 128
// to 448, the middle (24.09.2026); a user's roll sat 16 mm further right, at
// the fixed wall of the roll holder (30.09.2026). Where the roll runs is how
// it sits in the holder, not the model, so it is a setting of its own.
void labelPrinterOffsetRange(const LabelPrinterConfig& c, int16_t* min, int16_t* max) {
  // A Brother places the roll itself (the driver puts the raster on the
  // head): the label starts at the raster's first dot, nothing to set.
  if (labelPrinterIsNetwork(c.model)) {
    if (min) *min = 0;
    if (max) *max = 0;
    return;
  }
  const uint16_t row = labelPrinterRasterWidth(c.model, c.media_width_mm);
  const uint16_t content = labelPrinterContentWidth(c.model, c.media_width_mm);
  const int16_t slack = content < row ? int16_t(row - content) : 0;
  const int16_t centre = slack / 2;
  if (min) *min = -centre;
  if (max) *max = slack - centre;
}

int16_t labelPrinterOffset(const LabelPrinterConfig& c) {
  int16_t lo, hi;
  labelPrinterOffsetRange(c, &lo, &hi);
  return c.x_offset < lo ? lo : c.x_offset > hi ? hi : c.x_offset;
}

uint16_t labelPrinterContentX(const LabelPrinterConfig& c) {
  int16_t lo;
  labelPrinterOffsetRange(c, &lo, nullptr);
  return uint16_t(labelPrinterOffset(c) - lo);
}

// The renderer works in whole dots from the same conversion, so the content
// matches exactly; one dot of slack is left for a raster from elsewhere.
static bool nearDots(uint16_t px, uint16_t d) {
  return px + 1 >= d && px <= d + 1;
}

bool labelPrinterRasterFits(LabelPrinterModel model, const LabelRaster& image,
                            uint16_t media_width_mm, uint16_t media_length_mm) {
  const LabelPrinterProfile& p = labelPrinterProfile(model);
  return mediaFits(p, media_width_mm, media_length_mm) &&
         image.width == labelPrinterRasterWidth(model, media_width_mm) &&
         nearDots(image.content_width, labelPrinterContentWidth(model, media_width_mm)) &&
         nearDots(image.height, labelPrinterLengthDots(model, media_width_mm, media_length_mm));
}

// What the transport says, in the printer's terms; both drivers share it.
static LabelPrintResult fromBle(BleWriteResult r) {
  switch (r) {
    case BLE_WRITE_OK:                return LP_OK;
    case BLE_WRITE_OFF:               return LP_BLE_OFF;
    case BLE_WRITE_INIT_FAILED:       return LP_BLE_INIT;
    case BLE_WRITE_CONNECT_FAILED:    return LP_BLE_CONNECT;
    case BLE_WRITE_NO_CHARACTERISTIC: return LP_BLE_CHARACTERISTIC;
    case BLE_WRITE_STUCK:             return LP_BLE_STUCK;
    case BLE_WRITE_SENT_UNCONFIRMED:  return LP_SENT_UNCONFIRMED;
    default:                          return LP_BLE_WRITE;
  }
}

static LabelPrintResult printNiimbot(const LabelPrinterProfile& p, const LabelPrinterConfig& c,
                                     const LabelRaster& image, BleProgressFn progress) {
  NiimbotJobInfo info{};
  const NiimbotClass cls = p.model == LP_MODEL_NIIMBOT_M2     ? NB_CLASS_M2
                          : p.model == LP_MODEL_NIIMBOT_D110  ? NB_CLASS_D110
                          : p.model == LP_MODEL_NIIMBOT_B1PRO ? NB_CLASS_B1_PRO
                                                              : NB_CLASS_B;
  const NiimbotResult r = niimbotPrint(c.address, image, cls, progress, &info);
  logSDf("Printer: NIIMBOT %s result=%d model=0x%04X transport=%d", p.name, (int)r,
         (unsigned)info.model_id, (int)info.transport);
  switch (r) {
    case NB_OK:             return LP_OK;
    // A transport failure that left no reason is still a failure, never "ok".
    case NB_TRANSPORT:      return info.transport == BLE_WRITE_NO_CHARACTERISTIC ? LP_BLE_NOT_NIIMBOT
                                 : info.transport == BLE_WRITE_OK ? LP_BLE_WRITE
                                 : fromBle(info.transport);
    // Silent from the start: not a NIIMBOT. Silent after it had answered: the
    // printer dropped out mid-job.
    case NB_NO_REPLY:       return info.packets_rx ? LP_BLE_WRITE : LP_BLE_NOT_NIIMBOT;
    case NB_MODEL_UNKNOWN:  return LP_MODEL_UNKNOWN;
    case NB_MODEL_MISMATCH: return LP_MODEL_MISMATCH;
    case NB_PRN_COVER:      return LP_PRN_COVER;
    case NB_PRN_NO_PAPER:   return LP_PRN_NO_PAPER;
    case NB_PRN_NO_RIBBON:  return LP_PRN_NO_RIBBON;
    case NB_PRN_BUSY:       return LP_PRN_BUSY;
    case NB_UNCONFIRMED:    return LP_SENT_UNCONFIRMED;
    default:                return LP_PRN_ERROR;   // rejected, or another error code
  }
}

// A Brother on the network. The raster must have exactly the label's rows:
// the printer cuts after what it is told, and the header carries the count.
static LabelPrintResult printBrother(const LabelPrinterConfig& c, const LabelRaster& image,
                                     BleProgressFn progress) {
  BrotherQlLabel label{};
  if (!brotherLabel(c.model, c.media_width_mm, c.media_length_mm, &label)) return LP_MEDIA_MISMATCH;
  if (image.height != label.dots_h) return LP_MEDIA_MISMATCH;
  switch (brotherQlPrint(c.address, brotherModel(c.model), label, image, progress)) {
    case BQ_SENT:       return LP_NET_SENT;
    case BQ_BAD_RASTER: return LP_BAD_RASTER;
    case BQ_NO_WIFI:    return LP_NET_NO_WIFI;
    case BQ_CONNECT:    return LP_NET_CONNECT;
    default:            return LP_NET_WRITE;
  }
}

LabelPrintResult labelPrinterPrint(const LabelPrinterConfig& c, const LabelRaster& image,
                                   BleProgressFn progress) {
  const LabelPrinterProfile& p = labelPrinterProfile(c.model);
  if (p.model == LP_MODEL_NONE || !labelPrinterConfigured(c)) return LP_NO_PRINTER;
  if (!labelRasterValid(image)) return LP_BAD_RASTER;
  if (image.width > p.max_raster_width) return LP_TOO_WIDE;
  if (!labelPrinterRasterFits(c.model, image, c.media_width_mm, c.media_length_mm))
    return LP_MEDIA_MISMATCH;
  if (p.protocol == LP_PROTO_NIIMBOT) return printNiimbot(p, c, image, progress);
  if (p.protocol == LP_PROTO_BROTHER_QL) return printBrother(c, image, progress);
  if (p.protocol == LP_PROTO_TSPL)
    return fromBle(tsplPrint(c.address, image, c.media_width_mm, c.media_length_mm, progress));
  const PhomemoModel pm = p.protocol == LP_PROTO_PHOMEMO_M220 ? PHOMEMO_M220 : PHOMEMO_M110;
  return fromBle(phomemoMSeriesPrint(pm, c.address, image, progress));
}

int labelPrintResultString(LabelPrintResult r) {
  switch (r) {
    case LP_OK:                 return STR_PRN_OK;
    case LP_NO_PRINTER:         return STR_PRN_ERR_NO_PRINTER;
    case LP_BAD_RASTER:         return STR_PRN_ERR_RASTER;
    case LP_TOO_WIDE:           return STR_PRN_ERR_TOO_WIDE;
    case LP_MEDIA_MISMATCH:     return STR_PRN_ERR_MEDIA;
    case LP_BLE_OFF:            return STR_PRN_ERR_BLE_OFF;
    // The stack does not start for two reasons: no memory, or the memory it
    // needs went back to the heap at boot (see bleStackAvailable()).
    case LP_BLE_INIT:           return bleStackAvailable() ? STR_BT_INIT_FAILED
                                                           : STR_PRN_ERR_BLE_RESTART;
    case LP_BLE_CONNECT:        return STR_PRN_ERR_CONNECT;
    case LP_BLE_CHARACTERISTIC: return STR_PRN_ERR_NOT_PRINTER;
    case LP_BLE_STUCK:          return STR_PRN_ERR_STUCK;
    case LP_SENT_UNCONFIRMED:   return STR_PRN_UNCONF_MSG;
    case LP_BLE_NOT_NIIMBOT:    return STR_PRN_ERR_NOT_NIIMBOT;
    case LP_PRN_COVER:          return STR_PRN_ERR_COVER;
    case LP_PRN_NO_PAPER:       return STR_PRN_ERR_NO_PAPER;
    case LP_PRN_NO_RIBBON:      return STR_PRN_ERR_NO_RIBBON;
    case LP_PRN_BUSY:           return STR_PRN_ERR_BUSY;
    case LP_PRN_ERROR:          return STR_PRN_ERR_PRINTER;
    case LP_MODEL_MISMATCH:     return STR_PRN_ERR_MODEL_MISMATCH;
    case LP_MODEL_UNKNOWN:      return STR_PRN_ERR_MODEL_UNKNOWN;
    case LP_SERVER_LABEL:       return STR_PRN_ERR_SERVER_LABEL;
    case LP_NET_SENT:           return STR_PRN_NET_SENT;
    case LP_NET_NO_WIFI:        return STR_PRN_ERR_NO_WIFI;
    case LP_NET_CONNECT:        return STR_PRN_ERR_NET_CONNECT;
    case LP_NET_WRITE:          return STR_PRN_ERR_NET_WRITE;
    case LP_PRN_WRONG_MEDIA:    return STR_PRN_ERR_WRONG_MEDIA;
    default:                    return STR_PRN_ERR_WRITE;
  }
}

LabelMediaSize labelPrinterCustomMedia() {
  const int w = prefsGetInt(LP_KEY_CUSTOM_W, 0), l = prefsGetInt(LP_KEY_CUSTOM_L, 0);
  if (w > 0 && l > 0) return LabelMediaSize{ (uint8_t)w, (uint8_t)l };
  // Set before the size was remembered: the one in effect, if it is unchecked.
  const LabelPrinterConfig c = labelPrinterLoadConfig();
  if (labelMediaChecked(c.media_width_mm, c.media_length_mm)) return LabelMediaSize{ 0, 0 };
  return LabelMediaSize{ (uint8_t)c.media_width_mm, (uint8_t)c.media_length_mm };
}

// The lengths a Brother's continuous tape is offered in; any other is typed
// in the browser.
const uint8_t LABEL_BROTHER_LENGTHS[] = { 29, 40, 50, 62 };
const int LABEL_BROTHER_LENGTH_COUNT = sizeof(LABEL_BROTHER_LENGTHS) / sizeof(LABEL_BROTHER_LENGTHS[0]);

// A Brother's round: the sizes of the roll that is in, which has one width;
// the own size too when it is of that width.
static int brotherRound(const LabelPrinterConfig& c, LabelMediaSize* round, int cap) {
  LabelMediaSize all[LABEL_PRINTER_SIZES_MAX];
  const int got = labelPrinterBrotherSizes(c.model, LABEL_BROTHER_LENGTHS, LABEL_BROTHER_LENGTH_COUNT,
                                           all, LABEL_PRINTER_SIZES_MAX);
  int n = 0;
  for (int i = 0; i < got && n < cap; i++)
    if (all[i].width_mm == c.media_width_mm) round[n++] = all[i];
  const LabelMediaSize own = labelPrinterCustomMedia();
  bool listed = false;
  for (int i = 0; i < n; i++)
    listed = listed || (round[i].width_mm == own.width_mm && round[i].length_mm == own.length_mm);
  if (own.width_mm == c.media_width_mm && !listed && n < cap &&
      labelPrinterTakesMedia(c.model, own.width_mm, own.length_mm))
    round[n++] = own;
  return n;
}

// The round: the checked sizes the model takes, then the own one. A size not
// in it, the own one forgotten, goes on to the first.
void labelPrinterNextMedia(LabelPrinterConfig& c) {
  LabelMediaSize round[LABEL_PRINTER_SIZES_MAX];
  int n = 0;
  if (labelPrinterIsNetwork(c.model)) n = brotherRound(c, round, LABEL_PRINTER_SIZES_MAX);
  else for (int i = 0; i < LABEL_MEDIA_SIZE_COUNT; i++)
    if (labelPrinterTakesMedia(c.model, LABEL_MEDIA_SIZES[i].width_mm, LABEL_MEDIA_SIZES[i].length_mm))
      round[n++] = LABEL_MEDIA_SIZES[i];
  const LabelMediaSize own = labelPrinterCustomMedia();
  if (!labelPrinterIsNetwork(c.model) && own.width_mm && !labelMediaChecked(own.width_mm, own.length_mm) &&
      labelPrinterTakesMedia(c.model, own.width_mm, own.length_mm))
    round[n++] = own;
  if (n == 0) return;
  int at = -1;
  for (int i = 0; i < n; i++)
    if (round[i].width_mm == c.media_width_mm && round[i].length_mm == c.media_length_mm) at = i;
  c.media_width_mm = round[(at + 1) % n].width_mm;
  c.media_length_mm = round[(at + 1) % n].length_mm;
}

bool labelPrinterAskFirst() {
  if (!s_ask_loaded) { s_ask_first = prefsGetBool(LP_KEY_ASK, true); s_ask_loaded = true; }
  return s_ask_first;
}

bool labelPrinterSetAskFirst(bool ask) {
  const bool ok = prefsPutBool(LP_KEY_ASK, ask);
  if (ok) { s_ask_first = ask; s_ask_loaded = true; }
  logSDf("Printer: print sheet %s %s", ask ? "on" : "off", ok ? "saved" : "NOT saved");
  return ok;
}
