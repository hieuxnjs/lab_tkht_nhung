# BÁO CÁO THỰC HÀNH THIẾT KẾ HỆ THỐNG NHÚNG
## LAB 3.1: XÂY DỰNG HỆ THỐNG QUẢN LÝ NÔNG TRẠI THÔNG MINH (SMART FARM)

---

## 1. Kiến trúc tổng thể hệ thống

Hệ thống **Quản lý nông trại thông minh (Smart Farm)** được thiết kế theo mô hình IoT 4 tầng, kết hợp khả năng xử lý tự động tại biên (Edge Computing trên vi điều khiển ESP32) với khả năng giám sát, điều khiển từ xa theo thời gian thực thông qua ứng dụng Web đa thiết bị:

```text
┌─────────────────────────┐       MQTT (TCP/1883)       ┌─────────────────────────┐
│   TẦNG THIẾT BỊ BIÊN    │ ◄─────────────────────────► │   TẦNG TRUNG GIAN       │
│  ESP32 DevKit-C V4      │   /telemetry, /state, /cmd  │   MQTT Broker           │
│  (Cảm biến & Chấp hành) │                             │   (broker.hivemq.com)   │
└─────────────────────────┘                             └────────────┬────────────┘
                                                                     │ MQTT
                                                                     ▼
┌─────────────────────────┐     WebSocket / REST API    ┌─────────────────────────┐
│  TẦNG ỨNG DỤNG          │ ◄─────────────────────────► │   TẦNG MÁY CHỦ          │
│  Web Dashboard          │     Đồng bộ trạng thái      │   Node.js + Express     │
│  (PC & Điện thoại)      │     và biểu đồ real-time    │   + Socket.IO           │
└─────────────────────────┘                             └─────────────────────────┘
```

* **Tầng thiết bị biên (Wokwi - ESP32):** Thu thập thông số môi trường từ cảm biến, hiển thị tại chỗ qua màn hình LCD 20x4, tự động vận hành thiết bị theo ngưỡng an toàn và giao tiếp mạng qua Wi-Fi.
* **Tầng trung gian (Message Broker):** Sử dụng giao thức MQTT nhẹ, độ trễ thấp thông qua `broker.hivemq.com` (cổng `1883`) để định tuyến bản tin hai chiều giữa mạch mô phỏng Wokwi trên đám mây và máy chủ cục bộ.
* **Tầng máy chủ (Backend - Node.js):** Duy trì kết nối MQTT bền vững, lưu trữ bộ đệm lịch sử 50 mẫu cảm biến gần nhất, cung cấp REST API và mở kênh WebSocket (Socket.IO) để đồng bộ trạng thái tức thời tới mọi trình duyệt.
* **Tầng ứng dụng (Frontend - Web Responsive):** Giao diện trực quan dùng được trên cả máy tính và điện thoại, hiển thị thông số môi trường, biểu đồ diễn biến, công tắc gạt điều khiển thiết bị, 4 mức đóng/mở mái che và thanh trượt cài đặt ngưỡng tự động.

---

## 2. Thuyết minh sơ đồ nguyên lý phần cứng

### 2.1. Khối xử lý trung tâm và nguyên tắc phân phối nguồn
* **Vi điều khiển trung tâm:** Module **ESP32 DevKit-C V4** tích hợp sẵn Wi-Fi 2.4 GHz, bộ chuyển đổi ADC độ phân giải 12-bit (dải giá trị `0 – 4095`), giao tiếp nối tiếp I2C và bộ tạo xung PWM phần cứng.
* **Phân tách đường nguồn cấp:**
  * **Nguồn `3.3V`:** Cấp cho toàn bộ khối cảm biến đầu vào (`DHT22`, chiết áp độ ẩm đất, quang điện trở `LDR`, chiết áp trượt mực nước) nhằm đảm bảo mức điện áp tín hiệu đầu vào không vượt quá ngưỡng chịu đựng `3.3V` của các chân GPIO trên ESP32.
  * **Nguồn `5V`:** Cấp cho khối chấp hành và hiển thị công suất lớn hơn (`3 module Relay`, động cơ `Servo` mái che, màn hình `LCD 20x4`) để đảm bảo dòng điện ổn định, tránh sụt áp gây reset vi điều khiển. Toàn bộ linh kiện dùng chung một đường tham chiếu đất (`GND`).
