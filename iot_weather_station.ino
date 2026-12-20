/*
  Project: IoT Weather Station (ESP32)
  Author:  Shaik Abdul Haris (Codtech IT Solutions - IoT Internship, Task 2)

  Sensors & Peripherals:
  - DHT22 Temperature & Humidity sensor   -> GPIO 15
  - LDR Photoresistor Module (Light)      -> GPIO 34 (ADC1_CH6)
  - Rain / Moisture Sensor (Analog)       -> GPIO 35 (ADC1_CH7) [Potentiometer in Wokwi]
  - SSD1306 I2C OLED Display (128x64)     -> SDA: GPIO 21, SCL: GPIO 22 (0x3C)
  - Weather Alert LED (red + 220 ohm)     -> GPIO 26
  - Alert Buzzer (optional)               -> GPIO 27
  - Onboard Status LED                    -> GPIO 2

  Features:
  - Live Temperature, Humidity, Heat Index, Dew Point, Light %, and Rain % monitoring
  - Automatic weather condition & comfort classification
  - Configurable High Temp / High Humidity / Heavy Rain alerts (LED + buzzer + web banner)
  - Rolling 30-point history buffer with live SVG trend charts on the embedded dashboard
  - Min / Max tracking with reset support and downloadable CSV export
  - Responsive dark-mode web dashboard with °C / °F toggle (zero external CDN dependencies)
  - REST JSON API (/api/weather, /api/history, /api/config, /api/reset-minmax, /api/export.csv)
  - Ready for Wokwi simulator (WiFi SSID: "Wokwi-GUEST", empty password)
*/

#include <WiFi.h>
#include <WebServer.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <DHTesp.h>
#include <math.h>

// ===================== USER CONFIGURATION =====================
const char* WIFI_SSID = "Wokwi-GUEST"; // Change for real Wi-Fi hardware
const char* WIFI_PASS = "";            // Change for real Wi-Fi hardware

// Pin definitions
const int DHT_PIN      = 15; // DHT22 data pin
const int LDR_PIN      = 34; // Analog light sensor (ADC1_CH6)
const int RAIN_PIN     = 35; // Analog rain sensor / potentiometer (ADC1_CH7)
const int OLED_SDA     = 21;
const int OLED_SCL     = 22;
const int ALERT_LED    = 26; // Red alert LED
const int BUZZER_PIN   = 27; // Piezo alert buzzer
const int STATUS_LED   = 2;  // Onboard blue LED

// OLED display configuration
const int SCREEN_WIDTH  = 128;
const int SCREEN_HEIGHT = 64;
const uint8_t OLED_ADDR = 0x3C;

// Default alert thresholds (configurable live from the web UI)
float tempAlertC    = 35.0f;
float humAlertPct   = 85.0f;
int   rainAlertPct  = 60;
bool  ldrInvert     = true; // true: higher ADC = darker (matches Wokwi photoresistor module)
bool  buzzerEnabled = true;

// Sampling cadence
const unsigned long SAMPLE_INTERVAL_MS  = 2500;
const unsigned long HISTORY_INTERVAL_MS = 10000;
const int MAX_HISTORY = 30;

// ===================== HARDWARE OBJECTS =====================
DHTesp dht;
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
WebServer server(80);
bool oledReady = false;

// ===================== RUNTIME STATE =====================
struct Sample {
  unsigned long uptimeSec;
  float tempC;
  float humidity;
  int lightPct;
  int rainPct;
};

Sample history[MAX_HISTORY];
int histHead = 0;
int histCount = 0;

float currentTempC     = 24.0f;
float currentHumidity  = 50.0f;
float currentHeatIdxC  = 24.0f;
float currentDewPointC = 12.9f;
int   currentLdrRaw    = 0;
int   currentLightPct  = 50;
int   currentRainRaw   = 0;
int   currentRainPct   = 0;
bool  sensorValid      = false;

