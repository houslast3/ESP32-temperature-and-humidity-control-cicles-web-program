#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME280.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>

#include "program.h"
#include "control.h"
#include "web_ui.h"

// Pinos sensores/atuadores
#define BME_SDA 21
#define BME_SCL 22
#define PIN_RELAY 14        // Lâmpada (calor)
#define PIN_HUMID 27        // Umidificador (toggle por pulso)
#define PIN_FAN_EXHAUST 26  // Ventilação: exaustor (reduz umidade/pressão)
#define PIN_FAN_PRESS 25    // Ventilação: pressurizador (aumenta pressão)

// Objetos globais
WebServer server(80);
Preferences prefs;
Adafruit_BME280 bme;
DNSServer dnsServer; bool dnsActive=false;

// Estado WiFi
String savedSsid, savedPass; // legado (migração para lista)
bool apActive = false;
unsigned long lastConnectedMs = 0;
char apName[32];
unsigned long lastReconnectTry = 0;

// Programa & controle
ProgramState prog;
Readings current;
Controller ctrl;


// Timers
unsigned long lastSensorRead = 0;
unsigned long lastMetricsPush = 0;
unsigned long lastTSPost = 0;
unsigned long lastPeriodicPulse = 0;

 
uint32_t settingPulseEveryMin = 10;
uint32_t settingPulseDurMs = 500;
float settingGlobalHumTarget = NAN;
float settingGlobalHumHyst = NAN;


// Config ThingSpeak
const char* TS_WRITE_API = "T1Z9IFKPE4CC352K";
const char* TS_HOST = "api.thingspeak.com";
const int TS_SSL_PORT = 443;
const char* TS_CHANNEL = "3093546"; // apenas informativo
// Prototypes
void setupWiFi();
void startAP();
void stopAP();
void checkConnectionWatchdog();
void restoreProgram();
void saveProgramToPrefs();
void saveWiFiCreds(const String &ssid, const String &pass);
void addWiFiCred(const String &ssid, const String &pass);
bool deleteWiFiCred(const String &ssid);
String getWiFiListJson();
bool tryConnectSavedOnce(unsigned long timeoutMs = 12000);
void pushThingSpeak();

// Helpers
bool isConnected() { return WiFi.status() == WL_CONNECTED; }

