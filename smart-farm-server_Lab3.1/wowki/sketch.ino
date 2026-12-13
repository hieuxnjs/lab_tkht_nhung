/* ============================================================================
-  LAB 3.1 - HE THONG QUAN LY NONG TRAI THONG MINH (SMART FARM)
-  Board : ESP32 DevKit-C V4        Platform: Wokwi + Arduino framework
- ==========================================================================*/

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>

/* ----------------------------- CAU HINH ---------------------------------- */
#define WIFI_SSID     "Wokwi-GUEST"
#define WIFI_PASS     ""

#define MQTT_HOST     "broker.hivemq.com"
#define MQTT_PORT     1883

#define FARM_ID       "hieu"
#define BASE_TOPIC    "tkhtnhung/" FARM_ID "/lab3.1_smartfarm"

/* ------------------------------- CHAN GPIO -------------------------------- */
#define PIN_DHT        15   // DHT22 data
#define PIN_SOIL       34   // ADC - cam bien do am dat
#define PIN_LDR        35   // ADC - cam bien anh sang
#define PIN_TANK       32   // ADC - cam bien muc nuoc be
#define PIN_RAIN        4   // DI  - cong tac gat mua (Trai/LOW = mua, Phai/HIGH = tanh)
#define PIN_BTN_MODE    5   // DI  - nut doi che do AUTO/MANUAL

#define PIN_PUMP       25   // Relay 1 - bom tuoi
#define PIN_LIGHT      26   // Relay 2 - den chieu sang
#define PIN_FAN        27   // Relay 3 - quat thong gio
#define PIN_SERVO      13   // Servo   - mai che
#define PIN_BUZZER     14   // Buzzer  - canh bao

/* ------------------------------ DOI TUONG -------------------------------- */
DHT dht(PIN_DHT, DHT22);
LiquidCrystal_I2C lcd(0x27, 20, 4);
Servo roofServo;
WiFiClient net;
PubSubClient mqtt(net);

/* ------------------------- BIEN TRANG THAI ------------------------------- */
struct Sensors {
  float  temp = 0, humi = 0;
  int    soil = 0;      // %
  int    lux  = 0;      // lux
  int    tank = 0;      // %
  bool   rain = false;
} sv;

struct Devices {
  bool pump  = false;
  bool light = false;
  bool fan   = false;
  int  roof  = 0;       // 0 = mo, 45 = mo 1/2, 60 = mo he, 90 = dong
} dev;

struct Config {
  int soilMin = 40;     // < nguong -> bat bom
  int tempMax = 33;     // > nguong -> bat quat
  int luxMin  = 300;    // < nguong -> bat den
  int luxMax  = 1500;   // >= nguong -> nang to, dong mai che
  int tankMin = 20;     // < nguong -> canh bao, chan bom
} cfg;

bool autoMode = true;
bool alarmOn  = false;
String alarmMsg = "";

unsigned long tSensor = 0, tTele = 0, tLcd = 0, tBtn = 0, tMqtt = 0;
uint8_t lcdPage = 0;

/* ========================== TIEN ICH / HELPER ============================ */
int adcToPercent(int raw) { return constrain(map(raw, 0, 4095, 0, 100), 0, 100); }

void applyDevices() {
  digitalWrite(PIN_PUMP,  dev.pump  ? HIGH : LOW);
  digitalWrite(PIN_LIGHT, dev.light ? HIGH : LOW);
  digitalWrite(PIN_FAN,   dev.fan   ? HIGH : LOW);
  roofServo.write(dev.roof);
}

void publishState() {
  if (!mqtt.connected()) return;
  StaticJsonDocument<256> d;
  d["mode"]  = autoMode ? "auto" : "manual";
  d["pump"]  = dev.pump;
  d["light"] = dev.light;
  d["fan"]   = dev.fan;
  d["roof"]  = dev.roof;
  d["alarm"] = alarmMsg;
  char buf[256];
  size_t n = serializeJson(d, buf);
  mqtt.publish(BASE_TOPIC "/state", (uint8_t*)buf, n, true);
}

void publishTelemetry() {
  if (!mqtt.connected()) return;
  StaticJsonDocument<320> d;
  d["temp"] = round(sv.temp * 10) / 10.0;
  d["humi"] = round(sv.humi * 10) / 10.0;
  d["soil"] = sv.soil;
  d["lux"]  = sv.lux;
  d["tank"] = sv.tank;
  d["rain"] = sv.rain;
  d["mode"] = autoMode ? "auto" : "manual";
  JsonObject o = d.createNestedObject("dev");
  o["pump"] = dev.pump; o["light"] = dev.light; o["fan"] = dev.fan; o["roof"] = dev.roof;
  d["alarm"] = alarmMsg;

  char buf[320];
  size_t n = serializeJson(d, buf);
  mqtt.publish(BASE_TOPIC "/telemetry", (uint8_t*)buf, n, false);
  Serial.printf("[TELE] %s\n", buf);
}

