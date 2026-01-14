

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <Updater.h>

// =========================
// PIN DEFINITIONS
// =========================
#define PIN_JOK            16
#define PIN_ALARM          14
#define PIN_STARTER        13
#define PIN_KONTAK         12
#define PIN_OPTIONAL        5
#define PIN_DETECT_KONTAK   4
#define PIN_BATTERY        A0

#define CLIENT_TIMEOUT     8000 // ms tanpa klien dekat

ESP8266WebServer server(80);

// =========================
// STATE & CONFIG
// =========================
String wifiSSID = "benalu v3.1";
String wifiPASS = "benalu14";
String ACCESS_KEY = "benalu04";

unsigned long alarmDuration = 5000;
unsigned long starterDuration = 3000;
unsigned long alarmInterval = 300;

bool alarmActive = false;
bool starterActive = false;
unsigned long alarmStartTime = 0;
unsigned long alarmLastToggle = 0;
unsigned long starterStartTime = 0;

String currentMode = "manual";
unsigned long lastPing = 0;
bool safeTriggered = false;
int lastKontakState = LOW;

// =========================
// FILE SYSTEM
// =========================
const char* WIFI_FILE    = "/wifi.json";
const char* MODE_FILE    = "/mode.json";
const char* KEY_FILE     = "/key.json";
const char* ALARM_FILE   = "/alarm.json";
const char* STARTER_FILE = "/starter.json";

// =========================
// UTIL FUNCTIONS
// =========================
float readBattery() {
  int raw = analogRead(PIN_BATTERY);
  float v_adc = (raw / 1023.0);
  return v_adc * 16.0;
}

bool checkAuth() {
  return server.hasArg("key") && server.arg("key") == ACCESS_KEY;
}

bool isClientNear() {
  return (millis() - lastPing) < CLIENT_TIMEOUT;
}

void saveJson(const char* path, DynamicJsonDocument& doc) {
  File f = LittleFS.open(path, "w");
  if(f){
    serializeJson(doc,f);
    f.close();
  }
}

// =========================
// SAVE CONFIG
// =========================
void saveMode(String m){
  DynamicJsonDocument d(32);
  d["mode"] = m;
  saveJson(MODE_FILE,d);
}

void saveAlarmDuration(unsigned long v){
  DynamicJsonDocument d(32);
  d["duration"] = v;
  saveJson(ALARM_FILE,d);
}

void saveStarterDuration(unsigned long v){
  DynamicJsonDocument d(32);
  d["duration"] = v;
  saveJson(STARTER_FILE,d);
}

// =========================
// LOAD CONFIG
// =========================
void loadConfigs(){
  LittleFS.begin();

  if(LittleFS.exists(ALARM_FILE)){
    File f = LittleFS.open(ALARM_FILE,"r");
    DynamicJsonDocument d(64);
    if(deserializeJson(d,f) == DeserializationError::Ok) alarmDuration = d["duration"] | 5000;
    f.close();
  }

  if(LittleFS.exists(STARTER_FILE)){
    File f = LittleFS.open(STARTER_FILE,"r");
    DynamicJsonDocument d(64);
    if(deserializeJson(d,f) == DeserializationError::Ok) starterDuration = d["duration"] | 3000;
    f.close();
  }

  if(LittleFS.exists(MODE_FILE)){
    File f = LittleFS.open(MODE_FILE,"r");
    DynamicJsonDocument d(64);
    if(deserializeJson(d,f) == DeserializationError::Ok) currentMode = d["mode"] | "manual";
    f.close();
  }
}

// =========================
// SIMPLE PIN CONTROL
// =========================
void handleSimplePin(uint8_t pin){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  if(server.hasArg("v")) digitalWrite(pin,server.arg("v").toInt());
  server.send(200,"text/plain",String(digitalRead(pin)));
}

void handleJok()    { handleSimplePin(PIN_JOK); }
void handleAlarm()  { handleSimplePin(PIN_ALARM); }
void handleKontak() { handleSimplePin(PIN_KONTAK); }

void handleStarter(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }

  if(server.hasArg("v")){
    digitalWrite(PIN_STARTER,server.arg("v").toInt());
    starterActive=false;
    server.send(200,"text/plain",String(digitalRead(PIN_STARTER)));
    return;
  }

  digitalWrite(PIN_STARTER,HIGH);
  starterStartTime=millis();
  starterActive=true;
  server.send(200,"text/plain","Starter ON");
}

// =========================
// SENSOR
// =========================
void handleDetectKontak(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  server.send(200,"text/plain",String(digitalRead(PIN_DETECT_KONTAK)));
}

void handleBattery(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  server.send(200,"text/plain",String(readBattery(),2));
}