float minTempC =  999.0f;
float maxTempC = -999.0f;
float minHum   =  999.0f;
float maxHum   = -999.0f;

bool alertTemp   = false;
bool alertHum    = false;
bool alertRain   = false;
bool anyAlert    = false;
bool alertMuted  = false;
String conditionText = "Initializing";

unsigned long lastSampleMs  = 0;
unsigned long lastHistoryMs = 0;
unsigned long lastBlinkMs   = 0;
bool alertBlinkState = false;

// ===================== METEOROLOGY HELPERS =====================
float computeHeatIndexC(float tempC, float rh) {
  float tf = tempC * 1.8f + 32.0f;
  // Simple Steadman approximation for cooler temperatures
  float hiF = 0.5f * (tf + 61.0f + ((tf - 68.0f) * 1.2f) + (rh * 0.094f));
  if (hiF >= 80.0f) {
    // Full Rothfusz regression
    hiF = -42.379f + 2.04901523f * tf + 10.14333127f * rh
        - 0.22475541f * tf * rh - 0.00683783f * tf * tf
        - 0.05481717f * rh * rh + 0.00122874f * tf * tf * rh
        + 0.00085282f * tf * rh * rh - 0.00000199f * tf * tf * rh * rh;
  }
  return (hiF - 32.0f) / 1.8f;
}

float computeDewPointC(float tempC, float rh) {
  float safeRh = constrain(rh, 1.0f, 100.0f);
  const float a = 17.625f;
  const float b = 243.04f;
  float alpha = logf(safeRh / 100.0f) + (a * tempC) / (b + tempC);
  return (b * alpha) / (a - alpha);
}

String classifyCondition(float t, float h, int lightPct, int rainPct) {
  if (rainPct >= rainAlertPct) return "Heavy Rain";
  if (rainPct >= 25)           return "Light Rain";
  if (t >= tempAlertC)         return "Heat Alert";
  if (t >= 30.0f && h >= 70.0f) return "Hot & Humid";
  if (t >= 30.0f)              return "Hot & Dry";
  if (t <= 15.0f)              return "Cool";
  if (lightPct < 25)           return "Clear Night";
  if (h >= humAlertPct)        return "Very Humid";
  return "Sunny & Comfortable";
}

int readAvgAdc(int pin) {
  long sum = 0;
  for (int i = 0; i < 8; i++) {
    sum += analogRead(pin);
  }
  return (int)(sum / 8);
}

void pushHistory() {
  history[histHead].uptimeSec = millis() / 1000UL;
  history[histHead].tempC     = currentTempC;
  history[histHead].humidity  = currentHumidity;
  history[histHead].lightPct  = currentLightPct;
  history[histHead].rainPct   = currentRainPct;
  histHead = (histHead + 1) % MAX_HISTORY;
  if (histCount < MAX_HISTORY) histCount++;
}

void updateDisplay() {
  if (!oledReady) return;
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  // Header bar
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(anyAlert ? "!! WEATHER ALERT !!" : "IoT Weather Station");
  display.drawFastHLine(0, 10, SCREEN_WIDTH, SSD1306_WHITE);

  // Large temp reading
  display.setTextSize(2);
  display.setCursor(0, 15);
  display.printf("%.1fC", currentTempC);

  display.setTextSize(1);
  display.setCursor(80, 15);
  display.printf("H:%.0f%%", currentHumidity);
  display.setCursor(80, 25);
  display.printf("DP:%.1f", currentDewPointC);

  // Light and rain bars
  display.setCursor(0, 36);
  display.printf("Light:%3d%% Rain:%3d%%", currentLightPct, currentRainPct);

  // Condition & IP
  display.setCursor(0, 46);
  display.print(conditionText.substring(0, 21));
  display.setCursor(0, 56);
  display.print(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "WiFi offline");

  display.display();
}