void setup() {
  Serial.begin(115200);
  delay(100);

  // Armazenamento
  prefs.begin("salina", false);

  // I2C + BME280
  Wire.begin(BME_SDA, BME_SCL);
  bool bmeOK = bme.begin(0x76);
  if (!bmeOK) bmeOK = bme.begin(0x77);

  // Pinos atuadores
  ctrl.begin(PIN_RELAY, PIN_HUMID, PIN_FAN_EXHAUST, PIN_FAN_PRESS);

  // Programa salvo (e auto-start)
  restoreProgram();

  // WiFi + servidor HTTP
  setupWiFi();

  // Rotas HTTP
  server.on("/", HTTP_GET, [](){ server.send(200, "text/html", INDEX_HTML); });
  server.on("/generate_204", HTTP_GET, [](){ server.sendHeader("Location", "/", true); server.send(302, "text/plain", ""); });
  server.on("/hotspot-detect.html", HTTP_GET, [](){ server.sendHeader("Location", "/", true); server.send(302, "text/plain", ""); });
  server.onNotFound([](){ server.sendHeader("Location", "/", true); server.send(302, "text/plain", ""); });
  server.on("/metrics", HTTP_GET, [](){
    StaticJsonDocument<512> d;
    d["connected"] = isConnected();
    d["temp"] = current.t;
    d["hum"] = current.h;
    d["pres"] = current.p;
    d["relay"] = ctrl.relayOn;
    d["humid"] = ctrl.humidOn;
    d["fan_ex"] = ctrl.fanExOn;
    d["fan_pr"] = ctrl.fanPrOn;
    d["running"] = prog.running;
    d["stepIdx"] = prog.idx;
    d["stepCount"] = prog.count;
    d["stepRemain_s"] = prog.running ? prog.stepRemainingSeconds() : 0;
    d["ip"] = WiFi.localIP().toString();
    d["ap"] = apActive;
    String out; serializeJson(d, out);
    server.send(200, "application/json", out);
  });

  server.on("/program", HTTP_GET, [](){
    String out; programToJson(prog, out);
    server.send(200, "application/json", out);
  });

  server.on("/program", HTTP_POST, [](){
    String body = server.hasArg("plain") ? server.arg("plain") : String();
    Serial.println("[/program] received body:");
    Serial.println(body);
    ProgramState np;
    if (!programFromJson(body, np)) { Serial.println("[/program] invalid json"); server.send(400, "text/plain", "invalid json"); return; }
    prog = np; prog.running = true; prog.idx = 0; prog.stepStart = millis();
    saveProgramToPrefs(); prefs.putBool("auto", true);
    Serial.printf("[/program] loaded: %d steps, repeat=%d\n", prog.count, prog.repeat);
    server.send(200, "text/plain", "program saved & started");
  });

  server.on("/start", HTTP_POST, [](){
    if (prog.count == 0) { server.send(400, "text/plain", "no program"); return; }
    prog.running = true; prog.idx = 0; prog.stepStart = millis();
    prefs.putBool("auto", true);
    Serial.println("[/start] program started");
    server.send(200, "text/plain", "started");
  });

  server.on("/stop", HTTP_POST, [](){
    prog.running = false;
    prefs.putBool("auto", false);
    Serial.println("[/stop] program stopped");
    server.send(200, "text/plain", "stopped");
  });

  settingPulseEveryMin = prefs.getUInt("pulse_every_min", settingPulseEveryMin);
  settingPulseDurMs = prefs.getUInt("pulse_dur_ms", settingPulseDurMs);
  settingGlobalHumTarget = prefs.getFloat("global_hum_target", settingGlobalHumTarget);
  settingGlobalHumHyst = prefs.getFloat("global_hum_hyst", settingGlobalHumHyst);

  server.on("/settings", HTTP_GET, [](){
    StaticJsonDocument<256> d;
    d["pulseEveryMin"] = prefs.getUInt("pulse_every_min", settingPulseEveryMin);
    d["pulseDurMs"] = prefs.getUInt("pulse_dur_ms", settingPulseDurMs);
    d["globalHumTarget"] = prefs.getFloat("global_hum_target", settingGlobalHumTarget);
    d["globalHumHyst"] = prefs.getFloat("global_hum_hyst", settingGlobalHumHyst);
    String out; serializeJson(d, out);
    server.send(200, "application/json", out);
  });

  server.on("/settings", HTTP_POST, [](){
    String body = server.hasArg("plain") ? server.arg("plain") : String();
    StaticJsonDocument<256> d;
    DeserializationError e = deserializeJson(d, body);
    if (e) { server.send(400, "text/plain", "invalid json"); return; }
    if (d.containsKey("pulseEveryMin")) {
      uint32_t v = d["pulseEveryMin"].as<uint32_t>();
      if (v == 0) v = 1;
      settingPulseEveryMin = v;
      prefs.putUInt("pulse_every_min", v);
    }
    if (d.containsKey("pulseDurMs")) {
      uint32_t v = d["pulseDurMs"].as<uint32_t>();
      if (v < 50) v = 50;
      if (v > 5000) v = 5000;
      settingPulseDurMs = v;
      prefs.putUInt("pulse_dur_ms", v);
    }
    if (d.containsKey("globalHumTarget")) {
      float v = d["globalHumTarget"].as<float>();
      settingGlobalHumTarget = v;
      prefs.putFloat("global_hum_target", v);
    }
    if (d.containsKey("globalHumHyst")) {
      float v = d["globalHumHyst"].as<float>();
      settingGlobalHumHyst = v;
      prefs.putFloat("global_hum_hyst", v);
    }
    server.send(200, "text/plain", "saved");
  });

  // Portal WiFi e APIs
  server.on("/wifi", HTTP_GET, [](){ server.send(200, "text/html", WIFI_HTML); });
  // Listar redes salvas
  server.on("/wifi/saved", HTTP_GET, [](){
    String out = getWiFiListJson();
    server.send(200, "application/json", out);
  });
  // Escanear redes disponíveis
  server.on("/wifi/scan", HTTP_GET, [](){
    int n = WiFi.scanNetworks();
    DynamicJsonDocument doc(1024);
    JsonArray arr = doc.to<JsonArray>();
    for (int i=0;i<n;i++){
      JsonObject o = arr.createNestedObject();
      o["ssid"] = WiFi.SSID(i);
      o["rssi"] = WiFi.RSSI(i);
      o["enc"] = (int)WiFi.encryptionType(i);
    }
    String out; serializeJson(arr, out);
    server.send(200, "application/json", out);
  });
  // Adicionar rede salva
  server.on("/wifi/add", HTTP_POST, [](){
    if (!server.hasArg("ssid") || !server.hasArg("pass")) { server.send(400, "text/plain", "ssid/pass required"); return; }
    String s = server.arg("ssid"); String p = server.arg("pass");
    addWiFiCred(s, p);
    server.send(200, "text/plain", "saved");
  });
  // Remover rede salva
  server.on("/wifi/delete", HTTP_POST, [](){
    if (!server.hasArg("ssid")) { server.send(400, "text/plain", "ssid required"); return; }
    String s = server.arg("ssid");
    bool ok = deleteWiFiCred(s);
    server.send(ok?200:404, "text/plain", ok?"deleted":"not found");
  });

  server.begin();

  Serial.println("Ready");
}

