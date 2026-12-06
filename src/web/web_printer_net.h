#pragma once

#include <Arduino.h>
#include <WebServer.h>

#include "services/label_printer.h"

// ============================================================
//  THE PRINTER PAGE'S PARTS FOR A PRINTER ON THE NETWORK
//
//  A Brother QL needs no scan and no offset: its address is typed
//  in, its roll is continuous tape or die-cut labels. The printer
//  page shows these in place of the Bluetooth device tile while a
//  Brother is the model, and reloads when the model changes from
//  one kind to the other, so the markup is decided here once.
// ============================================================

// The address field and the roll kind, id 'pn'; hidden unless the model is
// a network printer.
void webPrinterNetTile(String& h, const LabelPrinterConfig& c);
// The state's network fields: net, ready and dieCut, each with its comma.
void webPrinterNetJson(String& j, const LabelPrinterConfig& c);
// What a Brother takes, as the sentence under a size typed in.
void webPrinterNetRange(char* out, size_t n, LabelPrinterModel model);
// The script: NET as rendered, netPaint(d) (true when the page reloads),
// and the handlers of the address and the roll kind. Needs $, postFlash and
// load from the page.
void webPrinterNetScript(String& h, const LabelPrinterConfig& c);
// The routes for the address and the roll kind.
void webPrinterNetRoutes(WebServer& srv);
// For a route that parks a print: false, and the reason sent as a 409,
// when the printer cannot print now (no printer, Bluetooth off or stuck,
// no WLAN for a network printer).
bool webPrinterReadyOrRefuse(WebServer& srv);