* **Lựa chọn nhóm chân ADC1:** Khi ESP32 bật Wi-Fi, bộ chuyển đổi `ADC2` bị chiếm dụng bởi trình điều khiển mạng không dây. Vì vậy, tất cả cảm biến xuất tín hiệu tương tự đều được đấu nối vào nhóm chân **ADC1** (`GPIO 32`, `GPIO 34`, `GPIO 35`) để đảm bảo đọc dữ liệu chính xác, không xung đột.

### 2.2. Bảng phân chân và chức năng linh kiện

| Khối chức năng | Linh kiện trên Wokwi | Chuẩn giao tiếp | Chân ESP32 | Nguyên lý hoạt động & Quy đổi tín hiệu |
| :--- | :--- | :--- | :--- | :--- |
| **Cảm biến môi trường** | Cảm biến nhiệt độ & độ ẩm `DHT22` | Digital (1-Wire) | `GPIO 15` | Truyền dữ liệu số nhiệt độ (°C) và độ ẩm không khí (%) trực tiếp về vi điều khiển. |
| **Cảm biến độ ẩm đất** | Chiết áp xoay (`Potentiometer`) | Analog (`ADC1`) | `GPIO 34` | Mô phỏng điện áp cảm biến độ ẩm đất (`0 – 3.3V`), quy đổi tuyến tính `0 – 4095` sang `0 – 100%`. |
| **Cảm biến ánh sáng** | Quang điện trở (`Photoresistor LDR`) | Analog (`ADC1`) | `GPIO 35` | Xuất điện áp giảm dần theo độ rọi; firmware đảo dải `4095 → 0` sang `0 → 2000 lux`. |
| **Cảm biến mực nước** | Chiết áp trượt (`Slide Pot`) | Analog (`ADC1`) | `GPIO 32` | Mô phỏng mức nước trong bể chứa, quy đổi `0 – 4095` sang `0 – 100%`. |
| **Cảm biến mưa** | Công tắc gạt (`Slide Switch`) | Digital Input (`PULLUP`) | `GPIO 4` | Gạt sang trái nối `GND` (`LOW`) báo hiệu **Đang mưa**; gạt sang phải (`HIGH`) báo hiệu **Tạnh ráo**. |
| **Nút chuyển chế độ** | Nút nhấn (`Pushbutton`) | Digital Input (`PULLUP`) | `GPIO 5` | Chuyển đổi nhanh giữa hai chế độ `AUTO` và `MANUAL` ngay tại vườn (chống dội phím `400 ms`). |
| **Chấp hành tưới tiêu** | `Relay 1` + LED xanh lá + R `220Ω` | Digital Output | `GPIO 25` | Kích mức cao (`HIGH`) đóng tiếp điểm thường mở `NO`, cấp nguồn `5V` bật LED mô phỏng máy bơm. |
| **Chấp hành chiếu sáng** | `Relay 2` + LED vàng + R `220Ω` | Digital Output | `GPIO 26` | Kích mức cao (`HIGH`) đóng tiếp điểm `NO`, bật LED mô phỏng đèn chiếu sáng bổ sung. |
| **Chấp hành thông gió** | `Relay 3` + LED xanh dương + R `220Ω` | Digital Output | `GPIO 27` | Kích mức cao (`HIGH`) đóng tiếp điểm `NO`, bật LED mô phỏng quạt thông gió làm mát. |
| **Chấp hành mái che** | Động cơ `Servo` | PWM (`50 Hz`) | `GPIO 13` | Điều chế độ rộng xung (`500 – 2400 µs`) xoay các góc: `0°` (Mở), `45°` (Mở 1/2), `60°` (Mở hé), `90°` (Đóng). |
| **Cảnh báo tại chỗ** | Còi báo (`Buzzer`) | Digital Output | `GPIO 14` | Kích mức cao (`HIGH`) phát âm thanh cảnh báo khi bể cạn nước, nhiệt độ quá cao hoặc đất quá khô. |
| **Hiển thị tại chỗ** | Màn hình `LCD 20x4 I2C` (địa chỉ `0x27`) | I2C (`400 kHz`) | `GPIO 21` (SDA)<br>`GPIO 22` (SCL) | Hiển thị xoay vòng 3 trang thông tin môi trường, trạng thái thiết bị và cảnh báo tại vườn. |

