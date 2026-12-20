# IoT Weather Station (ESP32)

A real-time **IoT Weather Station** built on the **ESP32** that monitors **Temperature**, **Humidity**, **Ambient Light**, and **Rain / Moisture Level**, displays live readings on a local **SSD1306 OLED screen**, triggers **visual and audible alerts** when thresholds are exceeded, and hosts a modern dark-mode **web telemetry dashboard** with trend charts, **Heat Index & Dew Point** calculations, **Min/Max tracking**, and **CSV export**.

> **Codtech IT Solutions — Internet of Things Internship (Task 2)**  
> **Author:** Shaik Abdul Haris  
> **Repository:** [github.com/shaikabdulharis-code/IoT-Weather-Station](https://github.com/shaikabdulharis-code/IoT-Weather-Station)

---

## Features

- **Multi-Sensor Telemetry** — Reads **DHT22** (temperature & humidity), **LDR Photoresistor** (ambient light %), and **Analog Rain / Moisture Sensor** (rain intensity %).
- **Derived Weather Metrics** — Calculates **Heat Index** (Steadman + Rothfusz regression), **Dew Point** (Magnus-Tetens formula), and human-readable **Weather Conditions** (*Sunny & Comfortable*, *Hot & Humid*, *Light Rain*, *Heavy Rain*, *Heat Alert*, *Cool*, *Clear Night*).
- **Local SSD1306 I2C OLED Display** — Shows temperature, humidity, dew point, light %, rain %, weather condition, alert banner, and Wi-Fi IP directly on a 128×64 display (gracefully continues in headless mode if omitted).
- **Live Alert System** — Configurable thresholds for high temperature, high humidity, and heavy rain drive a blinking **Red LED (`GPIO 26`)**, **Piezo Buzzer (`GPIO 27`)** with one-click mute, and a web alert banner.
- **Interactive Web Dashboard** — Responsive dark-mode UI served straight from the ESP32 with **°C / °F toggle**, live **SVG trend sparklines** (rolling 30-sample buffer), **Min / Max reset**, and **one-click CSV export** (`/api/export.csv`).
- **REST JSON API** — Clean endpoints for integration with mobile apps, MQTT bridges, or Home Assistant (`/api/weather`, `/api/history`, `/api/config`, `/api/reset-minmax`, `/api/export.csv`).
- **Zero-Hardware Testing** — Ships with both a ready-to-run **Wokwi circuit** (`diagram.json` + `libraries.txt` + `wokwi.toml`) and a **standalone browser + Python simulator** (`simulator/`).

---

## System Architecture

```mermaid
flowchart LR
    DHT["DHT22 Sensor (GPIO 15)"] --> ESP["ESP32 DevKit"]
    LDR["LDR Module (GPIO 34 / ADC1)"] --> ESP
    RAIN["Rain Sensor / Pot (GPIO 35 / ADC1)"] --> ESP
    ESP -- "I2C (GPIO 21/22)" --> OLED["SSD1306 OLED (128x64)"]
    ESP -- "Alert Blink (GPIO 26)" --> LED["Red Alert LED"]
    ESP -- "Tone (GPIO 27)" --> BUZ["Piezo Buzzer"]
    ESP -- "HTTP Dashboard & REST API (:80)" --> WEB["Phone / Laptop Browser"]
```

---

## Components & Wiring

### Hardware List
- 1 × ESP32 DevKit (`ESP32-DevKitC-V4`)
- 1 × DHT22 (AM2302) temperature & humidity sensor
- 1 × 0.96" SSD1306 I2C OLED display (128×64, address `0x3C`)
- 1 × LDR photoresistor module (analog `AO`)
- 1 × Analog rain / moisture sensor module (simulated by a potentiometer in Wokwi)
- 1 × Red LED + 220 Ω resistor
- 1 × Passive piezo buzzer
- Breadboard & jumper wires

### Pin Mapping

| Component | Pin | ESP32 Pin | Notes |
|---|---|---|---|
| SSD1306 OLED | `SDA` / `SCL` | `GPIO 21` / `GPIO 22` | I2C (`0x3C`), powered from `3V3` & `GND` |
| DHT22 | `SDA` (Data) | `GPIO 15` | Powered from `3V3` & `GND` |
| LDR Module | `AO` | `GPIO 34` | `ADC1_CH6` (input-only, Wi-Fi safe) |
| Rain Sensor / Pot | `SIG` / `AO` | `GPIO 35` | `ADC1_CH7` (0 = dry, 4095 = heavy rain) |
| Alert LED (+ 220 Ω) | Anode | `GPIO 26` | Blinks on any active weather alert |
| Piezo Buzzer | Signal (`+`) | `GPIO 27` | Uses `tone()` (mutable from web UI) |
| Status LED | Built-in | `GPIO 2` | Solid ON once Wi-Fi connects |

---

## Project Structure

```text
IoT-Weather-Station/
├── iot_weather_station.ino   # Main ESP32 Arduino firmware & embedded dashboard
├── diagram.json              # Ready-to-run Wokwi circuit schematic
├── libraries.txt             # Wokwi auto-install library manifest
├── wokwi.toml                # Wokwi VS Code / CLI configuration
├── platformio.ini            # PlatformIO build & library configuration
├── simulator/
│   ├── index.html            # Standalone interactive browser simulator
│   └── server.py             # Optional local Python REST API simulator
├── .gitignore
├── LICENSE
└── README.md
```

---

## How to Run

### Option 1: Instant Browser Preview (No Hardware / No Installs)
Double-click [`simulator/index.html`](simulator/index.html) to open the interactive dashboard:
- Adjust sliders for **Temperature**, **Humidity**, **LDR Light**, and **Rain ADC** (or click *Sunny Day*, *Heatwave Alert*, *Stormy Rain*, *Cool Night*).
- Watch **Heat Index**, **Dew Point**, **Trend Charts**, **Alert Banner**, and the live `/api/weather` JSON update instantaneously.
- Test **°C / °F**, **Min/Max Reset**, and **CSV Export**.

To run the matching Python REST API server locally:
```bash
python simulator/server.py
```
Then open `http://localhost:8081`.

### Option 2: Run in Wokwi Simulator
1. Open [wokwi.com](https://wokwi.com) and start a new **ESP32** project.
2. Paste [`iot_weather_station.ino`](iot_weather_station.ino) into the sketch tab.
3. Paste [`diagram.json`](diagram.json) into the `diagram.json` tab.
4. Add the 3 libraries listed in [`libraries.txt`](libraries.txt) via Wokwi's **Library Manager** (or include `libraries.txt` when using Wokwi for VS Code).
5. Click **Start Simulation**. Click the DHT22, photoresistor, or potentiometer knob while running to simulate weather changes and trigger alerts!

### Option 3: Upload to Real ESP32 Hardware

#### Arduino IDE
1. Install the **ESP32** board package and these libraries:
   - `DHT sensor library for ESPx`
   - `Adafruit SSD1306`
   - `Adafruit GFX Library`
2. Open `iot_weather_station.ino` and update `WIFI_SSID` / `WIFI_PASS`.
3. Set `ldrInvert = false` if your physical LDR divider outputs **lower ADC values in the dark** (or toggle it in the web UI).
4. Upload to **ESP32 Dev Module**, open Serial Monitor (`115200` baud), and visit the printed IP address.

#### PlatformIO
```bash
pio run --target upload
pio device monitor
```

---

## REST API Reference

| Endpoint | Method | Parameters | Description |
|---|---|---|---|
| `/` | `GET` | — | Serves the HTML/SVG telemetry dashboard |
| `/api/weather` | `GET` | — | Latest readings, derived metrics, min/max, alerts, and config |
| `/api/history` | `GET` | — | Rolling 30-sample JSON history buffer |
| `/api/config` | `GET` | `tempAlert`, `humAlert`, `rainAlert`, `invert=0\|1`, `buzzer=0\|1`, `toggleMute=1` | Update thresholds, LDR polarity, or buzzer mute live |
| `/api/reset-minmax` | `GET` | — | Resets recorded min/max temperature & humidity |
| `/api/export.csv` | `GET` | — | Downloads recorded history as `weather_history.csv` |

### Example Response (`GET /api/weather`)
```json
{
  "uptimeSec": 124,
  "ip": "192.168.1.48",
  "rssi": -46,
  "sensorValid": true,
  "tempC": 27.5,
  "tempF": 81.5,
  "humidity": 62.0,
  "heatIndexC": 28.6,
  "dewPointC": 19.6,
  "ldrRaw": 900,
  "lightPct": 78,
  "rainRaw": 120,
  "rainPct": 3,
  "condition": "Sunny & Comfortable",
  "minTempC": 26.2,
  "maxTempC": 27.8,
  "minHum": 58.0,
  "maxHum": 63.0,
  "alerts": { "any": false, "temp": false, "humidity": false, "rain": false, "muted": false },
  "config": { "tempAlertC": 35.0, "humAlertPct": 85.0, "rainAlertPct": 60, "ldrInvert": true, "buzzerEnabled": true }
}
```

---

## Derived Formulas

- **Heat Index:** Steadman formula for mild temps, switching to the NOAA **Rothfusz regression** at ≥ 80 °F.
- **Dew Point (Magnus-Tetens):**  
  $$\alpha = \ln\left(\frac{RH}{100}\right) + \frac{17.625 \cdot T}{243.04 + T}, \qquad T_d = \frac{243.04 \cdot \alpha}{17.625 - \alpha}$$

---

## Future Enhancements

- Add BMP280 / BME280 barometric pressure & altitude sensor over the same I2C bus
- Publish telemetry to MQTT / ThingSpeak / Blynk for remote cloud dashboards
- Deep-sleep battery mode with solar panel power tracking
- MicroSD card logging for long-term multi-day weather archives

---

## License

Licensed under the [MIT License](LICENSE).
