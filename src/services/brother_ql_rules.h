#pragma once

#include <stddef.h>
#include <stdint.h>

// ============================================================
//  A BROTHER QL JOB: THE RULES
//
//  What a Brother QL takes on its raw network socket for one
//  label, in black only: the bytes before the first row, the
//  rows placed on the head and mirrored, the print byte. Also
//  the stock each model takes, the check of the printer's
//  address, and the status the printer may send back. The driver
//  (services/brother_ql.*) opens the socket and sends the bytes;
//  the rules live here, without Arduino and without the network,
//  so that a host test (test/test_brother_ql.py) holds them to
//  the manuals.
//
//  Sources: Brother "Raster Command Reference" for the QL-800/
//  810W/820NWB and for the QL-1100/1110NWB. The QL-1100 family
//  has a 1296 pin head (162 bytes a row) and is flushed with 350
//  null bytes; the QL-800 family has 720 pins (90 bytes) and 400.
//  The stock table (printable dots and the pins right of the
//  print on a 720 pin head) is the one Brother lists per roll;
//  the 1296 pin head starts its print area 44 pins further left.
//
//  A job is, in this order: the null bytes, brotherQlStart()'s 38
//  bytes, one brotherQlRow() for every line of the label, and
//  BROTHER_QL_PRINT. No compression: 4D 00 says so outright.
//
//  Ported from the Eifel-Joe fork of SpoolmanScale
//  (github.com/Eifel-Joe/SpoolmanScale), where the QL-810W/820NWB
//  printed DK-11209, and extended to the QL-1100/1110NWB's rolls
//  up to 62 mm.
// ============================================================

// The Brother families this transport speaks to.
enum BrotherQlModel : uint8_t {
  BQL_MODEL_QL820 = 0,    // QL-800, QL-810W, QL-820NWB: 720 pins, up to 62 mm
  BQL_MODEL_QL1110 = 1,   // QL-1100, QL-1110NWB, QL-1115NWB: 1296 pins, rolls up to 62 mm
};

#define BROTHER_QL_PORT          9100
// Initialize, raster mode, print information, auto cut, cut each, expanded
// mode, margin and compression mode.
#define BROTHER_QL_START_BYTES   38
// The last page: print and feed (0C would be "more pages follow").
#define BROTHER_QL_PRINT         0x1A
// The widest row any supported head takes: 1296 pins.
#define BROTHER_QL_ROW_BYTES_MAX 162
// Media types in ESC i z and in the status.
#define BROTHER_QL_MEDIA_CONTINUOUS 0x0A
#define BROTHER_QL_MEDIA_DIE_CUT    0x0B
// Continuous tape is fed this many dots past the print, at the least.
#define BROTHER_QL_CONTINUOUS_FEED_DOTS 35
// The head's resolution along and across the feed.
#define BROTHER_QL_DPI           300

uint16_t brotherQlInvalidateBytes(BrotherQlModel model);
uint16_t brotherQlHeadDots(BrotherQlModel model);
uint16_t brotherQlRowBytes(BrotherQlModel model);
// A row on the wire: 67 00 N and the row's bytes.
uint16_t brotherQlLineBytes(BrotherQlModel model);

// One roll as Brother lists it. length_mm 0 is continuous tape, cut where
// the label ends; anything else a die-cut label of that size. The protocol
// size is what ESC i z carries, which for a few rolls differs by a
// millimetre from the size printed on the box.
struct BrotherQlMedia {
  uint8_t  width_mm, length_mm;              // as offered: on the box
  uint8_t  proto_width_mm, proto_length_mm;  // as ESC i z carries it
  uint16_t dots_w, dots_h;                   // printable; dots_h 0 for continuous
  uint8_t  offset_r;                         // pins right of the print, 720 pin head
};

extern const BrotherQlMedia BROTHER_QL_CONTINUOUS[];
extern const int BROTHER_QL_CONTINUOUS_COUNT;
extern const BrotherQlMedia BROTHER_QL_DIE_CUT[];
extern const int BROTHER_QL_DIE_CUT_COUNT;

// The shortest and longest continuous label the scale sends, in mm.
#define BROTHER_QL_CONT_MIN_MM   15
#define BROTHER_QL_CONT_MAX_MM   250

// One label as the job needs it: the size, the raster's dots, where the
// raster sits on the head (its first dot, counted from the head's left as
// the label reads) and what ESC i z and ESC i d carry.
struct BrotherQlLabel {
  uint8_t  width_mm, length_mm;
  uint16_t dots_w, dots_h;       // the raster: dots across, rows along
  uint16_t left;                 // first head dot of the raster, from the left
  uint8_t  media_type;
  uint8_t  proto_width_mm, proto_length_mm;  // continuous tape sends length 0
  uint16_t margin_dots;          // feed after the raster
};

