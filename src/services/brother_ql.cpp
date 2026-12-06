#include "services/brother_ql.h"

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <string.h>

#include "hardware/sd_logger.h"
#include "services/breadcrumb.h"

// How long a connect may take. A printer that is off or on another network
// must be given up on quickly: the loop stands still meanwhile.
#define BQ_CONNECT_MS     3000
// The least time between two looks at the held line.
#define BQ_POLL_MS          50
// What one look reads at most.
#define BQ_READ_MAX         64
// An IPv4 address as typed and its terminator.
#define BQ_HOST_LEN         16

// The null bytes in front of a job, from flash: a block written several
// times, so no buffer of 400 bytes ever sits in RAM.
static const uint8_t NULL_BLOCK[100] = {0};
// The log lines say "10 s" in words, so the two go together.
static_assert(BROTHER_QL_HOLD_MS == 10000, "the log text says 10 s");

static volatile BleSessionPhase s_phase = BLE_PHASE_IDLE;
static size_t s_sent = 0, s_total = 0;

// The line to the printer. At file scope: it outlives the job by the hold,
// and the loop looks at it from brotherQlTick().
static WiFiClient s_line;

// The hold of the last job's line, from its last byte to its end.
struct BqHold {
  bool     open;
  uint32_t from;        // when the last byte went out
  uint32_t last_look;   // for BQ_POLL_MS
  uint32_t heard;       // bytes the printer sent meanwhile
  char     host[BQ_HOST_LEN];
  BrotherQlLabel label; // what was sent, to hold a status block against
  uint8_t  block[BROTHER_QL_STATUS_BYTES];  // a status block being gathered
  uint8_t  block_n;
};
static BqHold s_hold = {};

// What the printer said during the hold, until the screen takes it.
static BrotherQlReply s_reply = {};
static bool s_reply_new = false;

#define BQ_HOLD_CLOSED  "closed by printer"
#define BQ_HOLD_TIMEOUT "still open after 10 s, closed"
#define BQ_HOLD_NEXT    "closed for the next label"

BleSessionPhase brotherQlPhase() { return s_phase; }
void brotherQlBytes(size_t* sent, size_t* total) {
  if (sent)  *sent  = s_sent;
  if (total) *total = s_total;
}

bool brotherQlTakeReply(BrotherQlReply* out) {
  if (!s_reply_new) return false;
  s_reply_new = false;
  if (out) *out = s_reply;
  return true;
}

// What one run is asked to do.
struct BqJob {
  const char*           host;
  BrotherQlModel        model;
  const BrotherQlLabel& label;
  const LabelRaster&    image;
  BleProgressFn         progress;
};

// What one run knows about itself, for the log line.
struct BqRun {
  size_t      total;   // the job's size, known once the raster has passed
  size_t      low;     // the least internal heap that was free at any check
  bool        held;    // the line stays open after the job
};

static void noteHeap(BqRun& run) {
  const size_t now = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (now < run.low) run.low = now;
}

// Closes the held line and says how the hold ended.
static void holdEnd(const char* how) {
  s_line.stop();
  s_hold.open = false;
  logSDf("Printer: Brother %s line %s after %u ms, %u B from the printer",
         s_hold.host, how, (unsigned)(millis() - s_hold.from), (unsigned)s_hold.heard);
}

void brotherQlRelease() {
  // Two labels directly after each other are about 2 s apart; the next one
  // is not held back for a printer that has not closed its line by then.
  if (s_hold.open) holdEnd(BQ_HOLD_NEXT);
  s_reply_new = false;
}

// Hands bytes to the socket and counts what it took. A short write is a
// failure: the line is gone or the printer stopped reading, and a job cannot
// be taken up again from the middle.
static bool putBytes(WiFiClient& client, const uint8_t* data, size_t len) {
  const size_t n = client.write(data, len);
  s_sent += n;
  return n == len;
}