---

## 3. Giải thích chi tiết mã nguồn Firmware trên Wokwi (`sketch.ino`)

Chương trình trên ESP32 được tổ chức theo kiến trúc **lập trình hướng sự kiện kết hợp đa nhiệm bất đồng bộ (Non-blocking)** dùng hàm `millis()`, tuyệt đối không dùng hàm `delay()` trong vòng lặp chính để tránh làm nghẽn việc nhận bản tin MQTT.

### 3.1. Cấu trúc dữ liệu và các topic MQTT
* **Định danh kênh truyền:** Sử dụng hằng số `BASE_TOPIC` (`tkhtnhung/hieu/lab3.1_smartfarm`) làm gốc cho 4 kênh con:
  * `/telemetry`: Gửi dữ liệu cảm biến định kỳ.
  * `/state`: Gửi trạng thái thiết bị ngay khi có sự thay đổi (kèm cờ `retain = true` để Broker lưu trạng thái cuối cùng).
  * `/cmd`: Lắng nghe lệnh điều khiển từ Server gửi xuống.
  * `/status`: Báo trạng thái trực tuyến (`online` / `offline`).
* **3 cấu trúc `struct` quản lý trạng thái:**
  * `Sensors sv`: Lưu giá trị tức thời của 6 cảm biến (`temp`, `humi`, `soil`, `lux`, `tank`, `rain`).
  * `Devices dev`: Lưu trạng thái điều khiển của 4 cơ cấu chấp hành (`pump`, `light`, `fan`, góc `roof`).
  * `Config cfg`: Lưu 5 ngưỡng vận hành tự động (`soilMin`, `tempMax`, `luxMin`, `luxMax`, `tankMin`).

### 3.2. Giải thích các hàm cốt lõi trong `sketch.ino`

1. **`connectWiFi()`:**
   * Thiết lập chế độ trạm `WiFi.mode(WIFI_STA)` và truyền tham số kênh cố định `WiFi.begin(WIFI_SSID, WIFI_PASS, 6)` vì mạng ảo `Wokwi-GUEST` hoạt động cố định trên kênh 6. Cách này bỏ qua bước quét 13 kênh tần số, giúp ESP32 kết nối Wi-Fi chỉ trong khoảng `1 – 2 giây`.
2. **`mqttConnect()`:**
   * Tạo mã định danh duy nhất `cid` dựa trên địa chỉ MAC phần cứng (`ESP.getEfuseMac()`).
   * Đăng ký thông điệp di chúc **Last Will and Testament (LWT)** với nội dung `"offline"` tại topic `/status`. Nếu mạch mô phỏng bị ngắt đột ngột, MQTT Broker tự động phát thông báo `"offline"` cho Server.
   * Ngay khi kết nối thành công, hàm đăng ký nhận tin tại topic `/cmd` và gọi `publishState()` để đồng bộ trạng thái ban đầu lên Web.
3. **`readSensors()`:**
   * Đọc nhiệt độ, độ ẩm từ `DHT22` (kiểm tra `!isnan()` để loại bỏ giá trị lỗi).
   * Đọc giá trị ADC 12-bit từ `GPIO 34` (độ ẩm đất) và `GPIO 32` (mực nước) rồi quy đổi sang phần trăm `0 – 100%` qua hàm `adcToPercent()`.
   * Đọc quang trở `LDR` tại `GPIO 35` và dùng `map(rawL, 4095, 0, 0, 2000)` để đảo chiều tín hiệu analog thành cường độ sáng `lux` thuận chiều tự nhiên.
   * Đọc trạng thái công tắc mưa tại `GPIO 4` (`LOW` tương ứng trời mưa).
