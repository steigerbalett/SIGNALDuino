#pragma once

/*
 * Minimalistic web configuration for SIGNALESP (ESP32 / ESP8266)
 *
 * - uses the already running WiFiManager web server (no extra server, no extra RAM)
 * - CC1101 settings: module on/off, frequency, bWidth, rAmpl, sens, data rate, deviation,
 *   modulation, PA (TX power), raw register writes
 * - decoder settings: MS, MU, MC, Mred, AFC, WMBus, WMBus_T
 * - EE_BANK_COUNT banks for complete CC1101 configurations (registers + patable + decoder flags)
 * - OTA firmware update (/update, /u), online update from the GitHub releases (/ug, /ugs)
 * - system: module names, frequency offset, MC min bit length, LED, hostname, web server timeout,
 *   user / password (ESP32), backup / restore of the configuration (ESP32)
 * - the web server is stopped after the configured timeout (default WEB_TIMEOUT_MS), unless the configuration
 *   page was opened. Once opened, it stays active until "Speichern & Neustart".
 */

#if defined (ESP32) || defined(ESP8266)

#include "WiFiManager.h"

extern WiFiManager wifiManager;
extern bool radioUsed[NUM_RADIO];

#ifndef WEB_TIMEOUT_MS
  #define WEB_TIMEOUT_MS       300000UL  // 5 minutes, default of the setting EE_SET_WEBTO
#endif

#define WS wifiManager.server

bool webKeepOpen = false;               // set as soon as the config page has been opened
static bool webRebootNeeded = false;    // a saved setting works only after a restart (module on/off, hostname, pins)
bool webPortalOn = true;
uint32_t webRestartAt = 0;              // restart requested (millis), done in loop after the response is sent

const char WEB_SEL[] PROGMEM = " selected";
const char WEB_CHK[] PROGMEM = " checked";

// ------------------------------- settings (EE_SET_*, radio.h) -------------------------------

String settingStr(uint16_t adr, uint8_t len) {
  String s;
  for (uint8_t i = 0; i < len; i++) {
    const char c = EEPROM.read(adr + i);
    if (c == 0 || c == (char)0xFF) break;
    s += c;
  }
  return s;
}

// minutes after start when the web server stops, 0 = stays on (setting 0, or a password is set on the ESP32)
static uint8_t webOffAtMin() {
#ifdef ESP32
  if (settingStr(EE_SET_PASS, EE_SET_PASSLEN).length() > 0) return 0;
#endif
  return EEPROM.read(EE_SET_WEBTO);
}

static void settingWriteStr(uint16_t adr, uint8_t len, const String &s) {
  for (uint8_t i = 0; i < len; i++) EEPROM.write(adr + i, i < s.length() && i < len - 1 ? s[i] : 0);
}

void settingsInit() {                   // defaults on first start, load LED
  if (EEPROM.read(EE_SET_BASE) != EE_SET_MARK) {
    for (uint16_t a = EE_SET_BASE + 1; a < EE_SET_END; a++) EEPROM.write(a, 0);
    EEPROM.write(EE_SET_LED, PIN_LED);
    EEPROM.write(EE_SET_LEDINV, radioLedInv);
    EEPROM.write(EE_SET_WEBTO, WEB_TIMEOUT_MS / 60000UL);
    settingWriteStr(EE_SET_USER, EE_SET_USERLEN, F("admin"));
    EEPROM.write(EE_SET_BASE, EE_SET_MARK);
    EEPROM.commit();
  }
  radioLedPin = EEPROM.read(EE_SET_LED);
  radioLedInv = EEPROM.read(EE_SET_LEDINV) == 1;
}

static String radioName(uint8_t r) {
  String n = settingStr(EE_SET_NAME + r * EE_SET_NAMELEN, EE_SET_NAMELEN);
  if (!n.length()) { n = F("Modul "); n += r + 1; }
  return n;
}

static String webClean(String s, bool host) {   // allowed characters for names / hostname
  String o;
  for (uint16_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (isalnum(c) || c == '-' || (!host && (c == ' ' || c == '_' || c == '.'))) o += c;
  }
  return o;
}

static void webOpt(String &p, const String &val, const String &txt, bool sel) {
  p += F("<option value='"); p += val; p += '\'';
  if (sel) p += FPSTR(WEB_SEL);
  p += '>'; p += txt; p += F("</option>");
}

static void webCheck(String &p, const char *name, const __FlashStringHelper *txt, bool chk) {
  p += F("<label><input type='checkbox' name='"); p += name; p += '\'';
  if (chk) p += FPSTR(WEB_CHK);
  p += F("> "); p += txt; p += F("</label> ");
}

// X5: back to <url> as soon as the device answers again (after it was gone once); meta refresh as fallback
static void webBackAfterRestart(String &p, const __FlashStringHelper *url) {
  p += F("<meta http-equiv='refresh' content='90;url="); p += url; p += F("'>"
         "<script>var g=0,n=0,t=setInterval(function(){n++;var c=new AbortController();setTimeout(function(){c.abort()},2500);"
         "fetch('/',{cache:'no-store',signal:c.signal}).then(function(){if(g||n>8){clearInterval(t);location.href='");
  p += url;
  p += F("'}}).catch(function(){g=1})},2000)</script>");
}

// X6: name every field by its label, the text before it or the first cell of its row
static const char WEB_A11Y[] PROGMEM =
  "<script>document.querySelectorAll('input:not([type=hidden]),select').forEach(function(c){if(c.labels&&c.labels.length||c.getAttribute('aria-label'))return;"
  "var p=c.previousSibling,t='';while(p&&!t){t=(p.textContent||'').trim();p=p.previousSibling}"
  "if(!t){var r=c.closest('tr');if(r){t=r.cells[0].textContent.trim();var h=r.parentNode.rows[0].cells[c.closest('td').cellIndex];if(h&&h!==r.cells[0]&&h.textContent.trim())t+=' '+h.textContent.trim()}}"
  "if(t)c.setAttribute('aria-label',t)})</script>";

static bool webArg(const char *name) {
  return WS->hasArg(name);
}

#ifdef CMP_CC1101

static inline uint8_t ccEE(uint8_t reg) {
  return EEPROM.read(EEADR(EE_CC1101_CFG + reg));
}

static void ccSet(uint8_t reg, uint8_t val) {   // CC1101 register address, write EEPROM + chip
  if (reg >= EE_CC1101_CFG_SIZE) return;
  EEPROM.write(EEADR(EE_CC1101_CFG + reg), val);
  if (hasCC1101) cc1101::writeReg(reg, val);
  if (reg == 0x12) cc1101::ccmode = (val & 0x70) >> 4;
}

static void ccSetBWidth(uint8_t val) {          // same logic as command W12xx
  ccSet(0x10, val);
  if (ccEE(0x00) == 0x0D) {                     // ASK/OOK, DN022 optimum register settings
    ccSet(0x21, val >= 0xC7 ? 0x56 : 0xB6);     // FREND1, bWidth <= 101 kHz
    ccSet(0x03, val >= 0x57 ? 0x47 : 0x07);     // FIFOTHR, bWidth <= 325 kHz
  }
}

static float ccFreq() {
  uint32_t f = ((uint32_t)ccEE(0x0D) << 16) | ((uint16_t)ccEE(0x0E) << 8) | ccEE(0x0F);
  return f * 26.0f / 65536.0f;
}

static uint16_t ccBw(uint8_t i) {               // i = (E << 2) | M of MDMCFG4[7:4]
  return 26000UL / (8UL * (4 + (i & 3)) << (i >> 2));
}

static float ccDrate() {                        // kBaud
  return (256 + ccEE(0x11)) * (float)(1UL << (ccEE(0x10) & 0x0F)) * 26000.0f / 268435456.0f;
}

static float ccDev() {                          // kHz
  uint8_t d = ccEE(0x15);
  return 26000.0f / 131072.0f * (8 + (d & 7)) * (1 << ((d >> 4) & 7));
}

static const uint8_t rAmplTab[] PROGMEM = {24, 27, 30, 33, 36, 38, 40, 42};
static const uint8_t pa433[] PROGMEM = {0x34, 0x68, 0x60, 0x84, 0xC8, 0xC0};  // -10, -5, 0, 5, 7, 10 dBm
static const uint8_t pa868[] PROGMEM = {0x27, 0x67, 0x50, 0x81, 0xCB, 0xC2};
static const int8_t paDbm[] PROGMEM = {-10, -5, 0, 5, 7, 10};

static const char * const modTxt[] = {"2-FSK", "GFSK", "", "ASK/OOK", "4-FSK", "", "", "MSK"};