void loop() {
  server.handleClient();
  if (apActive && dnsActive) dnsServer.processNextRequest();
  checkConnectionWatchdog();

  // Sensores a cada 1s
  unsigned long now = millis();
  if (now - lastSensorRead > 1000) {
    lastSensorRead = now;
    current.t = bme.readTemperature();
    current.h = bme.readHumidity();
    current.p = bme.readPressure() / 100.0f; // hPa
  }

  // ThingSpeak push every 16s (requires WiFi STA connected)
  if (isConnected() && now - lastTSPost >= 16000UL) { lastTSPost = now; pushThingSpeak(); }
  if (settingPulseEveryMin > 0) {
    unsigned long intervalMs = (unsigned long)settingPulseEveryMin * 60000UL;
    if (now - lastPeriodicPulse >= intervalMs) {
      if (ctrl.canStartPulse(10000UL)) {
        ctrl.pulseHumid(settingPulseDurMs);
        lastPeriodicPulse = now;
      }
    }
  }
  // Executor do programa
  if (prog.running && prog.count > 0) {
    const Segment &s = prog.segs[prog.idx];
    // Controle simples com histerese
    ctrl.apply(current, s);

    if (now - prog.stepStart >= (unsigned long)s.dur_s * 1000UL) {
      prog.idx++;
      if (prog.idx >= prog.count) {
        if (prog.repeat) prog.idx = 0; else { prog.running = false; prefs.putBool("auto", false); }
    }
    prog.stepStart = now;
  }
  } else {
    Segment s;
    s.targetHumPct = settingGlobalHumTarget;
    s.humHystPct = settingGlobalHumHyst;
    ctrl.apply(current, s);
  }
}

