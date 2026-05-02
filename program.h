#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

struct Segment {
  // Alvos
  float targetTempC = NAN;
  float targetHumPct = NAN;
  float targetPres_hPa = NAN;
  // Histereses configuráveis
  float tempHystC = NAN;      // banda ± da temperatura
  float humHystPct = NAN;     // banda ± da umidade
  // Exaustor por umidade máxima
  float exhaustHumMaxPct = NAN;
  // Duração
  uint32_t dur_s = 0;
};

struct ProgramState {
  Segment segs[16];
  uint8_t count = 0;
  bool repeat = true;

  // Execução
  bool running = false;
  uint8_t idx = 0;
  unsigned long stepStart = 0;

  unsigned long stepRemainingSeconds() const {
    if (!running || count == 0) return 0;
    const Segment &s = segs[idx];
    unsigned long elapsed = (millis() - stepStart) / 1000UL;
    if (elapsed >= s.dur_s) return 0;
    return s.dur_s - elapsed;
  }
};

inline void programToJson(const ProgramState &p, String &out) {
  StaticJsonDocument<1024> d;
  d["count"] = p.count;
  d["repeat"] = p.repeat;
  JsonArray a = d.createNestedArray("steps");
  for (uint8_t i=0;i<p.count;i++) {
    JsonObject o = a.createNestedObject();
    const Segment &s = p.segs[i];
    if (!isnan(s.targetTempC)) o["tempC"] = s.targetTempC;
    if (!isnan(s.tempHystC)) o["tempHystC"] = s.tempHystC;
    if (!isnan(s.targetHumPct)) o["humPct"] = s.targetHumPct;
    if (!isnan(s.humHystPct)) o["humHystPct"] = s.humHystPct;
    if (!isnan(s.exhaustHumMaxPct)) o["humExMax"] = s.exhaustHumMaxPct;
    if (!isnan(s.targetPres_hPa)) o["pres_hPa"] = s.targetPres_hPa;
    o["dur_s"] = s.dur_s;
  }
  serializeJson(d, out);
}

inline bool programFromJson(const String &body, ProgramState &out) {
  StaticJsonDocument<2048> d;
  DeserializationError e = deserializeJson(d, body);
  if (e) return false;
  JsonArray steps = d["steps"]; if (steps.isNull()) return false;
  out.count = 0;
  out.repeat = d["repeat"].isNull() ? true : d["repeat"].as<bool>();
  for (JsonObject s : steps) {
    if (out.count >= 16) break;
    Segment seg;
    seg.targetTempC = s.containsKey("tempC") ? s["tempC"].as<float>() : NAN;
    seg.tempHystC = s.containsKey("tempHystC") ? s["tempHystC"].as<float>() : NAN;
    seg.targetHumPct = s.containsKey("humPct") ? s["humPct"].as<float>() : NAN;
    seg.humHystPct = s.containsKey("humHystPct") ? s["humHystPct"].as<float>() : NAN;
    seg.exhaustHumMaxPct = s.containsKey("humExMax") ? s["humExMax"].as<float>() : NAN;
    seg.targetPres_hPa = s.containsKey("pres_hPa") ? s["pres_hPa"].as<float>() : NAN;
    if (!s.containsKey("dur_s")) return false;
    seg.dur_s = s["dur_s"].as<uint32_t>();
    out.segs[out.count++] = seg;
  }
  return out.count > 0;
}
