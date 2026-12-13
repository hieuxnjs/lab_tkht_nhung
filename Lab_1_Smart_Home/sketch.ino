/*
 * ===================================================================
 *  SMART HOME DON GIAN - ESP32 (mo phong tren Wokwi)
 * ===================================================================
 *  Chuc nang:
 *   1. Khoa cua: ban phim 4x4 (mat khau) + van tay (mo phong) -> Servo
 *   2. Dieu khien 3 thiet bi dien (Den/Quat/TV) qua Relay:
 *        - Remote hong ngoai (IR)
 *        - Bluetooth (ESP32 BluetoothSerial). Wokwi CHUA mo phong
 *          Bluetooth nen trong mo phong lenh duoc go qua Serial Monitor
 *          (giong het app "Serial Bluetooth Terminal" tren dien thoai).
 *   3. Hien thi nhiet do, do am (DHT22) len LCD 16x2 I2C
 *
 *  Ban phim:  0-9 nhap mat khau | # xac nhan | * xoa
 *             A doi mat khau (khi cua dang mo) | D khoa cua ngay
 *             B/C bat-tat Den/Quat nhanh
 *  Van tay :  nhan nut xanh "Cham van tay"; cong tac ben phai = van tay
 *             hop le (da dang ky), ben trai = van tay la.
 *  Remote  :  1/2/3 bat-tat Den/Quat/TV | 0 tat het | POWER bat het
 *             MENU xem trang thai thiet bi tren LCD
 *  Bluetooth / Serial: den on|off, quat on|off, tv on|off,
 *             all on|off, 1|2|3 (dao trang thai), status, help
 * ===================================================================
 */

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>
#include <DHTesp.h>
#include <ESP32Servo.h>
#include <IRremote.hpp>

// Dat = 1 khi nap len ESP32 that de dung Bluetooth (Wokwi khong ho tro)
#define USE_BLUETOOTH 0
#if USE_BLUETOOTH
#include <BluetoothSerial.h>
BluetoothSerial SerialBT;
#endif

// ----------------------- Chan ket noi -----------------------
#define PIN_DHT     15
#define PIN_IR      35
#define PIN_SERVO   18
#define PIN_BUZZER  19
#define PIN_FP_BTN   4   // nut "cham van tay"
#define PIN_FP_SW   34   // cong tac: HIGH = van tay hop le
const uint8_t RELAY_PIN[3] = {5, 17, 16};
const char*   DEV_NAME[3]  = {"Den", "Quat", "TV"};

// ----------------------- Ban phim 4x4 -----------------------
const byte ROWS = 4, COLS = 4;
char keys[ROWS][COLS] = {
  {'1', '2', '3', 'A'},
  {'4', '5', '6', 'B'},
  {'7', '8', '9', 'C'},
  {'*', '0', '#', 'D'}
};
byte rowPins[ROWS] = {13, 12, 14, 27};
byte colPins[COLS] = {26, 25, 33, 32};
Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// ----------------------- Doi tuong -----------------------
LiquidCrystal_I2C lcd(0x27, 16, 2);
DHTesp dht;
Servo doorServo;

// ----------------------- Trang thai -----------------------
String password   = "1234";
String inputBuf   = "";
bool   doorOpen   = false;
bool   changeMode = false;     // dang doi mat khau
bool   devState[3] = {false, false, false};
int    wrongCount = 0;
float  temperature = NAN, humidity = NAN;

unsigned long doorOpenedAt = 0;
unsigned long lockoutUntil = 0;
unsigned long msgUntil     = 0;
unsigned long lastDht      = 0;
unsigned long lastLcd      = 0;

const unsigned long AUTO_LOCK_MS = 8000;   // tu dong khoa sau 8s
const unsigned long LOCKOUT_MS   = 15000;  // khoa 15s khi sai 3 lan
const int  SERVO_LOCK = 0, SERVO_OPEN = 90;

// ====================== Tien ich ======================
void beep(int freq, int ms) { tone(PIN_BUZZER, freq, ms); }

void showMsg(const String& l1, const String& l2, unsigned long ms = 2000) {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(l1.substring(0, 16));
  lcd.setCursor(0, 1); lcd.print(l2.substring(0, 16));
  msgUntil = millis() + ms;
}

void logBoth(const String& s) {
  Serial.println(s);
#if USE_BLUETOOTH
  SerialBT.println(s);
#endif
}

// ====================== Khoa cua ======================
void openDoor(const String& by) {
  doorOpen = true;
  doorOpenedAt = millis();
  wrongCount = 0;
  doorServo.write(SERVO_OPEN);
  beep(2000, 150);
  showMsg("  CUA DA MO", "Boi: " + by, 2000);
  logBoth("[CUA] Mo cua boi " + by);
}

