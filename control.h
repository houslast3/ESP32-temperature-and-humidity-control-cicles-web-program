#pragma once
#include <Arduino.h>
#include "program.h"

struct Readings {
  float t = NAN;
  float h = NAN;
  float p = NAN;
};

struct Controller {
  int pinRelay, pinHumid, pinFanEx, pinFanPr;
  bool relayOn=false, humidOn=false, fanExOn=false, fanPrOn=false;
  unsigned long lastHumidPulse=0;
  bool humidPulseActive=false;
  unsigned long humidPulseEnd=0;
  unsigned long adaptivePulseMs=1000;
  unsigned long lastAdjustCheck=0;
  float lastHumForAdjust=NAN;

  void begin(int r,int h,int fx,int fp){
    pinRelay=r; pinHumid=h; pinFanEx=fx; pinFanPr=fp;
    pinMode(pinRelay, OUTPUT);
    pinMode(pinHumid, OUTPUT);
    pinMode(pinFanEx, OUTPUT);
    pinMode(pinFanPr, OUTPUT);
    digitalWrite(pinRelay, HIGH);
    digitalWrite(pinHumid, HIGH);
    digitalWrite(pinFanEx, LOW);
    digitalWrite(pinFanPr, LOW);
  }

  void setRelay(bool on){ relayOn=on; digitalWrite(pinRelay, on?LOW:HIGH); }
  void setFanEx(bool on){ fanExOn=on; digitalWrite(pinFanEx, on?LOW:HIGH); }
  void setFanPr(bool on){ fanPrOn=on; digitalWrite(pinFanPr, on?HIGH:LOW); }

  void setHumid(bool on){ humidOn=on; digitalWrite(pinHumid, on?LOW:HIGH); }
  void ensureHumid(bool want){
    if (want != humidOn) setHumid(want);
  }

  void startAdaptiveTracking(float preHum){
    lastAdjustCheck=millis();
    lastHumForAdjust=preHum;
  }

  bool canStartPulse(unsigned long cooldownMs){
    unsigned long now = millis();
    if (humidPulseActive) return false;
    if (humidPulseEnd == 0) return true;
    return now - humidPulseEnd >= cooldownMs;
  }

  void pulseHumid(unsigned long ms){
    unsigned long now = millis();
    if (humidPulseActive) return;
    lastHumidPulse = now;
    humidPulseEnd = now + ms;
    humidPulseActive = true;
    setHumid(true);
  }

  void apply(const Readings &r, const Segment &s){
    unsigned long now = millis();
    if (humidPulseActive){
      if (now < humidPulseEnd){
        setHumid(true);
      } else {
        humidPulseActive=false;
        setHumid(false);
      }
    }
    if (!isnan(s.targetHumPct) && !isnan(r.h)){
      if (lastAdjustCheck == 0){ lastAdjustCheck = now; lastHumForAdjust = r.h; }
      else if (now - lastAdjustCheck >= 10000UL){
        const float distBefore = fabs(lastHumForAdjust - s.targetHumPct);
        const float distNow = fabs(r.h - s.targetHumPct);
        const float improvement = distBefore - distNow;
        if (distNow <= (!isnan(s.humHystPct) ? s.humHystPct : 5.0f)){
          adaptivePulseMs = 1000;
        } else {
          if (improvement < 0.5f){
            unsigned long ms = adaptivePulseMs + 500UL; if (ms > 5000UL) ms = 5000UL; adaptivePulseMs = ms;
          } else if (improvement >= 2.0f){
            unsigned long base = 1000UL; unsigned long ms = adaptivePulseMs >= base ? adaptivePulseMs - 500UL : adaptivePulseMs - 500UL; if (ms < 500UL) ms = 500UL; adaptivePulseMs = ms;
          } else {
            if (distNow < distBefore){ unsigned long ms = adaptivePulseMs; if (ms > 1000UL) { ms -= 500UL; if (ms < 1000UL) ms = 1000UL; } adaptivePulseMs = ms; }
          }
        }
        lastAdjustCheck = now; lastHumForAdjust = r.h;
      }
    }
    const float dT = !isnan(s.tempHystC) ? s.tempHystC : 0.5f; // °C
    const float dH = !isnan(s.humHystPct) ? s.humHystPct : 5.0f; // %
    const float dP = 1.0f; // hPa (fixo)

    // Temperatura -> lâmpada (ativo-LOW)
    if (!isnan(s.targetTempC) && !isnan(r.t)){
      if (r.t < s.targetTempC - dT) setRelay(true);
      else if (r.t > s.targetTempC + dT) setRelay(false);
    }

    if (!isnan(s.targetHumPct) && !isnan(r.h)){
      if (r.h < s.targetHumPct - dH) {
        if (canStartPulse(10000UL)) {
          unsigned long ms = adaptivePulseMs; if (ms < 500UL) ms = 500UL; if (ms > 5000UL) ms = 5000UL; pulseHumid(ms);
        }
      } else if (r.h > s.targetHumPct + dH) {
        if (!humidPulseActive) ensureHumid(false);
        adaptivePulseMs = 1000;
      }
    }

    // Exaustor por umidade máxima (manual por threshold)
    bool fanExWant = false;
    if (!isnan(s.exhaustHumMaxPct) && !isnan(r.h)){
      fanExWant = (r.h > s.exhaustHumMaxPct);
    }

    // Pressão -> ventiladores; combina com exaustor por umidade
    if (!isnan(s.targetPres_hPa) && !isnan(r.p)){
      if (r.p < s.targetPres_hPa - dP){
        setFanPr(true); // aumentar pressão
        // só desligar exaustor se umidade não exigir
        if (!fanExWant) fanExWant = false;
      } else if (r.p > s.targetPres_hPa + dP){
        setFanPr(false);
        fanExWant = true; // reduzir pressão
      } else {
        // dentro da banda
        setFanPr(false);
        // manter exaustor conforme umidade
      }
    }

    setFanEx(fanExWant);
  }
};
