#include "services/brother_ql_rules.h"

#include <string.h>

// The heads: pins, and the null bytes that flush a job left half sent.
#define BQ_QL820_HEAD_DOTS     720
#define BQ_QL820_INVALIDATE    400
#define BQ_QL1110_HEAD_DOTS    1296
#define BQ_QL1110_INVALIDATE   350
// The 1296 pin head's print area starts this many pins further from its
// right edge than the 720 pin head's (QL-1100 reference, print area table).
#define BQ_QL1110_EXTRA_OFFSET 44
// The 300 dpi conversion, as a ratio so the rounding is exact.
#define BQ_TENTHS_PER_INCH     254

// Continuous tape (DK-22xxx and the like): width, printable dots and the
// pins right of the print on a 720 pin head. Up to 62 mm on both heads.
const BrotherQlMedia BROTHER_QL_CONTINUOUS[] = {
  { 12, 0,  12, 0,  106, 0, 29},
  { 29, 0,  29, 0,  306, 0,  6},
  { 38, 0,  38, 0,  413, 0, 12},
  { 50, 0,  50, 0,  554, 0, 12},
  { 54, 0,  54, 0,  590, 0,  0},
  { 62, 0,  62, 0,  696, 0, 12},
};
const int BROTHER_QL_CONTINUOUS_COUNT = sizeof(BROTHER_QL_CONTINUOUS) / sizeof(BROTHER_QL_CONTINUOUS[0]);

// Die-cut labels (DK-11xxx and the like). DK-11208 is sold as 38 x 90 and
// DK-11234 as 60 x 86; the printer knows them by the protocol size next to
// it. The 102 mm rolls are left out: the scale's raster stops at 1024 dots,
// short of their 1164.
const BrotherQlMedia BROTHER_QL_DIE_CUT[] = {
  { 17,  54,  17,  54,  165,  566,  0},
  { 17,  87,  17,  87,  165,  956,  0},
  { 23,  23,  23,  23,  202,  202, 42},
  { 29,  42,  29,  42,  306,  425,  6},
  { 29,  90,  29,  90,  306,  991,  6},
  { 38,  90,  38,  90,  413,  991, 12},
  { 39,  48,  39,  48,  425,  495,  6},
  { 52,  29,  52,  29,  578,  271,  0},
  { 54,  29,  54,  29,  598,  271, 60},
  { 60,  86,  60,  87,  672,  954, 18},
  { 62,  29,  62,  29,  696,  271, 12},
  { 62, 100,  62, 100,  696, 1109, 12},
};
const int BROTHER_QL_DIE_CUT_COUNT = sizeof(BROTHER_QL_DIE_CUT) / sizeof(BROTHER_QL_DIE_CUT[0]);

uint16_t brotherQlInvalidateBytes(BrotherQlModel model) {
  return model == BQL_MODEL_QL1110 ? BQ_QL1110_INVALIDATE : BQ_QL820_INVALIDATE;
}
uint16_t brotherQlHeadDots(BrotherQlModel model) {
  return model == BQL_MODEL_QL1110 ? BQ_QL1110_HEAD_DOTS : BQ_QL820_HEAD_DOTS;
}
uint16_t brotherQlRowBytes(BrotherQlModel model) {
  return brotherQlHeadDots(model) / 8;
}
uint16_t brotherQlLineBytes(BrotherQlModel model) {
  return 3 + brotherQlRowBytes(model);
}

static uint16_t mmToDots(uint16_t mm) {
  return (uint16_t)((uint32_t(mm) * BROTHER_QL_DPI * 10 + BQ_TENTHS_PER_INCH / 2) / BQ_TENTHS_PER_INCH);
}

static const BrotherQlMedia* findMedia(bool die_cut, uint8_t width_mm, uint8_t length_mm) {
  const BrotherQlMedia* list = die_cut ? BROTHER_QL_DIE_CUT : BROTHER_QL_CONTINUOUS;
  const int count = die_cut ? BROTHER_QL_DIE_CUT_COUNT : BROTHER_QL_CONTINUOUS_COUNT;
  for (int i = 0; i < count; i++)
    if (list[i].width_mm == width_mm && (!die_cut || list[i].length_mm == length_mm))
      return &list[i];
  return nullptr;
}