// rfmode presets, register values from FHEM (RFD-FHEM/RFFHEM, lib/FHEM/Devices/SIGNALduino/SD_Protocols/Data.pm)
// applied on top of the factory settings (like FHEM attr rfmode after SlowRF), format: count, count * (register, value)
static const uint8_t rfPresetReg[] PROGMEM = {
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x41, 0x04,0x2D, 0x05,0xD4, 0x06,0x05, 0x07,0x80, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x89, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x56, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Lacrosse_mode1
  26, 0x00,0x01, 0x02,0x46, 0x03,0x07, 0x04,0x2D, 0x05,0xD4, 0x06,0xFF, 0x07,0x00, 0x08,0x02, 0x0D,0x21, 0x0E,0x6B, 0x0F,0xD0, 0x10,0x88, 0x11,0x0B, 0x12,0x06, 0x13,0x22, 0x14,0xF8, 0x15,0x53, 0x17,0x00, 0x18,0x18, 0x19,0x16, 0x1B,0x43, 0x1C,0x68, 0x1D,0x91, 0x23,0xED, 0x25,0x17, 0x26,0x11,  // PCA301
  40, 0x00,0x01, 0x01,0x2E, 0x02,0x46, 0x03,0x04, 0x04,0xAA, 0x05,0x54, 0x06,0x0F, 0x07,0xE0, 0x08,0x00, 0x09,0x00, 0x0A,0x00, 0x0B,0x06, 0x0C,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x97, 0x11,0x83, 0x12,0x16, 0x13,0x63, 0x14,0xB9, 0x15,0x47, 0x16,0x07, 0x17,0x0C, 0x18,0x29, 0x19,0x36, 0x1A,0x6C, 0x1B,0x07, 0x1C,0x40, 0x1D,0x91, 0x1E,0x87, 0x1F,0x6B, 0x20,0xF8, 0x21,0x56, 0x22,0x11, 0x23,0xEF, 0x24,0x0A, 0x25,0x3D, 0x26,0x1F, 0x27,0x41,  // KOPP_FC
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x41, 0x04,0x2D, 0x05,0xD4, 0x06,0x05, 0x07,0x80, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0xC8, 0x11,0x83, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x42, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Lacrosse_mode2
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x43, 0x04,0x2D, 0x05,0xD4, 0x06,0x0E, 0x07,0x80, 0x08,0x00, 0x0D,0x10, 0x0E,0xB0, 0x0F,0x71, 0x10,0xA9, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x43, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Fine_Offset_WH51_434
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x43, 0x04,0x2D, 0x05,0xD4, 0x06,0x0E, 0x07,0x80, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0xE8, 0x10,0xA9, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x43, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Fine_Offset_WH51_868
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x46, 0x04,0x2D, 0x05,0xD4, 0x06,0x1A, 0x07,0xC0, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x88, 0x11,0x4C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x51, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Bresser_5in1
  23, 0x00,0x07, 0x02,0x2E, 0x03,0x02, 0x04,0xD3, 0x05,0x91, 0x06,0x0C, 0x07,0x88, 0x08,0x05, 0x0D,0x10, 0x0E,0xB0, 0x0F,0x71, 0x10,0xC8, 0x11,0x93, 0x12,0x13, 0x13,0x22, 0x14,0xF8, 0x15,0x35, 0x17,0x0F, 0x19,0x16, 0x1B,0x43, 0x1C,0x40, 0x21,0x56, 0x22,0x11,  // Rojaflex
  23, 0x00,0x01, 0x02,0x46, 0x03,0x01, 0x04,0x08, 0x05,0x69, 0x06,0xFF, 0x07,0x80, 0x08,0x02, 0x0D,0x10, 0x0E,0xAA, 0x0F,0x56, 0x10,0x8A, 0x11,0xF8, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x51, 0x19,0x16, 0x1B,0x43, 0x1C,0x40, 0x20,0xFB, 0x21,0x56, 0x22,0x11,  // Avantek
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x44, 0x04,0x2D, 0x05,0xD4, 0x06,0x12, 0x07,0xC0, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x88, 0x11,0x4C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x51, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Bresser_6in1
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x43, 0x04,0x2D, 0x05,0xD4, 0x06,0x09, 0x07,0x80, 0x08,0x00, 0x0D,0x10, 0x0E,0xB0, 0x0F,0x71, 0x10,0xA9, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x43, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Fine_Offset_WH57_434
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x43, 0x04,0x2D, 0x05,0xD4, 0x06,0x09, 0x07,0x80, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0xE8, 0x10,0xA9, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x43, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Fine_Offset_WH57_868
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x45, 0x04,0x2D, 0x05,0xD4, 0x06,0x17, 0x07,0xC0, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x88, 0x11,0x4C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x51, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Bresser_7in1
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x44, 0x04,0x2D, 0x05,0xD4, 0x06,0x12, 0x07,0xC0, 0x08,0x00, 0x0D,0x10, 0x0E,0xB0, 0x0F,0x71, 0x10,0xC8, 0x11,0x93, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x34, 0x19,0x16, 0x1B,0x43, 0x1C,0x48,  // Inkbird_IBS-P01R
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x42, 0x04,0x2D, 0x05,0xD4, 0x06,0x0B, 0x07,0x80, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0xE8, 0x10,0xA9, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x43, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Fine_Offset_WH31_868
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x43, 0x04,0x2D, 0x05,0xD4, 0x06,0x09, 0x07,0x80, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0xE8, 0x10,0xA9, 0x11,0x5C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x43, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Fine_Offset_WH40_868
  20, 0x00,0x01, 0x02,0x2E, 0x03,0x42, 0x04,0x2D, 0x05,0xD4, 0x06,0x0A, 0x07,0xC0, 0x08,0x00, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x88, 0x11,0x4C, 0x12,0x02, 0x13,0x22, 0x14,0xF8, 0x15,0x51, 0x19,0x16, 0x1B,0x43, 0x1C,0x68,  // Bresser_lightning
  23, 0x00,0x06, 0x02,0x00, 0x03,0x40, 0x04,0x76, 0x05,0x96, 0x06,0xFF, 0x07,0x04, 0x08,0x02, 0x0B,0x08, 0x0D,0x21, 0x0E,0x65, 0x0F,0x6A, 0x10,0x6A, 0x11,0x4A, 0x12,0x06, 0x13,0x22, 0x14,0xF8, 0x15,0x47, 0x19,0x2E, 0x1A,0x6D, 0x1B,0x04, 0x1C,0x09, 0x1D,0xB2,  // WMBus_S
  23, 0x00,0x06, 0x02,0x00, 0x03,0x40, 0x04,0x54, 0x05,0x3D, 0x06,0xFF, 0x07,0x04, 0x08,0x02, 0x0B,0x08, 0x0D,0x21, 0x0E,0x6B, 0x0F,0xD0, 0x10,0x5C, 0x11,0x04, 0x12,0x06, 0x13,0x22, 0x14,0xF8, 0x15,0x44, 0x19,0x2E, 0x1A,0xBF, 0x1B,0xC7, 0x1C,0x09, 0x1D,0xB2,  // WMBus_T
};
static const char rfPresetNames[] PROGMEM = "Lacrosse_mode1,PCA301,KOPP_FC,Lacrosse_mode2,Fine_Offset_WH51_434,Fine_Offset_WH51_868,Bresser_5in1,Rojaflex,Avantek,Bresser_6in1,Fine_Offset_WH57_434,Fine_Offset_WH57_868,Bresser_7in1,Inkbird_IBS-P01R,Fine_Offset_WH31_868,Fine_Offset_WH40_868,Bresser_lightning,WMBus_S,WMBus_T";   // separated by ','

static String rfPresetName(uint8_t n) {        // name n of rfPresetNames, "" if not found
  String names = FPSTR(rfPresetNames);
  int16_t st = 0;
  for (uint8_t i = 0; i < n && st >= 0; i++) {
    st = names.indexOf(',', st);
    if (st >= 0) st++;
  }
  if (st < 0) return String();
  int16_t e = names.indexOf(',', st);
  return names.substring(st, e < 0 ? names.length() : e);
}

static void rfPresetLoad(uint8_t n) {          // factory settings + preset registers, WMBus on for WMBus_S / WMBus_T
  const String name = rfPresetName(n);
  if (!name.length()) return;
  uint16_t i = 0;
  for (uint8_t k = 0; k < n; k++) i += 1 + 2 * pgm_read_byte(&rfPresetReg[i]);
  cc1101::ccFactoryReset();
  const uint8_t cnt = pgm_read_byte(&rfPresetReg[i++]);
  for (uint8_t k = 0; k < cnt; k++, i += 2) {
    const uint8_t reg = pgm_read_byte(&rfPresetReg[i]);
    if (reg < EE_CC1101_CFG_SIZE) EEPROM.write(EEADR(EE_CC1101_CFG + reg), pgm_read_byte(&rfPresetReg[i + 1]));
  }
  if (ccEE(0x0D) >= 0x20) EEPROM.write(EEADR(EE_CC1101_PA + 1), 0x81);     // 868 MHz: 5 dBm
  EEPROM.write(EEADR(EE_BANK_ACT), 0xFF);
  EEPROM.commit();
  wmbus = name.startsWith(F("WMBus_"));
  wmbus_t = (name == F("WMBus_T"));
  if (hasCC1101) cc1101::CCinit();
  storeFunctions(musterDec.MSenabled, musterDec.MUenabled, musterDec.MCenabled, musterDec.MredEnabled, AfcEnabled, wmbus, wmbus_t);  // incl. commit, WMBus init
}

static void ccDefaults(bool f868) {             // SlowRF defaults 433.92 / 868.35 MHz (FHEM rfmode SlowRF)
  cc1101::ccFactoryReset();
  if (f868) {
    static const uint8_t freq868[] = {0x21, 0x65, 0xE8};   // 868.350 MHz (FREQ2..0)
    for (uint8_t i = 0; i < 3; i++) EEPROM.write(EEADR(EE_CC1101_CFG + CC1101_FREQ2 + i), freq868[i]);
    EEPROM.write(EEADR(EE_CC1101_PA + 1), 0x81);          // 5 dBm for 868 MHz
  }
  EEPROM.write(EEADR(EE_BANK_ACT), 0xFF);
  EEPROM.commit();
  if (hasCC1101) cc1101::CCinit();
}

