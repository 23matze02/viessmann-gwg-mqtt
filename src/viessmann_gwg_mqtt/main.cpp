/*
  viessmann-gwg-mqtt
  Viessmann Vitodens 200 WB2 (GWG-Protokoll) per Optolink -> MQTT mit Home-Assistant-Discovery

  Abfragestufen:
    schnell  alle  5 s : Brennerzustand (0x9E) -> Brenner an, Starts, Laufzeit
    Programm alle 30 s : Betriebsprogramm (0x51, Programmwahlschalter)
    mittel   alle 30 s : Temperaturen und Statuswerte
    langsam  alle 15 min: Einstellungen, Geräte-ID, Firmware, Pumpengrenzen

  Hardware: ESP32 (getestet: ESP-WROOM-32 DevKit V1)
            Fototransistor an GPIO26, IR-LED an GPIO27 (siehe README)
  Build:       PlatformIO (siehe platformio.ini), Board "esp32doit-devkit-v1"
  Bibliothek:  "PubSubClient" von Nick O'Leary (wird von PlatformIO geladen)

  Zugangsdaten: include/secrets.h.example nach include/secrets.h kopieren und ausfüllen.

  Nur lesend. Quellen der Adressen:
   - openv Issue #724 (Vitodens 300 WB3, GWG_VBEM 2053)
   - openv Issue #690 (Vitodens 200 WB2, GWG)
   - openv Issue #701 (Geräte-ID-Abfrage 01 C7 F8 04 04)
   - dannerph/esphome_vitoconnect example-gwg-protocol.yaml
   - eigene Beobachtungen (Betriebsprogramm, Betriebsphase)

  Lizenz: MIT (siehe LICENSE)
*/

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoOTA.h>
#include <Preferences.h>

#include "secrets.h"   // WIFI_SSID, WIFI_PASSWORD, MQTT_*, OTA_PASSWORD

// ================== EINSTELLUNGEN ==================
const unsigned long FAST_INTERVAL_MS = 5000;      // Brennerzustand
const unsigned long PROGRAM_INTERVAL_MS = 30000;  // Betriebsprogramm (Drehschalter)
const unsigned long MID_INTERVAL_MS  = 30000;     // Temperaturen / Status
const unsigned long SLOW_INTERVAL_MS = 900000;    // Einstellungen (15 min)
const unsigned long SAVE_INTERVAL_MS = 900000;    // Zähler im Flash sichern (15 min)
// ===================================================

#define OPTO_RX 26   // D26 - Fototransistor
#define OPTO_TX 27   // D27 - IR-LED

const char* DEVICE_ID   = "viessmann_gwg";
const char* BASE_TOPIC  = "viessmann";
const char* AVAIL_TOPIC = "viessmann/status";

// Anfragetypen GWG
#define T_READ   0xCB
#define T_ID     0xC7
#define T_EEPROM 0xAE

#define ADDR_MODULATION 0x9E
#define MODULATION_OFF  16
#define ADDR_PROGRAM    0x51

enum Kind : uint8_t { K_NUM, K_HEX, K_U32 };
enum Tier : uint8_t { MID, SLOW, PROG };   // PROG = eigene schnelle Abfrage

struct Datapoint {
  Tier        tier;
  uint8_t     type;
  uint8_t     addr;
  uint8_t     len;
  Kind        kind;
  const char* id;
  const char* name;
  const char* unit;
  const char* devClass;
  float       factor;
  bool        isSigned;
  uint8_t     decimals;
};

