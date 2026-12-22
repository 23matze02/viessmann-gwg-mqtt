#!/usr/bin/env bash
# Update per WLAN (OTA) ohne Port-Auswahl in der Arduino IDE.
#
# Vorbereitung:
#   1. tools/ota_upload.conf.example nach tools/ota_upload.conf kopieren und ausfüllen
#   2. In der Arduino IDE "Sketch -> Kompilierte Binärdatei exportieren"
#      (die .bin landet dann unter viessmann_gwg_mqtt/build/...)
#   3. Firewall: eingehend TCP auf HOST_PORT aus dem Heimnetz erlauben, z. B.
#      sudo ufw allow from 192.168.178.0/24 to any port 50000 proto tcp
#
# Aufruf:  tools/ota_upload.sh  [pfad/zur/datei.bin]

set -euo pipefail
cd "$(dirname "$0")"

if [[ ! -f ota_upload.conf ]]; then
  echo "tools/ota_upload.conf fehlt (Vorlage: ota_upload.conf.example)" >&2
  exit 1
fi
# shellcheck source=/dev/null
source ota_upload.conf

BIN="${1:-}"
if [[ -z "$BIN" ]]; then
  BIN=$(find ../viessmann_gwg_mqtt/build -name "viessmann_gwg_mqtt.ino.bin" 2>/dev/null | head -n1 || true)
fi
if [[ -z "$BIN" || ! -f "$BIN" ]]; then
  echo "Keine .bin gefunden. In der Arduino IDE 'Kompilierte Binärdatei exportieren' ausführen" >&2
  echo "oder den Pfad als Parameter angeben." >&2
  exit 1
fi

ESPOTA=$(ls -d ~/.arduino15/packages/esp32/hardware/esp32/*/tools/espota.py 2>/dev/null | sort -V | tail -n1)
if [[ -z "$ESPOTA" ]]; then
  echo "espota.py nicht gefunden (ESP32-Boardpaket installiert?)" >&2
  exit 1
fi

echo "Lade $BIN auf $ESP_IP ..."
python3 "$ESPOTA" -r -i "$ESP_IP" -p 3232 -I "$HOST_IP" -P "$HOST_PORT" \
  --auth="$OTA_PASSWORD" -f "$BIN"
