#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHTesp.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <time.h>

// CAU HINH 
const char* WIFI_SSID   = "Wokwi-GUEST";
const char* WIFI_PASS   = "";
const char* MQTT_HOST   = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
#define TOPIC_BASE "tkhtnhung/hieu/lab2_smartuni"

const char* T_STATUS = TOPIC_BASE "/status";      // ESP32 -> dashboard (JSON, 2s/lan)
const char* T_ATTEND = TOPIC_BASE "/attendance";  // ESP32 -> dashboard (moi lan quet)
const char* T_ALERT  = TOPIC_BASE "/alert";       // ESP32 -> dashboard (canh bao)
const char* T_ONLINE = TOPIC_BASE "/online";      // retained "1"/"0" (LWT)
const char* T_CMD    = TOPIC_BASE "/cmd";         // dashboard -> ESP32

// CHAN GPIO 
// Cam bien
#define PIN_DHT        15   // DHT22 phong hop
#define PIN_CUR_PROJ   34   // ACS712 may chieu (Wokwi: bien tro)
#define PIN_CUR_AC     35   // ACS712 dieu hoa  (Wokwi: bien tro)
#define PIN_LDR        32   // Quang tro (AO)
#define PIN_PIR        27   // PIR phong hop
#define PIN_TRIG        5   // HC-SR04 be nuoc KTX
#define PIN_ECHO       18
// Diem danh (mo phong cam bien van tay)
#define PIN_FP1         4   // Van tay ID 1
#define PIN_FP2        16   // Van tay ID 2
#define PIN_FP3        17   // Van tay chua dang ky
#define PIN_BUZZER     14
// Relay (muc HIGH = dong relay = bat tai)
#define RL_PROJ        23   // May chieu phong hop
#define RL_AC          19   // Dieu hoa phong hop
#define RL_LIGHT       26   // Den phong hop / hanh lang
#define RL_DORM_LIGHT  25   // Den phong KTX
#define RL_DORM_FAN    33   // Quat phong KTX
#define RL_PUMP        13   // Bom nuoc KTX

// THAM SO 
const float  MAINS_V        = 220.0;   // Dien ap luoi (V)
const float  MAX_CURRENT_A  = 10.0;    // Thang do mo phong (A)
const float  OVERLOAD_A     = 8.0;     // Nguong qua tai -> cat relay
const float  DARK_LUX       = 200.0;   // Duoi nguong nay coi la toi
const uint32_t LIGHT_HOLD_MS = 15000;  // Giu den sau lan cuoi phat hien nguoi (demo: 15s)
const uint32_t EMPTY_OFF_MS  = 30000;  // Phong trong qua thoi gian nay -> tat thiet bi (demo: 30s)
const float  TANK_HEIGHT_CM = 200.0;   // Chieu cao be nuoc
const float  PUMP_ON_LEVEL  = 20.0;    // % -> bat bom
const float  PUMP_OFF_LEVEL = 95.0;    // % -> tat bom
const float  OVERFLOW_LEVEL = 98.0;    // % -> cat bom ke ca che do tay

//  DOI TUONG 
WiFiClient        net;
PubSubClient      mqtt(net);
DHTesp            dht;
LiquidCrystal_I2C lcd(0x27, 20, 4);

// TRANG THAI 
struct Device { const char* key; uint8_t pin; bool on; };
Device devs[] = {
  {"projector", RL_PROJ,       false},
  {"ac",        RL_AC,         false},
  {"light",     RL_LIGHT,      false},
  {"dormLight", RL_DORM_LIGHT, false},
  {"dormFan",   RL_DORM_FAN,   false},
  {"pump",      RL_PUMP,       false},
};
const int N_DEVS = sizeof(devs) / sizeof(devs[0]);
enum { D_PROJ, D_AC, D_LIGHT, D_DLIGHT, D_DFAN, D_PUMP };

bool lightAuto = true, roomAuto = true, pumpAuto = true;

float temp = NAN, hum = NAN, lux = 0, iProj = 0, iAC = 0, energyWh = 0;
float tankLevel = 0, tankDist = 0;
bool  motion = false;
uint32_t lastMotionMs = 0;

// Danh sach van tay da dang ky (ID trong module van tay -> sinh vien)
struct Student { int id; const char* name; const char* lcdName; const char* mssv; uint32_t lastScan; };
Student students[] = {
  {1, "Nguyễn Văn An",  "Nguyen Van An",  "AT200101", 0},
  {2, "Trần Thị Bình",  "Tran Thi Binh",  "AT200102", 0},
};
const int N_STU = sizeof(students) / sizeof(students[0]);

uint32_t lcdMsgUntil = 0;           // Thoi diem het hien thong bao diem danh tren LCD
uint32_t tSensor = 0, tPub = 0, tLcd = 0, tMqttRetry = 0, tEnergy = 0;