// =========================
// MODE
// =========================
void handleSetMode(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  if(!server.hasArg("m")){ server.send(400,"text/plain","Missing mode"); return; }

  String m = server.arg("m");
  if(m!="manual" && m!="parkir" && m!="aman"){ server.send(400,"text/plain","Invalid mode"); return; }

  saveMode(m);
  currentMode = m;
  server.send(200,"application/json","{\"mode\":\""+m+"\",\"status\":\"ok\"}");
}

// =========================
// PING
// =========================
void handlePing(){ lastPing=millis(); server.send(200,"text/plain","OK"); }

// =========================
// OTA
// =========================
void handleOTA() {
  HTTPUpload &upload = server.upload();
  if(upload.status == UPLOAD_FILE_START){
    uint32_t maxSketchSpace = (ESP.getFreeSketchSpace() - 0x1000) & 0xFFFFF000;
    if(!Update.begin(maxSketchSpace)) Update.printError(Serial);
  } else if(upload.status == UPLOAD_FILE_WRITE){
    if(Update.write(upload.buf, upload.currentSize)!=upload.currentSize) Update.printError(Serial);
  } else if(upload.status == UPLOAD_FILE_END){
    if(Update.end(true)){ delay(300); ESP.restart(); }
    else Update.printError(Serial);
  }
}

void handleOTAStart(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  if(currentMode!="manual"){ server.send(403,"text/plain","OTA disabled in this mode"); return; }
  server.send(200,"text/plain","OTA Start");
}

// =========================
// WEB INTERFACE
// =========================
void handleWebInterface(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }

  String html=R"rawliteral(
  <!DOCTYPE html>
  <html>
  <head>
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>Benalu V3.1 Control</title>
  </head>
  <body>
  <h2>Benalu V3.1 Full Control</h2>
  <h3>Pin Control</h3>
  <button onclick="togglePin('jok')">Toggle Jok</button>
  <button onclick="togglePin('alarm')">Toggle Alarm</button>
  <button onclick="togglePin('kontak')">Toggle Kontak</button>
  <button onclick="togglePin('starter')">Pulse Starter</button>
  <h3>Durasi</h3>
  <p>Alarm (ms): <span id="alarmVal"></span></p>
  <input type="range" min="100" max="60000" id="alarmRange" oninput="updateAlarm(this.value)">
  <p>Starter (ms): <span id="starterVal"></span></p>
  <input type="range" min="100" max="60000" id="starterRange" oninput="updateStarter(this.value)">
  <h3>Status Sensor</h3>
  <p>DetectKontak: <span id="kontakStatus"></span></p>
  <p>Battery: <span id="batteryVal"></span></p>
  <script>
  const key=')rawliteral"+ACCESS_KEY+R"rawliteral(';

  async function togglePin(pin){ await fetch('/'+pin+'?key='+key); }

  async function fetchDurations(){
    let r=await fetch('/getDurations?key='+key);
    let d=await r.json();
    document.getElementById('alarmRange').value=d.alarm;
    document.getElementById('alarmVal').innerText=d.alarm;
    document.getElementById('starterRange').value=d.starter;
    document.getElementById('starterVal').innerText=d.starter;
  }

  async function updateAlarm(v){ await fetch('/setAlarmDuration?key='+key+'&v='+v); document.getElementById('alarmVal').innerText=v; }
  async function updateStarter(v){ await fetch('/setStarterDuration?key='+key+'&v='+v); document.getElementById('starterVal').innerText=v; }

  async function fetchStatus(){
    let s1=await fetch('/detectKontak?key='+key);
    document.getElementById('kontakStatus').innerText=await s1.text();
    let s2=await fetch('/battery?key='+key);
    document.getElementById('batteryVal').innerText=await s2.text();
  }

  setInterval(fetchStatus,1000);
  fetchDurations();
  fetchStatus();
  </script>
  </body>
  </html>
  )rawliteral";

  server.send(200,"text/html",html);
}

// =========================
// GET DURATIONS
// =========================
void handleGetDurations(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  server.send(200,"application/json","{\"alarm\":"+String(alarmDuration)+",\"starter\":"+String(starterDuration)+"}");
}

// =========================
// SET DURASI VIA URL
// =========================
void handleSetAlarmDuration(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  if(!server.hasArg("v")){ server.send(400,"text/plain","Missing value"); return; }
  unsigned long v = server.arg("v").toInt();
  if(v<100 || v>60000){ server.send(400,"text/plain","Invalid"); return; }
  alarmDuration = v;
  saveAlarmDuration(v);
  server.send(200,"application/json","{\"alarmDuration\":"+String(v)+"}");
}