const Datapoint DPS[] = {
  // ===== MITTEL (30 s) =====
  // Temperaturen
  {MID,  T_READ, 0x6F, 1, K_NUM, "aussentemperatur",      "Außentemperatur",            "°C", "temperature", 0.5f, true,  1},
  {MID,  T_READ, 0x70, 1, K_NUM, "kesseltemperatur",      "Kesseltemperatur",           "°C", "temperature", 0.5f, false, 1},
  {MID,  T_READ, 0x71, 1, K_NUM, "kesseltemperatur_soll", "Kesseltemperatur Soll",      "°C", "temperature", 0.5f, false, 1},
  {MID,  T_READ, 0x42, 1, K_NUM, "warmwasser",            "Warmwassertemperatur",       "°C", "temperature", 0.5f, false, 1},
  {MID,  T_READ, 0x5C, 1, K_NUM, "warmwasser_soll",       "Warmwassertemperatur Soll",  "°C", "temperature", 0.5f, false, 1},
  {MID,  T_READ, 0x69, 1, K_NUM, "vorlauf_soll",          "Vorlauftemperatur Soll",     "°C", "temperature", 0.5f, false, 1},
  // Status
  {MID,  T_READ, 0x9E, 1, K_NUM, "brennermodulation_roh", "Brennermodulation (roh, 16=aus)", "", "",          1.0f, false, 0},
  {MID,  T_READ, 0x22, 1, K_NUM, "brennerstatus_roh",     "Brennerstatus (roh)",        "",   "",            1.0f, false, 0},
  {MID,  T_READ, 0x3D, 1, K_NUM, "betriebsphase_roh",     "Betriebsphase (roh)",        "",   "",            1.0f, false, 0},
  {PROG, T_READ, 0x51, 1, K_NUM, "betriebsprogramm_roh",  "Betriebsprogramm (roh)",     "",   "",            1.0f, false, 0},
  {MID,  T_READ, 0x3F, 1, K_NUM, "fehlercode",            "Fehlercode",                 "",   "",            1.0f, false, 0},
  {MID,  T_READ, 0x01, 1, K_NUM, "umschaltventil_roh",    "Umschaltventil (roh)",       "",   "",            1.0f, false, 0},
  {MID,  T_READ, 0xB0, 1, K_NUM, "pumpe_drehzahl_soll",   "Heizkreispumpe Drehzahl Soll (?)", "%", "",       1.0f, false, 0},

  // ===== LANGSAM (15 min) =====
  {SLOW, T_ID,   0xF8, 4, K_HEX, "geraete_id",            "Geräte-ID",                  "",   "",            1.0f, false, 0},
  {SLOW, T_ID,   0xFB, 1, K_NUM, "firmware",              "Firmwareversion",            "",   "",            1.0f, false, 0},
  {SLOW, T_READ, 0x53, 1, K_NUM, "raum_tag_soll",         "Raumtemperatur Tag Soll",    "°C", "temperature", 1.0f, false, 0},
  {SLOW, T_READ, 0x54, 1, K_NUM, "raum_nacht_soll",       "Raumtemperatur Nacht Soll",  "°C", "temperature", 1.0f, false, 0},
  {SLOW, T_READ, 0x64, 1, K_NUM, "kennlinie_niveau",      "Heizkennlinie Niveau",       "K",  "",            1.0f, true,  0},
  {SLOW, T_READ, 0x65, 1, K_NUM, "kennlinie_neigung",     "Heizkennlinie Neigung",      "",   "",            0.1f, false, 1},
  {SLOW, T_READ, 0x37, 1, K_NUM, "pumpe_drehzahl_max",    "Heizkreispumpe Drehzahl max",  "%", "",           1.0f, false, 0},
  {SLOW, T_READ, 0xA2, 1, K_NUM, "pumpe_drehzahl_min",    "Heizkreispumpe Drehzahl min",  "%", "",           1.0f, false, 0},
  {SLOW, T_READ, 0xA1, 1, K_NUM, "pumpe_drehzahl_absenk", "Heizkreispumpe Drehzahl Absenkung", "%", "",      1.0f, false, 0},
  // Adresse 0x17 bewusst nicht abgefragt:
  //  - CB 0x17 (4 Byte) ist keine Brennerlaufzeit (Antwort immer xx 67 10 04, nur xx ändert sich)
  //  - AE 0x17 (4 Byte) liefert keine Antwort
  // Die Brennerlaufzeit wird stattdessen im ESP gezählt (siehe handleFastSample).
};
const uint8_t NUM_DPS = sizeof(DPS) / sizeof(DPS[0]);