4. **`autoControl()` (Thuật toán tự động có vùng trễ Hysteresis):**
   * Chỉ thực thi khi biến `autoMode == true`.
   * Áp dụng vùng trễ giữa ngưỡng bật và ngưỡng tắt (ví dụ: bật bơm khi `soil < soilMin` và chỉ tắt khi `soil >= soilMin + 10`; đóng mái che `90°` khi có mưa hoặc `lux >= luxMax`, chỉ mở lại `0°` khi tạnh mưa và `lux <= luxMax - 150`) nhằm ngăn chặn hiện tượng Relay hoặc Servo đóng/mở liên tục khi giá trị cảm biến dao động quanh điểm ngưỡng.
   * So sánh trạng thái thiết bị trước và sau khi tính toán (`prev` vs `dev`); nếu có bất kỳ thiết bị nào đổi trạng thái, hàm lập tức xuất tín hiệu ra phần cứng (`applyDevices()`) và đẩy gói tin `/state` lên Server.
5. **`checkAlarm()`:**
   * Kiểm tra 3 điều kiện nguy hiểm theo thứ tự ưu tiên: cạn nước bể (`tank < tankMin`), quá nhiệt (`temp > tempMax + 5°C`), đất quá khô (`soil < 10%`). Khi phát hiện bất thường, chân `GPIO 14` được kích mức `HIGH` làm kêu còi `Buzzer` và gán chuỗi thông báo vào `alarmMsg`.
6. **`onMqttMessage()` (Hàm ngắt xử lý lệnh từ Server):**
   * Giải mã chuỗi JSON nhận được từ topic `/cmd` bằng thư viện `ArduinoJson`.
   * Cập nhật chế độ `auto`/`manual`, trạng thái thiết bị (chỉ cho phép điều khiển tay khi `autoMode == false`) hoặc các ngưỡng tự động mới.
   * Thực thi ngay ra phần cứng (`applyDevices()`) và gọi `publishState()` để xác nhận lại với Server.
7. **`loop()`:**
   * Duy trì kết nối mạng (`mqtt.loop()`).
   * Quét nút nhấn cứng `PIN_BTN_MODE` đổi chế độ tại chỗ.
   * **Nhịp `300 ms`:** Đọc cảm biến, chạy tự động và kiểm tra cảnh báo. Đặc biệt, nếu phát hiện biến `sv.rain` vừa thay đổi (người dùng gạt công tắc mưa), ESP32 lập tức gọi `publishTelemetry()` và `updateLcd()` mà không đợi hết chu kỳ 2 giây.
   * **Nhịp `2000 ms`:** Gửi gói dữ liệu môi trường tổng hợp lên `/telemetry`.
   * **Nhịp `2500 ms`:** Xoay vòng hiển thị 3 trang thông tin trên màn hình `LCD 20x4` (đã ép xung bus I2C lên `400 kHz` để vẽ chữ mượt mà).

---

## 4. Giải thích chi tiết mã nguồn Server Backend (`server.js`)

File `server.js` đóng vai trò **cầu nối giao thức (Protocol Bridge)** chuyển đổi qua lại giữa giao thức **MQTT** (giao tiếp với phần cứng ESP32) và giao thức **WebSocket / HTTP** (giao tiếp với trình duyệt người dùng).

### 4.1. Khởi tạo máy chủ và cấu hình tối ưu độ trễ
* **Express & HTTP Server:** Phục vụ các tệp giao diện tĩnh trong thư mục `public/` và cung cấp các endpoint REST API (`/api/state`, `/api/history`, `/api/cmd`). Sử dụng middleware `compression()` để nén dữ liệu truyền tải.
* **Socket.IO Server:** Thiết lập ưu tiên giao vận `transports: ['websocket', 'polling']` để thiết lập kênh song công (Full-duplex) ngay từ đầu, loại bỏ độ trễ của cơ chế hỏi vòng HTTP truyền thống.
* **Bộ nhớ đệm trong RAM (`state` và `history`):** Lưu trạng thái hiện tại của toàn bộ nông trại dưới dạng đối tượng JSON truy xuất tức thì $O(1)$ và duy trì mảng `history` tối đa 50 điểm dữ liệu gần nhất (`MAX_HISTORY = 50`) để cấp cho biểu đồ khi có người dùng mới mở trang Web.

