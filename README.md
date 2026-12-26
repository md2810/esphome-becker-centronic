# Becker Centronic mit ESPHome

Steuert Rollläden mit **Becker-Centronic-Funk** (868,3 MHz, auch von Roto verbaut) über einen ESP32 und ein CC1101-Funkmodul direkt aus Home Assistant. Der Becker-USB-Stick ist nicht nötig.

*English: ESPHome firmware that turns an ESP32 + CC1101 into a native Becker Centronic transmitter for Home Assistant. The radio protocol, including rolling code and unit ID, is documented in [docs/PROTOCOL.md](docs/PROTOCOL.md).*

- **Eigener Sender:** Der ESP32 wird wie eine zusätzliche Fernbedienung angelernt, mit eigener ID und eigenem Zähler. Vorhandene Fernbedienungen funktionieren unverändert weiter.
- **Hört mit:** Drückst du die Fernbedienung, kann die Anzeige in Home Assistant folgen.
- **Stromausfallsicher:** Der Zähler (Rolling Code) wird vor jedem Senden gespeichert.

## Getestet mit

| | |
|---|---|
| Rollladen | Roto-Dachfensterrollladen mit Becker-Centronic-Funk |
| Fernbedienung | Becker Centronic EasyControl EC411-III |
| Software | ESPHome 2026.12.2, Home Assistant |

Andere Centronic-Empfänger sollten funktionieren, sind aber nicht getestet. CentronicPlus ist ein anderes System und wird nicht unterstützt. Ein ESP32 steuert einen Rollladen.

## Hardware

ESP32-DevKit und ein CC1101-Modul **für 868 MHz** mit Antenne:

| CC1101 | ESP32 |
|---|---|
| VCC | 3V3 (nicht 5 V) |
| GND | GND |
| MOSI | GPIO23 |
| MISO / GDO1 | GPIO19 |
| SCK | GPIO18 |
| CSN | GPIO5 |
| GDO0 (Senden) | GPIO4 |
| GDO2 (Empfang) | GPIO27 |

## Installation

1. [ESPHome](https://esphome.io/guides/installing_esphome/) installieren und dieses Repository herunterladen.
2. `rollladen.example.yaml` als `rollladen.yaml` und `secrets.example.yaml` als `secrets.yaml` kopieren und anpassen.
3. Den ESP32 per USB anschließen und flashen:
   ```
   esphome run rollladen.yaml
   ```
   Manche Boards verlangen, dabei die BOOT-Taste zu halten.
4. Mit dem Handy ins WLAN `Rollladen-Setup` gehen (Passwort: `ap_password`) und das Heimnetz einrichten.
5. In Home Assistant erscheint das Gerät unter Einstellungen → Geräte & Dienste. Der abgefragte Schlüssel ist `api_encryption_key`.

## Anlernen

Du brauchst eine bereits angelernte Fernbedienung mit Einlerntaste (Mastersender).

1. In Home Assistant **Senden erlaubt** einschalten. Vorher sendet der ESP32 nichts.
2. Die Einlerntaste der Fernbedienung **3 Sekunden** drücken, bis der Rollladen klackt oder ruckt.
   Nicht 10 Sekunden: Damit werden Mastersender überschrieben.
3. Innerhalb von 3 Minuten in Home Assistant **Anlernen** drücken. Der Rollladen quittiert erneut.
4. STOPP, AUF und AB testen.

## Einstellungen in Home Assistant

| Einstellung | Bedeutung |
|---|---|
| Senden erlaubt | Hauptschalter, anfangs aus |
| Fahrzeit | Dauer einer vollen Fahrt. Der Rollladen meldet nichts zurück, offen/geschlossen ist daher nur geschätzt |
| Zähler synchronisieren | Sendet 3× STOPP, falls der Rollladen nach einem Zählersprung nicht mehr reagiert |
| Sendeart | „Eigener Sender“ (empfohlen) oder „Kopie der Fernbedienung“, siehe unten |
| Unit-ID, Zähler | Nur ändern, wenn nötig. Nach einer neuen Unit-ID muss neu angelernt werden |
| Präambel, Wiederholungen, Sendeleistung, Polarität | Funk-Feineinstellung. Die Voreinstellung funktioniert mit der getesteten Hardware |

**Fernbedienung bekannt machen (optional):** Eine Taste drücken und die fünfstellige ID aus „Zuletzt empfangen“ als `remote_unit` in die eigene YAML-Datei eintragen. Danach folgt die Anzeige auch der Fernbedienung.

**Kopie der Fernbedienung** sendet ohne Anlernen mit der ID aus `remote_unit`. Beide teilen sich dann einen Zähler, und die echte Fernbedienung kann zeitweise ignoriert werden. Am Rollladen getestet ist nur „Eigener Sender“.

## Wenn der Rollladen nicht reagiert

- „Zuletzt gesendet“ zeigt, ob und warum nicht gesendet wurde.
- „Funkempfang“ muss verbunden sein, sonst die Verkabelung prüfen.
- Steht beim Drücken der Fernbedienung nichts in „Zuletzt empfangen“, passen Antenne, Abstand oder GDO2 nicht.
- Näher an den Rollladen gehen und das Anlernen wiederholen.
- Für Details zum Funk `logger: level: VERBOSE` setzen.

## Sicherheit

- Der Rollladen darf nur fahren, wenn niemand gefährdet wird. Vorsicht mit Automationen, die ohne Aufsicht laufen.
- Der Rolling Code von Centronic ist kein echter Schutz: Wer ein Paket empfängt, kann ID und Zähler daraus ablesen. Veröffentliche deshalb keine Mitschnitte oder IDs deiner eigenen Fernbedienung.
- Nur für eigene Anlagen verwenden.

## Entwicklung

```
g++ -std=c++17 -Wall -Wextra -I. test/test_codec.cpp -o test_codec && ./test_codec
```

| Datei | Inhalt |
|---|---|
| `centronic_codec.h` | Protokoll, ohne ESPHome-Abhängigkeit |
| `centronic_hub.h` | Senden, Empfangen, Zähler und Rollladen-Zustand |
| `becker-centronic.yaml` | ESPHome-Konfiguration |

## Danke

- [ole1986/centronic-py](https://github.com/ole1986/centronic-py) für die Dokumentation des USB-Sticks und den [FHEM-Forumsbeitrag](https://forum.fhem.de/index.php/topic,110043.0.html) mit einem Paket bekannten Inhalts
- [ESPHome](https://esphome.io) für die CC1101-Unterstützung

Das Protokoll wurde mit Hilfe von KI-Assistenten (Gemini, Claude) analysiert.

## Lizenz

[MIT](LICENSE). Kein offizielles Produkt: Dieses Projekt steht in keiner Verbindung zu Becker-Antriebe oder Roto. Becker, Centronic und Roto sind Marken ihrer Inhaber.