// ---------- Klartext für Rohwerte ----------
// Betriebsphase (0x3D): aus eigener Beobachtung (Dez. 2026)
const char* phaseName(uint8_t v) {
  switch (v) {
    case 1: return "Warmwasserbereitung";
    case 2: return "Heizbetrieb";
    case 4: return "Nachlauf / Pause";
    default: return nullptr;
  }
}

// Betriebsprogramm (0x51): per Test am Programmwahlschalter ermittelt (Dez. 2026)
// Teststellung "T" liefert keinen eigenen Wert.
const char* programName(uint8_t v) {
  switch (v) {
    case 0: return "Nur Warmwasser";
    case 1: return "Dauernd reduzierte Raumtemperatur";
    case 2: return "Dauernd normale Raumtemperatur";
    case 3: return "Heizen und Warmwasser";
    case 5: return "Abschaltbetrieb";
    default: return nullptr;
  }
}

void nameOrUnknown(char* out, size_t n, const char* name, uint8_t v) {
  if (name) snprintf(out, n, "%s", name);
  else      snprintf(out, n, "Unbekannt (%u)", v);
}

HardwareSerial Opto(2);
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
Preferences prefs;

// Abfrage-Zustand
int8_t   nextMid  = -1;          // Index in DPS oder -1 (Runde fertig)
int8_t   nextSlow = -1;
int8_t   waitingDp = -1;
uint8_t  waitingFastAddr = 0;    // 0 = keine schnelle Abfrage offen
uint8_t  rxBuf[8];
unsigned long lastProgram = 0;
int16_t  lastProgramVal = -1;
unsigned long lastProgramPublish = 0;
uint8_t  rxCount = 0;
unsigned long requestTime = 0;
unsigned long lastFast = 0;
unsigned long lastMidStart = 0;
unsigned long lastSlowStart = 0;
bool     firstSlowDone = false;

// Brennerzähler
int8_t   burnerState = -1;        // -1 unbekannt, 0 aus, 1 an
uint32_t burnerStarts = 0;
uint64_t burnerOnMs = 0;
unsigned long lastFastSample = 0;
unsigned long lastCounterPublish = 0;
unsigned long lastSave = 0;
bool     countersDirty = false;

// ---------------------------------------------------
void connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("WLAN verbinden");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? " ok, IP: " + WiFi.localIP().toString() : " fehlgeschlagen");
}

String deviceJson() {
  return String("\"device\":{\"identifiers\":[\"") + DEVICE_ID + "\"],"
         "\"name\":\"Viessmann\",\"manufacturer\":\"Viessmann\","
         "\"model\":\"Vitodens 200 WB2 (GWG)\"}";
}

String baseJson(const char* id, const char* name) {
  String p = "{";
  p += "\"name\":\"" + String(name) + "\",";
  p += "\"unique_id\":\"" + String(DEVICE_ID) + "_" + id + "\",";
  p += "\"state_topic\":\"" + String(BASE_TOPIC) + "/" + id + "\",";
  p += "\"availability_topic\":\"" + String(AVAIL_TOPIC) + "\",";
  return p;
}

void publishConfig(const char* component, const char* id, const String& body) {
  char topic[128];
  snprintf(topic, sizeof(topic), "homeassistant/%s/%s/%s/config", component, DEVICE_ID, id);
  mqtt.publish(topic, body.c_str(), true);
  delay(20);
}