void setupWiFi() {
  // Migra credenciais legadas (ssid/pass) para lista
  savedSsid = prefs.getString("ssid", "");
  savedPass = prefs.getString("pass", "");
  if (savedSsid.length() > 0) {
    addWiFiCred(savedSsid, savedPass);
    prefs.remove("ssid");
    prefs.remove("pass");
  }

  // Carrega lista de redes salvas
  String list = prefs.getString("wifi_list", "[]");
  DynamicJsonDocument doc(1024);
  DeserializationError err = deserializeJson(doc, list);
  if (err) { Serial.println("[WiFi] failed to parse saved list, starting AP"); startAP(); return; }
  JsonArray arr = doc.as<JsonArray>();
  if (arr.size() == 0) { Serial.println("[WiFi] no saved networks, starting AP"); startAP(); return; }

  // Sempre manter AP ativo
  startAP();
  WiFi.setAutoReconnect(true);

  WiFi.persistent(true);

  // Scan e escolhe melhor rede salva disponível
  int n = WiFi.scanNetworks();
  Serial.printf("[WiFi] Found %d networks\n", n);
  int bestRssi = -1000; String bestSsid; String bestPass;
  for (int i=0;i<n;i++){
    String ssidFound = WiFi.SSID(i);
    for (JsonVariant v : arr){
      String s = v["ssid"].as<String>();
      if (s == ssidFound){
        int rssi = WiFi.RSSI(i);
        if (rssi > bestRssi){ bestRssi = rssi; bestSsid = s; bestPass = v["pass"].as<String>(); }
      }
    }
  }
  bool ok=false;
  if (bestSsid.length()>0){
    Serial.printf("[WiFi] Connecting to '%s' (RSSI %d)\n", bestSsid.c_str(), bestRssi);
    WiFi.begin(bestSsid.c_str(), bestPass.c_str());
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) { delay(300); Serial.print("."); }
    Serial.println();
    ok = (WiFi.status() == WL_CONNECTED);
  }
  // tenta demais salvas em sequência se falhou ou nenhuma disponível
  if (!ok){
    for (JsonVariant v : arr){
      String s = v["ssid"].as<String>(); String p = v["pass"].as<String>();
      if (s == bestSsid) continue;
      Serial.printf("[WiFi] Trying saved '%s'...\n", s.c_str());
      WiFi.begin(s.c_str(), p.c_str());
      unsigned long t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) { delay(300); Serial.print("."); }
      Serial.println();
      if (WiFi.status() == WL_CONNECTED) { ok=true; break; }
    }
  }

  if (ok){
    lastConnectedMs = millis();
    IPAddress ip = WiFi.localIP();
    Serial.printf("Connected IP: %s\n", ip.toString().c_str());
    Serial.printf("Web available at: http://%s/\n", ip.toString().c_str());
  } else {
    Serial.println("[WiFi] No saved networks available or failed connect. AP active.");
  }
}

void startAP() {
  if (apActive) return;
  uint32_t chip = (uint32_t)ESP.getEfuseMac();
  snprintf(apName, sizeof(apName), "SALINA-SETUP-%04X", (unsigned)(chip & 0xFFFF));
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName, "12345678");
  IPAddress ip = WiFi.softAPIP();
  Serial.printf("AP %s @ %s\n", apName, ip.toString().c_str());
  Serial.printf("WiFi setup page: http://%s/\n", ip.toString().c_str());
  dnsServer.start(53, "*", ip);
  dnsActive = true;
  Serial.println("DNS captive portal started");
  apActive = true;
}

void stopAP() {
  if (!apActive) return;
  WiFi.softAPdisconnect(true);
  if (dnsActive) { dnsServer.stop(); dnsActive=false; Serial.println("DNS captive portal stopped"); }
  apActive = false;
}

void checkConnectionWatchdog() {
  if (isConnected()) {
    lastConnectedMs = millis();
    // AP permanece sempre ligado
  } else {
    // AP sempre ligado
    if (!apActive) startAP();
    unsigned long now = millis();
    // tenta reconectar à última rede
    if (now - lastReconnectTry > 10000UL) {
      lastReconnectTry = now;
      Serial.println("[WiFi] Reconnecting to last network...");
      WiFi.reconnect();
      // aguarda curto período
      unsigned long t0 = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - t0 < 4000) { delay(200); }
      if (WiFi.status() != WL_CONNECTED) {
        // tenta uma das salvas via scan
        tryConnectSavedOnce(12000);
      }
    }
  }
}

void restoreProgram() {
  String j = prefs.getString("prog", "");
  if (j.length() > 0) {
    ProgramState tmp;
    if (programFromJson(j, tmp)) {
      prog = tmp;
    }
  }
  if (prefs.getBool("auto", false)) {
    if (prog.count > 0) { prog.running = true; prog.idx = 0; prog.stepStart = millis(); }
  }
}

void saveProgramToPrefs() {
  String j; programToJson(prog, j);
  prefs.putString("prog", j);
}

void saveWiFiCreds(const String &ssid, const String &pass) {
  // legado: mantém compatibilidade chamando addWiFiCred
  addWiFiCred(ssid, pass);
}

// Lista salvas como JSON
String getWiFiListJson(){
  String s = prefs.getString("wifi_list", "[]");
  if (s.length()==0) s = "[]";
  return s;
}

