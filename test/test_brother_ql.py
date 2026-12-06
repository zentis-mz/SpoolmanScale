"""Compile the production Brother QL job rules and check them against the manuals: the bytes a job starts with, every roll the QL-800 and QL-1100 families take and where it sits on the head, the mirrored raster row (against a reference written here in Python), the printer's address, the held line, the hex dump and the printer's status blocks."""
import random
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).parents[1]
source = r'''
#include "services/brother_ql_rules.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

// The protocol's numbers spelled out on purpose: the defines must agree with
// this text, not with themselves.
static_assert(BROTHER_QL_PORT == 9100, "the raw socket");
static_assert(BROTHER_QL_START_BYTES == 38, "the bytes before the first row");
static_assert(BROTHER_QL_PRINT == 0x1A, "print with feeding");
static_assert(BROTHER_QL_HOLD_MS == 10000, "the printer's 10 s");
static_assert(BROTHER_QL_ROW_BYTES_MAX == 162, "1296 pins");

static void heads() {
  assert(brotherQlHeadDots(BQL_MODEL_QL820) == 720 && brotherQlRowBytes(BQL_MODEL_QL820) == 90);
  assert(brotherQlLineBytes(BQL_MODEL_QL820) == 93 && brotherQlInvalidateBytes(BQL_MODEL_QL820) == 400);
  assert(brotherQlHeadDots(BQL_MODEL_QL1110) == 1296 && brotherQlRowBytes(BQL_MODEL_QL1110) == 162);
  assert(brotherQlLineBytes(BQL_MODEL_QL1110) == 165 && brotherQlInvalidateBytes(BQL_MODEL_QL1110) == 350);
}

// The fork's hardware-proven QL-820 job for DK-11209, byte for byte.
static void dk11209OnQl820() {
  BrotherQlLabel l{};
  assert(brotherQlLabelFor(BQL_MODEL_QL820, true, 62, 29, &l));
  assert(l.dots_w == 696 && l.dots_h == 271 && l.left == 12 && l.media_type == 0x0B);
  const uint8_t want[] = {0x1B,0x40, 0x1B,0x69,0x61,0x01,
    0x1B,0x69,0x7A,0xCE,0x0B,0x3E,0x1D,0x0F,0x01,0x00,0x00,0x00,0x00,
    0x1B,0x69,0x4D,0x40, 0x1B,0x69,0x41,0x01, 0x1B,0x69,0x4B,0x08,
    0x1B,0x69,0x64,0x00,0x00, 0x4D,0x00};
  uint8_t s[64];
  static_assert(sizeof(want) == BROTHER_QL_START_BYTES, "38");
  assert(brotherQlStart(l, 271, s, sizeof(s)) == sizeof(want) && memcmp(s, want, sizeof(want)) == 0);
  assert(brotherQlStart(l, 271, s, sizeof(want) - 1) == 0);
  assert(brotherQlJobBytes(BQL_MODEL_QL820, 271) == 25642);
}

// The QL-1110 on 62 mm continuous tape, cut at 29 mm: 308 rows and 35 dots
// of feed, length 0 in ESC i z, the print area from head dot 544.
static void continuousOnQl1110() {
  BrotherQlLabel l{};
  assert(brotherQlLabelFor(BQL_MODEL_QL1110, false, 62, 29, &l));
  assert(l.dots_w == 696 && l.dots_h == 308 && l.left == 544 && l.media_type == 0x0A);
  assert(l.proto_width_mm == 62 && l.proto_length_mm == 0 && l.margin_dots == 35);
  uint8_t s[64];
  assert(brotherQlStart(l, l.dots_h, s, sizeof(s)) == 38);
  assert(s[10] == 0x0A && s[11] == 62 && s[12] == 0 && s[13] == 0x34 && s[14] == 0x01);
  assert(s[31] == 0x1B && s[33] == 0x64 && s[34] == 35 && s[35] == 0);
  assert(brotherQlJobBytes(BQL_MODEL_QL1110, 308) == 350 + 38 + 308 * 165 + 1);
  // 102 mm tape is left out on both heads: past the scale's raster.
  assert(!brotherQlLabelFor(BQL_MODEL_QL1110, false, 102, 40, &l));
  assert(!brotherQlLabelFor(BQL_MODEL_QL820, false, 102, 40, &l));
  for (int i = 0; i < BROTHER_QL_CONTINUOUS_COUNT; i++) assert(BROTHER_QL_CONTINUOUS[i].width_mm <= 62);
  // Widths Brother sells, and nothing between them; lengths in range.
  for (int w : {12, 29, 38, 50, 54, 62}) {
    assert(brotherQlLabelFor(BQL_MODEL_QL820, false, w, 30, nullptr));
    assert(brotherQlLabelFor(BQL_MODEL_QL1110, false, w, 30, nullptr));
  }
  for (int w : {10, 40, 60, 100, 103}) assert(!brotherQlLabelFor(BQL_MODEL_QL1110, false, w, 30, nullptr));
  assert(!brotherQlLabelFor(BQL_MODEL_QL1110, false, 62, BROTHER_QL_CONT_MIN_MM - 1, nullptr));
  assert(brotherQlLabelFor(BQL_MODEL_QL1110, false, 62, BROTHER_QL_CONT_MIN_MM, nullptr));
  assert(brotherQlLabelFor(BQL_MODEL_QL1110, false, 62, BROTHER_QL_CONT_MAX_MM, nullptr));
}

// Every die-cut roll: in the table only, on both heads, the protocol size
// where the box says another, and always inside the head.
static void dieCut() {
  BrotherQlLabel l{};
  assert(brotherQlLabelFor(BQL_MODEL_QL1110, true, 38, 90, &l) && l.dots_w == 413 && l.dots_h == 991);
  assert(!brotherQlLabelFor(BQL_MODEL_QL1110, true, 102, 152, &l));
  assert(!brotherQlLabelFor(BQL_MODEL_QL1110, true, 102, 51, &l));
  assert(brotherQlLabelFor(BQL_MODEL_QL1110, true, 60, 86, &l) && l.proto_length_mm == 87);
  assert(!brotherQlLabelFor(BQL_MODEL_QL820, true, 102, 51, &l));
  assert(!brotherQlLabelFor(BQL_MODEL_QL1110, true, 62, 30, &l));
  assert(!brotherQlLabelFor(BQL_MODEL_QL1110, true, 50, 30, &l));
  for (int i = 0; i < BROTHER_QL_DIE_CUT_COUNT; i++) {
    const BrotherQlMedia& m = BROTHER_QL_DIE_CUT[i];
    for (BrotherQlModel model : {BQL_MODEL_QL820, BQL_MODEL_QL1110}) {
      const bool ok = brotherQlLabelFor(model, true, m.width_mm, m.length_mm, &l);
      assert(ok && m.width_mm <= 62);
      if (ok) assert(l.left + l.dots_w <= brotherQlHeadDots(model) && l.margin_dots == 0);
    }
  }
}

static void hosts() {
  assert(brotherQlHostValid("192.168.10.50") && brotherQlHostValid("10.0.0.1"));
  for (const char* bad : {"", "192.168.10", "192.168.10.256", "192.168.10.5.1", "192.168.010.5",
                          " 192.168.10.5", "192.168.10.5 ", "a.b.c.d", "192.168..5", "0.1.2.3", "brother.local"})
    assert(!brotherQlHostValid(bad));
  assert(!brotherQlHostValid(nullptr));
}

static void hold() {
  assert(brotherQlHoldVerdict(-1, true, 0) == BQH_WAIT);
  assert(brotherQlHoldVerdict(-1, true, 9999) == BQH_WAIT);
  assert(brotherQlHoldVerdict(-1, true, 10000) == BQH_TIMEOUT);
  assert(brotherQlHoldVerdict(0, false, 300) == BQH_CLOSED);
  assert(brotherQlHoldVerdict(0, true, 12000) == BQH_CLOSED);
  assert(brotherQlHoldVerdict(32, false, 300) == BQH_DATA);
  assert(brotherQlHoldVerdict(1, true, 12000) == BQH_DATA);
  assert(brotherQlHoldVerdict(-1, false, 300) == BQH_ABORT);
  const uint8_t got[] = {0x80, 0x20, 0x42, 0x34, 0x0A};
  char hex[16];
  assert(brotherQlBytesHex(got, 3, hex, sizeof(hex)) == 8 && strcmp(hex, "80 20 42") == 0);
  assert(brotherQlBytesHex(got, 5, hex, 12) == 11 && strcmp(hex, "80 20 42 34") == 0);
  assert(brotherQlBytesHex(got, 5, hex, 2) == 0 && hex[0] == '\0');
  assert(brotherQlBytesHex(nullptr, 5, hex, sizeof(hex)) == 0 && hex[0] == '\0');
  assert(brotherQlBytesHex(got, 5, nullptr, 0) == 0);
}

static void status() {
  uint8_t b[32] = {0x80, 0x20, 0x42, 0x34, 0x38};
  b[10] = 62; b[11] = 0x0A; b[18] = 0x01;
  BrotherQlStatus s{};
  assert(brotherQlStatusParse(b, sizeof(b), &s) && s.media_width_mm == 62 && s.status_type == 1);
  assert(!brotherQlStatusParse(b, 31, &s));
  BrotherQlLabel cont{}, die{}, narrow{};
  brotherQlLabelFor(BQL_MODEL_QL1110, false, 62, 29, &cont);
  brotherQlLabelFor(BQL_MODEL_QL1110, true, 62, 29, &die);
  brotherQlLabelFor(BQL_MODEL_QL1110, false, 29, 30, &narrow);
  assert(brotherQlStatusProblem(s, cont) == BQP_NONE);
  assert(brotherQlStatusProblem(s, die) == BQP_WRONG_MEDIA);
  assert(brotherQlStatusProblem(s, narrow) == BQP_WRONG_MEDIA);
  s.media_type = 0x4A;                               // high nibble set: still continuous
  assert(brotherQlStatusProblem(s, cont) == BQP_NONE);
  s.media_type = 0x0B; s.media_length_mm = 29;
  assert(brotherQlStatusProblem(s, die) == BQP_NONE);
  s.media_length_mm = 100;
  assert(brotherQlStatusProblem(s, die) == BQP_WRONG_MEDIA);
  s.media_length_mm = 30;                            // a millimetre off: the same roll
  assert(brotherQlStatusProblem(s, die) == BQP_NONE);
  s = BrotherQlStatus{}; s.err2 = 0x10;
  assert(brotherQlStatusProblem(s, cont) == BQP_COVER);
  s = BrotherQlStatus{}; s.err1 = 0x01;
  assert(brotherQlStatusProblem(s, cont) == BQP_NO_MEDIA);
  s = BrotherQlStatus{}; s.err2 = 0x01;
  assert(brotherQlStatusProblem(s, cont) == BQP_WRONG_MEDIA);
  s = BrotherQlStatus{}; s.err1 = 0x10;
  assert(brotherQlStatusProblem(s, cont) == BQP_BUSY);
  s = BrotherQlStatus{}; s.err2 = 0x80;
  assert(brotherQlStatusProblem(s, cont) == BQP_OTHER);
}

// Rows for the Python reference: "model dots left" and the raster bytes on
// stdin, the wire line in hex on stdout.
static void rows() {
  unsigned model, dots, left, n;
  while (scanf("%u %u %u %u", &model, &dots, &left, &n) == 4) {
    uint8_t row[200] = {}, out[3 + BROTHER_QL_ROW_BYTES_MAX];
    for (unsigned i = 0; i < n; i++) { unsigned v; scanf("%x", &v); row[i] = (uint8_t)v; }
    const BrotherQlModel m = (BrotherQlModel)model;
    brotherQlRow(row, (uint16_t)dots, (uint16_t)left, out, m);
    for (unsigned i = 0; i < brotherQlLineBytes(m); i++) printf("%02X", out[i]);
    printf("\n");
  }
}

int main() {
  heads();
  dk11209OnQl820();
  continuousOnQl1110();
  dieCut();
  hosts();
  hold();
  status();
  rows();
  return 0;
}
'''