void lockDoor() {
  doorOpen = false;
  changeMode = false;
  doorServo.write(SERVO_LOCK);
  beep(1000, 100);
  showMsg("  CUA DA KHOA", "", 1500);
  logBoth("[CUA] Da khoa");
}

void wrongAttempt(const String& by) {
  wrongCount++;
  logBoth("[CANH BAO] Sai " + by + " lan " + String(wrongCount));
  if (wrongCount >= 3) {
    lockoutUntil = millis() + LOCKOUT_MS;
    wrongCount = 0;
    showMsg("!! CANH BAO !!", "Tam khoa 15s", LOCKOUT_MS);
    for (int i = 0; i < 3; i++) { beep(3000, 200); delay(300); }
  } else {
    beep(400, 400);
    showMsg("Sai " + by + "!", "Con " + String(3 - wrongCount) + " lan thu", 1500);
  }
}

bool isLockedOut() { return millis() < lockoutUntil; }

// ====================== Thiet bi ======================
void setDevice(int i, bool on) {
  devState[i] = on;
  digitalWrite(RELAY_PIN[i], on ? HIGH : LOW);
  logBoth(String("[THIET BI] ") + DEV_NAME[i] + (on ? " BAT" : " TAT"));
}

void setAll(bool on) { for (int i = 0; i < 3; i++) setDevice(i, on); }

String deviceLine() {
  String s = "";
  for (int i = 0; i < 3; i++) {
    s += String(DEV_NAME[i][0]);   // D / Q / T
    s += devState[i] ? ":ON " : ":-- ";
  }
  return s;
}

void showDevices(const String& src) {
  showMsg(src, deviceLine(), 1500);
}

// ====================== Ban phim ======================
void handleKey(char k) {
  beep(1500, 40);
  if (isLockedOut()) return;

  if (k == 'D') { if (doorOpen) lockDoor(); inputBuf = ""; return; }
  if (k == 'B') { setDevice(0, !devState[0]); showDevices("Ban phim"); return; }
  if (k == 'C') { setDevice(1, !devState[1]); showDevices("Ban phim"); return; }
  if (k == 'A') {
    if (doorOpen) { changeMode = true; inputBuf = ""; showMsg("Mat khau moi:", "", 60000); }
    else showMsg("Mo cua truoc", "de doi mat khau", 1500);
    return;
  }
  if (k == '*') { inputBuf = ""; msgUntil = 0; return; }

  if (k == '#') {
    if (changeMode) {
      if (inputBuf.length() >= 4) {
        password = inputBuf;
        changeMode = false;
        showMsg("Doi mat khau", "thanh cong!", 1500);
        logBoth("[CUA] Da doi mat khau");
      } else showMsg("Mat khau phai", ">= 4 ky tu", 1500);
    } else if (inputBuf == password) {
      openDoor("Mat khau");
    } else {
      wrongAttempt("mat khau");
    }
    inputBuf = "";
    return;
  }

  // phim so
  if (inputBuf.length() < 8) inputBuf += k;
  String stars = "";
  for (unsigned i = 0; i < inputBuf.length(); i++) stars += changeMode ? String(inputBuf[i]) : String("*");
  showMsg(changeMode ? "Mat khau moi:" : "Nhap mat khau:", stars, changeMode ? 60000 : 5000);
  if (doorOpen) doorOpenedAt = millis();   // dang thao tac -> chua tu khoa
}

// ====================== Van tay (mo phong) ======================
// Thuc te: cam bien AS608/R307 (UART) + thu vien Adafruit_Fingerprint,
// finger.getImage() -> image2Tz() -> fingerFastSearch(). Wokwi khong co
// linh kien van tay nen dung nut nhan + cong tac de gia lap ket qua.
void handleFingerprint() {
  static bool lastBtn = HIGH;
  bool b = digitalRead(PIN_FP_BTN);
  if (lastBtn == HIGH && b == LOW) {
    if (!isLockedOut()) {
      showMsg("Dang quet", "van tay...", 600);
      delay(300);
      if (digitalRead(PIN_FP_SW) == HIGH) openDoor("Van tay #1");
      else wrongAttempt("van tay");
    }
  }
  lastBtn = b;
}

// ====================== Remote hong ngoai ======================
void handleIR() {
  if (!IrReceiver.decode()) return;
  if (!(IrReceiver.decodedIRData.flags & IRDATA_FLAGS_IS_REPEAT)) {
    uint8_t cmd = IrReceiver.decodedIRData.command;
    Serial.printf("[IR] command = %d\n", cmd);
    switch (cmd) {
      case 48:  setDevice(0, !devState[0]); showDevices("Remote IR"); break; // 1
      case 24:  setDevice(1, !devState[1]); showDevices("Remote IR"); break; // 2
      case 122: setDevice(2, !devState[2]); showDevices("Remote IR"); break; // 3
      case 104: setAll(false);              showDevices("Remote: tat het"); break; // 0
      case 162: setAll(true);               showDevices("Remote: bat het"); break; // POWER
      case 226: showDevices("Trang thai:"); break;                               // MENU
    }
    beep(1800, 40);
  }
  IrReceiver.resume();
}