// TIEN ICH 
void setDevice(int i, bool on, const char* reason = nullptr) {
  if (devs[i].on == on) return;
  devs[i].on = on;
  digitalWrite(devs[i].pin, on ? HIGH : LOW);
  Serial.printf("[RELAY] %s -> %s%s%s\n", devs[i].key, on ? "ON" : "OFF",
                reason ? " | " : "", reason ? reason : "");
}

void beep(int times, int ms) {
  for (int k = 0; k < times; k++) {
    tone(PIN_BUZZER, 2000, ms);
    delay(ms + 80);
  }
}

String nowStr() {
  struct tm t;
  if (getLocalTime(&t, 10)) {
    char buf[24];
    strftime(buf, sizeof(buf), "%d/%m/%Y %H:%M:%S", &t);
    return String(buf);
  }
  return "T+" + String(millis() / 1000) + "s";
}

void publishAlert(const char* level, const String& msg) {
  Serial.printf("[ALERT/%s] %s\n", level, msg.c_str());
  if (!mqtt.connected()) return;
  JsonDocument d;
  d["level"] = level; d["msg"] = msg; d["time"] = nowStr();
  char buf[256]; serializeJson(d, buf);
  mqtt.publish(T_ALERT, buf);
}

//  CAM BIEN 
float readCurrentA(uint8_t pin) {
  // Wokwi: bien tro 0..3.3V tuong ung 0..MAX_CURRENT_A.
  // Thuc te: ACS712-20A -> I = (Vout - 2.5) / 0.1 (sau phan ap ve 3.3V).
  long sum = 0;
  for (int k = 0; k < 8; k++) sum += analogRead(pin);
  return (sum / 8.0) / 4095.0 * MAX_CURRENT_A;
}

float readLux() {
  // Cong thuc cua module quang tro Wokwi (RL10 = 50k, gamma = 0.7), quy doi cho 3.3V/12-bit
  int a = analogRead(PIN_LDR);
  float v = a / 4095.0 * 3.3;
  if (v >= 3.29) return 0;
  float r = 2000.0 * v / (1.0 - v / 3.3);
  if (r <= 0) return 100000;
  return pow(50.0 * 1e3 * pow(10, 0.7) / r, 1.0 / 0.7);
}

float readTankDistanceCm() {
  digitalWrite(PIN_TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 30000);
  if (us == 0) return -1;
  return us / 58.0;
}

void readSensors() {
  TempAndHumidity th = dht.getTempAndHumidity();
  if (dht.getStatus() == 0) { temp = th.temperature; hum = th.humidity; }

  // Dong dien chi chay qua tai khi relay dong
  float rawP = readCurrentA(PIN_CUR_PROJ), rawA = readCurrentA(PIN_CUR_AC);
  iProj = devs[D_PROJ].on ? rawP : 0;
  iAC   = devs[D_AC].on   ? rawA : 0;

  lux = readLux();

  float d = readTankDistanceCm();
  if (d > 0) {
    tankDist = d;
    tankLevel = constrain((TANK_HEIGHT_CM - d) / TANK_HEIGHT_CM * 100.0, 0, 100);
  }
}

//  LOGIC TU DONG 
void autoLogic() {
  uint32_t now = millis();
  motion = digitalRead(PIN_PIR) == HIGH;
  if (motion) lastMotionMs = now;
  bool recentlyOccupied = lastMotionMs && (now - lastMotionMs < LIGHT_HOLD_MS);

  // (2) Den tu dong: co nguoi + troi toi
  if (lightAuto) setDevice(D_LIGHT, recentlyOccupied && lux < DARK_LUX, "auto PIR+LDR");

  // (1) Phong hop trong -> tat may chieu, dieu hoa
  bool empty = !lastMotionMs || (now - lastMotionMs > EMPTY_OFF_MS);
  if (roomAuto && empty && (devs[D_PROJ].on || devs[D_AC].on)) {
    setDevice(D_PROJ, false, "phong trong");
    setDevice(D_AC, false, "phong trong");
    publishAlert("info", "Phòng họp trống > " + String(EMPTY_OFF_MS / 1000) +
                 "s: đã tự tắt máy chiếu và điều hòa");
  }

  // (1) Qua tai -> cat relay
  if (iProj > OVERLOAD_A) {
    setDevice(D_PROJ, false, "qua tai");
    publishAlert("danger", "Máy chiếu quá tải " + String(iProj, 1) + "A -> đã ngắt relay");
  }
  if (iAC > OVERLOAD_A) {
    setDevice(D_AC, false, "qua tai");
    publishAlert("danger", "Điều hòa quá tải " + String(iAC, 1) + "A -> đã ngắt relay");
  }

  // (5) Bom nuoc KTX
  if (pumpAuto) {
    if (tankLevel <= PUMP_ON_LEVEL && !devs[D_PUMP].on) {
      setDevice(D_PUMP, true, "auto muc thap");
      publishAlert("warning", "Bể nước KTX thấp (" + String(tankLevel, 0) + "%): bật bơm");
    } else if (tankLevel >= PUMP_OFF_LEVEL && devs[D_PUMP].on) {
      setDevice(D_PUMP, false, "auto day be");
      publishAlert("info", "Bể nước KTX đã đầy (" + String(tankLevel, 0) + "%): tắt bơm");
    }
  }
  if (tankLevel >= OVERFLOW_LEVEL && devs[D_PUMP].on) {
    setDevice(D_PUMP, false, "chong tran");
    publishAlert("danger", "Bể sắp tràn: cưỡng chế tắt bơm");
  }

  // Tich luy dien nang (Wh) cua phong hop
  if (tEnergy) energyWh += (iProj + iAC) * MAINS_V * (now - tEnergy) / 3600000.0;
  tEnergy = now;
}