void handleSetStarterDuration(){
  if(!checkAuth()){ server.send(403,"text/plain","Forbidden"); return; }
  if(!server.hasArg("v")){ server.send(400,"text/plain","Missing value"); return; }
  unsigned long v = server.arg("v").toInt();
  if(v<100 || v>60000){ server.send(400,"text/plain","Invalid"); return; }
  starterDuration = v;
  saveStarterDuration(v);
  server.send(200,"application/json","{\"starterDuration\":"+String(v)+"}");
}

// =========================
// SETUP
// =========================
void setup(){
  pinMode(PIN_JOK,OUTPUT);
  pinMode(PIN_ALARM,OUTPUT);
  pinMode(PIN_STARTER,OUTPUT);
  pinMode(PIN_KONTAK,OUTPUT);
  pinMode(PIN_OPTIONAL,OUTPUT);
  pinMode(PIN_DETECT_KONTAK,INPUT);

  digitalWrite(PIN_JOK,LOW);
  digitalWrite(PIN_ALARM,LOW);
  digitalWrite(PIN_STARTER,LOW);
  digitalWrite(PIN_KONTAK,LOW);
  digitalWrite(PIN_OPTIONAL,LOW);

  loadConfigs();

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(IPAddress(192,168,4,14),IPAddress(192,168,4,14),IPAddress(255,255,255,0));
  WiFi.softAP(wifiSSID.c_str(),wifiPASS.c_str());

  // =========================
  // API ENDPOINTS
  // =========================
  server.on("/jok",handleJok);
  server.on("/alarm",handleAlarm);
  server.on("/starter",handleStarter);
  server.on("/kontak",handleKontak);
  server.on("/detectKontak",handleDetectKontak);
  server.on("/battery",handleBattery);
  server.on("/setmode",handleSetMode);
  server.on("/ping",handlePing);
  server.on("/ota",HTTP_POST,handleOTAStart,handleOTA);
  server.on("/setAlarmDuration",handleSetAlarmDuration);
  server.on("/setStarterDuration",handleSetStarterDuration);
  server.on("/getDurations",handleGetDurations);
  server.on("/",handleWebInterface);

  server.begin();
}

// =========================
// LOOP
// =========================
void loop(){
  unsigned long now=millis();

  // =========================
  // Mode Aman
  // =========================
  if(currentMode=="aman"){
    if(isClientNear()) safeTriggered=false;
    else if(!safeTriggered){
      digitalWrite(PIN_KONTAK,LOW);
      digitalWrite(PIN_STARTER,LOW);
      digitalWrite(PIN_JOK,LOW);
      alarmActive=true;
      alarmStartTime=now;
      alarmLastToggle=now;
      digitalWrite(PIN_ALARM,HIGH);
      safeTriggered=true;
    }
  }

  // =========================
  // Mode Parkir
  // =========================
  if(currentMode=="parkir"){
    int state=digitalRead(PIN_DETECT_KONTAK);
    if(!alarmActive && lastKontakState==LOW && state==HIGH){
      alarmActive=true;
      alarmStartTime=now;
      alarmLastToggle=now;
      digitalWrite(PIN_ALARM,HIGH);
    }
    lastKontakState=state;
  }

  // =========================
  // Alarm blink
  // =========================
  if(alarmActive){
    if(now-alarmStartTime>=alarmDuration){
      digitalWrite(PIN_ALARM,LOW);
      alarmActive=false;
    } else if(now-alarmLastToggle>=alarmInterval){
      alarmLastToggle=now;
      digitalWrite(PIN_ALARM,!digitalRead(PIN_ALARM));
    }
  }

  // =========================
  // Starter
  // =========================
  if(starterActive && now-starterStartTime>=starterDuration){
    digitalWrite(PIN_STARTER,LOW);
    starterActive=false;
  }

  digitalWrite(PIN_OPTIONAL,WiFi.softAPgetStationNum()>0?!digitalRead(PIN_OPTIONAL):LOW);

  server.handleClient();
}

// =========================
// =========================
// ENDPOINT RANGKUMAN
// =========================
// /jok                 -> toggle/read pin jok
// /alarm               -> toggle/read pin alarm
// /starter             -> toggle/pulse starter
// /kontak              -> toggle/read pin kontak
// /detectKontak        -> read sensor kontak
// /battery             -> read battery voltage
// /setmode?m=<mode>    -> set mode (manual/parkir/aman)
// /ping                -> update client ping
// /ota (POST)          -> upload firmware OTA
// /setAlarmDuration?v=<ms>   -> set alarm duration
// /setStarterDuration?v=<ms> -> set starter duration
// /getDurations        -> get alarm & starter durations
// /                    -> web interface