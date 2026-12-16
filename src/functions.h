#pragma once


#ifndef _FUNCTIONS_h
  #define _FUNCTIONS_h

  #if defined(ARDUINO) && ARDUINO >= 100
    #include "Arduino.h"
  #else
  //  #include "WProgram.h"
  #endif

  #include "compile_config.h"
  #include <EEPROM.h>
  #include "output.h"
  #include "SimpleFIFO.h"
  #include "cc1101.h"

  extern void DBG_PRINTtoHEX(uint8_t b);
  #ifdef RADIO_CTX                  // per radio, see radio.h
  extern SimpleFIFO<int, FIFO_LENGTH> FiFos[NUM_RADIO];
  extern SignalDetectorClass musterDecs[NUM_RADIO];
  #else
  extern volatile unsigned long lastTime;
  extern SimpleFIFO<int, FIFO_LENGTH> FiFo; //store FIFO_LENGTH # ints
  extern SignalDetectorClass musterDec;
  extern bool AfcEnabled;
  extern bool hasCC1101;
  #ifdef CMP_CC1101
    extern int8_t cc1101::freqOffAcc;
    extern float cc1101::freqErrAvg;
    #if defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB)
      extern bool wmbus;
      extern bool wmbus_t;
    #endif 
  #endif 
  #endif // RADIO_CTX

  #define pulseMin  90

  #if !defined(ESP8266) && !defined(ESP32)
    #define IRAM_ATTR 
  #else
    #ifdef ESP8266
      extern os_timer_t cronTimer;
    #endif
    #ifdef ESP32
      extern esp_timer_handle_t cronTimer;
    #endif
  #endif



//========================= Pulseauswertung ================================================
#ifdef RADIO_CTX
// one interrupt routine per radio, curRadio is not valid inside an interrupt
// Glitch filter: a pulse is only passed on at the next valid edge. An edge less than pulseMin after the last one
// is a spike: both edges are removed and the interrupted pulse continues. An edge with the same pin level as the
// last one (an edge was missed, very short spike) is ignored. So the decoder always gets pulses with alternating polarity.
static void IRAM_ATTR radioPulse(const uint8_t r) {
  const bool level = RADIO_PIN_HIGH(radioPinReceive[r]);   // read the level first, as close to the edge as possible
  RADIO_LOCK_ISR();
  radioPulseCnt[r]++;
  const unsigned long Time = micros();
  if (level == radioLevel[r]) {             // edge missed, spike shorter than the interrupt latency
    radioLevelRep[r]++;
  } else {
    const unsigned long duration = Time - lastTimes[r];
    radioLevel[r] = level;
    if (duration < pulseMin) {              // spike: remove it, the pulse before continues
      radioTrashCnt[r]++;
      lastTimes[r] = radioPrevEdge[r];
      radioPend[r] = 0;
    } else {
      if (radioPend[r] != 0 && !FiFos[r].enqueue(radioPend[r])) radioOvfCnt[r]++;
      int sDuration = duration < maxPulse ? int(duration) : maxPulse;   // groesste zulaessige Pulslaenge, max = 32000
      if (level) sDuration = -sDuration;    // Wenn jetzt high ist, dann muss vorher low gewesen sein
      radioPend[r] = sDuration;
      radioPrevEdge[r] = lastTimes[r];
      lastTimes[r] = Time;
    }
  }
  RADIO_UNLOCK_ISR();
}

void IRAM_ATTR handleInterrupt0() { radioPulse(0); }
#if NUM_RADIO > 1
void IRAM_ATTR handleInterrupt1() { radioPulse(1); }
#endif
#if NUM_RADIO > 2
void IRAM_ATTR handleInterrupt2() { radioPulse(2); }
#endif
#if NUM_RADIO > 3
void IRAM_ATTR handleInterrupt3() { radioPulse(3); }
#endif

void (* const radioIsr[NUM_RADIO])() = {
  handleInterrupt0
#if NUM_RADIO > 1
  , handleInterrupt1
#endif
#if NUM_RADIO > 2
  , handleInterrupt2
#endif
#if NUM_RADIO > 3
  , handleInterrupt3
#endif
};
#define handleInterrupt radioIsr[curRadio]