// DIEM DANH 
int scanFingerprint() {
  // Mo phong: moi nut nhan = mot ngon tay dat len cam bien.
  static uint32_t lastPress = 0;
  if (millis() - lastPress < 600) return 0;
  int id = 0;
  if (digitalRead(PIN_FP1) == LOW) id = 1;
  else if (digitalRead(PIN_FP2) == LOW) id = 2;
  else if (digitalRead(PIN_FP3) == LOW) id = -1;   
  if (id) lastPress = millis();
  return id;
}

void lcdShow(const char* l0, const String& l1, const String& l2, const String& l3) {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(l0);
  lcd.setCursor(0, 1); lcd.print(l1.substring(0, 20));
  lcd.setCursor(0, 2); lcd.print(l2.substring(0, 20));
  lcd.setCursor(0, 3); lcd.print(l3.substring(0, 20));
}

void handleAttendance() {
  int id = scanFingerprint();
  if (!id) return;

  JsonDocument d;
  d["time"] = nowStr();
  d["fingerId"] = id;

  Student* s = nullptr;
  for (int k = 0; k < N_STU; k++) if (students[k].id == id) s = &students[k];

  if (!s) {
    d["ok"] = false; d["status"] = "Vân tay không hợp lệ";
    lcdShow("== DIEM DANH ==", "VAN TAY KHONG HOP LE", "Vui long thu lai", "");
    beep(3, 120);
  } else if (s->lastScan && millis() - s->lastScan < 60000) {
    d["ok"] = true; d["dup"] = true; d["name"] = s->name; d["mssv"] = s->mssv;
    d["status"] = "Đã điểm danh trước đó";
    lcdShow("== DIEM DANH ==", s->lcdName, s->mssv, "Da diem danh roi");
    beep(2, 80);
  } else {
    s->lastScan = millis();
    d["ok"] = true; d["name"] = s->name; d["mssv"] = s->mssv; d["status"] = "Có mặt";
    String t = nowStr();
    lcdShow("== DIEM DANH OK ==", s->lcdName, String("MSSV: ") + s->mssv, t.substring(t.length() - 8));
    beep(1, 200);
  }
  lcdMsgUntil = millis() + 3000;

  char buf[256]; serializeJson(d, buf);
  Serial.printf("[ATTEND] %s\n", buf);
  if (mqtt.connected()) mqtt.publish(T_ATTEND, buf);
}

//LCD 
void lcdLine(int row, const String& s) {
  String t = s; while (t.length() < 20) t += ' ';
  lcd.setCursor(0, row); lcd.print(t.substring(0, 20));
}

void updateLcd() {
  if (millis() < lcdMsgUntil) return;
  float pw = (iProj + iAC) * MAINS_V;
  lcdLine(0, String("HVKTMM SMART ") + (WiFi.isConnected() ? "W" : "-") + (mqtt.connected() ? "M" : "-"));
  lcdLine(1, String("T:") + (isnan(temp) ? String("--") : String(temp, 1)) + "C H:" +
             (isnan(hum) ? String("--") : String(hum, 0)) + "% " + String(pw, 0) + "W");
  lcdLine(2, String("Den:") + (devs[D_LIGHT].on ? "ON " : "OFF") + " MC:" + (devs[D_PROJ].on ? "1" : "0") +
             " DH:" + (devs[D_AC].on ? "1" : "0") + (motion ? " P" : " -"));
  lcdLine(3, String("KTX Nuoc:") + String(tankLevel, 0) + "% Bom:" + (devs[D_PUMP].on ? "ON" : "OFF"));
}