// The label for this stock on this model, false for one it does not take:
// a width not in the tape table (102 mm among them), a die-cut size not in
// the table, a continuous length out of range.
bool brotherQlLabelFor(BrotherQlModel model, bool die_cut, uint8_t width_mm,
                       uint8_t length_mm, BrotherQlLabel* out);

// The 38 bytes that follow the null bytes, for a label printed in `lines`
// lines. 0 and nothing written when `cap` does not hold them.
size_t brotherQlStart(const BrotherQlLabel& label, uint16_t lines, uint8_t* out, size_t cap);

// One line of the job into `out` (brotherQlLineBytes(model) bytes): the
// raster row's first `dots` dots (dot 0 left, most significant bit first,
// as in label_raster.h) put on the head from dot `left`, the rest white,
// then mirrored: the printer counts its pins from the right, so the bytes
// go in reverse order with the bits of every byte reversed. Dots that would
// fall past the head are dropped.
void brotherQlRow(const uint8_t* row, uint16_t dots, uint16_t left, uint8_t* out,
                  BrotherQlModel model);

// What a whole job comes to for `lines` lines, null bytes and print byte
// included.
size_t brotherQlJobBytes(BrotherQlModel model, uint16_t lines);

// Whether this is an IPv4 address as a person types it: four numbers of 0 to
// 255 with dots, 1 to 3 digits each and no leading zero, the first one not 0.
// Nothing else passes, so no blank and no name (the socket is opened by
// address, not by lookup).
bool brotherQlHostValid(const char* host);

// How long the line stays open after the last byte, at most. A QL-810W
// closes it once it has read the job, and closing first leaves it busy; the
// QL-820NWB keeps it open. Through this time the loop looks at the line once
// per pass instead of waiting for it.
#define BROTHER_QL_HOLD_MS       10000

// What one look at the held line found. The look is a recv() that does not
// wait: `got` is its result (bytes read, 0 for the printer's close, -1 for
// none), `would_block` says that a -1 only means nothing has come yet, and
// `held_ms` is the time since the last byte went out.
enum BrotherQlHold : uint8_t {
  BQH_WAIT = 0,  // nothing yet, look again on the next pass
  BQH_CLOSED,    // the printer closed the line without a word: its normal end
  BQH_DATA,      // the printer sent bytes
  BQH_ABORT,     // the line broke (a reset or another error)
  BQH_TIMEOUT,   // BROTHER_QL_HOLD_MS in silence: the scale closes the line
};
BrotherQlHold brotherQlHoldVerdict(int got, bool would_block, uint32_t held_ms);

// The bytes as two upper-case hex digits each, a blank between them, into
// `out`, always terminated: as many whole bytes as `out_len` holds. Returns
// the characters written.
size_t brotherQlBytesHex(const uint8_t* bytes, size_t n, char* out, size_t out_len);

// ---- The printer's status ------------------------------------------------
//
// A QL answers in 32 byte status blocks: 80 20 42 at the start, the error
// bits in bytes 8 and 9, the loaded roll in 10 (width), 11 (type) and 17
// (length, 0 for continuous), the kind of block in 18. The printer may send
// them on its own while the line is held (printing completed, an error).
#define BROTHER_QL_STATUS_BYTES  32

struct BrotherQlStatus {
  uint8_t err1, err2;
  uint8_t media_width_mm, media_type, media_length_mm;
  uint8_t status_type;           // 0 reply, 1 printing completed, 2 error, 6 phase change
};
// False when the bytes are no status block.
bool brotherQlStatusParse(const uint8_t* bytes, size_t n, BrotherQlStatus* out);

enum BrotherQlProblem : uint8_t {
  BQP_NONE = 0,
  BQP_COVER,          // the cover is open
  BQP_NO_MEDIA,       // no roll, or the roll ran out
  BQP_WRONG_MEDIA,    // the roll in the printer is not the one set on the scale
  BQP_BUSY,           // the printer is in use
  BQP_OTHER,          // another error bit; the bytes are in the log
};
// What a status says against the label that was sent: an error bit, or a
// roll of another width or kind than the label's. BQP_NONE for a status
// without a problem.
BrotherQlProblem brotherQlStatusProblem(const BrotherQlStatus& s, const BrotherQlLabel& label);