#else
void IRAM_ATTR handleInterrupt() {
  #ifdef ARDUINO_MAPLEMINI_F103CB
    noInterrupts();
  #elif ESP32
    portMUX_TYPE mutex = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&mutex);
  #else
    cli();
  #endif
  const unsigned long Time = micros();
  const unsigned long  duration = Time - lastTime;
  lastTime = Time;
  if (duration >= pulseMin) {//kleinste zulaessige Pulslaenge
    int sDuration;
    if (duration < maxPulse) {//groesste zulaessige Pulslaenge, max = 32000
      sDuration = int(duration); //das wirft bereits hier unnoetige Nullen raus und vergroessert den Wertebereich
    }
    else {
      sDuration = maxPulse; // Maximalwert set to maxPulse defined in lib.
    }
    if (isHigh(PIN_RECEIVE)) { // Wenn jetzt high ist, dann muss vorher low gewesen sein, und dafuer gilt die gemessene Dauer.
      sDuration = -sDuration;
    }
    FiFo.enqueue(sDuration);
  } // else => trash
  #ifdef ARDUINO_MAPLEMINI_F103CB
    interrupts();
  #elif ESP32
    portEXIT_CRITICAL(&mutex);
  #else
    sei();
  #endif
}
#endif // RADIO_CTX


void enableReceive() {
  attachInterrupt(digitalPinToInterrupt(PIN_RECEIVE), handleInterrupt, CHANGE);
  #ifdef CMP_CC1101
    if (hasCC1101) cc1101::setReceiveMode();
  #endif
}


void disableReceive() {
  detachInterrupt(digitalPinToInterrupt(PIN_RECEIVE));

  #ifdef CMP_CC1101
    if (hasCC1101) cc1101::setIdleMode();
  #endif
}