/* ============================ DOC CAM BIEN =============================== */
void readSensors() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) sv.temp = t;
  if (!isnan(h)) sv.humi = h;

  sv.soil = adcToPercent(analogRead(PIN_SOIL));
  sv.tank = adcToPercent(analogRead(PIN_TANK));

  int rawL = analogRead(PIN_LDR);
  sv.lux   = map(rawL, 4095, 0, 0, 2000);
  // Cong tac gat sang trai (noi GND -> LOW) = troi mua
  sv.rain  = (digitalRead(PIN_RAIN) == LOW);
}

/* ======================== DIEU KHIEN TU DONG ============================= */
void autoControl() {
  if (!autoMode) return;

  Devices prev = dev;

  // 1. Tuoi tieu: dat kho + khong mua + be con nuoc
  if (sv.soil < cfg.soilMin && !sv.rain && sv.tank > cfg.tankMin) {
    dev.pump = true;
  } else if (sv.soil >= cfg.soilMin + 10 || sv.rain || sv.tank <= cfg.tankMin) {
    dev.pump = false;
  }

  // 2. Thong gio theo nhiet do (tre 2 do chong dao dong)
  if (sv.temp > cfg.tempMax) {
    dev.fan = true;
  } else if (sv.temp < cfg.tempMax - 2) {
    dev.fan = false;
  }

  // 3. Chieu sang bo sung khi thieu sang
  if (sv.lux < cfg.luxMin) {
    dev.light = true;
  } else if (sv.lux > cfg.luxMin + 100) {
    dev.light = false;
  }

  // 4. Mai che: tu dong dong (90) khi mua hoac nang to (>= luxMax),
  //    tu dong mo (0) khi tanh mua va nang diu xuong (<= luxMax - 150)
  if (sv.rain || sv.lux >= cfg.luxMax) {
    dev.roof = 90;
  } else if (!sv.rain && sv.lux <= cfg.luxMax - 150) {
    dev.roof = 0;
  }

  if (prev.pump != dev.pump || prev.light != dev.light ||
      prev.fan != dev.fan || prev.roof != dev.roof) {
    applyDevices();
    publishState();
  }
}

void checkAlarm() {
  alarmMsg = "";
  if (sv.tank < cfg.tankMin)          alarmMsg = "CANH BAO: Can nuoc!";
  else if (sv.temp > cfg.tempMax + 5) alarmMsg = "CANH BAO: Qua nong!";
  else if (sv.soil < 10)              alarmMsg = "CANH BAO: Dat qua kho!";

  bool want = alarmMsg.length() > 0;
  if (want != alarmOn) {
    alarmOn = want;
    digitalWrite(PIN_BUZZER, alarmOn ? HIGH : LOW);
  }
}

/* ================================ LCD ==================================== */
const char* roofLabel() {
  if (dev.roof >= 85) return "DONG";
  if (dev.roof >= 55) return "MO HE";
  if (dev.roof >= 30) return "MO 1/2";
  return "MO";
}

void updateLcd() {
  char l[21];
  lcd.clear();
  if (lcdPage == 0) {
    lcd.setCursor(0, 0); lcd.print("  SMART FARM HVKTMM ");
    snprintf(l, 21, "Nhiet do : %5.1f C", sv.temp);        lcd.setCursor(0, 1); lcd.print(l);
    snprintf(l, 21, "Am k.khi : %5.1f %%", sv.humi);       lcd.setCursor(0, 2); lcd.print(l);
    snprintf(l, 21, "Am dat   : %3d %%  %s", sv.soil, sv.rain ? "MUA" : "");
    lcd.setCursor(0, 3); lcd.print(l);
  } else if (lcdPage == 1) {
    lcd.setCursor(0, 0); lcd.print("--- MOI TRUONG ---");
    snprintf(l, 21, "Anh sang : %4d lux", sv.lux);         lcd.setCursor(0, 1); lcd.print(l);
    snprintf(l, 21, "Muc nuoc : %3d %%", sv.tank);         lcd.setCursor(0, 2); lcd.print(l);
    snprintf(l, 21, "Che do   : %s", autoMode ? "AUTO" : "MANUAL");
    lcd.setCursor(0, 3); lcd.print(l);
  } else {
    lcd.setCursor(0, 0); lcd.print("--- THIET BI ---");
    snprintf(l, 21, "Bom:%s  Den:%s", dev.pump ? "ON " : "OFF", dev.light ? "ON" : "OFF");
    lcd.setCursor(0, 1); lcd.print(l);
    snprintf(l, 21, "Quat:%s Mai:%s", dev.fan ? "ON " : "OFF", roofLabel());
    lcd.setCursor(0, 2); lcd.print(l);
    lcd.setCursor(0, 3);
    lcd.print(alarmMsg.length() ? alarmMsg : (mqtt.connected() ? "MQTT: Online" : "MQTT: Offline"));
  }
  lcdPage = (lcdPage + 1) % 3;
}