static uint8_t rfLast[NUM_RADIO];             // last loaded preset + 1, 0 = none (presets with equal registers)

static String rfPresetActive() {                 // value of the rfmode selection that matches the current registers, "" = none
  bool slow = true;                              // SlowRF: factory registers, frequency any
  for (uint8_t i = 0; i < EE_CC1101_CFG_SIZE && slow; i++) {
    if (i >= CC1101_FREQ2 && i <= CC1101_FREQ0) continue;
    if (i == 0x03 || i == 0x10 || i == 0x1B || i == 0x1D || i == 0x21) continue;   // FIFOTHR, bWidth, rAmpl, sens, FREND1 changeable
    slow = ccEE(i) == pgm_read_byte(&cc1101::initVal[i]);
  }
  if (slow) return ccEE(CC1101_FREQ2) >= 0x20 ? F("s8") : F("s4");
  uint16_t i = 0;
  int8_t found = -1;
  for (uint8_t n = 0; i < sizeof(rfPresetReg); n++) {
    const uint8_t cnt = pgm_read_byte(&rfPresetReg[i++]);
    bool ok = true;
    for (uint8_t k = 0; k < cnt; k++, i += 2) {
      const uint8_t reg = pgm_read_byte(&rfPresetReg[i]);
      if (reg < EE_CC1101_CFG_SIZE && ccEE(reg) != pgm_read_byte(&rfPresetReg[i + 1])) ok = false;
    }
    if (ok && (found < 0 || n + 1 == rfLast[curRadio])) found = n;
  }
  return found < 0 ? String() : String(found);
}

// ------------------------------- banks -------------------------------
// bank layout: [0] marker, [1..0x29] cc1101 regs, [0x2A..0x31] patable, [0x32] features, [0x33..0x3F] name

static inline uint16_t bankAdr(uint8_t b) { return EE_BANK_BASE + b * EE_BANK_SIZE; }

static bool bankValid(uint8_t b) { return EEPROM.read(bankAdr(b)) == EE_BANK_MARK; }

static String bankName(uint8_t b) {
  String n;
  uint16_t a = bankAdr(b) + 0x33;
  for (uint8_t i = 0; i < EE_BANK_NAMELEN; i++) {
    char c = EEPROM.read(a + i);
    if (c == 0) break;
    n += c;
  }
  return n;
}

static void bankStore(uint8_t b, const String &name) {
  uint16_t a = bankAdr(b);
  EEPROM.write(a, EE_BANK_MARK);
  for (uint8_t i = 0; i < EE_CC1101_CFG_SIZE; i++) EEPROM.write(a + 1 + i, EEPROM.read(EEADR(EE_CC1101_CFG + i)));
  for (uint8_t i = 0; i < EE_CC1101_PA_SIZE; i++) EEPROM.write(a + 0x2A + i, EEPROM.read(EEADR(EE_CC1101_PA + i)));
  EEPROM.write(a + 0x32, EEPROM.read(EEADR(addr_features)));
  for (uint8_t i = 0; i < EE_BANK_NAMELEN; i++) {
    char c = i < name.length() ? name[i] : 0;
    if (c && !isalnum(c) && c != ' ' && c != '-' && c != '_' && c != '.') c = '_';
    EEPROM.write(a + 0x33 + i, c);
  }
  EEPROM.write(EEADR(EE_BANK_ACT), b);
  EEPROM.commit();
}

static void bankLoad(uint8_t b) {
  if (!bankValid(b)) return;
  uint16_t a = bankAdr(b);
  for (uint8_t i = 0; i < EE_CC1101_CFG_SIZE; i++) EEPROM.write(EEADR(EE_CC1101_CFG + i), EEPROM.read(a + 1 + i));
  for (uint8_t i = 0; i < EE_CC1101_PA_SIZE; i++) EEPROM.write(EEADR(EE_CC1101_PA + i), EEPROM.read(a + 0x2A + i));
  EEPROM.write(EEADR(addr_features), EEPROM.read(a + 0x32));
  EEPROM.write(EEADR(EE_BANK_ACT), b);
  EEPROM.commit();
  getFunctions(&musterDec.MSenabled, &musterDec.MUenabled, &musterDec.MCenabled, &musterDec.MredEnabled, &AfcEnabled, &wmbus, &wmbus_t);
  if (hasCC1101) {
    cc1101::CCinit();
    storeFunctions(musterDec.MSenabled, musterDec.MUenabled, musterDec.MCenabled, musterDec.MredEnabled, AfcEnabled, wmbus, wmbus_t);  // AFC reset, WMBus init
  }
}

// ------------------------------- apply form -------------------------------

static void ccApplyForm() {
  String v;
  if (hasCC1101) cc1101::setIdleMode();
  v = WS->arg(F("f"));                          // frequency MHz
  if (v.length()) {
    float f = v.toFloat();
    if (f >= 299.0f && f <= 929.0f) {
      uint32_t w = (uint32_t)(f * 65536.0f / 26.0f + 0.5f);
      ccSet(0x0D, w >> 16);
      ccSet(0x0E, w >> 8);
      ccSet(0x0F, w);
    }
  }
  v = WS->arg(F("bw"));                         // bWidth index (E<<2|M)
  if (v.length()) {
    uint8_t i = v.toInt() & 0x0F;
    ccSetBWidth((i << 4) | (ccEE(0x10) & 0x0F));
  }
  v = WS->arg(F("dr"));                         // data rate kBaud
  if (v.length()) {
    float r = v.toFloat() * 1000.0f;
    if (r >= 0.6f && r <= 600000.0f) {
      uint8_t e = 0;
      while (e < 15 && r * 1048576.0f / 26000000.0f >= (2UL << e)) e++;  // 2^(e+1) * 2^20 / 26e6 > r
      int m = (int)(r * 268435456.0f / (26000000.0f * (1UL << e)) - 256.0f + 0.5f);
      if (m > 255) { m = 0; if (e < 15) e++; }
      if (m < 0) m = 0;
      ccSet(0x10, (ccEE(0x10) & 0xF0) | e);
      ccSet(0x11, m);
    }
  }
  v = WS->arg(F("dev"));                        // deviation kHz
  if (v.length()) {
    float d = v.toFloat(), best = 1e9;
    uint8_t bv = ccEE(0x15);
    for (uint8_t e = 0; e < 8; e++)
      for (uint8_t m = 0; m < 8; m++) {
        float x = 26000.0f / 131072.0f * (8 + m) * (1 << e) - d;
        if (x < 0) x = -x;
        if (x < best) { best = x; bv = (e << 4) | m; }
      }
    ccSet(0x15, bv);
  }
  v = WS->arg(F("mod"));                        // modulation
  if (v.length()) ccSet(0x12, (ccEE(0x12) & 0x8F) | ((v.toInt() & 7) << 4));
  v = WS->arg(F("ra"));                         // rAmpl index
  if (v.length()) ccSet(0x1B, (ccEE(0x1B) & 0xF8) | (v.toInt() & 7));
  v = WS->arg(F("se"));                         // sens index
  if (v.length()) ccSet(0x1D, (ccEE(0x1D) & 0xFC) | (v.toInt() & 3));
  v = WS->arg(F("reg"));                        // raw registers "RRVV RRVV ..." (cc1101 addresses)
  for (int i = 0; i + 3 < (int)v.length(); ) {
    if (isxdigit(v[i]) && isxdigit(v[i+1]) && isxdigit(v[i+2]) && isxdigit(v[i+3])) {
      uint8_t r = strtol(v.substring(i, i + 2).c_str(), nullptr, 16);
      uint8_t x = strtol(v.substring(i + 2, i + 4).c_str(), nullptr, 16);
      if (r == 0x10) ccSetBWidth(x); else ccSet(r, x);
      i += 4;
    } else {
      i++;
    }
  }
  v = WS->arg(F("pa"));                         // patable
  if (v.length()) {
    uint8_t p = strtol(v.c_str(), nullptr, 16);
    if (p != EEPROM.read(EEADR(EE_CC1101_PA + 1))) {
      for (uint8_t i = 0; i < EE_CC1101_PA_SIZE; i++) EEPROM.write(EEADR(EE_CC1101_PA + i), i == 1 ? p : 0);
      if (hasCC1101) cc1101::writePatable();
    }
  }
  const uint8_t off = webArg("on") ? 0 : 1;
  if (EEPROM.read(EEADR(EE_CC_OFF)) != off) webRebootNeeded = true;
  EEPROM.write(EEADR(EE_CC_OFF), off);
  if (hasCC1101) cc1101::setReceiveMode();
}
#endif // CMP_CC1101

