# Yeelight Ceiling 15 mit ESPHome

Das Beispiel ist für die YLXD42YL mit Single-Core-ESP32 und bereits installiertem ESPHome gedacht. Für Ceiling 1, 3 und 4 mit MediaTek gibt es [eigene Firmware](../../ports/mt7697n/README-zeitautomatik.md).

1. Dieses Verzeichnis samt Unterordnern kopieren. Für jede Lampe eigene Werte für `name`, `friendly_name` und `ip` verwenden.
2. `secrets.example.yaml` als lokale `secrets.yaml` speichern. Alle Beispielwerte ersetzen, die IP im Router reservieren und einen erreichbaren Zeitserver eintragen. Das Beispiel geht von einem /24-Netz aus. Die Netzmaske steht in `yeelight/ceiling15.yaml`.
3. Bei bestehenden Installationen den bisherigen API-Schlüssel und die OTA-Einstellungen prüfen. Für neue Schlüssel liefert `openssl rand -base64 32` einen geeigneten Wert. Das Passwort für den Fallback-Access-Point muss mindestens acht Zeichen lang sein.
4. Mit `esphome config ceiling15.yaml` prüfen und mit `esphome compile ceiling15.yaml` bauen. Die Konfiguration wurde mit ESPHome 2026.11.2 geprüft. Die Einstellungen für Single-Core und die Partitionstabelle in der Basisdatei beibehalten.

## Bedienung

Die Zeitautomatik schaltet beim Einschalten im Winter von 20 bis 7 Uhr und im Sommer von 22 bis 7 Uhr auf Mondlicht. Die Startverzögerung ist über Home Assistant zwischen 0 und 2000 ms einstellbar. Ohne gültige Uhrzeit startet die Lampe nach der Wartezeit im Mondlicht. Bei 0 ms beginnt sie sofort im Mondlicht.

Mit `kurzschalten: "true"` lässt sich der gewählte Modus durch kurzes Einschalten unter vier Sekunden, Ausschalten und erneutes Einschalten umkehren. Standardmäßig ist diese Funktion aus.

Die Watt- und Wh-Werte beruhen auf PWM und angenommenen Leistungswerten. Die Parameter stehen in `yeelight/zeitautomatik.yaml`. Das MQTT-Paket für MediaTek wird hier nicht benötigt.

## Herkunft

Die angepasste Basisdatei beruht auf [syssi/esphome-yeelight-ceiling-light](https://github.com/syssi/esphome-yeelight-ceiling-light/tree/a5234531581dc982b988c6551e37ade131330ef5) unter [Apache 2.0](LICENSE-Apache-2.0). Die externe Komponente ist auf denselben Commit festgelegt.
