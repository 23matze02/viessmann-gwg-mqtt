# viessmann-gwg-mqtt

Alte Viessmann-Gaswandgeräte mit **GWG-Protokoll** (z. B. **Vitodens 200 WB2**) über die
**Optolink**-Schnittstelle mit einem **ESP32** auslesen und per **MQTT** an **Home Assistant**
übergeben – inklusive Auto-Discovery, Brennerstart-Zähler und Klartext für Betriebsprogramm
und Betriebsphase.

> **Nur lesend.** Der Sketch schreibt keine Werte in die Heizung.
> Nutzung auf eigene Gefahr. Dieses Projekt steht in keiner Verbindung zu Viessmann.

---

## Getestete Anlage

| | |
|---|---|
| Kessel | Viessmann Vitodens 200, Typ WB2 (ca. 1998) |
| Regelung | Bedienteil abgesetzt an der Wand, Optolink am Kessel („V“ zwischen den Status-LEDs) |
| Protokoll | **GWG** (KW und P300 liefern keine Antwort) |
| ESP | ESP-WROOM-32 DevKit V1 |

Andere Geräte mit GWG-Regelung (Geräte-ID `2053…`, „GWG_VBEM“) sollten ähnlich funktionieren,
die Adressen können aber abweichen.

**Woran erkennt man GWG?** Die Regelung sendet ca. alle 1–2 s ein `0x05`. KW-Anfragen
(`01 F7 …`) werden ignoriert, GWG-Anfragen (`01 CB <adr> <len> 04`) direkt beantwortet.
Zum Prüfen gibt es den Test-Sketch unter `src/optolink_gwg_test/`
(`pio run -e optolink_test -t upload`).

---

## Hardware

| Bauteil | Beispiel |
|---|---|
| ESP32 | ESP-WROOM-32 DevKit V1 (kein WROVER – dort sind GPIO16/17 belegt) |
| IR-LED, ca. 875 nm | Everlight SIR204-A, Vishay TSHA4401, Osram SFH 487 |
| Fototransistor | Osram SFH 309 FA |
| Vorwiderstand LED | 100–220 Ω |
| Pull-up Fototransistor | 47 kΩ (10 kΩ war bei mir zu schwach) |

### Schaltung

```
3V3 ──[100–220 Ω]──►|── GPIO27 (TX)        IR-LED: Anode an Widerstand/3V3, Kathode an GPIO27
                 Anode  Kathode

3V3 ──[47 kΩ]──┬── GPIO26 (RX)
               │
          Kollektor
         SFH 309 FA
           Emitter
               │
              GND
```

Hinweise:

- Die LED liegt **zwischen 3,3 V und TX**. Im Ruhezustand ist sie dunkel und leuchtet nur bei
  den 0-Bits – so erwartet es die Optolink-Schnittstelle.
- Die Beine des Fototransistors am besten mit dem Multimeter bestimmen: im Widerstandsbereich
  mit Licht (z. B. Feuerzeugflamme) davor – in der Richtung, in der der Widerstand auf kΩ fällt,
  ist das Bein an der **roten** Messspitze der **Kollektor**.
- LED und Fototransistor direkt nebeneinander, gerade nach vorne, plan auf das „V“ der
  Optolink-Schnittstelle. Fremdlicht abschirmen.
- Wer einen 3D-Drucker hat: Halter siehe openv-Wiki
  (*Bauanleitung ESP32 Adafruit Feather Huzzah32 and Proto Wing*).

---

## Installation

### 1. Home Assistant vorbereiten

1. Add-on **Mosquitto broker** installieren und starten.
2. Einen eigenen Benutzer für MQTT anlegen (Einstellungen → Personen → Benutzer).
3. Integration **MQTT** hinzufügen bzw. bestätigen.

### 2. Firmware flashen (PlatformIO)