static void webApplySettings() {         // module name, frequency offset, MC min bit length + system settings
  if (!WS->hasArg("mn")) return;
  settingWriteStr(EE_SET_NAME + curRadio * EE_SET_NAMELEN, EE_SET_NAMELEN, webClean(WS->arg(F("mn")), false));
  int16_t mb = WS->arg(F("mb")).toInt();
  if (mb < 0 || mb > 255) mb = 0;
  EEPROM.write(EE_SET_MCMBL + curRadio, mb);
  musterDec.mcMinBitLen = mb ? mb : 17;
#ifdef CMP_CC1101
  float fo = WS->arg(F("fo")).toFloat() / (26000.0f / 16384.0f);      // kHz -> FSCTRL0 steps (1.587 kHz)
  int16_t st = fo < 0 ? (int16_t)(fo - 0.5f) : (int16_t)(fo + 0.5f);
  if (st < -128) st = -128;
  if (st > 127) st = 127;
  if ((int8_t)EEPROM.read(EE_SET_FOFF + curRadio) != st) {
    EEPROM.write(EE_SET_FOFF + curRadio, (uint8_t)(int8_t)st);
    cc1101::freqOffAcc = st;
    cc1101::freqErrAvg = 0;
    if (hasCC1101) cc1101::writeReg(0x0C, (uint8_t)(int8_t)st);
  }
#endif
  const String host = webClean(WS->arg(F("hn")), true);
  if (host != settingStr(EE_SET_HOST, EE_SET_HOSTLEN)) webRebootNeeded = true;
  settingWriteStr(EE_SET_HOST, EE_SET_HOSTLEN, host);
  int16_t to = WS->arg(F("to")).toInt();
  EEPROM.write(EE_SET_WEBTO, to < 0 ? 0 : (to > 255 ? 255 : to));
#ifdef ESP32
  String u = webClean(WS->arg(F("au")), true);
  if (u.length()) settingWriteStr(EE_SET_USER, EE_SET_USERLEN, u);
  if (webArg("ax")) {
    settingWriteStr(EE_SET_PASS, EE_SET_PASSLEN, String());            // remove password
  } else if (WS->arg(F("ap")).length()) {
    settingWriteStr(EE_SET_PASS, EE_SET_PASSLEN, WS->arg(F("ap")));
  }
#endif
}

static void webApplyForm() {
  webApplySettings();
#ifdef CMP_CC1101
  ccApplyForm();
  wmbus = webArg("wm");
  wmbus_t = webArg("wt");
  AfcEnabled = webArg("afc");
#endif
  musterDec.MSenabled = webArg("ms");
  musterDec.MUenabled = webArg("mu");
  musterDec.MCenabled = webArg("mc");
  musterDec.MredEnabled = webArg("mr");
#ifdef CMP_CC1101
  EEPROM.write(EEADR(EE_BANK_ACT), 0xFF);               // changed config, no longer equal to a bank
  storeFunctions(musterDec.MSenabled, musterDec.MUenabled, musterDec.MCenabled, musterDec.MredEnabled, AfcEnabled, wmbus, wmbus_t);  // incl. commit
#else
  storeFunctions(musterDec.MSenabled, musterDec.MUenabled, musterDec.MCenabled, musterDec.MredEnabled, AfcEnabled);
#endif
}

// ------------------------------- page -------------------------------

static void webHead(String &p) {
  p += FPSTR(HTTP_HEAD_START);
  p.replace(FPSTR(T_v), F("SIGNAL-ESP"));
  p += FPSTR(HTTP_STYLE);
  p += F("<style>.wrap{display:block;max-width:560px;margin:auto}select,input{width:auto;max-width:100%;padding:4px}fieldset{margin:8px 0;min-width:0}"
         "table{width:100%}td{padding:2px 6px;vertical-align:top}td:first-child{width:35%}td small{display:block}"
         "small{overflow-wrap:anywhere}input[name=reg]{width:100%}summary{cursor:pointer;padding:8px 0;font-weight:bold}button{margin:4px 0}"
         "@media(max-width:480px){td{display:block;width:auto!important;padding:2px 0}td:first-child{padding-top:8px;font-weight:bold}select{width:100%}}</style>");
  p += FPSTR(HTTP_HEAD_END);
  if (EEPROM.read(EE_WM_THEME)) p.replace(FPSTR(T_c), F("invert"));
}

// ------------------------------- pins (ESP32) -------------------------------
#ifdef RADIO_PIN_CFG
#define PIN_CNT (3 + NUM_RADIO * 3)     // SCK, MISO, MOSI, per radio CS, GDO0, GDO2

static bool pinOut(uint8_t p) {         // ESP32 GPIO usable as output (no flash, no UART0)
  return p == 0 || p == 2 || p == 4 || p == 5 || (p >= 12 && p <= 19) || (p >= 21 && p <= 23) || (p >= 25 && p <= 27) || p == 32 || p == 33;
}

static bool pinIn(uint8_t p) {          // GPIO 34-39 input only
  return pinOut(p) || (p >= 34 && p <= 39);
}

static void pinName(char *n, uint8_t i) {
  n[0] = 'p'; n[1] = '0' + i / 10; n[2] = '0' + i % 10; n[3] = 0;
}

static uint8_t pinCur(uint8_t i) {      // saved value (EEPROM) or active default
  if (EEPROM.read(EE_PIN_BASE) == EE_PIN_MARK) return EEPROM.read(EE_PIN_BASE + 1 + i);
  if (i < 3) return radioSpiPin[i];
  i -= 3;
  const uint8_t r = i / 3;
  return i % 3 == 0 ? radioCsPin[r] : i % 3 == 1 ? radioPinSend[r] : radioPinReceive[r];
}

static bool webSavePins() {
  uint8_t v[PIN_CNT];
  uint8_t used[PIN_CNT + 1];             // pins + LED
  uint8_t cnt = 0;
  char n[4];
  for (uint8_t i = 0; i < PIN_CNT; i++) {
    pinName(n, i);
    String s = WS->arg(n);
    s.trim();
    if (s.length() == 0 || s[0] == '-') v[i] = RADIO_NO_PIN;
    else v[i] = s.toInt() >= 0 && s.toInt() <= 39 ? s.toInt() : 254;   // 254 -> invalid
  }
  if (!pinOut(v[0]) || !pinIn(v[1]) || !pinOut(v[2])) return false;    // SCK, MISO, MOSI
  used[cnt++] = v[0]; used[cnt++] = v[1]; used[cnt++] = v[2];
  for (uint8_t r = 0; r < NUM_RADIO; r++) {
    const uint8_t cs = v[3 + r * 3], tx = v[4 + r * 3], rx = v[5 + r * 3];
    if (cs == RADIO_NO_PIN && r > 0) continue;                         // module not used
    if (cs != RADIO_NO_PIN) { if (!pinOut(cs)) return false; used[cnt++] = cs; }
    if (tx != RADIO_NO_PIN) { if (!pinOut(tx)) return false; used[cnt++] = tx; }
    if (!pinIn(rx)) return false;                                      // GDO2 needed
    used[cnt++] = rx;
  }
  String l = WS->arg(F("pl"));                                        // LED, empty = no LED
  l.trim();
  const uint8_t led = (l.length() == 0 || l[0] == '-') ? RADIO_NO_PIN : (l.toInt() >= 0 && l.toInt() <= 39 ? l.toInt() : 254);
  if (led != RADIO_NO_PIN) {
    if (!pinOut(led)) return false;
    used[cnt++] = led;
  }
  for (uint8_t i = 0; i < cnt; i++)
    for (uint8_t j = i + 1; j < cnt; j++)
      if (used[i] == used[j]) return false;                            // pin used twice
  for (uint8_t i = 0; i < PIN_CNT; i++) if (pinCur(i) != v[i]) webRebootNeeded = true;
  if (EEPROM.read(EE_SET_LED) != led) webRebootNeeded = true;
  EEPROM.write(EE_PIN_BASE, EE_PIN_MARK);
  for (uint8_t i = 0; i < PIN_CNT; i++) EEPROM.write(EE_PIN_BASE + 1 + i, v[i]);
  EEPROM.write(EE_SET_LED, led);
  EEPROM.write(EE_SET_LEDINV, webArg("li") ? 1 : 0);
  EEPROM.commit();
  return true;
}

static void webPinInput(String &p, uint8_t i) {
  char n[4];
  pinName(n, i);
  p += F("<input name='"); p += n; p += F("' size='2' value='");
  uint8_t v = pinCur(i);
  if (v != RADIO_NO_PIN) p += v;
  p += F("'>");
}

static void webPins(String &p) {
  p += F("<details><summary>Pins (GPIO, wirksam nach Neustart)</summary>SCK ");
  webPinInput(p, 0);
  p += F(" MISO ");
  webPinInput(p, 1);
  p += F(" MOSI ");
  webPinInput(p, 2);
  p += F("<table><tr><td></td><td>CS</td><td>GDO0 (TX)</td><td>GDO2 (RX)</td></tr>");
  for (uint8_t r = 0; r < NUM_RADIO; r++) {
    p += F("<tr><td>Modul "); p += r + 1; p += F("</td>");
    for (uint8_t k = 0; k < 3; k++) {
      p += F("<td>");
      webPinInput(p, 3 + r * 3 + k);
      p += F("</td>");
    }
    p += F("</tr>");
  }
  p += F("</table>LED <input name='pl' size='2' value='");
  if (EEPROM.read(EE_SET_LED) != RADIO_NO_PIN) p += EEPROM.read(EE_SET_LED);
  p += F("'> ");
  webCheck(p, "li", F("invertiert"), EEPROM.read(EE_SET_LEDINV) == 1);
  p += F("<br><small>Leer = nicht belegt (LED leer = keine LED). Modul ohne CS = nicht verwendet, ohne GDO0 = nur Empfang/xFSK. Standard-LED ");
  p += PIN_LED;
  p += F(".</small><br><button name='a' value='pd'>Standard-Pins</button></details>");
}
#endif