### 4.2. Luồng xử lý MQTT trên Backend
* **Kết nối bền vững & Tắt thuật toán Nagle:** Khi `mqttClient` kết nối thành công tới `broker.hivemq.com:1883`, server gọi `mqttClient.stream.setNoDelay(true)` để buộc hệ điều hành gửi các gói tin JSON nhỏ đi ngay lập tức thay vì gom gói chờ đầy bộ đệm TCP, giúp giảm đáng kể độ trễ điều khiển.
* **Xử lý bản tin đến (`mqttClient.on('message')`):**
  * Nhận tin từ `/status`: Cập nhật cờ `state.online` (`true`/`false`) và phát sự kiện `state_sync` xuống giao diện.
  * Nhận tin từ `/telemetry`: Cập nhật 6 thông số cảm biến, trạng thái thiết bị, cảnh báo; đẩy một điểm dữ liệu mới vào mảng `history` và phát sự kiện `telemetry` xuống toàn bộ trình duyệt đang mở.
  * Nhận tin từ `/state`: Cập nhật ngay trạng thái thiết bị vừa thay đổi và phát sự kiện `state_ack` để giao diện xác nhận thao tác.
* **Cơ chế giám sát nhịp tim (Heartbeat Watchdog):** Một bộ định thời `setInterval` chạy mỗi `2000 ms` kiểm tra mốc thời gian nhận gói tin cuối cùng (`lastPacketTs`). Nếu quá `7000 ms` không nhận được tín hiệu mới từ ESP32, server tự động chuyển `state.online = false` và báo lên Web trạng thái *"Chưa kết nối vườn"*.

### 4.3. Hàm điều phối lệnh `dispatchCommand(rawCmd)`
* Kiểm tra kết nối MQTT trước khi gửi; nếu broker đang mất kết nối sẽ trả về thông báo lỗi rõ ràng cho giao diện hiển thị Toast.
* **Gộp lệnh thông minh (Command Coalescing):** Nếu hệ thống đang ở chế độ `auto` mà người dùng bấm bật/tắt một thiết bị bất kỳ trên Web, hàm tự động chèn thêm `"mode": "manual"` vào cùng một gói JSON (ví dụ `{"mode":"manual","pump":1}`) để ESP32 chuyển chế độ và thực thi lệnh chỉ trong 1 gói tin duy nhất.
* Đóng gói JSON gọn nhẹ và phát hành xuống topic `tkhtnhung/hieu/lab3.1_smartfarm/cmd` với `QoS 0` để đạt tốc độ truyền nhanh nhất.

---

## 5. Mô tả chi tiết quá trình tương tác từ Wokwi đến Server (và ngược lại)

### 5.1. Kịch bản A: Người dùng thao tác trên Wokwi → Dữ liệu cập nhật lên Server và Web
Ví dụ: Người dùng **gạt công tắc mưa** sang trái (hoặc xoay biến trở độ ẩm đất xuống thấp) trên mạch mô phỏng Wokwi.

1. **Bước 1 – Thu nhận tín hiệu vật lý trên ESP32:**
   * Khi công tắc mưa gạt sang trái, chân `GPIO 4` bị kéo xuống mức điện áp `0V` (`LOW`).
   * Trong vòng `300 ms`, hàm `readSensors()` trong `loop()` đọc được `digitalRead(PIN_RAIN) == LOW` và gán `sv.rain = true`.
2. **Bước 2 – Xử lý tự động tại biên (nếu đang ở chế độ AUTO):**
   * Hàm `autoControl()` phát hiện `sv.rain == true`, lập tức quyết định đóng mái che (`dev.roof = 90`) và ngắt máy bơm (`dev.pump = false`).
   * Hàm `applyDevices()` xuất xung PWM đưa cánh tay động cơ `Servo` trên Wokwi quay góc `90°` và ngắt `Relay 1` (tắt LED xanh máy bơm).
   * Vì trạng thái thiết bị vừa thay đổi, ESP32 gọi `publishState()` gửi gói JSON `{"mode":"auto","pump":false,...,"roof":90}` lên topic `/state`.
