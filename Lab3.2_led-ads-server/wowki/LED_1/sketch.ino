/* ============================================================
 *  HE THONG QUAN LY DEN LED QUANG CAO - MAX7219 (LAB 3.2)
 *  Phan cung: ESP32 DevKit v1 + 4 x MAX7219 (32x8) + 2 LED + 1 Button
 *  Dong bo toc do (ms/cot) va 4 che do hien thi voi Web
 * ============================================================ */

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <MD_Parola.h>
#include <MD_MAX72xx.h>
#include <SPI.h>

/* ---------- 1. CAU HINH PHAN CUNG ---------- */
#define HARDWARE_TYPE  MD_MAX72XX::PAROLA_HW
#define MAX_DEVICES    4
#define CS_PIN         5
#define PIN_LED_ONLINE 2
#define PIN_LED_ALERT  4
#define PIN_BUTTON     15

MD_Parola P = MD_Parola(HARDWARE_TYPE, CS_PIN, MAX_DEVICES);

/* ---------- 2. CAU HINH MANG / MQTT ---------- */
const char* WIFI_SSID    = "Wokwi-GUEST";
const char* WIFI_PASS    = "";
const char* MQTT_HOST    = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;

// Doi thanh "LED02" va ten tuong ung cho mach mo phong thu 2
#define DEVICE_ID   "LED01"
#define DEVICE_NAME "Bien LED Cong truong KMA"
#define NAMESPACE   "hvktmm/ledads"

char topicCmd[64];
char topicCmdAll[64];
char topicState[64];

WiFiClient netClient;
PubSubClient mqtt(netClient);
Preferences prefs;

/* ---------- 3. TRANG THAI BIEN LED ---------- */
struct AdState {
  bool    power      = true;
  uint8_t brightness = 10;              // 0..15
  uint8_t speed      = 45;              // ms/cot dich chuyen
  char    effect[16] = "scroll_left";   // scroll_left | scroll_right | static | blink
  char    text[160]  = "CHAO MUNG DEN HVKTMM * LIEN HE 0900 000 000 *";
} st;

bool blinkVisible = true;
unsigned long lastBlinkMs   = 0;
unsigned long lastStatePub  = 0;
unsigned long lastReconnect = 0;
bool lastBtn = HIGH;
unsigned long lastBtnMs = 0;

bool isValidEffect(const char* e) {
  return e && (strcmp(e, "scroll_left") == 0 ||
               strcmp(e, "scroll_right") == 0 ||
               strcmp(e, "static") == 0 ||
               strcmp(e, "blink") == 0);
}

/* ---------- 4. LUU / DOC BO NHO NVS ---------- */
void saveState() {
  prefs.begin("ledads", false);
  prefs.putBool("power", st.power);
  prefs.putUChar("bright", st.brightness);
  prefs.putUChar("speed", st.speed);
  prefs.putString("effect", st.effect);
  prefs.putString("text", st.text);
  prefs.end();
}

void loadState() {
  prefs.begin("ledads", true);
  st.power      = prefs.getBool("power", st.power);
  st.brightness = prefs.getUChar("bright", st.brightness);
  st.speed      = prefs.getUChar("speed", st.speed);
  String e = prefs.getString("effect", st.effect);
  String t = prefs.getString("text", st.text);
  prefs.end();

  if (isValidEffect(e.c_str())) {
    e.toCharArray(st.effect, sizeof(st.effect));
  } else {
    strlcpy(st.effect, "scroll_left", sizeof(st.effect));
  }
  t.toCharArray(st.text, sizeof(st.text));
}

/* ---------- 5. AP DUNG 4 CHE DO LEN MAX7219 ---------- */
void setMatrixShutdown(bool off) {
  P.getGraphicObject()->control(
    MD_MAX72XX::SHUTDOWN,
    off ? MD_MAX72XX::ON : MD_MAX72XX::OFF
  );
}

void applyAll() {
  P.setIntensity(constrain(st.brightness, 0, 15));

  if (!st.power) {
    setMatrixShutdown(false);
    P.displayClear();
    P.displaySuspend(true);
    digitalWrite(PIN_LED_ALERT, HIGH);
    return;
  }

  digitalWrite(PIN_LED_ALERT, LOW);
  setMatrixShutdown(false);
  P.displaySuspend(false);
  P.displayClear();

  blinkVisible = true;
  lastBlinkMs  = millis();

  String e = String(st.effect);
  if (e == "scroll_left") {
    P.displayText(st.text, PA_LEFT, st.speed, 0, PA_SCROLL_LEFT, PA_SCROLL_LEFT);
  } else if (e == "scroll_right") {
    P.displayText(st.text, PA_LEFT, st.speed, 0, PA_SCROLL_RIGHT, PA_SCROLL_RIGHT);
  } else {
    // "static" va "blink": hien thi can giua
    P.displayText(st.text, PA_CENTER, 0, 0, PA_PRINT, PA_NO_EFFECT);
  }
  P.displayReset();
}

/* ---------- 6. GUI TRANG THAI LEN SERVER ---------- */
void publishState() {
  if (!mqtt.connected()) return;
  StaticJsonDocument<512> doc;
  doc["id"]         = DEVICE_ID;
  doc["name"]       = DEVICE_NAME;
  doc["online"]     = true;
  doc["power"]      = st.power;
  doc["text"]       = st.text;
  doc["brightness"] = st.brightness;
  doc["speed"]      = st.speed;
  doc["effect"]     = st.effect;
  doc["ip"]         = WiFi.localIP().toString();
  doc["rssi"]       = WiFi.RSSI();
  doc["uptime"]     = (uint32_t)(millis() / 1000);

  char buf[512];
  size_t n = serializeJson(doc, buf);
  mqtt.publish(topicState, (uint8_t*)buf, n, true);
  Serial.printf("[MQTT] -> %s %s\n", topicState, buf);
}