static void handleConfigRadio() {

  if (WS->method() == HTTP_POST) {
    String a = WS->arg(F("a"));
    bool pinErr = false;
#ifdef RADIO_PIN_CFG
    if (a == "pd") {                            // default pins
      webRebootNeeded = true;
      EEPROM.write(EE_PIN_BASE, 0);
      EEPROM.write(EE_SET_LED, PIN_LED);
#ifdef PIN_LED_INVERSE
      EEPROM.write(EE_SET_LEDINV, 1);
#else
      EEPROM.write(EE_SET_LEDINV, 0);
#endif
      EEPROM.commit();
    } else if (a != "bl" && a != "rm" && WS->hasArg("p00")) {
      pinErr = !webSavePins();
    }
#endif
#ifdef CMP_CC1101
    uint8_t b = WS->arg(F("b")).toInt() % EE_BANK_COUNT;
    if (a == "bl") {
      bankLoad(b);
    } else if (a == "rm") {                     // rfmode of this module: SlowRF 433 / 868 or FSK preset
      const String rf = WS->arg(F("rf"));
      if (rf == "s4" || rf == "s8") ccDefaults(rf == "s8");
      else if (rf.length()) {
        rfPresetLoad(rf.toInt());
        rfLast[curRadio] = rf.toInt() + 1;
      }
    } else
#endif
    {
      webApplyForm();
#ifdef CMP_CC1101
      if (a == "bs") bankStore(b, WS->arg(F("n")));
#endif
    }
    if (a == "rb" && !pinErr) {
      String p;
      webHead(p);
      webBackAfterRestart(p, F("/sd"));
      p += F("Gespeichert, Neustart ... Die Seite l&auml;dt sich selbst neu, sobald das Ger&auml;t wieder antwortet.");
      p += FPSTR(HTTP_END);
      WS->send(200, FPSTR(HTTP_HEAD_CT), p);
      webRestartAt = millis() + 1000;           // restart from loop, after the response is sent
      return;
    }
    WS->sendHeader(F("Location"), WS->uri() + F("?m=") + curRadio + (pinErr ? F("&e=1") : F("&s=1")));   // PRG, avoid resubmit on reload
    WS->send(303);
    return;
  }

  String p;
  p.reserve(7000);
  webHead(p);
  p += F("<h3>SIGNAL-ESP</h3><small translate='no'>" PROGVERS " | Uptime ");
  p += getUptime();
  p += F(" s</small><p>");
  for (uint8_t r = 0; r < NUM_RADIO; r++) {     // radio selection
    if (!radioUsed[r]) continue;
    if (r == curRadio) p += F("<b>"); else { p += F("<a href='?m="); p += r; p += F("'>"); }
    p += radioName(r); p += F(" (Port "); p += RADIO_PORT_BASE + r; p += ')';
    p += r == curRadio ? F("</b> ") : F("</a> ");
  }
  p += F("</p>");
  if (WS->hasArg("e")) p += F("<p style='color:red'>Ung&uuml;ltige oder doppelte Pins, nicht gespeichert!</p>");
  else if (WS->hasArg("s")) p += F("<p style='color:#2e7d32'>&#10003; Gespeichert.</p>");
  if (webRebootNeeded)
    p += F("<p style='padding:8px;border:1px solid #f57c00;border-radius:4px'>Einige &Auml;nderungen wirken erst nach einem Neustart "
           "(Modul an/aus, Hostname oder Pins). <button form='cfg' name='a' value='rb'>Jetzt neu starten</button></p>");
  p += F("<form method='post' id='cfg'><button name='a' value='set' style='position:absolute;left:-9999px' tabindex='-1'></button>"  // default for enter key
         "<input type='hidden' name='m' value='");
  p += curRadio;
  p += F("'>");

#ifdef CMP_CC1101
  p += F("<fieldset><legend>CC1101 ");
  if (hasCC1101) p += F("(gefunden)"); else p += F("(nicht aktiv)");
  if (PIN_SEND == RADIO_NO_PIN) p += F(" ohne GDO0: nur Empfang + xFSK-Senden, kein WMBus");
  p += F("</legend><table><tr><td>Modul</td><td>");
  webCheck(p, "on", F("aktiv (nach Neustart)"), EEPROM.read(EEADR(EE_CC_OFF)) != 1);
  p += F("</td></tr><tr><td>Name</td><td><input name='mn' maxlength='11' size='12' value='");
  p += settingStr(EE_SET_NAME + curRadio * EE_SET_NAMELEN, EE_SET_NAMELEN);
  p += F("'></td></tr>");
  {                                             // rfmode of this module: the usual way to set it up, so first
    const String act = rfPresetActive();
    p += F("<tr><td>rfmode</td><td><select name='rf'>");
    if (!act.length()) webOpt(p, String(), F("benutzerdefiniert"), true);
    webOpt(p, F("s4"), F("SlowRF 433 MHz (ASK/OOK, Standard)"), act == "s4");
    webOpt(p, F("s8"), F("SlowRF 868 MHz (ASK/OOK, Standard)"), act == "s8");
    String n;
    for (uint8_t i = 0; (n = rfPresetName(i)).length(); i++) webOpt(p, String(i), n, act == String(i));
    p += F("</select> <button name='a' value='rm' onclick=\"return confirm('rfmode laden? Die CC1101-Werte dieses Moduls werden ersetzt.')\">rfmode laden</button>"
           "<small>Der aktuelle rfmode ist vorausgew&auml;hlt. SlowRF = Werkseinstellungen, FSK = Register des FHEM-rfmode, WMBus wird bei WMBus_S/T aktiviert. "
           "In FHEM die passenden MN-Protokolle aktivieren, Attribut rfmode nicht zus&auml;tzlich setzen.</small></td></tr>");
  }
  p += F("</table></fieldset>");
#endif
  // S1: everything below the rfmode is for experts, closed until opened (the browser remembers it)
  p += F("<details id='xp' ontoggle=\"try{localStorage.sdxp=this.open?1:''}catch(e){}\"><summary>Experten: CC1101-Register, Decoder, B&auml;nke</summary>");
#ifdef CMP_CC1101
  p += F("<fieldset><legend>CC1101-Register</legend><table><tr><td>Frequenz MHz</td><td><input name='f' type='number' step='any' min='300' max='928' value='");
  p += String(ccFreq(), 3);
  p += F("'></td></tr><tr><td>Frequenz-Offset kHz</td><td><input name='fo' type='number' step='any' min='-203' max='201' value='");
  p += String((int8_t)EEPROM.read(EE_SET_FOFF + curRadio) * (26000.0f / 16384.0f), 1);
  p += F("'> <small>Quarzkorrektur, 1,59-kHz-Schritte</small></td></tr><tr><td>bWidth kHz</td><td><select name='bw'>");
  uint8_t bw = ccEE(0x10) >> 4;
  for (int8_t i = 15; i >= 0; i--) webOpt(p, String(i), String(ccBw(i)), i == bw);
  p += F("</select></td></tr><tr><td>rAmpl dB</td><td><select name='ra'>");
  uint8_t ra = ccEE(0x1B) & 7;
  for (uint8_t i = 0; i < 8; i++) webOpt(p, String(i), String(pgm_read_byte(&rAmplTab[i])), i == ra);
  p += F("</select></td></tr><tr><td>sens dB</td><td><select name='se'>");
  uint8_t se = ccEE(0x1D) & 3;
  for (uint8_t i = 0; i < 4; i++) webOpt(p, String(i), String(4 + i * 4), i == se);
  p += F("</select></td></tr><tr><td>Modulation</td><td><select name='mod'>");
  uint8_t md = (ccEE(0x12) >> 4) & 7;
  for (uint8_t i = 0; i < 8; i++) {
    if (modTxt[i][0]) webOpt(p, String(i), modTxt[i], i == md);
  }
  p += F("</select></td></tr><tr><td>Datenrate kBaud</td><td><input name='dr' type='number' step='any' value='");
  p += String(ccDrate(), 2);
  p += F("'></td></tr><tr><td>Deviation kHz</td><td><input name='dev' type='number' step='any' value='");
  p += String(ccDev(), 2);
  p += F("'></td></tr><tr><td>Sendeleistung</td><td><select name='pa'>");
  const uint8_t *pt = ccFreq() < 600.0f ? pa433 : pa868;
  uint8_t pa = EEPROM.read(EEADR(EE_CC1101_PA + 1));
  bool found = false;
  for (uint8_t i = 0; i < sizeof(pa433); i++) {
    uint8_t x = pgm_read_byte(&pt[i]);
    found |= x == pa;
    webOpt(p, cc1101::dec2hex(x), String((int)(int8_t)pgm_read_byte(&paDbm[i])) + F(" dBm"), x == pa);
  }
  if (!found) webOpt(p, cc1101::dec2hex(pa), String(F("0x")) + cc1101::dec2hex(pa), true);
  p += F("</select></td></tr><tr><td>Register</td><td><input name='reg' placeholder='z.B. 0D21 0E65' size='24'></td></tr></table>");
  p += F("<small translate='no'>Register (Adr Wert, hex): ");
  for (uint8_t i = 0; i < EE_CC1101_CFG_SIZE; i++) {
    p += cc1101::dec2hex(ccEE(i));
    p += (i & 7) == 7 ? F(" | ") : F(" ");
  }
  p += F("</small></fieldset>");

#endif

#ifdef RADIO_PIN_CFG
#endif
  p += F("<fieldset><legend>Decoder</legend><small>Welche Nachrichten an FHEM gehen. Im Normalfall so lassen, wie sie sind.</small><br>");
  webCheck(p, "ms", F("MS <small>Nachrichten mit Sync (die meisten Thermometer, Funksteckdosen)</small>"), musterDec.MSenabled);
  p += F("<br>");
  webCheck(p, "mu", F("MU <small>Nachrichten ohne Sync, FHEM sucht das Muster selbst</small>"), musterDec.MUenabled);
  p += F("<br>");
  webCheck(p, "mc", F("MC <small>Manchester-Nachrichten (z.&nbsp;B. Oregon, Hideki, LaCrosse)</small>"), musterDec.MCenabled);
  p += F("<br>");
  webCheck(p, "mr", F("Mred <small>k&uuml;rzere Ausgabe, spart Zeit auf der Leitung</small>"), musterDec.MredEnabled);
#ifndef CMP_CC1101
  p += F("<input type='hidden' name='mn' value='");      // no cc1101 table: keep name
  p += settingStr(EE_SET_NAME + curRadio * EE_SET_NAMELEN, EE_SET_NAMELEN);
  p += F("'>");
#endif
  p += F("<br>MC min. Bitl&auml;nge <input name='mb' type='number' min='0' max='255' size='3' value='");
  if (EEPROM.read(EE_SET_MCMBL + curRadio)) p += EEPROM.read(EE_SET_MCMBL + curRadio);
  p += F("'> <small>leer = Standard (17)</small>");
#ifdef CMP_CC1101
  p += F("<br>");
  webCheck(p, "afc", F("AFC <small>gleicht kleine Frequenzabweichungen des Senders aus</small>"), AfcEnabled);
  p += F("<br>");
  webCheck(p, "wm", F("WMBus <small>Funk-Z&auml;hler (Wireless M-Bus, Modus S)</small>"), wmbus);
  p += F("<br>");
  webCheck(p, "wt", F("WMBus T <small>Funk-Z&auml;hler im Modus T</small>"), wmbus_t);
#endif
  p += F("</fieldset>");

#ifdef CMP_CC1101
  uint8_t act = EEPROM.read(EEADR(EE_BANK_ACT));
  p += F("<fieldset><legend>B&auml;nke</legend><small>Eine Bank merkt sich die komplette Funk-Einstellung (Register, Sendeleistung, Decoder). "
         "So kann man schnell zwischen zwei Einstellungen wechseln, z.&nbsp;B. 433 und 868&nbsp;MHz. * = gerade aktiv.</small><br>"
         "<select name='b' aria-label='Bank'>");
  for (uint8_t i = 0; i < EE_BANK_COUNT; i++) {
    String t = String(i) + F(": ");
    if (bankValid(i)) {
      t += bankName(i);
      t += F(" (");
      // frequency of bank
      uint16_t a = bankAdr(i) + 1;
      uint32_t f = ((uint32_t)EEPROM.read(a + 0x0D) << 16) | ((uint16_t)EEPROM.read(a + 0x0E) << 8) | EEPROM.read(a + 0x0F);
      t += String(f * 26.0f / 65536.0f, 2);
      t += F(" MHz)");
    } else {
      t += '-';
    }
    if (i == act) t += F(" *");
    webOpt(p, String(i), t, i == act);
  }
  p += F("</select> <label>Name <input name='n' maxlength='12' size='10'></label><br>"
         "<button name='a' value='bs'>Aktuelle Werte in Bank speichern</button> "
         "<button name='a' value='bl'>Bank laden</button></fieldset>");
#endif
  p += F("</details><script>try{if(localStorage.sdxp)document.getElementById('xp').open=true}catch(e){}</script>");

  p += F("<fieldset><legend>System (alle Module)</legend><table><tr><td>Hostname</td><td><input name='hn' maxlength='31' size='20' placeholder='SIGNAL-ESP32-...' value='");
  p += settingStr(EE_SET_HOST, EE_SET_HOSTLEN);
  p += F("'> <small>nach Neustart</small></td></tr><tr><td>Webserver aus nach</td><td><input name='to' type='number' min='0' max='255' size='3' value='");
  p += EEPROM.read(EE_SET_WEBTO);
  p += F("'> min <small>0 = immer an");
#ifdef ESP32
  p += F(", mit Passwort immer an");
#endif
  p += F("</small></td></tr>");
#ifdef ESP32
  p += F("<tr><td>Benutzer</td><td><input name='au' maxlength='15' size='12' value='");
  p += settingStr(EE_SET_USER, EE_SET_USERLEN);
  p += F("'></td></tr><tr><td>Passwort</td><td><input name='ap' type='password' maxlength='19' size='12' autocomplete='new-password' placeholder='");
  p += settingStr(EE_SET_PASS, EE_SET_PASSLEN).length() ? F("unver&auml;ndert") : F("kein Schutz");
  p += F("'> ");
  webCheck(p, "ax", F("Passwort l&ouml;schen"), false);
  p += F("<br><small>Sch&uuml;tzt Konfiguration, Status und OTA-Update (nicht im WLAN-Setup-Modus).</small></td></tr>");
#endif
  p += F("</table></fieldset>");

  p += F("<button name='a' value='set'>Speichern</button> "
         "<small>Wirkt sofort. Muss das Ger&auml;t neu starten, steht danach oben ein Hinweis.</small>");
#ifdef RADIO_PIN_CFG
  webPins(p);
#endif
#ifdef CMP_CC1101
#endif
  p += F("</form>");
#ifdef ESP32
  p += F("<form method='post' action='/rs' enctype='multipart/form-data' onsubmit=\"return confirm('Konfiguration wiederherstellen und neu starten?')\">"
         "<fieldset><legend>Backup</legend><button type='button' onclick=\"location.href='/bk'\">Backup erstellen (Download)</button><br>"
         "<input type='file' name='f' accept='.sdc'> <button>Backup einspielen</button>"
         "<br><small>Sichert die komplette Konfiguration aller Module, B&auml;nke, Pins und Systemeinstellungen (ohne WLAN-Zugangsdaten).</small></fieldset></form>");
#endif
  p += FPSTR(WEB_A11Y);
  p += F("<hr><button type='button' onclick=\"location.href='/wifi'\">WLAN</button> "
         "<button type='button' onclick=\"location.href='/update'\">Firmware-Update (OTA)</button> "
         "<button type='button' onclick=\"location.href='/info'\">Info</button> "
         "<button type='button' onclick=\"location.href='/custom'\">Status</button> "
         "<button type='button' onclick=\"location.href='/param'\">Theme</button>"
         );
  p += FPSTR(HTTP_END);
  WS->send(200, FPSTR(HTTP_HEAD_CT), p);
}

