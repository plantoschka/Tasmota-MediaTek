# Yeelight MT7697N Tasmota Fork (`main`)

Dieser Fork baut auf [`eisi484/Tasmota-MediaTek`](https://github.com/eisi484/Tasmota-MediaTek) (Branch `wohnzimmer`, Basis `6e04060fc`) auf und bündelt alle Optimierungen für den Alltag hinter normalen Wandschaltern (schneller Kaltstart < 1 s, zeitgesteuertes Tag-/Mondlicht, BLE-Auto-Off, schneller OTA-Download) für alle unterstützten Yeelight-MT7697N-Modelle in einem Repository.

> **Wichtig:** Die erzeugten OTA-Pakete sind reine Anwendungs-Updates für **bereits auf das SDK-Layout migrierte** Yeelight-MT7697N-Lampen. Nicht auf Stock-Firmware, `transition1` oder ESP-Geräten verwenden. Das gemeinsame OTA-Format unterscheidet die Lampenkalibrierungen nicht automatisch – vor dem Flashen immer `Status 2` (`Hardware`) abgleichen!
>
> **Erst-Migration ab Werk (ohne Öffnen/UART):** Für die einmalige Umstellung von Stock-Firmware auf das Tasmota-SDK-Layout (inkl. **Ceiling 1 / `YLXD01YL` Stock `2.0.6_0193`**, Ceiling 3 und Ceiling 4) liegt die komplette WLAN-Migrations-Toolchain direkt im Unterordner [migration/](../../migration/README.md).

## Unterstützte Modelle

| `--lamp` | Typische Lampe | Erwartetes `Status 2`-Feld `Hardware` | Release-Ordner |
| :--- | :--- | :--- | :--- |
| `ylxd01yl` | Yeelight Ceiling 1 (`YLXD01YL`, Flur EG/OG) | `YLXD01YL / MT7697N` | `Flur-Ceiling1` |
| `ceiling4` | Yeelight Ceiling 4 (Wohnzimmer, inkl. Ambient-RGB) | `YLXD01YL, Ceiling 4 calibration / MT7697N` | `Wohnzimmer-Ceiling4` |
| `ceiling3` | Yeelight Ceiling 3 | `YLXD01YL, Ceiling 3 calibration / MT7697N` | `Ceiling3` |

## Erweiterungen gegenüber Upstream (`6e04060fc`)

1. **Zeitautomatik & Saison-Modus (`LampPowerOnMode 3` / `4`):**
   - **Modus 3:** Feste Nachtgrenzen (`LampNightStart` / `LampNightEnd`, z. B. `22:00`–`06:00`).
   - **Modus 4:** Saison-Zeitautomatik über `Timezone 99` (Winterzeit `20:00–07:00`, Sommerzeit `22:00–07:00`).
   - **`LampStartupWait` (`0..1200` ms, Standard `1200`):** Hält beim Kaltstart in Modus 3/4 das Weißlicht kurz zurück, bis die Systemzeit vorliegt, und schaltet dann direkt in die passende Lichtgruppe (bei Zeitüberschreitung Rückfall auf Mondlicht; mit `LampStartupWait 0` sofortiges Mondlicht nach 25 ms).
   - Seit V21 verwendet die Automatik die Systemzeit ohne Hardware-RTC. `LampClock` zeigt Zeitgültigkeit, lokale Uhrzeit und ausstehende Entscheidungen.
2. **Schneller Kaltstart (< 1 s bis gültige NTP-Zeit bei statischer IP):**
   - **107 ms WPA2-Schlüsselberechnung (`wifi_boot_key_arm.S`):** Spezialisierter Thumb-2-SHA-1-PBKDF2-Kern im 0-Wait-State-TCMRAM (`.ramTEXT`) – zustandslos, **kein** PMK-Flash-Cache, vollständiges volatiles Nullen von Stack/Registern.
   - **STA-Preload & Single-Channel-Scan-Hint:** Vorab-Übergabe in `wifi_init` (5 s Rückfall auf Normalpfad), gezielter erster Scan auf dem zuletzt verbundenen Kanal. V22 versucht bei regulärem Fehlschlag und zeitnaher Wiederholung diesen Kanal ein zweites Mal. Danach folgt die volle Kanalliste mit einmalig verkürzter Wartezeit von 100 ms. Ein Kanalwechsel kann den Start verzögern.
   - **Boot-Polling (1 ms) & statische IPv4-Validierung:** Ungültige statische Konfigurationen fallen sauber auf DHCP zurück; NTP-Backoff wird bei Wiederverbindung ohne gültige Zeit sofort zurückgesetzt.
3. **Alltag, Wartung & Telemetrie:**
   - **Leistung und Energie ab V21** – `LampEnergy` liefert Schätzwerte aus der PWM-Ansteuerung. `LampWatts` konfiguriert Standby, Warmweiß, Kaltweiß und Mondlicht in Hundertstel Watt. Seit V21.1 erscheinen laufende MQTT-Meldungen zu `LAMPENERGY` erst im Debug-Log. Das [Home-Assistant-Beispiel](../../examples/home-assistant/yeelight_energy.yaml) benötigt pro Lampe die eigene `Id` aus dem MQTT-Payload. Nur den kumulierten kWh-Sensor im Energie-Dashboard verwenden.
   - **Startschutz** – Drei frühe Fehlstarts bei erhaltenem RAM aktivieren den eingeschränkten Betrieb für die Sitzung. Nach 60 Sekunden stabiler Laufzeit wird der Fehlerzähler zurückgesetzt.
   - **BLE-Auto-Off:** Bluetooth-Scan startet nicht, wenn `0` Fernbedienungen gekoppelt sind (spart ~5 KB Heap und verhindert Millionen unnötiger Scan-Reports).
   - **Schnelles OTA:** Bis zu 16 × 1024-Byte-Blöcke pro Durchlauf und reduzierte Pause während des Downloads (~30 s statt ~90 s).
   - **RAM-Diagnosebefehle:** `LampBoot`, `LampWifi`, `LampScan`, `LampTiming`, `LampJoin`, `LampAssoc`, `LampClock`, `RemoteStatus`.

## Bauen & Testen (Multi-Lamp-Release)

Voraussetzung ist das vorhandene `vendor/`-Verzeichnis (MediaTek-SDK, GCC-4.8.3-Runtime, GCC-13-Toolchain, Arduino-ctags) auf derselben Ebene wie der Repo-Ordner (wie bei Upstream beschrieben) sowie ein Python-Environment mit `unicorn` und `pyelftools`.

```bash
# Flur (Ceiling 1) + Wohnzimmer (Ceiling 4) bauen, alle Host-, ARM- und Unicorn-Tests ausführen:
../venv/bin/python ports/mt7697n/release.py --tag v22 --lamps ylxd01yl ceiling4

# Alle drei Modelle inkl. Ceiling 3:
../venv/bin/python ports/mt7697n/release.py --tag v22 --all
```

Alle erzeugten Pakete, `Build.json`, Testprotokolle und `SHA256SUMS` landen unter `releases/<tag>/` (per `.gitignore` vom Git-Tracking ausgeschlossen). Es wird niemals `--config-override` verwendet – die erzeugten Binaries enthalten keinerlei WLAN- oder MQTT-Zugangsdaten.

## Sicherheit & Privatsphäre

- Niemals Geräte-Dumps (`*.dmp`), `privat-*/`-Ordner oder `tasmota/user_config_override.h` committen (sind über `.gitignore` geschützt).
- Vor jedem OTA-Update die aktuellen Einstellungen privat sichern (`/dl`) und `OtaUrl` nach dem Neustart mit `OtaUrl 1` wieder leeren.