void sampleSensors() {
  TempAndHumidity reading = dht.getTempAndHumidity();
  if (!isnan(reading.temperature) && !isnan(reading.humidity)) {
    currentTempC    = reading.temperature;
    currentHumidity = reading.humidity;
    sensorValid     = true;
    if (currentTempC < minTempC) minTempC = currentTempC;
    if (currentTempC > maxTempC) maxTempC = currentTempC;
    if (currentHumidity < minHum) minHum = currentHumidity;
    if (currentHumidity > maxHum) maxHum = currentHumidity;
  } else {
    sensorValid = false;
  }

  currentLdrRaw   = readAvgAdc(LDR_PIN);
  int effLight    = ldrInvert ? (4095 - currentLdrRaw) : currentLdrRaw;
  currentLightPct = constrain(map(effLight, 0, 4095, 0, 100), 0, 100);

  currentRainRaw  = readAvgAdc(RAIN_PIN);
  currentRainPct  = constrain(map(currentRainRaw, 0, 4095, 0, 100), 0, 100);

  currentHeatIdxC  = computeHeatIndexC(currentTempC, currentHumidity);
  currentDewPointC = computeDewPointC(currentTempC, currentHumidity);
  conditionText    = classifyCondition(currentTempC, currentHumidity, currentLightPct, currentRainPct);

  alertTemp = currentTempC >= tempAlertC;
  alertHum  = currentHumidity >= humAlertPct;
  alertRain = currentRainPct >= rainAlertPct;
  anyAlert  = alertTemp || alertHum || alertRain;

  Serial.printf("[+%lus] T=%.1fC H=%.1f%% HI=%.1fC DP=%.1fC Light=%d%% Rain=%d%% Cond=\"%s\" Alert=%s\n",
                millis() / 1000UL, currentTempC, currentHumidity,
                currentHeatIdxC, currentDewPointC,
                currentLightPct, currentRainPct,
                conditionText.c_str(), anyAlert ? "YES" : "NO");

  updateDisplay();
}

// ===================== JSON & CSV BUILDERS =====================
String escapeJson(const String& input) {
  String out;
  out.reserve(input.length() + 4);
  for (size_t i = 0; i < input.length(); i++) {
    char c = input[i];
    if (c == '\\' || c == '"') { out += '\\'; out += c; }
    else if (c == '\n') out += "\\n";
    else if (c != '\r') out += c;
  }
  return out;
}

String buildWeatherJson() {
  float safeMinT = (minTempC < 500.0f) ? minTempC : currentTempC;
  float safeMaxT = (maxTempC > -500.0f) ? maxTempC : currentTempC;
  float safeMinH = (minHum < 500.0f) ? minHum : currentHumidity;
  float safeMaxH = (maxHum > -500.0f) ? maxHum : currentHumidity;

  String json = "{";
  json += "\"uptimeSec\":" + String(millis() / 1000UL) + ",";
  json += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
  json += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  json += "\"sensorValid\":" + String(sensorValid ? "true" : "false") + ",";
  json += "\"tempC\":" + String(currentTempC, 1) + ",";
  json += "\"tempF\":" + String(currentTempC * 1.8f + 32.0f, 1) + ",";
  json += "\"humidity\":" + String(currentHumidity, 1) + ",";
  json += "\"heatIndexC\":" + String(currentHeatIdxC, 1) + ",";
  json += "\"dewPointC\":" + String(currentDewPointC, 1) + ",";
  json += "\"ldrRaw\":" + String(currentLdrRaw) + ",";
  json += "\"lightPct\":" + String(currentLightPct) + ",";
  json += "\"rainRaw\":" + String(currentRainRaw) + ",";
  json += "\"rainPct\":" + String(currentRainPct) + ",";
  json += "\"condition\":\"" + escapeJson(conditionText) + "\",";
  json += "\"minTempC\":" + String(safeMinT, 1) + ",";
  json += "\"maxTempC\":" + String(safeMaxT, 1) + ",";
  json += "\"minHum\":" + String(safeMinH, 1) + ",";
  json += "\"maxHum\":" + String(safeMaxH, 1) + ",";
  json += "\"alerts\":{";
  json += "\"any\":" + String(anyAlert ? "true" : "false") + ",";
  json += "\"temp\":" + String(alertTemp ? "true" : "false") + ",";
  json += "\"humidity\":" + String(alertHum ? "true" : "false") + ",";
  json += "\"rain\":" + String(alertRain ? "true" : "false") + ",";
  json += "\"muted\":" + String(alertMuted ? "true" : "false");
  json += "},";
  json += "\"config\":{";
  json += "\"tempAlertC\":" + String(tempAlertC, 1) + ",";
  json += "\"humAlertPct\":" + String(humAlertPct, 1) + ",";
  json += "\"rainAlertPct\":" + String(rainAlertPct) + ",";
  json += "\"ldrInvert\":" + String(ldrInvert ? "true" : "false") + ",";
  json += "\"buzzerEnabled\":" + String(buzzerEnabled ? "true" : "false");
  json += "}}";
  return json;
}