/* ---------- 7. NHAN LENH TU SERVER ---------- */
void handleCommand(const char* payload, unsigned int len) {
  StaticJsonDocument<512> doc;
  if (deserializeJson(doc, payload, len)) {
    Serial.println("[MQTT] JSON loi, bo qua");
    return;
  }

  bool changed = false;

  if (doc.containsKey("text")) {
    strlcpy(st.text, doc["text"] | st.text, sizeof(st.text));
    changed = true;
  }
  if (doc.containsKey("brightness")) {
    st.brightness = constrain((int)doc["brightness"], 0, 15);
    changed = true;
  }
  if (doc.containsKey("speed")) {
    st.speed = constrain((int)doc["speed"], 15, 200);
    changed = true;
  }
  if (doc.containsKey("effect")) {
    const char* e = doc["effect"];
    if (isValidEffect(e)) {
      strlcpy(st.effect, e, sizeof(st.effect));
      changed = true;
    }
  }
  if (doc.containsKey("power")) {
    st.power = doc["power"].as<bool>();
    changed = true;
  }
  if (doc.containsKey("reboot") && doc["reboot"].as<bool>()) {
    Serial.println("[CMD] Reboot...");
    delay(150);
    ESP.restart();
  }

  if (changed) {
    applyAll();
    saveState();
    publishState();
  }
}

void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  Serial.printf("[MQTT] <- %s (%u bytes)\n", topic, length);
  handleCommand((const char*)payload, length);
}

/* ---------- 8. KET NOI WIFI & MQTT ---------- */
void connectWiFi() {
  setMatrixShutdown(false);
  P.displayClear();
  P.print("WiFi..");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  Serial.print("[WiFi] Dang ket noi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(250);
    Serial.print(".");
  }
  Serial.printf("\n[WiFi] OK - IP: %s\n", WiFi.localIP().toString().c_str());
}

bool connectMqtt() {
  String clientId = String("ledads-") + DEVICE_ID + "-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  String will = String("{\"id\":\"") + DEVICE_ID + "\",\"online\":false}";

  Serial.print("[MQTT] Dang ket noi broker... ");
  setMatrixShutdown(false);
  P.displayClear();
  P.print("MQTT..");
  bool ok = mqtt.connect(clientId.c_str(), topicState, 1, true, will.c_str());
  if (ok) {
    Serial.println("OK");
    mqtt.subscribe(topicCmd, 1);
    mqtt.subscribe(topicCmdAll, 1);
    digitalWrite(PIN_LED_ONLINE, HIGH);
    applyAll();
    publishState();
  } else {
    Serial.printf("THAT BAI (rc=%d)\n", mqtt.state());
    digitalWrite(PIN_LED_ONLINE, LOW);
  }
  return ok;
}

/* ---------- 9. NUT BAM LOCAL ---------- */
void pollButton() {
  bool b = digitalRead(PIN_BUTTON);
  if (lastBtn == HIGH && b == LOW && millis() - lastBtnMs > 250) {
    lastBtnMs = millis();
    st.power = !st.power;
    Serial.printf("[BTN] Power -> %s\n", st.power ? "ON" : "OFF");
    applyAll();
    saveState();
    if (mqtt.connected()) publishState();
  }
  lastBtn = b;
}

/* ---------- 10. SETUP / LOOP ---------- */
void setup() {
  Serial.begin(115200);
  delay(150);
  Serial.println("\n=== LED ADS MAX7219 CONTROLLER - LAB 3.2 ===");

  pinMode(PIN_LED_ONLINE, OUTPUT);
  pinMode(PIN_LED_ALERT, OUTPUT);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  digitalWrite(PIN_LED_ONLINE, LOW);
  digitalWrite(PIN_LED_ALERT, LOW);

  snprintf(topicCmd,    sizeof(topicCmd),    "%s/%s/cmd",   NAMESPACE, DEVICE_ID);
  snprintf(topicCmdAll, sizeof(topicCmdAll), "%s/all/cmd",  NAMESPACE);
  snprintf(topicState,  sizeof(topicState),  "%s/%s/state", NAMESPACE, DEVICE_ID);

  P.begin();
  P.setIntensity(st.brightness);
  P.displayClear();

  loadState();
  connectWiFi();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(30);
  connectMqtt();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    digitalWrite(PIN_LED_ONLINE, LOW);
    connectWiFi();
  }
  if (!mqtt.connected()) {
    digitalWrite(PIN_LED_ONLINE, LOW);
    if (millis() - lastReconnect > 3000) {
      lastReconnect = millis();
      connectMqtt();
    }
  } else {
    mqtt.loop();
    if (millis() - lastStatePub > 15000) {
      lastStatePub = millis();
      publishState();
    }
  }

  pollButton();

  if (st.power) {
    String e = String(st.effect);
    if (e == "scroll_left" || e == "scroll_right") {
      if (P.displayAnimate()) {
        P.displayReset();
      }
    } else {
      P.displayAnimate();
      if (e == "blink") {
        unsigned long blinkPeriod = (unsigned long)st.speed * 8;
        if (millis() - lastBlinkMs >= blinkPeriod) {
          lastBlinkMs = millis();
          blinkVisible = !blinkVisible;
          setMatrixShutdown(!blinkVisible);
        }
      }
    }
  }
}