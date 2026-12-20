#!/usr/bin/env python3
"""
Local Python HTTP simulator for IoT Weather Station (ESP32).
Mirrors the exact REST API endpoints exposed by iot_weather_station.ino.

Usage:
    python simulator/server.py
Then open http://localhost:8081 in your browser.
"""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse
import json
import math
import threading
import time

PORT = 8081
START_TIME = time.monotonic()
LOCK = threading.Lock()
HTML_PATH = Path(__file__).with_name("index.html")

STATE = {
    "tempC": 27.5,
    "humidity": 62.0,
    "ldrRaw": 900,
    "rainRaw": 120,
    "minTempC": 27.5,
    "maxTempC": 27.5,
    "minHum": 62.0,
    "maxHum": 62.0,
    "tempAlertC": 35.0,
    "humAlertPct": 85.0,
    "rainAlertPct": 60,
    "ldrInvert": True,
    "buzzerEnabled": True,
    "alertMuted": False,
    "history": [
        {"t": 0, "tempC": 26.2, "humidity": 58.0, "lightPct": 78, "rainPct": 3},
        {"t": 10, "tempC": 26.8, "humidity": 60.0, "lightPct": 78, "rainPct": 3},
        {"t": 20, "tempC": 27.5, "humidity": 62.0, "lightPct": 78, "rainPct": 3},
    ],
}


def uptime_sec() -> int:
    return int(time.monotonic() - START_TIME)


def heat_index_c(temp_c: float, rh: float) -> float:
    tf = temp_c * 1.8 + 32.0
    hi_f = 0.5 * (tf + 61.0 + ((tf - 68.0) * 1.2) + (rh * 0.094))
    if hi_f >= 80.0:
        hi_f = (
            -42.379
            + 2.04901523 * tf
            + 10.14333127 * rh
            - 0.22475541 * tf * rh
            - 0.00683783 * tf * tf
            - 0.05481717 * rh * rh
            + 0.00122874 * tf * tf * rh
            + 0.00085282 * tf * rh * rh
            - 0.00000199 * tf * tf * rh * rh
        )
    return (hi_f - 32.0) / 1.8


def dew_point_c(temp_c: float, rh: float) -> float:
    safe_rh = max(1.0, min(100.0, rh))
    a, b = 17.625, 243.04
    alpha = math.log(safe_rh / 100.0) + (a * temp_c) / (b + temp_c)
    return (b * alpha) / (a - alpha)


def classify(t: float, h: float, light_pct: int, rain_pct: int) -> str:
    if rain_pct >= STATE["rainAlertPct"]:
        return "Heavy Rain"
    if rain_pct >= 25:
        return "Light Rain"
    if t >= STATE["tempAlertC"]:
        return "Heat Alert"
    if t >= 30.0 and h >= 70.0:
        return "Hot & Humid"
    if t >= 30.0:
        return "Hot & Dry"
    if t <= 15.0:
        return "Cool"
    if light_pct < 25:
        return "Clear Night"
    if h >= STATE["humAlertPct"]:
        return "Very Humid"
    return "Sunny & Comfortable"


def build_weather() -> dict:
    ldr = STATE["ldrRaw"]
    eff_light = (4095 - ldr) if STATE["ldrInvert"] else ldr
    light_pct = max(0, min(100, round((eff_light / 4095) * 100)))
    rain_pct = max(0, min(100, round((STATE["rainRaw"] / 4095) * 100)))
    t, h = STATE["tempC"], STATE["humidity"]
    hi_c = heat_index_c(t, h)
    dp_c = dew_point_c(t, h)
    a_temp = t >= STATE["tempAlertC"]
    a_hum = h >= STATE["humAlertPct"]
    a_rain = rain_pct >= STATE["rainAlertPct"]
    any_alert = a_temp or a_hum or a_rain
    if not any_alert:
        STATE["alertMuted"] = False

    return {
        "uptimeSec": uptime_sec(),
        "ip": f"127.0.0.1:{PORT}",
        "rssi": -46,
        "sensorValid": True,
        "tempC": round(t, 1),
        "tempF": round(t * 1.8 + 32.0, 1),
        "humidity": round(h, 1),
        "heatIndexC": round(hi_c, 1),
        "dewPointC": round(dp_c, 1),
        "ldrRaw": ldr,
        "lightPct": light_pct,
        "rainRaw": STATE["rainRaw"],
        "rainPct": rain_pct,
        "condition": classify(t, h, light_pct, rain_pct),
        "minTempC": round(STATE["minTempC"], 1),
        "maxTempC": round(STATE["maxTempC"], 1),
        "minHum": round(STATE["minHum"], 1),
        "maxHum": round(STATE["maxHum"], 1),
        "alerts": {
            "any": any_alert,
            "temp": a_temp,
            "humidity": a_hum,
            "rain": a_rain,
            "muted": STATE["alertMuted"],
        },
        "config": {
            "tempAlertC": round(STATE["tempAlertC"], 1),
            "humAlertPct": round(STATE["humAlertPct"], 1),
            "rainAlertPct": STATE["rainAlertPct"],
            "ldrInvert": STATE["ldrInvert"],
            "buzzerEnabled": STATE["buzzerEnabled"],
        },
    }