void handleConfig() {
  webKeepOpen = true;                           // page opened -> keep web server until save & reboot
  const uint8_t remRadio = curRadio;
  uint8_t m = WS->arg(F("m")).toInt();
  curRadio = (m < NUM_RADIO && radioUsed[m]) ? m : 0;
  handleConfigRadio();
  curRadio = remRadio;
}

#ifdef ESP32
/*
 * OTA update (/u), replaces the WiFiManager handler (registered first in bindServerCallback):
 * - receiving is stopped before flashing (interrupts, cron timer, CC1101 idle)
 * - the restart is done from loop after the response has been sent completely,
 *   the result page reloads the start page after the restart
 */
#include <Update.h>
extern esp_timer_handle_t cronTimer_handle;
static bool webOtaRadioStopped = false;

static void webOtaStopRadios() {
  if (webOtaRadioStopped) return;
  webOtaRadioStopped = true;
  esp_timer_stop(cronTimer_handle);
  const uint8_t remRadio = curRadio;
  for (curRadio = 0; curRadio < NUM_RADIO; curRadio++) {
    if (radioUsed[curRadio]) disableReceive();
  }
  curRadio = remRadio;
}

static bool webOtaBusy();

static void handleOtaUpload() {
  HTTPUpload &upload = WS->upload();
  if (webOtaBusy()) return;                     // online update is running
  if (upload.status == UPLOAD_FILE_START) {
    webKeepOpen = true;
    webOtaStopRadios();
    DBG_PRINT(F("OTA start ")); DBG_PRINTLN(upload.filename);
    Update.begin(UPDATE_SIZE_UNKNOWN);
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!Update.hasError()) Update.write(upload.buf, upload.currentSize);
  } else if (upload.status == UPLOAD_FILE_END) {
    Update.end(true);
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
  }
  delay(0);
}

static void handleOtaDone() {
  const bool ok = !Update.hasError() && Update.isFinished();
  String p;
  webHead(p);
  if (ok) {
    webBackAfterRestart(p, F("/"));
    p += F("<h3>Update erfolgreich</h3>Neustart, die Seite l&auml;dt sich selbst neu, sobald das Ger&auml;t wieder antwortet.");
  } else {
    p += F("<h3>Update fehlgeschlagen</h3>");
    p += Update.errorString();
    p += F("<br>Neustart mit der bisherigen Firmware ...");
  }
  p += FPSTR(HTTP_END);
  WS->sendHeader(F("Connection"), F("close"));
  WS->send(200, FPSTR(HTTP_HEAD_CT), p);
  webRestartAt = millis() + 1500;                // also after an error: receiving was stopped
}

// ------------------------------- online update (GitHub releases) -------------------------------
// /update: the browser asks the GitHub API for the releases of FW_REPO, shows the ones with a file for this
// firmware variant (FW_VARIANT) and compares them with the commit of the running firmware (FW_COMMIT).
// "Installieren" sends tag + file name to /ug, the device loads the file itself via HTTPS (Mozilla CA bundle)
// directly into the free OTA partition and restarts. Only files under
// https://github.com/FW_REPO/releases/download/ for this variant are accepted.
// Arduino core 2.x (core2-fallback) has no CA bundle: the page offers the files for download and upload.
#ifndef FW_REPO
  #define FW_REPO              "steigerbalett/SIGNALDuino"