def reference_row(head, dots, left, raster):
    """The printer's line, written from the manual's words: the label's dot x on head dot left+x, dot 0 of the wire the head's rightmost pin."""
    placed = [0] * head
    for x in range(dots):
        if left + x < head and raster[x // 8] & (0x80 >> (x % 8)):
            placed[left + x] = 1
    wire = list(reversed(placed))
    data = bytes(int("".join(map(str, wire[i:i + 8])), 2) for i in range(0, head, 8))
    return (bytes([0x67, 0x00, head // 8]) + data).hex().upper()


cases = []
rng = random.Random(7)
for model, head, dots, left in [(0, 720, 696, 12), (1, 1296, 696, 544),
                                (1, 1296, 106, 1117), (0, 720, 306, 408), (1, 1296, 696, 1290)]:
    nbytes = (dots + 7) // 8
    for pattern in ("first", "last", "random"):
        raster = [0] * nbytes
        if pattern == "first":
            raster[0] = 0x80
        elif pattern == "last":
            raster[(dots - 1) // 8] = 0x80 >> ((dots - 1) % 8)
        else:
            raster = [rng.randrange(256) for _ in range(nbytes)]
            # Bits past the label's last dot are white, as in a valid raster.
            if dots % 8:
                raster[-1] &= (0xFF << (8 - dots % 8)) & 0xFF
        cases.append((model, head, dots, left, raster))

with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / "t.cpp"
    binary = Path(tmp) / "t"
    cpp.write_text(source, encoding="utf-8")
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-result",
                    "-I", str(root / "src"), str(cpp),
                    str(root / "src" / "services" / "brother_ql_rules.cpp"), "-o", str(binary)], check=True)
    stdin = "".join(f"{m} {d} {l} {len(r)} " + " ".join(f"{b:02x}" for b in r) + "\n"
                    for m, _, d, l, r in cases)
    out = subprocess.run([str(binary)], input=stdin, capture_output=True, text=True, check=True)
    got = out.stdout.split()
    assert len(got) == len(cases), (len(got), len(cases))
    for (m, head, d, l, r), line in zip(cases, got):
        assert line == reference_row(head, d, l, r), (m, d, l)
print("brother ql rules: ok")