def build_csv() -> str:
    lines = ["uptime_sec,temp_c,humidity_pct,light_pct,rain_pct"]
    for s in STATE["history"]:
        lines.append(f"{s['t']},{s['tempC']},{s['humidity']},{s['lightPct']},{s['rainPct']}")
    return "\n".join(lines) + "\n"


def first(qs: dict, key: str, default: str = "") -> str:
    vals = qs.get(key)
    return vals[0] if vals else default


def clamp_float(raw: str, lo: float, hi: float, fallback: float) -> float:
    try:
        return max(lo, min(hi, float(raw)))
    except ValueError:
        return fallback


def clamp_int(raw: str, lo: int, hi: int, fallback: int) -> int:
    try:
        return max(lo, min(hi, int(raw)))
    except ValueError:
        return fallback


class Handler(BaseHTTPRequestHandler):
    def send_json(self, payload: dict, status: int = 200) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        qs = parse_qs(parsed.query)
        path = parsed.path

        if path == "/":
            body = HTML_PATH.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return

        with LOCK:
            if path == "/api/weather":
                self.send_json(build_weather())
                return

            if path == "/api/history":
                self.send_json({"samples": list(STATE["history"])})
                return

            if path == "/api/export.csv":
                body = build_csv().encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/csv; charset=utf-8")
                self.send_header("Content-Disposition", "attachment; filename=weather_history.csv")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return

            if path == "/api/reset-minmax":
                STATE["minTempC"] = STATE["maxTempC"] = STATE["tempC"]
                STATE["minHum"] = STATE["maxHum"] = STATE["humidity"]
                self.send_json(build_weather())
                return

            if path == "/api/config":
                if "tempAlert" in qs:
                    STATE["tempAlertC"] = clamp_float(first(qs, "tempAlert"), -20.0, 80.0, STATE["tempAlertC"])
                if "humAlert" in qs:
                    STATE["humAlertPct"] = clamp_float(first(qs, "humAlert"), 10.0, 100.0, STATE["humAlertPct"])
                if "rainAlert" in qs:
                    STATE["rainAlertPct"] = clamp_int(first(qs, "rainAlert"), 5, 100, STATE["rainAlertPct"])
                if "invert" in qs:
                    STATE["ldrInvert"] = first(qs, "invert") in ("1", "true")
                if "buzzer" in qs:
                    STATE["buzzerEnabled"] = first(qs, "buzzer") in ("1", "true")
                if "toggleMute" in qs:
                    STATE["alertMuted"] = not STATE["alertMuted"]
                if "temp" in qs:
                    STATE["tempC"] = clamp_float(first(qs, "temp"), -40.0, 80.0, STATE["tempC"])
                    STATE["minTempC"] = min(STATE["minTempC"], STATE["tempC"])
                    STATE["maxTempC"] = max(STATE["maxTempC"], STATE["tempC"])
                if "humidity" in qs:
                    STATE["humidity"] = clamp_float(first(qs, "humidity"), 0.0, 100.0, STATE["humidity"])
                    STATE["minHum"] = min(STATE["minHum"], STATE["humidity"])
                    STATE["maxHum"] = max(STATE["maxHum"], STATE["humidity"])
                if "ldr" in qs:
                    STATE["ldrRaw"] = clamp_int(first(qs, "ldr"), 0, 4095, STATE["ldrRaw"])
                if "rain" in qs:
                    STATE["rainRaw"] = clamp_int(first(qs, "rain"), 0, 4095, STATE["rainRaw"])
                w = build_weather()
                STATE["history"].append(
                    {"t": w["uptimeSec"], "tempC": w["tempC"], "humidity": w["humidity"], "lightPct": w["lightPct"], "rainPct": w["rainPct"]}
                )
                del STATE["history"][:-30]
                self.send_json(w)
                return

        self.send_json({"error": "not found"}, 404)

    def log_message(self, format: str, *args) -> None:
        return


def main() -> None:
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print(f"IoT Weather Station simulator running at http://localhost:{PORT}")
    print("Press Ctrl+C to stop.")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nSimulator stopped.")
        server.server_close()


if __name__ == "__main__":
    main()