#endif
#ifndef FW_COMMIT
  #define FW_COMMIT            ""
#endif
#ifndef FW_VARIANT
  #define FW_VARIANT           ""
#endif

#if ESP_ARDUINO_VERSION_MAJOR >= 4
  #define WEB_OTA_ONLINE
  #include <HTTPUpdate.h>
  #include <NetworkClientSecure.h>

enum : uint8_t { DL_IDLE, DL_RUN, DL_OK, DL_ERR };
static volatile uint8_t dlState = DL_IDLE;
static volatile int dlCur = 0;
static volatile int dlTotal = 0;
static char dlErr[96];
static String dlUrl;

static void dlTask(void *) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  client.setHandshakeTimeout(30);
  HTTPUpdate up(30000);
  up.rebootOnUpdate(false);                     // restart from loop, after the page got the result
  up.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);   // github.com redirects to the asset host
  up.onProgress([](int cur, int total) { dlCur = cur; dlTotal = total; });
  const t_httpUpdate_return r = up.update(client, dlUrl);
  if (r == HTTP_UPDATE_OK) {
    dlState = DL_OK;
  } else {
    snprintf(dlErr, sizeof(dlErr), "%d %s", up.getLastError(), up.getLastErrorString().c_str());
    dlState = DL_ERR;
  }
  vTaskDelete(nullptr);
}

static bool dlNameOk(const String &s) {         // release tag / file name: no '/', so the URL stays in the release folder
  if (!s.length() || s.length() > 120 || s.indexOf(F("..")) >= 0) return false;
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (!isalnum(c) && c != '.' && c != '_' && c != '-' && c != '+') return false;
  }
  return true;
}

static void handleOnlineUpdate() {              // POST /ug, tag + file
  const String tag = WS->arg(F("tag"));
  const String file = WS->arg(F("file"));
  if (!dlNameOk(tag) || !dlNameOk(file) || !file.endsWith(F("_" FW_VARIANT "_OTA-update.bin")) || !strlen(FW_VARIANT)) {
    WS->send(400, F("text/plain"), F("Datei passt nicht zu dieser Firmware"));
    return;
  }
  if (dlState == DL_RUN || Update.isRunning()) {
    WS->send(409, F("text/plain"), F("Update l\xC3\xA4uft bereits"));
    return;
  }
  if (ESP.getMaxAllocHeap() < 40000) {
    WS->send(503, F("text/plain"), F("Zu wenig freier Speicher f\xC3\xBCr HTTPS"));
    return;
  }
  webKeepOpen = true;
  webOtaStopRadios();                           // same as the upload: no receiving while flashing
  dlUrl = F("https://github.com/" FW_REPO "/releases/download/");
  dlUrl += tag; dlUrl += '/'; dlUrl += file;
  dlCur = 0; dlTotal = 0; dlErr[0] = 0;
  dlState = DL_RUN;
  if (xTaskCreate(dlTask, "otaDl", 8192, nullptr, 1, nullptr) != pdPASS) {
    strcpy(dlErr, "task");
    dlState = DL_ERR;
  }
  WS->send(200, F("text/plain"), F("OK"));
}

static void handleOnlineStatus() {              // GET /ugs
  String j = F("{\"s\":");
  j += dlState; j += F(",\"c\":"); j += dlCur; j += F(",\"t\":"); j += dlTotal; j += F(",\"e\":\"");
  for (const char *c = dlErr; *c; c++) if (*c != '"' && *c != '\\') j += *c;
  j += F("\"}");
  WS->sendHeader(F("Cache-Control"), F("no-store"));
  WS->send(200, F("application/json"), j);
}
#endif

static void handleUpdatePage() {                // GET /update, replaces the page of WiFiManager
  webKeepOpen = true;
  String p;
  webHead(p);
  p += F("<h3>Firmware-Update</h3><small translate='no'>" PROGVERS);
  if (strlen(FW_VARIANT)) p += F(" | " FW_VARIANT);
  if (strlen(FW_COMMIT)) { p += F(" | "); p += String(F(FW_COMMIT)).substring(0, 7); }
  p += F("</small>"
         "<fieldset><legend>Online-Update</legend>"
         "<div id='st'>Suche Releases ...</div>"
         "<label><input type='checkbox' id='be' onchange='ld()'> Betas anzeigen</label>"
         "<table id='tb'></table>"
         "<small>Die Liste kommt direkt von GitHub (Browser braucht Internet). "
         "<a href='https://github.com/" FW_REPO "/releases' target='_blank' rel='noopener'>Release-Seite</a></small>"
         "</fieldset>"
         "<form method='post' action='/u' enctype='multipart/form-data' onsubmit=\"document.getElementById('ub').disabled=true;document.getElementById('ub').textContent='L&auml;dt hoch ...'\">"
         "<fieldset><legend>Datei hochladen</legend><input type='file' name='update' accept='.bin'> <button id='ub'>Update</button>"
         "<br><small>Datei <i>*_OTA-update.bin</i> passend zur Hardware.</small></fieldset></form>"
         "<button type='button' onclick=\"location.href='/sd'\">Zur&uuml;ck</button>"
         "<script>var R='" FW_REPO "',C='" FW_COMMIT "',V='" FW_VARIANT "',O=");
#ifdef WEB_OTA_ONLINE
  p += '1';
#else
  p += '0';
#endif
  p += F(";var A='https://api.github.com/repos/'+R,L=[];function $(i){return document.getElementById(i)}"
         "function cmp(t){if(!C)return Promise.resolve('');return fetch(A+'/compare/'+C+'...'+encodeURIComponent(t)).then(function(r){return r.ok?r.json():{}}).then(function(j){return j.status||''}).catch(function(){return ''})}"
         "var ST={ahead:'neuer',identical:'installiert',behind:'&auml;lter',diverged:'anderer Zweig'};"
         "function ld(){$('st').textContent='Suche Releases ...';$('tb').innerHTML='';"
         "fetch(A+'/releases?per_page=30',{headers:{Accept:'application/vnd.github+json'}}).then(function(r){if(!r.ok)throw 'HTTP '+r.status;return r.json()}).then(function(l){"
         "var b=$('be').checked;L=l.filter(function(r){return !r.draft&&(b||!r.prerelease)}).map(function(r){return{r:r,a:(r.assets||[]).filter(function(a){return V&&a.name.endsWith('_'+V+'_OTA-update.bin')})[0]}}).filter(function(x){return x.a}).slice(0,6);"
         "if(!L.length){$('st').textContent='Kein passendes Release gefunden'+(V?'':' (Variante unbekannt)')+'.';return}"
         "return Promise.all(L.map(function(x){return cmp(x.r.tag_name).then(function(s){x.s=s})})).then(function(){"
         "var n=L.filter(function(x){return x.s=='ahead'})[0],i=L.filter(function(x){return x.s=='identical'})[0];"
         "$('st').innerHTML=n?'<b>Update verf&uuml;gbar: '+n.r.tag_name+'</b>':(i?'Die Firmware ist aktuell.':'Kein neueres Release gefunden.');"
         "var h='<tr><th>Release</th><th>Datum</th><th>Stand</th><th></th></tr>';L.forEach(function(x,k){"
         "h+='<tr><td><a href=\"'+x.r.html_url+'\" target=_blank rel=noopener>'+x.r.tag_name+'</a>'+(x.r.prerelease?' <small>Beta</small>':'')+'</td><td>'+(x.r.published_at||'').slice(0,10)+'</td><td>'+(ST[x.s]||'?')+'</td><td>'"
         "+(O?'<button type=button onclick=\"inst('+k+')\">Installieren</button>':'<a href=\"'+x.a.browser_download_url+'\">Download</a>')+'</td></tr>'});$('tb').innerHTML=h})"
         "}).catch(function(e){$('st').textContent='GitHub nicht erreichbar ('+e+').'})}"
         "function inst(k){var x=L[k];if(!confirm('Firmware '+x.r.tag_name+' installieren? Der Empfang wird gestoppt, danach startet das Ger\\u00e4t neu.'))return;"
         "document.querySelectorAll('button').forEach(function(b){b.disabled=true});$('st').textContent='Starte Download ...';"
         "fetch('/ug',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'tag='+encodeURIComponent(x.r.tag_name)+'&file='+encodeURIComponent(x.a.name)})"
         ".then(function(r){if(!r.ok)return r.text().then(function(t){throw t});poll()}).catch(function(e){$('st').textContent='Fehler: '+e})}"
         "function poll(){fetch('/ugs',{cache:'no-store'}).then(function(r){return r.json()}).then(function(j){"
         "if(j.s==1){$('st').textContent='Lade Firmware ... '+(j.t>0?Math.round(j.c*100/j.t)+' %':Math.round(j.c/1024)+' KB');setTimeout(poll,1000)}"
         "else if(j.s==2){$('st').textContent='Update erfolgreich, Neustart ...';back()}"
         "else{$('st').textContent='Update fehlgeschlagen ('+j.e+'), Neustart mit der bisherigen Firmware ...';back()}"
         "}).catch(function(){setTimeout(poll,2000)})}"
         "function back(){var g=0,n=0,t=setInterval(function(){n++;var c=new AbortController();setTimeout(function(){c.abort()},2500);"
         "fetch('/',{cache:'no-store',signal:c.signal}).then(function(){if(g||n>8){clearInterval(t);location.href='/update'}}).catch(function(){g=1})},2000)}"
         "ld()</script>");
  p += FPSTR(HTTP_END);
  WS->send(200, FPSTR(HTTP_HEAD_CT), p);
}