// Tenta conectar a uma rede salva disponível (scan + tentativa)
bool tryConnectSavedOnce(unsigned long timeoutMs) {
  String list = prefs.getString("wifi_list", "[]");
  DynamicJsonDocument doc(1024);
  DeserializationError err = deserializeJson(doc, list);
  if (err) return false;
  JsonArray arr = doc.as<JsonArray>();
  if (arr.size()==0) return false;

  int n = WiFi.scanNetworks();
  int bestRssi = -1000; String bestSsid; String bestPass;
  for (int i=0;i<n;i++){
    String ssidFound = WiFi.SSID(i);
    for (JsonVariant v : arr){
      String s = v["ssid"].as<String>();
      if (s == ssidFound){
        int rssi = WiFi.RSSI(i);
        if (rssi > bestRssi){ bestRssi = rssi; bestSsid = s; bestPass = v["pass"].as<String>(); }
      }
    }
  }

  if (bestSsid.length()>0){
    Serial.printf("[WiFi] tryConnectSavedOnce => '%s'\n", bestSsid.c_str());
    WiFi.begin(bestSsid.c_str(), bestPass.c_str());
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) { delay(300); }
    return WiFi.status() == WL_CONNECTED;
  }

  // fallback: tentar cada salva por curto período
  for (JsonVariant v : arr){
    String s = v["ssid"].as<String>(); String p = v["pass"].as<String>();
    Serial.printf("[WiFi] fallback try '%s'\n", s.c_str());
    WiFi.begin(s.c_str(), p.c_str());
    unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 8000) { delay(300); }
    if (WiFi.status() == WL_CONNECTED) return true;
  }
  return false;
}

void addWiFiCred(const String &ssid, const String &pass){
  DynamicJsonDocument doc(1024);
  String s = prefs.getString("wifi_list", "[]");
  if (s.length()==0) s = "[]";
  deserializeJson(doc, s);
  JsonArray arr = doc.as<JsonArray>();
  // remove duplicata
  for (int i=0;i<arr.size();i++){
    JsonObject o = arr[i].as<JsonObject>();
    if (o["ssid"].as<String>() == ssid){ arr.remove(i); break; }
  }
  JsonObject o = arr.createNestedObject();
  o["ssid"] = ssid;
  o["pass"] = pass;
  String out; serializeJson(arr, out);
  prefs.putString("wifi_list", out);
  Serial.printf("[WiFi] saved '%s' (list size=%d)\n", ssid.c_str(), arr.size());
}

bool deleteWiFiCred(const String &ssid){
  DynamicJsonDocument doc(1024);
  String s = prefs.getString("wifi_list", "[]");
  if (s.length()==0) s = "[]";
  deserializeJson(doc, s);
  JsonArray arr = doc.as<JsonArray>();
  bool removed=false;
  for (int i=0;i<arr.size();i++){
    if (arr[i]["ssid"].as<String>() == ssid){ arr.remove(i); removed=true; break; }
  }
  if (removed){ String out; serializeJson(arr, out); prefs.putString("wifi_list", out); }
  Serial.printf("[WiFi] delete '%s' => %d (list size=%d)\n", ssid.c_str(), removed?1:0, arr.size());
  return removed;
}

void pushThingSpeak() {
  // Envia dados para ThingSpeak via HTTPS usando WiFiClientSecure sem libs adicionais
  if (!isConnected()) return;
  WiFiClientSecure client;
  client.setInsecure(); // evita necessidade de certificado
  if (!client.connect(TS_HOST, TS_SSL_PORT)) {
    Serial.println("[ThingSpeak] Falha ao conectar");
    return;
  }
  String url = String("/update?api_key=") + TS_WRITE_API +
               "&field1=" + String(current.t, 2) +
               "&field2=" + String(current.h, 2) +
               "&field3=" + String(current.p, 2);
  // HTTP GET
  client.println(String("GET ") + url + " HTTP/1.1");
  client.println(String("Host: ") + TS_HOST);
  client.println("User-Agent: ESP32-Salina");
  client.println("Connection: close");
  client.println();
  // Ler resposta (opcional)
  unsigned long t0 = millis();
  String statusLine;
  while (client.connected() && millis() - t0 < 3000) {
    if (client.available()) {
      statusLine = client.readStringUntil('\n');
      break; // primeira linha contém o status
    }
    delay(10);
  }
  client.stop();
  Serial.printf("[ThingSpeak] Enviado: T=%.2f H=%.2f P=%.2f | %s\n", current.t, current.h, current.p, statusLine.c_str());
}

