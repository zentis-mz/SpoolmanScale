#include "web/web_printer_net.h"

#include "hardware/sd_logger.h"
#include "services/ble_service.h"
#include "services/brother_ql_rules.h"
#include "web/web_access.h"
#include "web/web_shell.h"
// Last on purpose: T() is a macro, see the pages.
#include "lang.h"

// The widths a model's continuous tape comes in, "12, 29, ... 62".
static void tapeWidths(char* out, size_t n, LabelPrinterModel model) {
  size_t o = 0;
  out[0] = '\0';
  for (int i = 0; i < BROTHER_QL_CONTINUOUS_COUNT && o < n; i++) {
    const uint8_t w = BROTHER_QL_CONTINUOUS[i].width_mm;
    if (!labelPrinterTakesMedia(model, w, BROTHER_QL_CONT_MIN_MM) &&
        !labelPrinterTakesMedia(model, w, LABEL_BROTHER_LENGTHS[0])) continue;
    const int used = snprintf(out + o, n - o, "%s%u", o ? ", " : "", (unsigned)w);
    if (used < 0) break;
    o += (size_t)used;
  }
}

void webPrinterNetRange(char* out, size_t n, LabelPrinterModel model) {
  char widths[48];
  tapeWidths(widths, sizeof(widths), model);
  const LabelPrinterProfile& p = labelPrinterProfile(model);
  snprintf(out, n, T(STR_W_P_BQ_RANGE), widths, (unsigned)p.min_length_mm, (unsigned)p.max_length_mm);
}

void webPrinterNetJson(String& j, const LabelPrinterConfig& c) {
  j += F(",\"net\":");
  j += labelPrinterIsNetwork(c.model) ? F("true") : F("false");
  j += F(",\"ready\":");
  j += labelPrinterReady(c) == LP_OK ? F("true") : F("false");
  j += F(",\"dieCut\":");
  j += c.die_cut ? F("true") : F("false");
}

static void rollTabs(String& h, const LabelPrinterConfig& c) {
  h += F("<div class='field'><label>");
  h += T(STR_PRN_ROLL);
  h += F("</label><div class='btabs' id='pnr'><button class='btab");
  if (!c.die_cut) h += F(" on");
  h += F("' data-r='0'>");
  h += T(STR_PRN_ROLL_CONT);
  h += F("</button><button class='btab");
  if (c.die_cut) h += F(" on");
  h += F("' data-r='1'>");
  h += T(STR_PRN_ROLL_DIECUT);
  h += F("</button></div><span class='msg' id='pnr-s'></span></div>");
}

void webPrinterNetTile(String& h, const LabelPrinterConfig& c) {
  const bool net = labelPrinterIsNetwork(c.model);
  h += F("<div id='pn'");
  if (!net) h += F(" style='display:none'");
  h += F("><div class='field'><label for='pnh'>");
  h += T(STR_W_P_HOST_TITLE);
  h += F("</label><div class='inrow'><input id='pnh' type='text' inputmode='decimal' "
         "maxlength='15' autocomplete='off' placeholder='192.168.1.50' value='");
  // Only ever an address brotherQlHostValid() took: digits and dots.
  if (net) h += c.address;
  h += F("'><button id='pnu'>");
  h += T(STR_W_SAVE);
  h += F("</button></div><span class='hint'>");
  h += T(STR_W_P_HOST_HINT);
  h += F("</span><span class='msg' id='pnh-s'></span></div>");
  rollTabs(h, c);
  h += F("</div>");
}

void webPrinterNetScript(String& h, const LabelPrinterConfig& c) {
  h += F("const NET=");
  h += labelPrinterIsNetwork(c.model) ? F("true") : F("false");
  h += F(";"
         // The page is built for one kind of printer: a model of the other
         // kind brings the page that fits it.
         "function netPaint(d){if(d.printer.net!==NET){location.reload();return true;}return false;}"
         "if(NET){"
         "$('pnu').addEventListener('click',function(){"
         "postFlash('/api/printer/host',$('pnh').value.trim(),'pnh-s',4000).then(load);});"
         "$('pnh').addEventListener('keydown',function(e){if(e.key==='Enter')$('pnu').click();});"
         // The sizes on offer follow the roll kind, so the page comes back.
         "document.querySelectorAll('#pnr .btab').forEach(function(b){"
         "b.addEventListener('click',function(){if(b.classList.contains('on'))return;"
         "postFlash('/api/printer/roll',b.dataset.r,'pnr-s',4000).then(function(r){"
         "if(r&&r.ok)location.reload();});});});}");
}

void webPrinterNetRoutes(WebServer& srv) {
  // The address as typed: "" forgets it, anything but an IPv4 address is refused.
  srv.on("/api/printer/host", HTTP_POST, [&srv]() {
    if (!webRequire(srv, GATE_CONFIG, T(STR_W_NAV_PRINTER))) return;
    String v = srv.arg("plain");
    v.trim();
    if (v.length() >= BLE_ADDR_LEN || !labelPrinterSetHost(v.c_str())) {
      srv.send(400, "text/plain", T(STR_W_P_HOST_BAD));
      return;
    }
    logSDf("Web: Brother address -> %s", v.length() ? v.c_str() : "-");
    srv.send(200, "application/json", "{\"ok\":true}");
  });

  // "1" for die-cut labels, "0" for continuous tape.
  srv.on("/api/printer/roll", HTTP_POST, [&srv]() {
    if (!webRequire(srv, GATE_CONFIG, T(STR_W_NAV_PRINTER))) return;
    const bool die_cut = srv.arg("plain").toInt() != 0;
    const bool ok = labelPrinterSetDieCut(die_cut);
    logSDf("Web: Brother roll -> %s", die_cut ? "die-cut" : "continuous");
    srv.send(ok ? 200 : 500, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
  });
}

bool webPrinterReadyOrRefuse(WebServer& srv) {
  const LabelPrinterConfig c = labelPrinterLoadConfig();
  const LabelPrintResult r = labelPrinterReady(c);
  if (r != LP_OK) {
    srv.send(409, "text/plain", T(labelPrintResultString(r)));
    return false;
  }
  if (!labelPrinterIsNetwork(c.model) && bleStackStuck()) {
    srv.send(409, "text/plain", T(STR_PRN_ERR_STUCK));
    return false;
  }
  return true;
}