String buildHistoryJson() {
  String json = "{\"samples\":[";
  for (int i = 0; i < histCount; i++) {
    int idx = (histHead - histCount + i + MAX_HISTORY) % MAX_HISTORY;
    if (i > 0) json += ",";
    json += "{";
    json += "\"t\":" + String(history[idx].uptimeSec) + ",";
    json += "\"tempC\":" + String(history[idx].tempC, 1) + ",";
    json += "\"humidity\":" + String(history[idx].humidity, 1) + ",";
    json += "\"lightPct\":" + String(history[idx].lightPct) + ",";
    json += "\"rainPct\":" + String(history[idx].rainPct);
    json += "}";
  }
  json += "]}";
  return json;
}

String buildCsv() {
  String csv = "uptime_sec,temp_c,humidity_pct,light_pct,rain_pct\n";
  for (int i = 0; i < histCount; i++) {
    int idx = (histHead - histCount + i + MAX_HISTORY) % MAX_HISTORY;
    csv += String(history[idx].uptimeSec) + ","
         + String(history[idx].tempC, 1) + ","
         + String(history[idx].humidity, 1) + ","
         + String(history[idx].lightPct) + ","
         + String(history[idx].rainPct) + "\n";
  }
  return csv;
}

// ===================== WEB DASHBOARD HTML =====================
const char DASHBOARD_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>IoT Weather Station — ESP32</title>
<style>
  :root {
    --bg: #0b1220;
    --card: #151f32;
    --border: #26354d;
    --text: #f1f5f9;
    --muted: #94a3b8;
    --temp: #fb923c;
    --hum: #38bdf8;
    --light: #facc15;
    --rain: #60a5fa;
    --ok: #22c55e;
    --danger: #ef4444;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    background: radial-gradient(circle at top, #172a45 0%, var(--bg) 55%);
    color: var(--text); min-height: 100vh; padding: 18px 14px 40px;
  }
  .wrap { max-width: 900px; margin: 0 auto; }
  header {
    display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center;
    gap: 12px; padding-bottom: 14px; border-bottom: 1px solid var(--border); margin-bottom: 16px;
  }
  h1 { font-size: 1.45rem; letter-spacing: -0.02em; }
  .sub { font-size: 0.84rem; color: var(--muted); margin-top: 2px; }
  .header-right { display: flex; gap: 8px; align-items: center; flex-wrap: wrap; }
  .pill {
    display: inline-flex; align-items: center; gap: 7px; font-size: 0.78rem; font-weight: 600;
    padding: 6px 12px; border-radius: 999px;
    background: rgba(34,197,94,0.14); color: #86efac; border: 1px solid rgba(34,197,94,0.35);
  }
  .dot { width: 8px; height: 8px; border-radius: 50%; background: var(--ok); }
  .alert-banner {
    display: none; align-items: center; justify-content: space-between; gap: 10px;
    background: rgba(239,68,68,0.18); border: 1px solid rgba(239,68,68,0.55);
    color: #fecaca; padding: 12px 16px; border-radius: 12px; margin-bottom: 14px;
    font-size: 0.88rem; font-weight: 600;
  }
  .alert-banner.show { display: flex; flex-wrap: wrap; }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(195px, 1fr)); gap: 12px; }
  .card {
    background: var(--card); border: 1px solid var(--border);
    border-radius: 15px; padding: 16px; box-shadow: 0 8px 22px rgba(0,0,0,0.28);
  }
  .metric-label { font-size: 0.78rem; color: var(--muted); text-transform: uppercase; letter-spacing: 0.05em; }
  .metric-val { font-size: 2rem; font-weight: 700; margin: 6px 0 4px; }
  .metric-sub { font-size: 0.78rem; color: var(--muted); }
  .bar { height: 7px; background: #0b1220; border-radius: 999px; overflow: hidden; margin-top: 8px; }
  .bar > div { height: 100%; border-radius: 999px; transition: width 0.3s ease; }
  .section { margin-top: 14px; }
  .charts { display: grid; grid-template-columns: repeat(auto-fit, minmax(280px, 1fr)); gap: 12px; margin-top: 14px; }
  .chart-title { display: flex; justify-content: space-between; font-size: 0.86rem; font-weight: 600; margin-bottom: 8px; }
  svg.spark { width: 100%; height: 110px; background: #0b1220; border-radius: 10px; border: 1px solid var(--border); }
  .cfg-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 10px; margin-top: 10px; }
  label.fld { display: block; font-size: 0.76rem; color: var(--muted); margin-bottom: 4px; }
  input[type=number] {
    width: 100%; padding: 8px; border-radius: 8px; border: 1px solid var(--border);
    background: #0b1220; color: var(--text); font-size: 0.9rem;
  }
  .checks { display: flex; flex-wrap: wrap; gap: 16px; margin-top: 10px; font-size: 0.82rem; color: var(--muted); }
  .btn-row { display: flex; gap: 8px; flex-wrap: wrap; margin-top: 12px; }
  .btn {
    border: none; border-radius: 9px; padding: 8px 13px; cursor: pointer;
    font-size: 0.82rem; font-weight: 600; color: #fff; background: #334155;
  }
  .btn-accent { background: var(--hum); color: #082f49; }
  .btn-danger { background: var(--danger); }
  footer { text-align: center; color: var(--muted); font-size: 0.76rem; margin-top: 18px; }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div>
      <h1>IoT Weather Station</h1>
      <p class="sub" id="condLine">ESP32 Live Telemetry &bull; Waiting for sensors...</p>
    </div>
    <div class="header-right">
      <button class="btn" id="unitBtn" onclick="toggleUnit()">Switch to &deg;F</button>
      <div class="pill"><span class="dot"></span><span id="connText">Connecting...</span></div>
    </div>
  </header>

  <div class="alert-banner" id="alertBanner">
    <span id="alertText">Weather alert active</span>
    <button class="btn btn-danger" onclick="toggleMute()" id="muteBtn">Mute Buzzer</button>
  </div>

  <div class="grid">
    <div class="card">
      <div class="metric-label">Temperature</div>
      <div class="metric-val" style="color:var(--temp)" id="tempVal">--</div>
      <div class="metric-sub" id="tempMM">Min -- &bull; Max --</div>
    </div>
    <div class="card">
      <div class="metric-label">Humidity</div>
      <div class="metric-val" style="color:var(--hum)" id="humVal">--</div>
      <div class="metric-sub" id="humMM">Min -- &bull; Max --</div>
    </div>
    <div class="card">
      <div class="metric-label">Heat Index &amp; Dew Point</div>
      <div class="metric-val" style="font-size:1.45rem;margin-top:12px" id="hiVal">--</div>
      <div class="metric-sub" id="dpVal">Dew Point: --</div>
    </div>
    <div class="card">
      <div class="metric-label">Ambient Light &amp; Rain</div>
      <div class="metric-val" style="font-size:1.4rem;color:var(--light);margin-top:10px" id="lightVal">--</div>
      <div class="bar"><div id="lightBar" style="width:0%;background:var(--light)"></div></div>
      <div class="metric-sub" style="margin-top:8px" id="rainVal">Rain Sensor: --</div>
      <div class="bar"><div id="rainBar" style="width:0%;background:var(--rain)"></div></div>
    </div>
  </div>

  <div class="charts">
    <div class="card">
      <div class="chart-title"><span>Temperature Trend</span><span id="tempTrendLbl" style="color:var(--temp)">--</span></div>
      <svg class="spark" id="tempChart" viewBox="0 0 300 110" preserveAspectRatio="none"></svg>
    </div>
    <div class="card">
      <div class="chart-title"><span>Humidity Trend</span><span id="humTrendLbl" style="color:var(--hum)">--</span></div>
      <svg class="spark" id="humChart" viewBox="0 0 300 110" preserveAspectRatio="none"></svg>
    </div>
  </div>

  <div class="card section">
    <div style="font-weight:600;font-size:0.95rem">Alert Thresholds &amp; Tools</div>
    <div class="cfg-grid">
      <div><label class="fld" for="tThr">Temp Alert (&deg;C)</label><input type="number" id="tThr" step="0.5" value="35"></div>
      <div><label class="fld" for="hThr">Humidity Alert (%)</label><input type="number" id="hThr" step="1" value="85"></div>
      <div><label class="fld" for="rThr">Rain Alert (%)</label><input type="number" id="rThr" step="5" value="60"></div>
    </div>
    <div class="checks">
      <label><input type="checkbox" id="invLdr" checked> Invert LDR (Wokwi polarity)</label>
      <label><input type="checkbox" id="buzEn" checked> Enable buzzer alerts</label>
    </div>
    <div class="btn-row">
      <button class="btn btn-accent" onclick="saveConfig()">Save Settings</button>
      <button class="btn" onclick="resetMinMax()">Reset Min / Max</button>
      <a class="btn" href="/api/export.csv" download="weather_history.csv" style="text-decoration:none">Export CSV</a>
    </div>
  </div>

  <footer id="footInfo">Codtech IT Solutions &bull; IoT Internship Task 2 &bull; ESP32 Weather Station</footer>
</div>

<script>
let useF = false;
let cfgLoaded = false;

function fmtTemp(c) {
  return useF ? `${(c * 1.8 + 32).toFixed(1)} °F` : `${c.toFixed(1)} °C`;
}

function toggleUnit() {
  useF = !useF;
  document.getElementById("unitBtn").textContent = useF ? "Switch to °C" : "Switch to °F";
  refresh();
}

function drawSpark(id, values, color, minFloor, maxCeil) {
  const svg = document.getElementById(id);
  if (!values || values.length < 2) {
    svg.innerHTML = `<text x="150" y="58" text-anchor="middle" fill="#64748b" font-size="11">Collecting samples...</text>`;
    return;
  }
  const lo = Math.min(minFloor, ...values);
  const hi = Math.max(maxCeil, ...values);
  const span = Math.max(1, hi - lo);
  const pts = values.map((v, i) => {
    const x = (i / (values.length - 1)) * 284 + 8;
    const y = 98 - ((v - lo) / span) * 86;
    return `${x.toFixed(1)},${y.toFixed(1)}`;
  }).join(" ");
  svg.innerHTML = `<polyline fill="none" stroke="${color}" stroke-width="2.5" stroke-linejoin="round" points="${pts}"/>`;
}

function renderWeather(d) {
  document.getElementById("connText").textContent = "ESP32 Online";
  document.getElementById("condLine").textContent = `Condition: ${d.condition} • IP ${d.ip} • Uptime ${d.uptimeSec}s`;
  document.getElementById("tempVal").textContent = fmtTemp(d.tempC);
  document.getElementById("tempMM").textContent = `Min ${fmtTemp(d.minTempC)} • Max ${fmtTemp(d.maxTempC)}`;
  document.getElementById("humVal").textContent = `${d.humidity.toFixed(1)}%`;
  document.getElementById("humMM").textContent = `Min ${d.minHum.toFixed(1)}% • Max ${d.maxHum.toFixed(1)}%`;
  document.getElementById("hiVal").textContent = `HI ${fmtTemp(d.heatIndexC)}`;
  document.getElementById("dpVal").textContent = `Dew Point: ${fmtTemp(d.dewPointC)}`;
  document.getElementById("lightVal").textContent = `Light ${d.lightPct}%`;
  document.getElementById("lightBar").style.width = `${d.lightPct}%`;
  document.getElementById("rainVal").textContent = `Rain Sensor: ${d.rainPct}% (ADC ${d.rainRaw})`;
  document.getElementById("rainBar").style.width = `${d.rainPct}%`;

  const banner = document.getElementById("alertBanner");
  const reasons = [];
  if (d.alerts.temp) reasons.push(`High Temp (${fmtTemp(d.tempC)})`);
  if (d.alerts.humidity) reasons.push(`High Humidity (${d.humidity.toFixed(0)}%)`);
  if (d.alerts.rain) reasons.push(`Heavy Rain (${d.rainPct}%)`);
  banner.classList.toggle("show", d.alerts.any);
  document.getElementById("alertText").textContent = reasons.length ? `ALERT: ${reasons.join(" • ")}` : "";
  document.getElementById("muteBtn").textContent = d.alerts.muted ? "Unmute Buzzer" : "Mute Buzzer";

  if (!cfgLoaded) {
    document.getElementById("tThr").value = d.config.tempAlertC;
    document.getElementById("hThr").value = d.config.humAlertPct;
    document.getElementById("rThr").value = d.config.rainAlertPct;
    document.getElementById("invLdr").checked = d.config.ldrInvert;
    document.getElementById("buzEn").checked = d.config.buzzerEnabled;
    cfgLoaded = true;
  }
}

async function refresh() {
  try {
    const [wRes, hRes] = await Promise.all([fetch("/api/weather"), fetch("/api/history")]);
    const w = await wRes.json();
    const h = await hRes.json();
    renderWeather(w);
    const temps = h.samples.map(s => useF ? s.tempC * 1.8 + 32 : s.tempC);
    const hums = h.samples.map(s => s.humidity);
    drawSpark("tempChart", temps, "#fb923c", useF ? 50 : 10, useF ? 105 : 40);
    drawSpark("humChart", hums, "#38bdf8", 0, 100);
    document.getElementById("tempTrendLbl").textContent = `${h.samples.length} pts`;
    document.getElementById("humTrendLbl").textContent = `${h.samples.length} pts`;
  } catch (e) {
    document.getElementById("connText").textContent = "Reconnecting...";
  }
}

async function saveConfig() {
  const t = document.getElementById("tThr").value;
  const h = document.getElementById("hThr").value;
  const r = document.getElementById("rThr").value;
  const inv = document.getElementById("invLdr").checked ? 1 : 0;
  const buz = document.getElementById("buzEn").checked ? 1 : 0;
  await fetch(`/api/config?tempAlert=${t}&humAlert=${h}&rainAlert=${r}&invert=${inv}&buzzer=${buz}`);
  refresh();
}

async function toggleMute() {
  await fetch("/api/config?toggleMute=1");
  refresh();
}

async function resetMinMax() {
  await fetch("/api/reset-minmax");
  refresh();
}

refresh();
setInterval(refresh, 2500);
</script>
</body>
</html>
)rawliteral";

// ===================== HTTP ROUTE HANDLERS =====================
void handleRoot() {
  server.send_P(200, "text/html", DASHBOARD_HTML);
}

void handleWeather() {
  server.send(200, "application/json", buildWeatherJson());
}

void handleHistory() {
  server.send(200, "application/json", buildHistoryJson());
}

void handleCsv() {
  server.sendHeader("Content-Disposition", "attachment; filename=weather_history.csv");
  server.send(200, "text/csv", buildCsv());
}

void handleResetMinMax() {
  minTempC = currentTempC;
  maxTempC = currentTempC;
  minHum   = currentHumidity;
  maxHum   = currentHumidity;
  server.send(200, "application/json", buildWeatherJson());
}

void handleConfig() {
  if (server.hasArg("tempAlert")) tempAlertC   = constrain(server.arg("tempAlert").toFloat(), -20.0f, 80.0f);
  if (server.hasArg("humAlert"))  humAlertPct  = constrain(server.arg("humAlert").toFloat(), 10.0f, 100.0f);
  if (server.hasArg("rainAlert")) rainAlertPct = constrain(server.arg("rainAlert").toInt(), 5, 100);
  if (server.hasArg("invert"))    ldrInvert    = (server.arg("invert") == "1" || server.arg("invert") == "true");
  if (server.hasArg("buzzer"))    buzzerEnabled = (server.arg("buzzer") == "1" || server.arg("buzzer") == "true");
  if (server.hasArg("toggleMute")) alertMuted = !alertMuted;

  sampleSensors();
  server.send(200, "application/json", buildWeatherJson());
}

// ===================== SETUP & LOOP =====================
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== IoT Weather Station (ESP32) ===");

  pinMode(ALERT_LED, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(STATUS_LED, OUTPUT);
  pinMode(LDR_PIN, INPUT);
  pinMode(RAIN_PIN, INPUT);
  analogReadResolution(12);

  dht.setup(DHT_PIN, DHTesp::DHT22);

  Wire.begin(OLED_SDA, OLED_SCL);
  if (display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    oledReady = true;
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(10, 22);
    display.println("IoT Weather Station");
    display.setCursor(22, 36);
    display.println("Connecting WiFi...");
    display.display();
  } else {
    Serial.println("OLED not detected at 0x3C (continuing in headless mode)");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 60) {
    delay(300);
    Serial.print(".");
    tries++;
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nConnected! Open http://" + WiFi.localIP().toString());
    digitalWrite(STATUS_LED, HIGH);
  } else {
    Serial.println("\nWiFi timed out. Check SSID/password.");
  }

  sampleSensors();
  pushHistory();
  lastSampleMs  = millis();
  lastHistoryMs = millis();

  server.on("/", handleRoot);
  server.on("/api/weather", handleWeather);
  server.on("/api/history", handleHistory);
  server.on("/api/config", handleConfig);
  server.on("/api/reset-minmax", handleResetMinMax);
  server.on("/api/export.csv", handleCsv);
  server.onNotFound([]() {
    server.send(404, "application/json", "{\"error\":\"not found\"}");
  });
  server.begin();
  Serial.println("HTTP dashboard server started on port 80");
}

void loop() {
  server.handleClient();

  unsigned long now = millis();
  if (now - lastSampleMs >= SAMPLE_INTERVAL_MS) {
    lastSampleMs = now;
    sampleSensors();
  }
  if (now - lastHistoryMs >= HISTORY_INTERVAL_MS) {
    lastHistoryMs = now;
    pushHistory();
  }

  // Non-blocking alert LED / buzzer indicator
  if (anyAlert) {
    if (now - lastBlinkMs >= 450) {
      lastBlinkMs = now;
      alertBlinkState = !alertBlinkState;
      digitalWrite(ALERT_LED, alertBlinkState ? HIGH : LOW);
      if (buzzerEnabled && !alertMuted && alertBlinkState) {
        tone(BUZZER_PIN, 2200, 120);
      } else {
        noTone(BUZZER_PIN);
      }
    }
  } else {
    alertBlinkState = false;
    alertMuted = false;
    digitalWrite(ALERT_LED, LOW);
    noTone(BUZZER_PIN);
  }
}