//================================= EEProm commands ======================================
// apply the runtime side effects of the feature flags without storing them in EEPROM
#if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
  int8_t applyFunctions(const int8_t afc, int8_t wmb, const int8_t wmb_t) {   // returns wmb, 0 if WMBus is already active on another radio
#else
  void applyFunctions(const int8_t afc) {
#endif
  #ifdef CMP_CC1101
    if (afc == 0) { // reset AFC
      cc1101::freqOffAcc = CC_FOFF_BASE;   // 0, on ESP the frequency offset of the web configuration
      cc1101::freqErrAvg = 0;
      if (hasCC1101) cc1101::writeReg(static_cast<uint8_t>(0x0C), static_cast<uint8_t>(cc1101::freqOffAcc) ); // reset 0x0C: FSCTRL0 – Frequency Synthesizer Control
    }
    #if defined (ESP8266) || defined (ESP32)
      if (wmb == 1) { // WMBus
        if (!mbusStart(wmb_t + 1)) { // WMBus mode S or T, only one radio at a time
          wmb = 0;
          wmbus = false;
          MSG_PRINTLN(F("WMBus already active on another radio"));
        }
      } else if (mbusStop() && hasCC1101) { // WMBus switched off on this radio
        cc1101::setReceiveMode();
      }
    #endif
  #endif
  #if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
    return wmb;
  #endif
}

#if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
  void storeFunctions(const int8_t ms, int8_t mu, int8_t mc, int8_t red, int8_t afc, int8_t wmb, int8_t wmb_t) {
    wmb = applyFunctions(afc, wmb, wmb_t);
#else
  void storeFunctions(const int8_t ms, int8_t mu, int8_t mc, int8_t red, int8_t afc) {
    applyFunctions(afc);
#endif
  mu = mu << 1;
  mc = mc << 2;
  red = red << 3;
  afc = afc << 4;
  #if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
    wmb = wmb << 5;
    wmb_t = wmb_t << 6;
    int8_t dat = ms | mu | mc | red | afc | wmb | wmb_t;
  #else
    int8_t dat = ms | mu | mc | red | afc;
  #endif
  EEPROM.write(EEADR(addr_features), dat);
  #if defined(ESP8266) || defined(ESP32)
    EEPROM.commit();
  #endif
}

#if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
  void getFunctions(bool *ms, bool *mu, bool *mc, bool *red, bool *afc, bool *wmb, bool *wmb_t) {
#else
  void getFunctions(bool *ms, bool *mu, bool *mc, bool *red, bool *afc) {
#endif
  int8_t dat = EEPROM.read(EEADR(addr_features));

  *ms = bool(dat &(1 << 0));
  *mu = bool(dat &(1 << 1));
  *mc = bool(dat &(1 << 2));
  *red = bool(dat &(1 << 3));
  *afc = bool(dat &(1 << 4));
  #if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
    *wmb = bool(dat &(1 << 5));
    *wmb_t = bool(dat &(1 << 6));
  #endif
}

void dumpEEPROM() {
  #ifdef DEBUG
    DBG_PRINT(F("dump, ")); DBG_PRINT(FPSTR(TXT_EEPROM)); DBG_PRINTLN(F(":"));
    for (uint8_t i = EE_MAGIC_OFFSET; i < 56+ EE_MAGIC_OFFSET; i++) {
      DBG_PRINTtoHEX(EEPROM.read(i));
      DBG_PRINT(FPSTR(TXT_BLANK));
        if ((i & 0x0F) == 0x0F)
        DBG_PRINTLN("");
    }
    DBG_PRINTLN("");
  #endif
}

#if defined(ESP8266) || defined(ESP32)
void eeBegin() {                    // called once per radio and before the pins are loaded
  #ifndef EE_SIZE
    #define EE_SIZE 512
  #endif
  static bool begun = false;
  if (!begun) {
    EEPROM.begin(EE_SIZE); //Max bytes of eeprom to use
    begun = true;
  }
}
#endif

void initEEPROM(void) { 
  #if defined(ESP8266) || defined(ESP32)
  eeBegin();
  #endif
  if (EEPROM.read(EEADR(EE_MAGIC_OFFSET)) == VERSION_1 && EEPROM.read(EEADR(EE_MAGIC_OFFSET + 1)) == VERSION_2) {
    DBG_PRINT(F("Reading values from ")); DBG_PRINT(FPSTR(TXT_EEPROM)); DBG_PRINT(FPSTR(TXT_DOT)); DBG_PRINT(FPSTR(TXT_DOT));
  } else {
    #if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
      storeFunctions(1, 1, 1, 1, 0, 0, 0); // Init EEPROM with all flags enabled, AFC, WMBus and WMBus_T disabled
    #else
      storeFunctions(1, 1, 1, 1, 0); // Init EEPROM with all flags enabled, AFC disabled
    #endif
    MSG_PRINTLN(F("Init eeprom to defaults after clear eeprom"));
    EEPROM.write(EEADR(EE_MAGIC_OFFSET), VERSION_1);
    EEPROM.write(EEADR(EE_MAGIC_OFFSET + 1), VERSION_2);
    #ifdef CMP_CC1101
      cc1101::ccFactoryReset();
    #endif

    #if defined(ESP8266) || defined(ESP32)
      EEPROM.commit();
    #endif
  }
  #if defined (CMP_CC1101) && (defined (ESP8266) || defined (ESP32) || defined (ARDUINO_MAPLEMINI_F103CB))
    getFunctions(&musterDec.MSenabled, &musterDec.MUenabled, &musterDec.MCenabled, &musterDec.MredEnabled, &AfcEnabled, &wmbus, &wmbus_t);
  #else
    getFunctions(&musterDec.MSenabled, &musterDec.MUenabled, &musterDec.MCenabled, &musterDec.MredEnabled, &AfcEnabled);
  #endif
  DBG_PRINTLN(F("done"));
  dumpEEPROM();
}


//================================= getUptime command Receiver ======================================
inline unsigned long getUptime() {
  unsigned long now = millis();
  static uint16_t times_rolled = 0;
  static unsigned long last = 0;
  // If this run is less than the last the counter rolled
  //unsigned long seconds = now / 1000;
  if (now < last) {
    times_rolled++;
  }
  last = now;
  return (0xFFFFFFFF / 1000) * times_rolled + (now / 1000);
}

#if defined (ESP8266) || defined (ESP32)
// This function will read IPAddress (4 byte) from the eeprom at the specified address to address + 3.
IPAddress EEPROM_read_ipaddress(int address) {
  IPAddress ip;
  for (uint8_t x = 0; x < 4; x++) {
    ip[x] = EEPROM.read(address + x);
  }
  #ifdef DEBUG
    Serial.print(F("EEPROM read IPAddress at address: "));
    Serial.print(address);
    Serial.print(F(" - "));
    Serial.println(ip);
  #endif
  return ip;
}

// This function will write IPAddress (4 byte) to the eeprom at the specified address to address + 3.
void EEPROM_write_ipaddress(int address, IPAddress ip) {
  #ifdef DEBUG
    Serial.print(F("EEPROM write IPAddress at address: "));
    Serial.print(address);
    Serial.print(F(" - "));
    Serial.println(ip);
  #endif
  for (uint8_t x = 0; x < 4; x++) {
    EEPROM.write(address + x, ip[x]);
  }
  EEPROM.commit();
}
#endif
#endif // endif _FUNCTIONS_h
