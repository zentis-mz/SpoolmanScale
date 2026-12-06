#pragma once

#include <stddef.h>
#include <stdint.h>

#include "services/ble_service.h"
#include "services/brother_ql_rules.h"
#include "services/label_raster.h"

// ============================================================
//  A BROTHER QL ON THE NETWORK
//
//  The driver that carries one label to a Brother QL-810W/820NWB
//  or QL-1100/1110NWB: a TCP connection to its raw port, the job's
//  bytes produced row by row from the raster (the rules are in
//  brother_ql_rules.h), then the line held open for the printer.
//  Like the Bluetooth drivers it blocks the loop while it
//  connects and sends, 3 s at most to connect. It starts no task
//  of its own.
//
//  The raster is only as wide as the label (labelPrinterRasterWidth()
//  for a Brother); the driver puts it where the roll runs on the
//  head, 720 or 1296 pins, so no raster ever has to hold the
//  whole head.
//
//  The hold. A QL-810W closes the line once it has read the job,
//  and a sender that closes first leaves it busy; a QL-820NWB
//  never closes it. So the line stays open up to
//  BROTHER_QL_HOLD_MS, the loop looks at it once per pass
//  (brotherQlTick()), and the scale is free as soon as the bytes
//  are out. What the printer sends meanwhile is read as status
//  blocks; one that reports a problem (cover open, no roll, the
//  wrong roll) is handed to the screen (brotherQlTakeReply()).
//  The next print attempt closes a held line first.
//
//  It never sends twice. A job that met an open lid or an empty
//  roll is held by the printer and printed later, and a second
//  send would print it twice.
//
//  Free of Arduino on purpose: the screens include this.
// ============================================================

enum BrotherQlResult : uint8_t {
  BQ_SENT = 0,   // all bytes handed over; the printer has them or holds them
  BQ_BAD_RASTER, // not the label's raster: another height, or narrower than the label
  BQ_NO_WIFI,    // the scale is not on a network
  BQ_CONNECT,    // no valid address, or nobody answered within 3 s
  BQ_WRITE,      // the line broke or stalled mid-job; nothing is resent
};

// `host` is the printer's IPv4 address as typed. Blocking while it connects
// and sends, from appLoop() only; a line still held from the job before is
// closed first. `progress` is called about once per row. BQ_SENT leaves the
// line held (brotherQlTick()).
BrotherQlResult brotherQlPrint(const char* host, BrotherQlModel model, const BrotherQlLabel& label,
                               const LabelRaster& image, BleProgressFn progress);

// Looks at the held line, at most every 50 ms, and ends the hold when the
// printer closes it, the line breaks or BROTHER_QL_HOLD_MS are over. From the
// loop on every pass; nothing to do without a hold.
void brotherQlTick();
// Ends a held line before another print attempt and drops what the printer
// said meanwhile that the screen has not taken.
void brotherQlRelease();

// What the printer said while its line was held, worth showing.
enum BrotherQlReplyKind : uint8_t {
  BQR_NONE = 0,
  BQR_PROBLEM,  // a status block reported a problem, in `problem`
  BQR_BROKEN,   // the line broke before any bytes came (errno in `err`)
};
struct BrotherQlReply {
  BrotherQlReplyKind kind;
  BrotherQlProblem   problem;
  BrotherQlStatus    status;   // the block that reported it
  int                err;      // errno of a broken line, else 0
};
// Hands out what the printer said during the hold, once; false when it has
// said nothing new worth showing.
bool brotherQlTakeReply(BrotherQlReply* out);

// Where a run stands, for the print card; idle outside a run. The same two
// calls the Bluetooth session has, so the card does not care which it asks.
BleSessionPhase brotherQlPhase();
void brotherQlBytes(size_t* sent, size_t* total);