bool brotherQlLabelFor(BrotherQlModel model, bool die_cut, uint8_t width_mm,
                       uint8_t length_mm, BrotherQlLabel* out) {
  const BrotherQlMedia* m = findMedia(die_cut, width_mm, length_mm);
  if (!m) return false;
  if (!die_cut && (length_mm < BROTHER_QL_CONT_MIN_MM || length_mm > BROTHER_QL_CONT_MAX_MM))
    return false;
  const uint16_t head = brotherQlHeadDots(model);
  const uint16_t right = m->offset_r + (model == BQL_MODEL_QL1110 ? BQ_QL1110_EXTRA_OFFSET : 0);
  if (m->dots_w + right > head) return false;
  if (!out) return true;
  BrotherQlLabel l{};
  l.width_mm = width_mm;
  l.length_mm = length_mm;
  l.dots_w = m->dots_w;
  // Continuous tape: the label is as long as asked, the feed after the print
  // included, so the raster is the length less the feed.
  l.dots_h = die_cut ? m->dots_h : uint16_t(mmToDots(length_mm) - BROTHER_QL_CONTINUOUS_FEED_DOTS);
  l.left = uint16_t(head - m->dots_w - right);
  l.media_type = die_cut ? BROTHER_QL_MEDIA_DIE_CUT : BROTHER_QL_MEDIA_CONTINUOUS;
  l.proto_width_mm = m->proto_width_mm;
  l.proto_length_mm = die_cut ? m->proto_length_mm : 0;
  l.margin_dots = die_cut ? 0 : BROTHER_QL_CONTINUOUS_FEED_DOTS;
  *out = l;
  return true;
}

size_t brotherQlStart(const BrotherQlLabel& label, uint16_t lines, uint8_t* out, size_t cap) {
  if (!out || cap < BROTHER_QL_START_BYTES) return 0;
  const uint8_t start[] = {
    0x1B, 0x40,                                  // initialize
    0x1B, 0x69, 0x61, 0x01,                      // raster mode
    // Print information: valid flags, media type, width and length in mm,
    // the number of lines in four bytes little endian, first page, 0.
    0x1B, 0x69, 0x7A, 0xCE, label.media_type, label.proto_width_mm, label.proto_length_mm,
    (uint8_t)(lines & 0xFF), (uint8_t)(lines >> 8), 0x00, 0x00,
    0x00, 0x00,
    0x1B, 0x69, 0x4D, 0x40,                      // auto cut
    0x1B, 0x69, 0x41, 0x01,                      // cut after every label
    0x1B, 0x69, 0x4B, 0x08,                      // expanded: cut at end, one colour
    0x1B, 0x69, 0x64, (uint8_t)(label.margin_dots & 0xFF),
    (uint8_t)(label.margin_dots >> 8),           // die-cut 0; continuous 35 dots
    0x4D, 0x00,                                  // no compression, said outright
  };
  static_assert(sizeof(start) == BROTHER_QL_START_BYTES, "the start of a job is 38 bytes");
  memcpy(out, start, sizeof(start));
  return sizeof(start);
}

// The bits of a byte in the opposite order: halves, pairs, then neighbours.
static uint8_t reverseBits(uint8_t b) {
  b = (uint8_t)(((b & 0xF0) >> 4) | ((b & 0x0F) << 4));
  b = (uint8_t)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
  b = (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
  return b;
}

// The raster's dots on the head, as the label reads: dot x lands on head
// dot left + x. Bit by bit; a row is a few hundred dots.
static void placeRow(const uint8_t* row, uint16_t dots, uint16_t left, uint16_t head,
                     uint8_t* placed) {
  memset(placed, 0, head / 8);
  for (uint16_t x = 0; x < dots && left + x < head; x++) {
    if (!(row[x / 8] & (0x80 >> (x % 8)))) continue;
    const uint16_t at = uint16_t(left + x);
    placed[at / 8] |= uint8_t(0x80 >> (at % 8));
  }
}

void brotherQlRow(const uint8_t* row, uint16_t dots, uint16_t left, uint8_t* out,
                  BrotherQlModel model) {
  const uint16_t row_bytes = brotherQlRowBytes(model);
  uint8_t placed[BROTHER_QL_ROW_BYTES_MAX];
  placeRow(row, dots, left, brotherQlHeadDots(model), placed);
  // 67 00 N: raster graphics transfer, one full head row follows.
  out[0] = 0x67;
  out[1] = 0x00;
  out[2] = (uint8_t)row_bytes;
  // The printer's dot 0 is the pin on the right of the print, so the last
  // byte of the row goes first and every byte is turned around.
  for (uint16_t i = 0; i < row_bytes; i++)
    out[3 + i] = reverseBits(placed[row_bytes - 1 - i]);
}

size_t brotherQlJobBytes(BrotherQlModel model, uint16_t lines) {
  return size_t(brotherQlInvalidateBytes(model)) + BROTHER_QL_START_BYTES +
         size_t(lines) * brotherQlLineBytes(model) + 1;   // 1: the print byte
}

// Digits of one number at p, moved past them. False for none, more than
// three, a leading zero or a value over 255.
static bool hostNumber(const char** p, int* value) {
  const char* s = *p;
  int digits = 0, v = 0;
  while (*s >= '0' && *s <= '9') {
    if (++digits > 3) return false;
    v = v * 10 + (*s - '0');
    s++;
  }
  if (digits == 0 || v > 255 || (digits > 1 && **p == '0')) return false;
  *p = s;
  *value = v;
  return true;
}

bool brotherQlHostValid(const char* host) {
  if (!host) return false;
  const char* p = host;
  for (int part = 0; part < 4; part++) {
    int value = 0;
    if (!hostNumber(&p, &value)) return false;
    if (part == 0 && value == 0) return false;   // 0.x.x.x is no host
    if (part < 3) {
      if (*p != '.') return false;
      p++;
    }
  }
  return *p == '\0';
}

BrotherQlHold brotherQlHoldVerdict(int got, bool would_block, uint32_t held_ms) {
  // Bytes first: whatever the printer says is worth showing, also late.
  if (got > 0) return BQH_DATA;
  if (got == 0) return BQH_CLOSED;
  if (!would_block) return BQH_ABORT;
  return held_ms >= BROTHER_QL_HOLD_MS ? BQH_TIMEOUT : BQH_WAIT;
}

size_t brotherQlBytesHex(const uint8_t* bytes, size_t n, char* out, size_t out_len) {
  if (!out || out_len == 0) return 0;
  out[0] = '\0';
  if (!bytes) return 0;
  static const char DIGITS[] = "0123456789ABCDEF";
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    // Two digits, a blank before every byte but the first, and the end.
    if (o + (i ? 3 : 2) + 1 > out_len) break;
    if (i) out[o++] = ' ';
    out[o++] = DIGITS[bytes[i] >> 4];
    out[o++] = DIGITS[bytes[i] & 0x0F];
  }
  out[o] = '\0';
  return o;
}