/* ================================ MQTT =================================== */
void onMqttMessage(char* topic, byte* payload, unsigned int len) {
  StaticJsonDocument<256> d;
  if (deserializeJson(d, payload, len)) { Serial.println("[MQTT] JSON loi"); return; }

  if (d.containsKey("mode")) {
    autoMode = (String((const char*)d["mode"]) == "auto");
    Serial.printf("[CMD] Che do -> %s\n", autoMode ? "AUTO" : "MANUAL");
  }
  if (!autoMode) {
    if (d.containsKey("pump"))  dev.pump  = d["pump"].as<int>()  != 0;
    if (d.containsKey("light")) dev.light = d["light"].as<int>() != 0;
    if (d.containsKey("fan"))   dev.fan   = d["fan"].as<int>()   != 0;
    if (d.containsKey("roof"))  dev.roof  = constrain(d["roof"].as<int>(), 0, 180);
  }
  if (d.containsKey("soilMin")) cfg.soilMin = d["soilMin"];
  if (d.containsKey("tempMax")) cfg.tempMax = d["tempMax"];
  if (d.containsKey("luxMin"))  cfg.luxMin  = d["luxMin"];
  if (d.containsKey("luxMax"))  cfg.luxMax  = d["luxMax"];
  if (d.containsKey("tankMin")) cfg.tankMin = d["tankMin"];

  if (autoMode) autoControl();
  applyDevices();
  publishState();
}

void mqttConnect() {
  if (millis() - tMqtt < 3000) return;
  tMqtt = millis();
  String cid = String("esp32-") + FARM_ID + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  Serial.print("[MQTT] Dang ket noi... ");
  if (mqtt.connect(cid.c_str(), nullptr, nullptr, BASE_TOPIC "/status", 0, true, "offline")) {
    Serial.println("OK");
    mqtt.subscribe(BASE_TOPIC "/cmd");
    mqtt.publish(BASE_TOPIC "/status", "online", true);
    publishState();
  } else {
    Serial.printf("that bai, rc=%d\n", mqtt.state());
  }
}

void connectWiFi() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  lcd.setCursor(0, 2); lcd.print("Ket noi WiFi...");
  Serial.print("[WiFi] Dang ket noi");
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);

  unsigned long tStart = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(250);
    Serial.print(".");
    if (millis() - tStart > 15000) {
      WiFi.disconnect(true);
      WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
      tStart = millis();
    }
  }
  Serial.printf("\n[WiFi] OK - IP: %s\n", WiFi.localIP().toString().c_str());
  lcd.setCursor(0, 3); lcd.print(WiFi.localIP().toString());
}

/* ================================ SETUP ================================== */
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== SMART FARM - LAB 3.1 - HVKTMM ===");

  pinMode(PIN_RAIN,     INPUT_PULLUP);
  pinMode(PIN_BTN_MODE, INPUT_PULLUP);
  pinMode(PIN_PUMP,     OUTPUT);
  pinMode(PIN_LIGHT,    OUTPUT);
  pinMode(PIN_FAN,      OUTPUT);
  pinMode(PIN_BUZZER,   OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

  Wire.begin(21, 22);
  lcd.init();
  Wire.setClock(400000);
  lcd.backlight();
  lcd.setCursor(0, 0); lcd.print("  SMART FARM HVKTMM ");
  lcd.setCursor(0, 1); lcd.print("Khoi dong he thong..");

  connectWiFi();

  analogReadResolution(12);
  dht.begin();

  roofServo.setPeriodHertz(50);
  roofServo.attach(PIN_SERVO, 500, 2400);
  roofServo.write(0);
  applyDevices();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setBufferSize(512);
  mqttConnect();

  delay(500);
}

/* ================================= LOOP ================================== */
void loop() {
  if (!mqtt.connected()) mqttConnect();
  mqtt.loop();

  if (digitalRead(PIN_BTN_MODE) == LOW && millis() - tBtn > 400) {
    tBtn = millis();
    autoMode = !autoMode;
    Serial.printf("[BTN] Che do -> %s\n", autoMode ? "AUTO" : "MANUAL");
    if (autoMode) autoControl();
    publishState();
  }

  // Doc cam bien moi 300ms
  if (millis() - tSensor >= 300) {
    tSensor = millis();
    bool prevRain = sv.rain;
    readSensors();
    autoControl();
    checkAlarm();
    applyDevices();

    // Gui du lieu len Web va cap nhat LCD ngay khi gat cong tac mua
    if (prevRain != sv.rain) {
      Serial.printf("[RAIN] Thoi tiet -> %s\n", sv.rain ? "DANG MUA" : "TANH RAO");
      publishTelemetry();
      updateLcd();
    }
  }

  if (millis() - tTele >= 2000) {
    tTele = millis();
    publishTelemetry();
  }

  if (millis() - tLcd >= 2500) {
    tLcd = millis();
    updateLcd();
  }
}