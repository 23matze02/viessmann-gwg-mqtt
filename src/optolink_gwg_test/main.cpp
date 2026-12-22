/*
  Optolink-Test für das GWG-Protokoll – ohne WLAN/MQTT, nur Serieller Monitor (115200 Baud)

  Zweck: prüfen, ob der Lesekopf funktioniert und die Anlage GWG spricht.
   - zeigt jedes empfangene Byte an; die Anlage sendet ca. alle 1-2 s ein 0x05
   - direkt nach einem 0x05 wird alle 5 s die Geräte-ID bzw. Außentemperatur abgefragt

  GWG: 4800 Baud 8E2, Anfrage  01 <Typ> <Adresse> <Anzahl> 04
       Typ 0xCB = Datenpunkt lesen, 0xC7 = Geräteidentifikation

  Flashen: pio run -e optolink_test -t upload && pio device monitor
*/

#include <Arduino.h>

#define OPTO_RX 26   // Fototransistor
#define OPTO_TX 27   // IR-LED

HardwareSerial Opto(2);

struct Req { uint8_t type, addr, len; const char* name; };
const Req REQS[] = {
  {0xC7, 0xF8, 4, "Geraete-ID (erwartet 20 53 ..)"},
  {0xCB, 0x6F, 1, "Aussentemperatur (signed /2)"},
  {0xCB, 0x70, 1, "Kesseltemperatur (/2)"},
};
const uint8_t NUM_REQS = sizeof(REQS) / sizeof(REQS[0]);

uint8_t idx = 0;
int8_t  waiting = -1;
uint8_t rx[8], rxCount = 0;
unsigned long lastRequest = 0;

void setup() {
  Serial.begin(115200);
  delay(500);
  Opto.begin(4800, SERIAL_8E2, OPTO_RX, OPTO_TX);
  Serial.println("\nGWG-Test gestartet, warte auf 0x05 ...");
}

void loop() {
  while (Opto.available()) {
    uint8_t b = Opto.read();
    unsigned long now = millis();

    if (waiting >= 0) {
      rx[rxCount++] = b;
      if (rxCount >= REQS[waiting].len) {
        Serial.printf("[%7lu] Antwort %s:", now, REQS[waiting].name);
        for (uint8_t i = 0; i < rxCount; i++) Serial.printf(" %02X", rx[i]);
        Serial.println();
        waiting = -1;
      }
      continue;
    }

    Serial.printf("[%7lu] empfangen: 0x%02X%s\n", now, b, b == 0x05 ? "  (Sync)" : "");

    if (b == 0x05 && now - lastRequest > 5000) {
      const Req& r = REQS[idx];
      const uint8_t req[] = {0x01, r.type, r.addr, r.len, 0x04};
      Opto.write(req, sizeof(req));
      waiting = idx;
      rxCount = 0;
      lastRequest = now;
      idx = (idx + 1) % NUM_REQS;
      Serial.printf("          -> Anfrage: %s\n", r.name);
    }
  }

  if (waiting >= 0 && millis() - lastRequest > 1500) {
    Serial.println("          !! keine (vollständige) Antwort");
    waiting = -1;
  }
}