// ---- The printer's status ------------------------------------------------

// Where the fields sit in a status block.
#define BQS_HEAD_MARK   0x80
#define BQS_SIZE        0x20
#define BQS_BROTHER     0x42
#define BQS_AT_ERR1     8
#define BQS_AT_ERR2     9
#define BQS_AT_WIDTH    10
#define BQS_AT_TYPE     11
#define BQS_AT_LENGTH   17
#define BQS_AT_STATUS   18
// Error information 1 and 2.
#define BQS_E1_NO_MEDIA   0x01
#define BQS_E1_END_MEDIA  0x02
#define BQS_E1_IN_USE     0x10
#define BQS_E2_REPLACE    0x01
#define BQS_E2_COVER      0x10
#define BQS_E2_NO_FEED    0x40
// Some models set a high nibble on the media type; the kind is the low one.
#define BQS_TYPE_KIND     0x0F
// A die-cut length the printer reports may differ by a millimetre from the
// protocol size (DK-11241 is 152 on the box, 153 in ESC i z).
#define BQS_LENGTH_SLACK_MM 1

bool brotherQlStatusParse(const uint8_t* b, size_t n, BrotherQlStatus* out) {
  if (!b || n < BROTHER_QL_STATUS_BYTES) return false;
  if (b[0] != BQS_HEAD_MARK || b[1] != BQS_SIZE || b[2] != BQS_BROTHER) return false;
  if (out) {
    out->err1 = b[BQS_AT_ERR1];
    out->err2 = b[BQS_AT_ERR2];
    out->media_width_mm = b[BQS_AT_WIDTH];
    out->media_type = b[BQS_AT_TYPE];
    out->media_length_mm = b[BQS_AT_LENGTH];
    out->status_type = b[BQS_AT_STATUS];
  }
  return true;
}

// A roll the printer reports that is not the label's: another width, the
// other kind, or another die-cut length. A field the printer leaves 0 says
// nothing.
static bool wrongRoll(const BrotherQlStatus& s, const BrotherQlLabel& label) {
  if (s.media_width_mm && s.media_width_mm != label.proto_width_mm) return true;
  const uint8_t kind = s.media_type & BQS_TYPE_KIND;
  if ((kind == BROTHER_QL_MEDIA_CONTINUOUS || kind == BROTHER_QL_MEDIA_DIE_CUT) &&
      kind != label.media_type) return true;
  if (label.media_type != BROTHER_QL_MEDIA_DIE_CUT || !s.media_length_mm) return false;
  const int diff = int(s.media_length_mm) - int(label.proto_length_mm);
  return diff > BQS_LENGTH_SLACK_MM || diff < -BQS_LENGTH_SLACK_MM;
}

BrotherQlProblem brotherQlStatusProblem(const BrotherQlStatus& s, const BrotherQlLabel& label) {
  if (s.err2 & BQS_E2_COVER) return BQP_COVER;
  if (s.err1 & (BQS_E1_NO_MEDIA | BQS_E1_END_MEDIA) || s.err2 & BQS_E2_NO_FEED) return BQP_NO_MEDIA;
  if (s.err2 & BQS_E2_REPLACE) return BQP_WRONG_MEDIA;
  if (s.err1 & BQS_E1_IN_USE) return BQP_BUSY;
  if (s.err1 || s.err2) return BQP_OTHER;
  return wrongRoll(s, label) ? BQP_WRONG_MEDIA : BQP_NONE;
}