3. **Bước 3 – Gửi dữ liệu cảm biến tức thời lên MQTT Broker:**
   * Vì phát hiện `prevRain != sv.rain`, vòng lặp `loop()` không chờ hết chu kỳ 2 giây mà gọi ngay `publishTelemetry()`, đóng gói chuỗi JSON chứa `"rain": true` và gửi qua Wi-Fi ảo `Wokwi-GUEST` tới `broker.hivemq.com:1883` tại topic `tkhtnhung/hieu/lab3.1_smartfarm/telemetry`.
4. **Bước 4 – Server Node.js tiếp nhận và xử lý:**
   * `mqttClient` trong `server.js` (đã subscribe sẵn topic `/telemetry` và `/state`) nhận bản tin ngay khi Broker định tuyến tới.
   * Server phân tích cú pháp JSON (`JSON.parse`), cập nhật đối tượng `state` trong RAM, lưu thêm một điểm dữ liệu mới vào mảng `history` và ghi nhận mốc thời gian `lastPacketTs`.
5. **Bước 5 – Đẩy dữ liệu thời gian thực xuống trình duyệt Web:**
   * Server gọi `io.emit('telemetry', { state, point })` để phát sự kiện qua kết nối WebSocket tới tất cả trình duyệt máy tính và điện thoại đang truy cập.
   * Mã JavaScript phía Frontend nhận sự kiện, cập nhật thẻ **Thời tiết** thành *"Đang mưa"*, chuyển trạng thái nút mái che sang **Đóng** và vẽ thêm một điểm mới lên biểu đồ Chart.js.

### 5.2. Kịch bản B: Người dùng thao tác trên Web → Thiết bị trên Wokwi thực thi
Ví dụ: Người dùng **gạt công tắc Bơm tưới nước** sang vị trí bật trên trình duyệt điện thoại hoặc máy tính.

1. **Bước 1 – Phản hồi giao diện tức thời (Optimistic UI):**
   * Ngay khi người dùng chạm vào thẻ *Bơm tưới nước*, hàm `toggleDev('pump')` trên trình duyệt cập nhật ngay hiệu ứng nút gạt sang màu xanh để tạo cảm giác phản hồi tức thì, đồng thời phát sự kiện WebSocket `socket.emit('cmd', { mode: 'manual', pump: 1 })` tới Server Node.js.
2. **Bước 2 – Server kiểm tra và phát lệnh qua MQTT:**
   * Hàm `dispatchCommand()` trong `server.js` nhận yêu cầu, chuẩn hóa dữ liệu thành chuỗi JSON tối giản `{"mode":"manual","pump":1}` và gọi `mqttClient.publish()` gửi xuống topic `tkhtnhung/hieu/lab3.1_smartfarm/cmd`.
3. **Bước 3 – ESP32 nhận lệnh và điều khiển phần cứng:**
   * Hàm `mqtt.loop()` trên ESP32 nhận bản tin từ Broker và tự động kích hoạt hàm callback `onMqttMessage()`.
   * Hàm `onMqttMessage()` giải mã JSON, chuyển `autoMode = false`, đặt `dev.pump = true` và gọi `applyDevices()` để xuất mức điện áp cao (`HIGH`) ra chân `GPIO 25`.
   * Trên màn hình mô phỏng Wokwi, cuộn hút của `Relay 1` đóng tiếp điểm thường mở `NO`, cấp nguồn `5V` làm **đèn LED xanh lá (Pump) sáng lên**.
4. **Bước 4 – Xác nhận hai chiều (Acknowledgement):**
   * Cuối hàm `onMqttMessage()`, ESP32 gọi `publishState()` gửi lại bản tin xác nhận trạng thái thực tế lên topic `/state`.
   * Server nhận gói `/state`, phát sự kiện `state_ack` xuống Web để đồng bộ trạng thái chính xác cho mọi thiết bị (máy tính và điện thoại) đang cùng mở trang quản lý.