void sendDiscovery() {
  for (uint8_t i = 0; i < NUM_DPS; i++) {
    const Datapoint& d = DPS[i];
    String p = baseJson(d.id, d.name);
    if (strlen(d.unit))     p += "\"unit_of_measurement\":\"" + String(d.unit) + "\",";
    if (strlen(d.devClass)) p += "\"device_class\":\"" + String(d.devClass) + "\",\"state_class\":\"measurement\",";
    if (d.kind == K_HEX || d.type == T_ID) p += "\"entity_category\":\"diagnostic\",";
    p += deviceJson() + "}";
    publishConfig("sensor", d.id, p);
  }
  {
    String p = baseJson("betriebsphase", "Betriebsphase");
    p += "\"icon\":\"mdi:state-machine\",";
    p += deviceJson() + "}";
    publishConfig("sensor", "betriebsphase", p);
  }
  {
    String p = baseJson("betriebsprogramm", "Betriebsprogramm");
    p += "\"icon\":\"mdi:knob\",";
    p += deviceJson() + "}";
    publishConfig("sensor", "betriebsprogramm", p);
  }
  {
    String p = baseJson("brennerstarts", "Brennerstarts");
    p += "\"state_class\":\"total_increasing\",\"icon\":\"mdi:counter\",";
    p += deviceJson() + "}";
    publishConfig("sensor", "brennerstarts", p);
  }
  {
    String p = baseJson("brennerlaufzeit", "Brennerlaufzeit");
    p += "\"unit_of_measurement\":\"h\",\"device_class\":\"duration\",\"state_class\":\"total_increasing\",";
    p += "\"suggested_display_precision\":2,";
    p += deviceJson() + "}";
    publishConfig("sensor", "brennerlaufzeit", p);
  }
  {
    String p = baseJson("brenner_an", "Brenner an");
    p += "\"device_class\":\"heat\",";
    p += deviceJson() + "}";
    publishConfig("binary_sensor", "brenner_an", p);
  }
  {
    String p = baseJson("brenner_status", "Brenner an (Status-Bit)");
    p += "\"device_class\":\"heat\",";
    p += deviceJson() + "}";
    publishConfig("binary_sensor", "brenner_status", p);
  }
  {
    String p = baseJson("nachlauf", "Nachlauf");
    p += "\"device_class\":\"running\",";
    p += deviceJson() + "}";
    publishConfig("binary_sensor", "nachlauf", p);
  }
  {
    String p = baseJson("warmwasserbereitung", "Warmwasserbereitung aktiv");
    p += "\"device_class\":\"heat\",";
    p += deviceJson() + "}";
    publishConfig("binary_sensor", "warmwasserbereitung", p);
  }
  // entfernte Sensoren: leere retained Config -> Home Assistant löscht die Entität
  publishConfig("sensor", "brennerlaufzeit_roh_cb", "");
  publishConfig("sensor", "brennerlaufzeit_roh_ae", "");
  Serial.println("Home-Assistant-Discovery gesendet");
}

void publishRaw(const char* id, const char* val) {
  char topic[64];
  snprintf(topic, sizeof(topic), "%s/%s", BASE_TOPIC, id);
  mqtt.publish(topic, val, true);
}

void publishCounters() {
  char val[24];
  snprintf(val, sizeof(val), "%lu", (unsigned long)burnerStarts);
  publishRaw("brennerstarts", val);
  dtostrf(burnerOnMs / 3600000.0, 1, 3, val);
  publishRaw("brennerlaufzeit", val);
  lastCounterPublish = millis();
}

void saveCounters() {
  prefs.putUInt("starts", burnerStarts);
  prefs.putULong64("onms", burnerOnMs);
  countersDirty = false;
  lastSave = millis();
  Serial.println("Zähler gesichert");
}

void connectMqtt() {
  if (mqtt.connected()) return;
  Serial.print("MQTT verbinden ... ");
  if (mqtt.connect(DEVICE_ID, MQTT_USER, MQTT_PASSWORD, AVAIL_TOPIC, 0, true, "offline")) {
    Serial.println("ok");
    mqtt.publish(AVAIL_TOPIC, "online", true);
    sendDiscovery();
    publishCounters();
  } else {
    Serial.printf("Fehler %d\n", mqtt.state());
  }
}

