#include "web/web_printer_select.h"

#include "app_config.h"
#include "services/brother_ql_rules.h"

// Last on purpose: T() is a macro, see the pages.
#include "lang.h"

void webPrinterModelOptions(String& h, const LabelPrinterConfig& c) {
  for (int i = 0; i < LABEL_PRINTER_MODEL_COUNT; i++) {
    const LabelPrinterModel m = LABEL_PRINTER_MODELS[i];
    const LabelPrinterProfile& p = labelPrinterProfile(m);
    h += F("<option value='");
    h += String((int)m);
    h += F("'");
    if (c.model == m) h += F(" selected");
    h += F(">");
    h += p.brand; h += ' '; h += p.name;
    if (p.experimental) { h += ' '; h += T(STR_PRN_EXPERIMENTAL); }
    h += F("</option>");
  }
}

void webPrinterFitList(String& h, uint16_t width_mm, uint16_t length_mm) {
  bool first = true;
  for (int i = 0; i < LABEL_PRINTER_MODEL_COUNT; i++) {
    if (!labelPrinterTakesMedia(LABEL_PRINTER_MODELS[i], width_mm, length_mm)) continue;
    if (!first) h += ' ';
    h += String((int)LABEL_PRINTER_MODELS[i]);
    first = false;
  }
}

// Whether the list holds the size already.
static bool listed(const LabelMediaSize* list, int n, uint8_t w, uint8_t l) {
  for (int i = 0; i < n; i++)
    if (list[i].width_mm == w && list[i].length_mm == l) return true;
  return false;
}

static void offerOne(LabelMediaSize* out, int* n, int cap, uint8_t w, uint8_t l) {
  if (*n >= cap || listed(out, *n, w, l)) return;
  if (!labelPrinterTakesMedia(LP_MODEL_BROTHER_QL1110, w, l)) return;
  out[(*n)++] = LabelMediaSize{ w, l };
}

// The first offered length this tape width takes, else the length in effect.
static uint8_t firstLength(uint8_t w, uint8_t now) {
  if (labelPrinterTakesMedia(LP_MODEL_BROTHER_QL1110, w, now)) return now;
  for (int k = 0; k < LABEL_BROTHER_LENGTH_COUNT; k++)
    if (labelPrinterTakesMedia(LP_MODEL_BROTHER_QL1110, w, LABEL_BROTHER_LENGTHS[k]))
      return LABEL_BROTHER_LENGTHS[k];
  return now;
}

// Both models take the same rolls here (up to 62 mm), so the QL-1110's
// list stands for both; data-fit hides what the picked model cannot print.
int webPrinterBrotherOffer(const LabelPrinterConfig& c, bool all, LabelMediaSize* out, int cap) {
  int n = 0;
  if (c.die_cut || all)
    n = labelPrinterBrotherSizes(LP_MODEL_BROTHER_QL1110, LABEL_BROTHER_LENGTHS,
                                 LABEL_BROTHER_LENGTH_COUNT, out, cap);
  else {
    const uint8_t now_l = (uint8_t)c.media_length_mm, now_w = (uint8_t)c.media_width_mm;
    for (int i = 0; i < BROTHER_QL_CONTINUOUS_COUNT; i++) {
      const uint8_t w = BROTHER_QL_CONTINUOUS[i].width_mm;
      offerOne(out, &n, cap, w, firstLength(w, now_l));
    }
    for (int k = 0; k < LABEL_BROTHER_LENGTH_COUNT; k++) offerOne(out, &n, cap, now_w, LABEL_BROTHER_LENGTHS[k]);
  }
  return n;
}

// One size as an option; an unchecked one says so after its size.
static void mediaOption(String& h, const LabelMediaSize& s, const LabelPrinterConfig& c) {
  h += F("<option value='");
  h += String(s.width_mm); h += 'x'; h += String(s.length_mm);
  h += F("' data-fit='");
  webPrinterFitList(h, s.width_mm, s.length_mm);
  h += F("'");
  if (s.width_mm == c.media_width_mm && s.length_mm == c.media_length_mm) h += F(" selected");
  h += F(">");
  h += String(s.width_mm); h += F(" x "); h += String(s.length_mm); h += F(" mm");
  if (!labelMediaChecked(s.width_mm, s.length_mm)) {
    h += F(" (");
    h += T(STR_PRN_MEDIA_UNCHECKED);
    h += ')';
  }
  h += F("</option>");
}

void webPrinterMediaOptions(String& h, const LabelPrinterConfig& c) {
  for (int i = 0; i < LABEL_MEDIA_SIZE_COUNT; i++) mediaOption(h, LABEL_MEDIA_SIZES[i], c);
  const LabelMediaSize own = labelPrinterCustomMedia();
  // The own size, unless it is one of the suggested rolls anyway.
  if (own.width_mm && !labelMediaSuggested(own.width_mm, own.length_mm)) mediaOption(h, own, c);
  for (int i = 0; i < LABEL_MEDIA_SUGGESTED_COUNT; i++) mediaOption(h, LABEL_MEDIA_SUGGESTED[i], c);
  // A Brother's rolls, which no Bluetooth printer takes: data-fit hides them
  // for the others.
  LabelMediaSize bq[LABEL_PRINTER_SIZES_MAX];
  const int n = webPrinterBrotherOffer(c, true, bq, LABEL_PRINTER_SIZES_MAX);
  for (int i = 0; i < n; i++) {
    const bool mine = bq[i].width_mm == own.width_mm && bq[i].length_mm == own.length_mm;
    if (!mine && !listed(LABEL_MEDIA_SIZES, LABEL_MEDIA_SIZE_COUNT, bq[i].width_mm, bq[i].length_mm))
      mediaOption(h, bq[i], c);
  }
}

void webPrinterWishLink(String& h) {
  h += F("<a href='" WEBSITE_URL);
  h += g_lang == LANG_DE ? F(WEBSITE_WISH_PATH_DE) : F(WEBSITE_WISH_PATH_EN);
  h += F("?fw=" FW_VERSION "' target='_blank' rel='noopener'>");
  h += T(STR_W_P_WISH_LINK);
  h += F(" &rarr;</a>");
}