static bool webOtaBusy() {
#ifdef WEB_OTA_ONLINE
  return dlState == DL_RUN;
#else
  return false;
#endif
}

// ------------------------------- backup / restore -------------------------------
// file: "SDC1", EE_SIZE (2 byte, little endian), EEPROM content

static const char BK_MAGIC[] = "SDC1";
static uint8_t *rsBuf = nullptr;
static uint16_t rsLen = 0;

static void handleBackup() {
  const uint16_t n = 6 + EE_SIZE;
  uint8_t *b = (uint8_t *)malloc(n);
  if (!b) { WS->send(500); return; }
  memcpy(b, BK_MAGIC, 4);
  b[4] = EE_SIZE & 0xFF;
  b[5] = EE_SIZE >> 8;
  for (uint16_t i = 0; i < EE_SIZE; i++) b[6 + i] = EEPROM.read(i);
  String host = settingStr(EE_SET_HOST, EE_SET_HOSTLEN);
  if (!host.length()) host = F("signalesp");
  WS->sendHeader(F("Content-Disposition"), String(F("attachment; filename=")) + host + F(".sdc"));
  WS->send_P(200, "application/octet-stream", (const char *)b, n);
  free(b);
}

static void handleRestoreUpload() {
  HTTPUpload &upload = WS->upload();
  if (upload.status == UPLOAD_FILE_START) {
    free(rsBuf);
    rsBuf = (uint8_t *)malloc(6 + EE_SIZE);
    rsLen = 0;
  } else if (upload.status == UPLOAD_FILE_WRITE && rsBuf) {
    for (size_t i = 0; i < upload.currentSize && rsLen < 6 + EE_SIZE + 1; i++) {
      if (rsLen < 6 + EE_SIZE) rsBuf[rsLen] = upload.buf[i];
      rsLen++;                                   // rsLen > 6 + EE_SIZE -> file too big
    }
  }
}

static void handleRestoreDone() {
  const bool ok = rsBuf && rsLen == 6 + EE_SIZE && memcmp(rsBuf, BK_MAGIC, 4) == 0 && rsBuf[4] == (EE_SIZE & 0xFF) && rsBuf[5] == (EE_SIZE >> 8);
  String p;
  webHead(p);
  if (ok) {
    for (uint16_t i = 0; i < EE_SIZE; i++) EEPROM.write(i, rsBuf[6 + i]);
    EEPROM.commit();
    webBackAfterRestart(p, F("/"));
    p += F("<h3>Konfiguration wiederhergestellt</h3>Neustart ...");
    webRestartAt = millis() + 1500;
  } else {
    p += F("<h3>Ung&uuml;ltige Backup-Datei</h3><a href='/sd'>Zur&uuml;ck</a>");
  }
  free(rsBuf);
  rsBuf = nullptr;
  p += FPSTR(HTTP_END);
  WS->send(200, FPSTR(HTTP_HEAD_CT), p);
}

// ------------------------------- authentication -------------------------------
// first request handler: if a password is set, every request needs basic auth,
// afterwards the request is passed to the next matching handler (WiFiManager, configuration, OTA).
// In the WiFi setup portal (open access point, also after failed connects, e.g. router not reachable after a
// power cut) only the WiFi setup stays open: firmware update, backup / restore and the configuration still need
// the password, so nobody within radio range can flash or read the configuration.
// Requests from a foreign web page (Origin header of another host, or Sec-Fetch-Site cross-site for a page that
// changes something) are refused: basic auth does not protect against that (CSRF), the browser sends the stored
// login along.
// Signatures for Arduino core 2.x (String) and 3.x (const String &).

static bool webPortalOpenUri(const String &uri) {
  return !(uri == "/u" || uri == "/update" || uri == "/ug" || uri == "/ugs" || uri == "/bk" || uri == "/rs" || uri == "/sd" || uri == "/erase");
}

static bool webPasswordSet() {
  return settingStr(EE_SET_PASS, EE_SET_PASSLEN).length() > 0;
}

static bool webAuthNeeded(const String &uri) {
  return webPasswordSet() && (!wifiManager.getConfigPortalActive() || !webPortalOpenUri(uri));
}

static bool webForeignOrigin() {
  if (!WS->hasHeader("Origin")) return false;
  const String o = WS->header("Origin");
  return o.length() && !o.equalsIgnoreCase(String(F("http://")) + WS->hostHeader());
}

// WiFiManager pages that change something also by GET (save WiFi, restart, erase WiFi, leave the portal):
// a link or picture on a foreign web page sends no Origin header, so the browser's Sec-Fetch-Site header
// is checked. Without a password nothing else would stop such a request, with a password the browser
// may send the stored login along.
static bool webChangingUri(const String &uri) {
  return uri == "/wifisave" || uri == "/erase" || uri == "/exit" || uri == "/paramsave" ||
         uri == "/restart" || uri == "/close";
}

static bool webCrossSite(const String &uri) {
  if (!WS->hasHeader("Sec-Fetch-Site")) return false;    // not a current browser (FHEM, curl): no CSRF
  const String s = WS->header("Sec-Fetch-Site");
  if (s != "cross-site" && s != "same-site") return false;   // same-origin, or none = typed address / bookmark
  return WS->method() != HTTP_GET || webChangingUri(uri);
}

static bool webForeign(const String &uri) {
  return webForeignOrigin() || webCrossSite(uri);
}

static bool webAuthOk(const String &uri) {
  if (webForeign(uri)) return false;
  if (!webAuthNeeded(uri)) return true;
  return WS->authenticate(settingStr(EE_SET_USER, EE_SET_USERLEN).c_str(), settingStr(EE_SET_PASS, EE_SET_PASSLEN).c_str());
}

class WebAuthHandler : public RequestHandler {
  using RequestHandler::canHandle;              // keep the other overloads of the core visible
  using RequestHandler::canUpload;
  RequestHandler *find(HTTPMethod m, const String &uri) {
    for (RequestHandler *h = next(); h; h = h->next()) {
      if (h->canHandle(m, uri)) return h;
    }
    return nullptr;
  }
  bool doHandle(WebServer &server, HTTPMethod m, const String &uri) {
    if (webForeign(uri)) {
      server.send(403, "text/plain", "Forbidden");
      return true;
    }
    if (!webAuthOk(uri)) {
      server.requestAuthentication(BASIC_AUTH, "SIGNAL-ESP");
      return true;
    }
    RequestHandler *h = find(m, uri);
    if (h) return h->handle(server, m, uri);
    return false;                                 // not found
  }
  void doUpload(WebServer &server, const String &uri, HTTPUpload &upload) {
    if (!webAuthOk(uri)) return;
    RequestHandler *h = find(HTTP_POST, uri);
    if (h) h->upload(server, uri, upload);
  }
  bool needed(const String &uri) {
    return webAuthNeeded(uri) || webForeign(uri);
  }
public:
  bool canHandle(HTTPMethod m, String uri) { (void)m; return needed(uri); }
  bool canHandle(HTTPMethod m, const String &uri) { (void)m; return needed(uri); }
  bool canUpload(String uri) { return needed(uri); }
  bool canUpload(const String &uri) { return needed(uri); }
  bool handle(WebServer &server, HTTPMethod m, String uri) { return doHandle(server, m, uri); }
  bool handle(WebServer &server, HTTPMethod m, const String &uri) { return doHandle(server, m, uri); }
  void upload(WebServer &server, String uri, HTTPUpload &upload) { doUpload(server, uri, upload); }
  void upload(WebServer &server, const String &uri, HTTPUpload &upload) { doUpload(server, uri, upload); }
};

void webOtaBind() {
  static const char *headerKeys[] = { "Origin", "Sec-Fetch-Site" };
  WS->collectHeaders(headerKeys, 2);            // for webForeign
  WS->addHandler(new WebAuthHandler());         // must be the first handler
  WS->on("/u", HTTP_POST, handleOtaDone, handleOtaUpload);
  WS->on("/update", HTTP_GET, handleUpdatePage);
#ifdef WEB_OTA_ONLINE
  WS->on("/ug", HTTP_POST, handleOnlineUpdate);
  WS->on("/ugs", HTTP_GET, handleOnlineStatus);
#endif
  WS->on("/bk", HTTP_GET, handleBackup);
  WS->on("/rs", HTTP_POST, handleRestoreDone, handleRestoreUpload);
}
#endif

// stop web server after the configured timeout (EE_SET_WEBTO minutes, 0 = never), if nobody opened the configuration page.
// With a password (ESP32) it stays on: it is protected, and a gateway that suddenly no longer answers looks broken.
inline void webConfigLoop() {
#ifdef WEB_OTA_ONLINE
  static bool dlDone = false;
  if (!dlDone && (dlState == DL_OK || dlState == DL_ERR)) {   // online update finished: restart (receiving was stopped)
    dlDone = true;
    webRestartAt = millis() + 4000;             // the page fetches the result first
  }
#endif
  if (webRestartAt && (int32_t)(millis() - webRestartAt) >= 0) {
    WS->stop();
    WiFi.disconnect(true);
    delay(100);
    ESP.restart();
  }
  if (webOffAtMin() && webPortalOn && !webKeepOpen && !wifiManager.getConfigPortalActive() && millis() > webOffAtMin() * 60000UL) {
    wifiManager.stopWebPortal();
    webPortalOn = false;
    DBG_PRINTLN(F("web server stopped"));
  }
}

#endif