// ---------------------------------------------------
void publishValue(const Datapoint& d, const uint8_t* buf) {
  char val[24];

  if (d.kind == K_HEX) {
    char* p = val;
    for (uint8_t i = 0; i < d.len; i++) p += sprintf(p, "%02X", buf[i]);
  } else if (d.kind == K_U32) {
    uint32_t v = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
    snprintf(val, sizeof(val), "%lu", (unsigned long)v);
  } else {
    float v = d.isSigned ? (float)(int8_t)buf[0] : (float)buf[0];
    v *= d.factor;
    dtostrf(v, 1, d.decimals, val);
  }
  publishRaw(d.id, val);

  Serial.printf("%-36s [%02X %02X] = %s %s  (", d.name, d.type, d.addr, val, d.unit);
  for (uint8_t i = 0; i < d.len; i++) Serial.printf("%02X ", buf[i]);
  Serial.println(")");

  // Brennerstatus (0x22), Bitfeld (eigene Beobachtung, Dez. 2026):
  //   Bit 0 = Warmwasserbereitung
  //   Bit 1 = Brenner an
  //   Bit 4 = Nachlauf nach Speicherladung
  //   Bit 2 = einmal gesehen, unklar
  if (d.type == T_READ && d.addr == 0x22) {
    publishRaw("warmwasserbereitung", (buf[0] & 0x01) ? "ON" : "OFF");
    publishRaw("brenner_status",      (buf[0] & 0x02) ? "ON" : "OFF");
    publishRaw("nachlauf",            (buf[0] & 0x10) ? "ON" : "OFF");
  }
  if (d.type == T_READ && d.addr == 0x3D) {
    char txt[40];
    nameOrUnknown(txt, sizeof(txt), phaseName(buf[0]), buf[0]);
    publishRaw("betriebsphase", txt);
  }
}

// schnelle Abfrage Betriebsprogramm: Änderungen sofort melden und loggen
void handleProgramSample(uint8_t raw) {
  unsigned long now = millis();
  bool changed = (lastProgramVal != raw);
  if (changed || now - lastProgramPublish > 60000) {
    char val[8], txt[40];
    snprintf(val, sizeof(val), "%u", raw);
    publishRaw("betriebsprogramm_roh", val);
    nameOrUnknown(txt, sizeof(txt), programName(raw), raw);
    publishRaw("betriebsprogramm", txt);
    lastProgramPublish = now;
    if (changed) {
      Serial.printf("[%lu] Betriebsprogramm: %u (%s)\n", now / 1000, raw, txt);
    }
  }
  lastProgramVal = raw;
}

void handleFastSample(uint8_t raw) {
  unsigned long now = millis();
  bool on = raw > MODULATION_OFF;

  if (burnerState == 1 && lastFastSample != 0) {
    unsigned long dt = now - lastFastSample;
    if (dt < 60000) {
      burnerOnMs += dt;
      countersDirty = true;
    }
  }

  if (burnerState == 0 && on) {
    burnerStarts++;
    countersDirty = true;
    publishCounters();
  }

  if (burnerState != (on ? 1 : 0)) {
    publishRaw("brenner_an", on ? "ON" : "OFF");
    char val[8];
    snprintf(val, sizeof(val), "%u", raw);
    publishRaw("brennermodulation_roh", val);
    Serial.printf("[%lu] Brenner %s (Modulation %u), Starts gesamt: %lu\n",
                  now / 1000, on ? "AN" : "AUS", raw, (unsigned long)burnerStarts);
  }

  burnerState = on ? 1 : 0;
  lastFastSample = now;
}

void sendRequest(uint8_t type, uint8_t addr, uint8_t len) {
  const uint8_t req[] = {0x01, type, addr, len, 0x04};
  Opto.write(req, sizeof(req));
  rxCount = 0;
  requestTime = millis();
}

// nächsten Datenpunkt einer Stufe ab Index 'from' suchen, -1 wenn keiner mehr
int8_t findNext(Tier tier, int8_t from) {
  for (int8_t i = from; i < NUM_DPS; i++) {
    if (DPS[i].tier == tier) return i;
  }
  return -1;
}