//  MQTT 
void publishStatus() {
  JsonDocument d;
  JsonObject m = d["meeting"].to<JsonObject>();
  m["temp"] = isnan(temp) ? 0 : temp;
  m["hum"]  = isnan(hum)  ? 0 : hum;
  m["motion"] = motion;
  m["lux"] = (int)lux;
  m["iProj"] = iProj; m["pProj"] = iProj * MAINS_V;
  m["iAC"] = iAC;     m["pAC"] = iAC * MAINS_V;
  m["power"] = (iProj + iAC) * MAINS_V;
  m["energyWh"] = energyWh;

  JsonObject dm = d["dorm"].to<JsonObject>();
  dm["level"] = tankLevel; dm["distance"] = tankDist;

  JsonObject sw = d["dev"].to<JsonObject>();
  for (int k = 0; k < N_DEVS; k++) sw[devs[k].key] = devs[k].on;

  JsonObject md = d["mode"].to<JsonObject>();
  md["lightAuto"] = lightAuto; md["roomAuto"] = roomAuto; md["pumpAuto"] = pumpAuto;

  d["uptime"] = millis() / 1000;
  d["time"] = nowStr();

  char buf[640]; serializeJson(d, buf);
  mqtt.publish(T_STATUS, buf);
}

// Lenh tu dashboard: {"dev":"projector","state":true}  |  {"mode":"pumpAuto","state":false}
void onMqtt(char* topic, byte* payload, unsigned int len) {
  JsonDocument d;
  if (deserializeJson(d, payload, len)) return;
  bool st = d["state"] | false;

  if (d["dev"].is<const char*>()) {
    const char* key = d["dev"];
    for (int k = 0; k < N_DEVS; k++) {
      if (strcmp(key, devs[k].key) != 0) continue;
      // Thao tac tay se chuyen thiet bi do sang che do tay
      if (k == D_LIGHT) lightAuto = false;
      if (k == D_PUMP) {
        pumpAuto = false;
        if (st && tankLevel >= OVERFLOW_LEVEL) { publishAlert("warning", "Bể đầy, không thể bật bơm"); break; }
      }
      setDevice(k, st, "lenh tu xa");
      if ((k == D_PROJ || k == D_AC) && st) lastMotionMs = millis();  // tranh tu tat ngay
    }
  } else if (d["mode"].is<const char*>()) {
    const char* m = d["mode"];
    if (!strcmp(m, "lightAuto")) lightAuto = st;
    else if (!strcmp(m, "roomAuto")) roomAuto = st;
    else if (!strcmp(m, "pumpAuto")) pumpAuto = st;
    Serial.printf("[MODE] %s = %d\n", m, st);
  } else if (d["action"] == "resetEnergy") {
    energyWh = 0;
  }
  tPub = 0; 
}

void mqttLoop() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (!mqtt.connected()) {
    if (millis() - tMqttRetry < 5000) return;
    tMqttRetry = millis();
    String cid = "hvktmm-esp32-" + String((uint32_t)ESP.getEfuseMac(), HEX);
    Serial.print("[MQTT] Ket noi... ");
    if (mqtt.connect(cid.c_str(), T_ONLINE, 0, true, "0")) {
      Serial.println("OK");
      mqtt.publish(T_ONLINE, "1", true);
      mqtt.subscribe(T_CMD);
    } else {
      Serial.printf("loi %d\n", mqtt.state());
      return;
    }
  }
  mqtt.loop();
}

//SETUP / LOOP
void setup() {
  Serial.begin(115200);

  for (int k = 0; k < N_DEVS; k++) { pinMode(devs[k].pin, OUTPUT); digitalWrite(devs[k].pin, LOW); }
  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_FP1, INPUT_PULLUP);
  pinMode(PIN_FP2, INPUT_PULLUP);
  pinMode(PIN_FP3, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  analogReadResolution(12);

  dht.setup(PIN_DHT, DHTesp::DHT22);
  lcd.init(); lcd.backlight();
  lcdShow("HVKTMM SMART UNI", "Dai hoc thong minh", "Dang ket noi WiFi...", "");

  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) { delay(250); Serial.print('.'); }
  Serial.println(WiFi.isConnected() ? "\n[WiFi] OK" : "\n[WiFi] That bai - chay offline");

  configTime(7 * 3600, 0, "pool.ntp.org", "time.google.com");  // GMT+7
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(1024);

  lcd.clear();
  Serial.println("[SYS] Topic goc: " TOPIC_BASE);
}

void loop() {
  uint32_t now = millis();
  mqttLoop();
  handleAttendance();

  if (now - tSensor >= 1000) { tSensor = now; readSensors(); }
  autoLogic();
  if (now - tLcd >= 1000) { tLcd = now; updateLcd(); }
  if (mqtt.connected() && (tPub == 0 || now - tPub >= 2000)) { tPub = now ? now : 1; publishStatus(); }

  delay(20);
}