static bool sendNulls(WiFiClient& client, uint16_t count) {
  for (uint16_t sent = 0; sent < count;) {
    const uint16_t n = count - sent < sizeof(NULL_BLOCK) ? count - sent : sizeof(NULL_BLOCK);
    if (!putBytes(client, NULL_BLOCK, n)) return false;
    sent += n;
  }
  return true;
}

// The job, in the order the printer wants it: the null bytes, the start
// bytes, one line per raster row, the print byte. Each row is placed on the
// head and mirrored into the one small buffer and written at once.
static bool sendJob(WiFiClient& client, const BqJob& job, BqRun& run) {
  const BrotherQlModel model = job.model;
  const BrotherQlLabel& label = job.label;
  const LabelRaster& image = job.image;
  uint8_t buf[3 + BROTHER_QL_ROW_BYTES_MAX];
  static_assert(sizeof(buf) >= BROTHER_QL_START_BYTES, "the row buffer holds the start bytes");
  if (!sendNulls(client, brotherQlInvalidateBytes(model))) return false;
  const size_t head = brotherQlStart(label, image.height, buf, sizeof(buf));
  if (head != BROTHER_QL_START_BYTES || !putBytes(client, buf, head)) return false;
  for (uint16_t y = 0; y < image.height; y++) {
    brotherQlRow(image.pixels + size_t(y) * image.row_bytes, label.dots_w, label.left, buf, model);
    if (!putBytes(client, buf, brotherQlLineBytes(model))) return false;
    noteHeap(run);
    if (job.progress) job.progress();
  }
  const uint8_t print = BROTHER_QL_PRINT;
  return putBytes(client, &print, 1);
}

static void holdStart(const char* host, const BrotherQlLabel& label) {
  s_hold.open      = true;
  s_hold.from      = millis();
  s_hold.last_look = s_hold.from;
  s_hold.heard     = 0;
  s_hold.block_n   = 0;
  s_hold.label     = label;
  snprintf(s_hold.host, sizeof(s_hold.host), "%s", host);
}

static BrotherQlResult runJob(const BqJob& job, BqRun& run) {
  const char* host = job.host;
  const BrotherQlLabel& label = job.label;
  const LabelRaster& image = job.image;
  const BleProgressFn progress = job.progress;
  // The line of the label before ends here at the latest.
  brotherQlRelease();
  if (!labelRasterValid(image) || image.width < label.dots_w || image.height != label.dots_h)
    return BQ_BAD_RASTER;
  run.total = brotherQlJobBytes(job.model, image.height);
  if (WiFi.status() != WL_CONNECTED) return BQ_NO_WIFI;

  crumbSet("brother connect");
  s_phase = BLE_PHASE_CONNECT;
  if (progress) progress();
  // The address as a person types it and nothing else: IPAddress::fromString
  // would also take an IPv6 address, and the socket is opened by address.
  IPAddress ip;
  if (!brotherQlHostValid(host) || !ip.fromString(host)) return BQ_CONNECT;
  if (!s_line.connect(ip, (uint16_t)BROTHER_QL_PORT, BQ_CONNECT_MS)) return BQ_CONNECT;
  noteHeap(run);

  crumbSet("brother send");
  s_phase = BLE_PHASE_SEND;
  s_total = run.total;
  if (progress) progress();
  if (!sendJob(s_line, job, run)) {
    s_line.stop();
    return BQ_WRITE;
  }
  holdStart(host, label);
  run.held = true;
  return BQ_SENT;
}