// eine Anfrage aus der angegebenen Runde senden und Index weiterschalten
void sendFromRound(int8_t& idx, Tier tier) {
  const Datapoint& d = DPS[idx];
  sendRequest(d.type, d.addr, d.len);
  waitingDp = idx;
  idx = findNext(tier, idx + 1);
}

void handleOptolink() {
  while (Opto.available()) {
    uint8_t b = Opto.read();

    if (waitingFastAddr) {
      if (waitingFastAddr == ADDR_MODULATION) handleFastSample(b);
      else if (waitingFastAddr == ADDR_PROGRAM) handleProgramSample(b);
      waitingFastAddr = 0;
      continue;
    }

    if (waitingDp >= 0) {
      rxBuf[rxCount++] = b;
      if (rxCount >= DPS[waitingDp].len) {
        publishValue(DPS[waitingDp], rxBuf);
        waitingDp = -1;
      }
      continue;
    }

    // Sync-Byte: Priorität schnell > mittel > langsam
    if (b == 0x05) {
      if (millis() - lastFast >= FAST_INTERVAL_MS) {
        sendRequest(T_READ, ADDR_MODULATION, 1);
        waitingFastAddr = ADDR_MODULATION;
        lastFast = millis();
      } else if (millis() - lastProgram >= PROGRAM_INTERVAL_MS) {
        sendRequest(T_READ, ADDR_PROGRAM, 1);
        waitingFastAddr = ADDR_PROGRAM;
        lastProgram = millis();
      } else if (nextMid >= 0) {
        sendFromRound(nextMid, MID);
      } else if (nextSlow >= 0) {
        sendFromRound(nextSlow, SLOW);
      }
    }
  }

  // Timeouts
  if ((waitingFastAddr || waitingDp >= 0) && millis() - requestTime > 1000) {
    if (waitingDp >= 0) {
      Serial.printf("keine/unvollständige Antwort: %s [%02X %02X] (%u von %u Bytes)\n",
                    DPS[waitingDp].name, DPS[waitingDp].type, DPS[waitingDp].addr,
                    rxCount, DPS[waitingDp].len);
    }
    waitingFastAddr = 0;
    waitingDp = -1;
  }

  // Runden starten
  unsigned long now = millis();
  if (nextMid < 0 && now - lastMidStart >= MID_INTERVAL_MS) {
    lastMidStart = now;
    nextMid = findNext(MID, 0);
  }
  if (nextSlow < 0 && (!firstSlowDone || now - lastSlowStart >= SLOW_INTERVAL_MS)) {
    firstSlowDone = true;
    lastSlowStart = now;
    nextSlow = findNext(SLOW, 0);
    Serial.println("--- Einstellungen werden abgefragt ---");
  }
}

// ---------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\nViessmann GWG -> MQTT (v7)");

  prefs.begin("viessmann", false);
  burnerStarts = prefs.getUInt("starts", 0);
  burnerOnMs   = prefs.getULong64("onms", 0);
  Serial.printf("Gespeicherte Zähler: %lu Starts, %.2f h\n",
                (unsigned long)burnerStarts, burnerOnMs / 3600000.0);

  Opto.begin(4800, SERIAL_8E2, OPTO_RX, OPTO_TX);

  connectWifi();

  ArduinoOTA.setHostname("viessmann-gwg");
  ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() { if (countersDirty) saveCounters(); });
  ArduinoOTA.begin();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(1024);
  connectMqtt();

  lastMidStart = millis() - MID_INTERVAL_MS;   // sofort erste Runde
  lastSave = millis();
}

void loop() {
  handleOptolink();

  static unsigned long lastNetCheck = 0;
  if (millis() - lastNetCheck > 10000) {
    lastNetCheck = millis();
    if (WiFi.status() != WL_CONNECTED) connectWifi();
    if (!mqtt.connected()) connectMqtt();
  }

  if (millis() - lastCounterPublish > 60000) publishCounters();
  if (countersDirty && millis() - lastSave > SAVE_INTERVAL_MS) saveCounters();

  mqtt.loop();
  ArduinoOTA.handle();
}