// ====================== Bluetooth / Serial ======================
void handleCommand(String c, const String& src) {
  c.trim(); c.toLowerCase();
  if (c.length() == 0) return;
  logBoth("> " + c);
  bool on = c.endsWith(" on");
  bool off = c.endsWith(" off");

  if      (c.startsWith("den")  && (on || off)) setDevice(0, on);
  else if (c.startsWith("quat") && (on || off)) setDevice(1, on);
  else if (c.startsWith("tv")   && (on || off)) setDevice(2, on);
  else if (c.startsWith("all")  && (on || off)) setAll(on);
  else if (c == "1" || c == "2" || c == "3") { int i = c.toInt() - 1; setDevice(i, !devState[i]); }
  else if (c == "status") {
    logBoth("Nhiet do: " + String(temperature, 1) + " C, Do am: " + String(humidity, 0) + " %");
    logBoth(String("Cua: ") + (doorOpen ? "MO" : "KHOA") + " | " + deviceLine());
    return;
  }
  else {
    logBoth("Lenh: den/quat/tv/all on|off, 1|2|3, status");
    return;
  }
  showDevices(src);
}

void handleSerial() {
  static String line = "";
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n' || ch == '\r') { handleCommand(line, "Bluetooth"); line = ""; }
    else line += ch;
  }
#if USE_BLUETOOTH
  static String btLine = "";
  while (SerialBT.available()) {
    char ch = SerialBT.read();
    if (ch == '\n' || ch == '\r') { handleCommand(btLine, "Bluetooth"); btLine = ""; }
    else btLine += ch;
  }
#endif
}

// ====================== Man hinh chinh ======================
void updateDHT() {
  if (millis() - lastDht < 2000) return;
  lastDht = millis();
  // Tam dung ngat timer cua IRremote de DHT22 doc dung thoi gian bit
  IrReceiver.stop();
  TempAndHumidity d = dht.getTempAndHumidity();
  IrReceiver.start();
  if (dht.getStatus() == 0) { temperature = d.temperature; humidity = d.humidity; }
  else Serial.printf("[DHT] loi: %s\n", dht.getStatusString());
}

void drawHome() {
  if (millis() < msgUntil) return;            // dang hien thong bao
  if (millis() - lastLcd < 500) return;
  lastLcd = millis();
  char l1[17], l2[17];
  if (isnan(temperature)) snprintf(l1, sizeof(l1), "T:--.-%cC H:--%% ", 223);
  else snprintf(l1, sizeof(l1), "T:%4.1f%cC H:%2.0f%% ", temperature, 223, humidity);
  snprintf(l2, sizeof(l2), "%s D:%d Q:%d T:%d", doorOpen ? "MO  " : "KHOA",
           devState[0], devState[1], devState[2]);
  lcd.setCursor(0, 0); lcd.print(l1); lcd.print("                ");
  lcd.setCursor(0, 1); lcd.print(l2); lcd.print("                ");
}

// ====================== setup / loop ======================
void setup() {
  Serial.begin(115200);
#if USE_BLUETOOTH
  SerialBT.begin("SmartHome-ESP32");
#endif
  for (int i = 0; i < 3; i++) { pinMode(RELAY_PIN[i], OUTPUT); digitalWrite(RELAY_PIN[i], LOW); }
  pinMode(PIN_FP_BTN, INPUT_PULLUP);
  pinMode(PIN_FP_SW, INPUT);
  pinMode(PIN_BUZZER, OUTPUT);

  lcd.init();
  lcd.backlight();
  dht.setup(PIN_DHT, DHTesp::DHT22);
  doorServo.attach(PIN_SERVO, 500, 2400);
  doorServo.write(SERVO_LOCK);
  IrReceiver.begin(PIN_IR, DISABLE_LED_FEEDBACK);

  showMsg("  SMART HOME", "  Khoi dong...", 1500);
  Serial.println("=== SMART HOME san sang ===");
  Serial.println("Mat khau mac dinh: 1234 (nhap roi bam #)");
  Serial.println("Lenh Bluetooth: den/quat/tv/all on|off, 1|2|3, status");
}

void loop() {
  char k = keypad.getKey();
  if (k) handleKey(k);

  handleFingerprint();
  handleIR();
  handleSerial();
  updateDHT();

  // Tu dong khoa cua
  if (doorOpen && !changeMode && millis() - doorOpenedAt > AUTO_LOCK_MS) lockDoor();

  drawHome();
  delay(10);
}