// Gathers the printer's bytes into status blocks; the first block with a
// problem goes to the screen, every block into the log.
static void takeBytes(const uint8_t* buf, int got) {
  for (int i = 0; i < got; i++) {
    s_hold.block[s_hold.block_n++] = buf[i];
    if (s_hold.block_n < BROTHER_QL_STATUS_BYTES) continue;
    s_hold.block_n = 0;
    char hex[BROTHER_QL_STATUS_BYTES * 3];
    brotherQlBytesHex(s_hold.block, BROTHER_QL_STATUS_BYTES, hex, sizeof(hex));
    BrotherQlStatus st{};
    const bool ok = brotherQlStatusParse(s_hold.block, BROTHER_QL_STATUS_BYTES, &st);
    const BrotherQlProblem p = ok ? brotherQlStatusProblem(st, s_hold.label) : BQP_NONE;
    logSDf("Printer: Brother %s status %s problem=%d: %s", s_hold.host, ok ? "ok" : "unknown",
           (int)p, hex);
    if (p == BQP_NONE || (s_reply_new && s_reply.kind == BQR_PROBLEM)) continue;
    s_reply = BrotherQlReply{BQR_PROBLEM, p, st, 0};
    s_reply_new = true;
  }
  s_hold.heard += (uint32_t)got;
}

static void lineBroken(int err) {
  // A line that breaks after the printer's bytes keeps those: they say more
  // than the break, which goes to the log.
  if (s_hold.heard == 0) {
    s_reply = BrotherQlReply{BQR_BROKEN, BQP_NONE, {}, err};
    s_reply_new = true;
  }
  char how[40];
  snprintf(how, sizeof(how), "broken (errno %d)", err);
  holdEnd(how);
}

void brotherQlTick() {
  if (!s_hold.open) return;
  const uint32_t now = millis();
  if (now - s_hold.last_look < BQ_POLL_MS) return;
  s_hold.last_look = now;

  // One recv() that does not wait, on the client's own socket: it tells the
  // printer's close (0) from a reset (-1, ECONNRESET), which connected() does
  // not. Nothing else reads this socket during the hold.
  uint8_t buf[BQ_READ_MAX];
  const int fd = s_line.fd();
  int got = -1, err = EBADF;
  if (fd >= 0) {
    errno = 0;
    got = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
    err = errno;
  }
  const bool would_block = got < 0 && (err == EWOULDBLOCK || err == EAGAIN);
  const uint32_t held = now - s_hold.from;

  switch (brotherQlHoldVerdict(got, would_block, held)) {
    case BQH_WAIT:    return;
    case BQH_CLOSED:  holdEnd(BQ_HOLD_CLOSED); return;
    case BQH_TIMEOUT: holdEnd(BQ_HOLD_TIMEOUT); return;
    case BQH_ABORT:   lineBroken(err); return;
    case BQH_DATA:
      takeBytes(buf, got);
      // A printer that keeps sending does not keep the line past the limit.
      if (held >= BROTHER_QL_HOLD_MS) holdEnd(BQ_HOLD_TIMEOUT);
      return;
  }
}

static const char* resultName(BrotherQlResult r) {
  switch (r) {
    case BQ_SENT:       return "sent";
    case BQ_BAD_RASTER: return "bad raster";
    case BQ_NO_WIFI:    return "no wifi";
    case BQ_CONNECT:    return "no connect";
    case BQ_WRITE:      return "write failed";
  }
  return "?";
}

BrotherQlResult brotherQlPrint(const char* host, BrotherQlModel model, const BrotherQlLabel& label,
                               const LabelRaster& image, BleProgressFn progress) {
  const uint32_t started = millis();
  s_sent = s_total = 0;
  BqRun run{0, heap_caps_get_free_size(MALLOC_CAP_INTERNAL), false};

  const BqJob job{host, model, label, image, progress};
  const BrotherQlResult r = runJob(job, run);

  s_phase = BLE_PHASE_IDLE;
  crumbSet("loop");
  logSDf("Printer: Brother %s %ux%u mm %s %u/%u B in %u ms, %s, internal low %u B",
         host ? host : "(none)", (unsigned)label.width_mm, (unsigned)label.length_mm,
         resultName(r), (unsigned)s_sent, (unsigned)run.total, (unsigned)(millis() - started),
         run.held ? "line held" : "line not held", (unsigned)run.low);
  return r;
}
