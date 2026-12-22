CLAUDE.md – viessmann-gwg-mqtt
Ziel

Viessmann Vitodens 200 WB2 (ca. 1998, Standard-Bedienteil mit Drehknöpfen) über die Optolink-Schnittstelle mit einem ESP32 auslesen und per MQTT mit Home-Assistant-Discovery an Home Assistant schicken.

Nur lesend. Keine Schreibzugriffe auf die Heizung einbauen, ohne ausdrücklich nachzufragen – Schreiben per GWG ist ungetestet.

Projekt
PlatformIO, Framework Arduino, Board esp32doit-devkit-v1, Quellcode unter src/
Bibliothek: knolleary/PubSubClient
Zugangsdaten (WLAN, MQTT, OTA-Passwort) in secrets.h – darf nie ins Repo, muss in .gitignore stehen. Im Repo nur secrets.h.example.
Persönliche Projektnotizen in CLAUDE.local.md (nicht im Repo).
Hardware
ESP32: ESP-WROOM-32 DevKit V1 (kein WROVER)
IR-LED, ca. 875 nm (z. B. SIR204-A, TSHA4401, SFH 487): Anode über 100–220 Ω an 3V3, Kathode an GPIO27 (TX) – im Ruhezustand dunkel
Fototransistor SFH 309 FA: Kollektor an GPIO26 (RX) + 47 kΩ Pull-up nach 3V3, Emitter an GND (10 kΩ war zu schwach)
Lesekopf sitzt plan auf dem „V“ zwischen den Status-LEDs am Kessel
Protokoll: GWG
4800 Baud, 8E2. Die Regelung sendet ca. alle 1,2 s ein 0x05.
Genau eine Anfrage pro 0x05, direkt danach: 01 <Typ> <Adr> <Len> 04. Antwort: <Len> Bytes nach ca. 20 ms. So läuft es stabil.
Typen: CB = lesen, C7 = Geräteidentifikation (C7 F8 04), AE = EEPROM
KW (01 F7 …) und P300 getestet → keine Antwort
ESPHome (dannerph/esphome_vitoconnect, GWG) lief nicht – vermutlich nur wegen falscher Pins in der damaligen Konfiguration, nicht weiter untersucht. Daher eigener Sketch.
Abfragestufen (Vorrang von oben nach unten)
Stufe	Intervall	Inhalt
schnell	5 s	0x9E → Brenner an/aus, Brennerstarts + Laufzeit im ESP gezählt (alle 15 min in NVS)
Programm	30 s	0x51
mittel	30 s	Temperaturen, Status
langsam	15 min	Einstellungen, Geräte-ID, Firmware, Pumpengrenzen
Datenpunkte (Typ CB, 1 Byte, wenn nicht anders angegeben)
Adr	Wert	Umrechnung
6F	Außentemperatur	signed × 0,5 °C
70 / 71	Kesseltemperatur Ist / Soll	× 0,5 °C
42 / 5C	Warmwasser Ist / Soll	× 0,5 °C
69	Vorlauftemperatur Soll	× 0,5 °C
53 / 54	Raumtemperatur Tag / Nacht Soll	°C
64 / 65	Heizkennlinie Niveau (signed, K) / Neigung (× 0,1)	
9E	Brennermodulation	roh, 16 = aus, > 16 = Brenner an
22	Brennerstatus	Bitfeld, siehe unten
3D	Betriebsphase	siehe unten
51	Betriebsprogramm	siehe unten
3F	Fehlercode	roh
01	Umschaltventil	roh, ungeprüft
B0 / 37 / A2 / A1	Heizkreispumpe Drehzahl Soll / max / min / Absenkung	%
C7 F8 (4 Byte)	Geräte-ID	Hex, erwartet 20 53 …
C7 FB	Firmwareversion	
Selbst ermittelt
0x51 Betriebsprogramm: 0 Nur Warmwasser · 1 Dauernd reduziert · 2 Dauernd normal · 3 Heizen und Warmwasser · 5 Abschaltbetrieb (4 nie gesehen, Teststellung „T“ ohne eigenen Wert)
0x3D Betriebsphase: 1 Warmwasserbereitung · 2 Heizbetrieb (normal und reduziert gleich) · 4 Nachlauf (~4 min nach jeder Speicherladung) · 5 einmal gesehen, unklar
0x22 Brennerstatus: Bit 0 Warmwasserbereitung · Bit 1 Brenner an · Bit 4 Nachlauf · Bit 2 einmal gesehen, unklar. Beobachtete Werte: 0/2 Heizen, 1/3 Warmwasser, 17/19 Nachlauf, 5
Brennerlaufzeit: CB 0x17 (4 Byte) ist keine Laufzeit (xx 67 10 04, nur xx ändert sich), AE 0x17 (4 Byte) ohne Antwort. Das Standard-Bedienteil hat keinen Betriebsstundenzähler (nur Comfortrol, Codieradressen 049/050).
Offene Punkte
README von Arduino IDE auf PlatformIO umstellen, OTA-Environment (upload_protocol = espota, Passwort aus Umgebungsvariable) in platformio.ini
Bit 1 von 0x22 gegen „Brenner an“ aus 0x9E gegenprüfen
Bedeutung von 0x3F, 0x01 und Bit 2 von 0x22 klären
Erkenntnisse in openv Issues #724 (0x51, 0x3D) und #690 (0x22, 0x17) teilen

@CLAUDE.local.md