Das Projekt wird mit [PlatformIO](https://platformio.org/) gebaut – entweder in VS Code mit der
PlatformIO-Erweiterung oder auf der Kommandozeile (`pio`). Boardpaket und die Bibliothek
**PubSubClient** werden automatisch geladen.

1. `include/secrets.h.example` nach **`include/secrets.h`** kopieren und WLAN-, MQTT- und
   OTA-Zugangsdaten eintragen.
2. ESP32 per USB anschließen und flashen:

   ```bash
   pio run -t upload
   pio device monitor        # 115200 Baud
   ```

3. Im Seriellen Monitor erscheinen WLAN/MQTT-Status und die gelesenen Werte.

In Home Assistant taucht danach automatisch ein Gerät **„Viessmann“** mit allen Sensoren auf.

| Umgebung | Inhalt |
|---|---|
| `viessmann` (Standard) | Hauptfirmware, Upload per USB |
| `ota` | Hauptfirmware, Upload per WLAN |
| `optolink_test` | Test-Sketch ohne WLAN/MQTT, nur Serieller Monitor |

### 3. Dashboard (optional)

`homeassistant/dashboard.yaml` über *Dashboard → Bearbeiten → ⋮ → Raw-Konfigurationseditor*
einfügen. Es nutzt nur Standard-Karten. Entity-IDs ggf. anpassen.

### 4. Updates per WLAN (OTA)

```bash
cp platformio_local.ini.example platformio_local.ini   # einmalig: IP und OTA-Passwort eintragen
pio run -e ota -t upload
```

Ohne `platformio_local.ini` wird `viessmann-gwg.local` (mDNS) ohne Passwort verwendet.

Unter Linux mit aktiver Firewall müssen mDNS (UDP 5353) und der Rückkanal (TCP, `--host_port`,
z. B. 50000) aus dem Heimnetz erlaubt sein, z. B. mit ufw:

```bash
sudo ufw allow from 192.168.178.0/24 to any port 5353 proto udp
sudo ufw allow from 192.168.178.0/24 to any port 50000 proto tcp
```

## Projektstruktur

```
platformio.ini                 Build-Konfiguration (Umgebungen siehe oben)
platformio_local.ini.example   Vorlage für lokale OTA-Einstellungen
include/secrets.h.example      Vorlage für Zugangsdaten
src/viessmann_gwg_mqtt/        Hauptfirmware
src/optolink_gwg_test/         Test-Sketch für Lesekopf und Protokoll
homeassistant/dashboard.yaml   Beispiel-Dashboard
```

---

## Abfrage

GWG erlaubt genau **eine Anfrage pro `0x05`** (ca. alle 1,2 s). Der Sketch verteilt die
Anfragen auf Stufen, mit Vorrang von oben nach unten:

| Stufe | Intervall | Inhalt |
|---|---|---|
| schnell | 5 s | Brennerzustand (0x9E) → *Brenner an*, *Brennerstarts*, *Brennerlaufzeit* |
| Programm | 30 s | Betriebsprogramm (0x51) |
| mittel | 30 s | Temperaturen, Status |
| langsam | 15 min | Einstellungen, Geräte-ID, Pumpengrenzen |

Brennerstarts und -laufzeit werden im ESP gezählt und alle 15 min im Flash gesichert.

---

## Datenpunkte

Anfrage: `01 <Typ> <Adresse> <Länge> 04`, Antwort: `<Länge>` Bytes.
Typ `CB` = lesen, `C7` = Geräteidentifikation, `AE` = EEPROM lesen.

| Typ | Adr. | Länge | Wert | Umrechnung | Status |
|---|---|---|---|---|---|
| C7 | F8 | 4 | Geräte-ID | Hex | Quelle: openv #701/#724 (`20 53 …`) |
| C7 | FB | 1 | Firmwareversion | – | Quelle: ESPHome-Beispiel |
| CB | 6F | 1 | Außentemperatur | signed, × 0,5 °C | bestätigt |
| CB | 70 | 1 | Kesseltemperatur | × 0,5 °C | bestätigt |
| CB | 71 | 1 | Kesseltemperatur Soll | × 0,5 °C | bestätigt |
| CB | 42 | 1 | Warmwassertemperatur | × 0,5 °C | bestätigt |
| CB | 5C | 1 | Warmwassertemperatur Soll | × 0,5 °C | bestätigt |
| CB | 69 | 1 | Vorlauftemperatur Soll | × 0,5 °C | bestätigt |
| CB | 53 | 1 | Raumtemperatur Tag Soll | °C | bestätigt |
| CB | 54 | 1 | Raumtemperatur Nacht Soll | °C | bestätigt |
| CB | 64 | 1 | Heizkennlinie Niveau | signed, K | bestätigt |
| CB | 65 | 1 | Heizkennlinie Neigung | × 0,1 | bestätigt |
| CB | 9E | 1 | Brennermodulation | roh, 16 = aus | „> 16 = Brenner an“ passt zum Verlauf |
| CB | 22 | 1 | **Brennerstatus** | Bitfeld, siehe unten | eigene Beobachtung |
| CB | 3D | 1 | **Betriebsphase** | siehe unten | eigene Beobachtung |
| CB | 51 | 1 | **Betriebsprogramm** | siehe unten | eigener Test |
| CB | 3F | 1 | Fehlercode | roh | ungeprüft |
| CB | 01 | 1 | Umschaltventil | roh | ungeprüft |
| CB | B0 | 1 | Heizkreispumpe Drehzahl Soll | % | unbestätigt |
| CB | 37 / A2 / A1 | 1 | Pumpe max / min / Absenkung | % | Quelle: ESPHome-Beispiel |

### Betriebsprogramm (0x51)

Ermittelt durch Drehen des Programmwahlschalters:

| Wert | Bedeutung |
|---|---|
| 0 | Nur Warmwasser |
| 1 | Dauernd reduzierte Raumtemperatur |
| 2 | Dauernd normale Raumtemperatur |
| 3 | Heizen und Warmwasser |
| 5 | Abschaltbetrieb |

4 tritt nicht auf, die Teststellung „T“ liefert keinen eigenen Wert.

### Betriebsphase (0x3D)

Aus dem Verlauf über mehrere Tage, abgeglichen mit Kessel-Soll und Warmwasser:

| Wert | Bedeutung |
|---|---|
| 1 | Warmwasserbereitung (Kessel-Soll springt auf ~74 °C) |
| 2 | Heizbetrieb – normal und reduziert werden nicht unterschieden |
| 4 | ca. 4 min nach jeder Speicherladung – vermutlich Nachlauf / kein Bedarf |
| 5 | einmalig gesehen, unklar |

### Brennerstatus (0x22)

Bitfeld, aus dem Verlauf abgeglichen mit Brennermodulation (0x9E) und Betriebsphase (0x3D):

| Bit | Wert | Bedeutung | Home Assistant |
|---|---|---|---|
| 0 | 1 | Warmwasserbereitung | `binary_sensor.viessmann_warmwasserbereitung_aktiv` |
| 1 | 2 | Brenner an | `binary_sensor.viessmann_brenner_an_status_bit` |
| 2 | 4 | einmal gesehen, unklar | – |
| 4 | 16 | Nachlauf nach Speicherladung | `binary_sensor.viessmann_nachlauf` |

Beobachtete Werte: 0 / 2 Heizen (Brenner aus / an), 1 / 3 Warmwasser (Brenner aus / an),
17 / 19 Nachlauf (Brenner aus / an), einmal 5.

### Brennerlaufzeit

- `CB 0x17` (4 Byte) ist **keine** Brennerlaufzeit: Die Antwort ist immer `xx 67 10 04`,
  nur das erste Byte ändert sich.
- `AE 0x17` (EEPROM, 4 Byte) liefert keine Antwort.
- Das Standard-Bedienteil hat keinen Betriebsstundenzähler; den gibt es nur mit Comfortrol
  (Codieradressen 049/050).

Brennerstarts und -laufzeit werden deshalb im ESP aus 0x9E gezählt (siehe *Abfrage*).

---

## Fehlersuche

| Symptom | Ursache / Lösung |
|---|---|
| Kein `0x05` im Test-Sketch | Fototransistor verpolt, falscher Pin, Kopf sitzt nicht am „V“, Pull-up zu klein |
| `0x05` kommt, aber keine Antwort | falsches Protokoll (KW/P300 statt GWG), LED zu schwach/falsch ausgerichtet oder verpolt |
| Lauter `0x00` | Fototransistor sieht die eigene LED → abschirmen |
| Spannung an RX fällt bei Licht nicht unter ~0,8 V | Pull-up vergrößern (47 kΩ) oder Fototransistor defekt |

---

## Quellen & Dank

- [openv/openv](https://github.com/openv/openv) – Wiki *Protokoll GWG*, Issues
  [#690](https://github.com/openv/openv/issues/690),
  [#701](https://github.com/openv/openv/issues/701),
  [#724](https://github.com/openv/openv/issues/724)
- [dannerph/esphome_vitoconnect](https://github.com/dannerph/esphome_vitoconnect) –
  `example-gwg-protocol.yaml`

## Lizenz

[MIT](LICENSE)
