# BÁO CÁO THỰC HÀNH THIẾT KẾ HỆ THỐNG NHÚNG

## LAB 3.2: XÂY DỰNG HỆ THỐNG QUẢN LÝ CÁC ĐÈN LED QUẢNG CÁO TỪ XA

---

## 1. Kiến trúc tổng thể hệ thống

Hệ thống **Quản lý đèn LED quảng cáo (LED Ads Studio)** được thiết kế theo mô hình IoT đa người dùng (Multi-tenant) gồm 4 tầng, trong đó **Server Backend (Node.js)** đóng vai trò trung tâm xử lý xác thực, phân quyền sở hữu thiết bị, lưu trữ dữ liệu bền vững và làm cầu nối giao tiếp thời gian thực với các mạch mô phỏng trên Wokwi:

```text
┌─────────────────────────────┐      MQTT (TCP/1883)       ┌─────────────────────────┐
│    TẦNG THIẾT BỊ BIÊN       │ ◄────────────────────────► │     TẦNG TRUNG GIAN     │
│  Wokwi: LED01, LED02 ...    │  .../cmd   &   .../state   │     MQTT Broker         │
│  (ESP32 + 4x MAX7219 32x8)  │                            │   (broker.hivemq.com)   │
└─────────────────────────────┘                            └────────────┬────────────┘
                                                                        │ MQTT
                                                                        ▼
┌─────────────────────────────┐   REST API + Socket.IO     ┌─────────────────────────┐
│      TẦNG ỨNG DỤNG          │ ◄────────────────────────► │     TẦNG MÁY CHỦ        │
│  Web Dashboard 3D           │   Xác thực Token & Push    │  Node.js + Express      │
│  (Điện thoại & Máy tính)    │   đồng bộ thời gian thực   │  + database.js (JSON)   │
└─────────────────────────────┘                            └─────────────────────────┘
```

---

## 2. Liệt kê linh kiện, cơ chế hoạt động và lý do lựa chọn

Mỗi biển LED quảng cáo (`LED01`, `LED02`) được mô phỏng trên một dự án Wokwi độc lập với cấu trúc phần cứng thống nhất:

| STT | Linh kiện trên Wokwi | Mã linh kiện | Chân nối ESP32 | Cơ chế hoạt động | Lý do lựa chọn |
| :-: | :--- | :--- | :--- | :--- | :--- |
| 1 | **Vi điều khiển ESP32 DevKit v1** | `board-esp32-devkit-v1` | — | Chạy firmware Arduino, kết nối Wi-Fi `Wokwi-GUEST`, xử lý bản tin MQTT và điều khiển ngoại vi qua giao tiếp SPI/GPIO. | Tích hợp sẵn Wi-Fi 2.4 GHz, có bộ nhớ NVS (`Preferences`) lưu cấu hình khi mất điện và hỗ trợ SPI phần cứng tốc độ cao. |
| 2 | **Ma trận LED 4× MAX7219 (32×8)** | `wokwi-max7219-matrix` (`chain: 4`, `layout: parola`) | `DIN → D23`<br>`CS → D5`<br>`CLK → D18`<br>`VCC → VIN`<br>`GND → GND` | 4 module LED 8×8 mắc nối tiếp (daisy-chain) dùng IC giải mã MAX7219, nhận dữ liệu nối tiếp qua bus SPI để quét hàng/cột và điều chỉnh độ sáng (0–15). | Chuẩn công nghiệp cho biển LED ma trận chạy chữ; chỉ tốn 3 chân điều khiển (`DIN, CS, CLK`) để quản lý 256 điểm ảnh, tương thích hoàn hảo với thư viện `MD_Parola`. |
| 3 | **LED xanh lá (ONLINE)** + Điện trở `220Ω` | `wokwi-led` + `wokwi-resistor` | `D2 → R1 → Anode`<br>`Cathode → GND` | Xuất mức cao (`HIGH`) khi ESP32 kết nối thành công tới MQTT Broker; xuất mức thấp (`LOW`) khi rớt mạng. Điện trở `220Ω` hạn dòng bảo vệ LED. | Giúp quan sát trực tiếp tình trạng kết nối mạng của biển quảng cáo ngay tại hiện trường mà không cần mở Serial Monitor. |
| 4 | **LED đỏ (ALERT)** + Điện trở `220Ω` | `wokwi-led` + `wokwi-resistor` | `D4 → R2 → Anode`<br>`Cathode → GND` | Sáng (`HIGH`) khi biển LED đang ở trạng thái tắt nguồn (`power = false`), tắt (`LOW`) khi biển đang trình chiếu bình thường. | Cảnh báo trực quan trạng thái tạm ngừng hiển thị của bảng quảng cáo. |
| 5 | **Nút nhấn ON/OFF tại chỗ** | `wokwi-pushbutton` | `D15` (`INPUT_PULLUP`) & `GND` | Bình thường chân `D15` ở mức `HIGH`; khi nhấn nút sẽ kéo xuống `LOW` (chống dội phím `250 ms`) để đảo trạng thái bật/tắt bảng LED. | Cho phép nhân viên bảo trì tắt/bật biển LED trực tiếp tại chỗ và kiểm thử khả năng đồng bộ ngược trạng thái từ phần cứng lên Web. |

---

## 3. Các chức năng đã xây dựng trong hệ thống

### 3.1. Chức năng phía thiết bị (Wokwi ESP32)
* Kết nối Wi-Fi và MQTT Broker tự động, tự kết nối lại khi mất mạng và hỗ trợ cơ chế **Last Will and Testament (LWT)** để báo `offline` ngay khi dừng mạch.
* Lưu giữ toàn bộ cấu hình (`power`, `text`, `brightness`, `speed`, `effect`) vào bộ nhớ không bay hơi **NVS (`Preferences`)** để tự khôi phục khi khởi động lại.
* Hỗ trợ **4 chế độ hiển thị đồng bộ** với Web: *Chạy sang trái*, *Chạy sang phải*, *Đứng yên* và *Nhấp nháy* (dùng thanh ghi `SHUTDOWN` của MAX7219).
* Điều khiển bật/tắt tại chỗ bằng nút cứng và gửi trạng thái phản hồi tức thời lên Server.

### 3.2. Chức năng phía Server & Giao diện Web (PC & Điện thoại)
* **Đăng nhập & Xác thực:** Mã hóa mật khẩu bằng thuật toán `scrypt` (kèm salt ngẫu nhiên) và cấp phát Token xác thực ký bằng `HMAC-SHA256` có thời hạn 24 giờ.
* **Quản lý người dùng (Dành cho Admin):** Tạo mới, chỉnh sửa, đổi mật khẩu, xóa tài khoản, **gạt công tắc khóa/mở quyền đăng nhập** và **phân quyền sở hữu** từng biển LED (`LED01`, `LED02`...) cho từng người dùng.
* **Quản lý & Điều khiển biển LED:**
  * Người dùng thường (`User`) chỉ nhìn thấy và điều khiển được các biển LED được gán cho mình.
  * Quản trị viên (`Admin`) quản lý toàn bộ biển LED, thêm/sửa/xóa thiết bị và có chức năng **Phát đồng loạt tất cả (`Broadcast`)** tới mọi biển LED cùng lúc.
  * Tự động chuẩn hóa tiếng Việt có dấu sang bảng mã ASCII in hoa không dấu trước khi gửi xuống ESP32.
  * **Mô phỏng bảng LED 32×8 thời gian thực trên Web:** Dùng chung bộ phông điểm ảnh 5×7 và đồng hồ tốc độ (`ms/cột`) với Wokwi; tự động tắt đèn và dừng chạy chữ trên Web khi thiết bị báo **Ngoại tuyến**.
* **Kho mẫu nội dung quảng cáo:** Lưu sẵn các câu khẩu hiệu mẫu kèm tốc độ, độ sáng và hiệu ứng để phát nhanh lên biển LED chỉ với 1 cú bấm.
* **Nhật ký hoạt động (Audit Log):** Ghi lại toàn bộ lịch sử đăng nhập, điều khiển thiết bị và thay đổi phân quyền theo thời gian thực.

---

## 4. Giải thích chi tiết mã nguồn

### 4.1. Mã nguồn Firmware trên Wokwi (`sketch.ino`)
* **Khởi tạo phần cứng & Topic (`setup()`):**
  * Cấu hình chân `D2`, `D4` là `OUTPUT`, `D15` là `INPUT_PULLUP`.
  * Tự động sinh 3 topic theo `NAMESPACE` và `DEVICE_ID`: `hvktmm/ledads/<ID>/cmd` (lệnh riêng), `hvktmm/ledads/all/cmd` (lệnh toàn hệ thống), và `hvktmm/ledads/<ID>/state` (trạng thái phản hồi).
  * Gọi `loadState()` để khôi phục nội dung cũ từ NVS, kết nối Wi-Fi kênh cố định `6` (`WiFi.begin(WIFI_SSID, WIFI_PASS, 6)`) để rút ngắn thời gian quét kênh trên Wokwi, sau đó kết nối MQTT Broker.
* **Điều khiển hiển thị đồng bộ (`applyAll()` & `loop()`):**
  * `applyAll()` thiết lập độ sáng `P.setIntensity(st.brightness)` và chọn chế độ hiển thị tương ứng trên thư viện `MD_Parola`.
  * Trong `loop()`, với chế độ `scroll_left` / `scroll_right`, hàm `P.displayAnimate()` dịch 1 cột điểm ảnh sau mỗi `st.speed` ms. Với chế độ `blink`, firmware giữ chữ căn giữa và đóng/mở chế độ `MD_MAX72XX::SHUTDOWN` theo chu kỳ `st.speed * 8` ms.
* **Xử lý lệnh & Phản hồi (`onMqttMessage()` & `handleCommand()`):**
  * Phân tích gói tin JSON nhận được từ topic `/cmd`, kiểm tra hợp lệ và cập nhật các trường thay đổi (`text`, `brightness`, `speed`, `effect`, `power`, `reboot`).
  * Nếu có thay đổi, lập tức gọi `applyAll()` để hiển thị ra LED Matrix, `saveState()` để lưu vào NVS và `publishState()` để xác nhận trạng thái mới về Server.
* **Nút cứng tại chỗ (`pollButton()`):**
  * Kiểm tra sườn xuống (`HIGH → LOW`) của chân `D15` với thời gian chống dội `250 ms`, đảo biến `st.power`, cập nhật màn hình và gọi `publishState()` để đồng bộ lên Web.

### 4.2. Mã nguồn Cơ sở dữ liệu (`database.js`)
* **Bảo mật mật khẩu (`hashPassword()`, `verifyPassword()`):** Sử dụng module `crypto` tích hợp sẵn của Node.js với hàm băm `scryptSync` và so sánh an toàn thời gian hằng (`timingSafeEqual`) để chống tấn công dò mật khẩu.
* **Lưu trữ bền vững (`loadDB()`, `saveDB()`):** Lưu toàn bộ 4 bảng dữ liệu (`users`, `devices`, `templates`, `logs`) vào tệp `data.json`. Khi ghi file, sử dụng cơ chế ghi file tạm (`data.json.tmp`) rồi đổi tên (`fs.renameSync`) để tránh hỏng dữ liệu nếu server bị tắt đột ngột.
* **Khởi tạo dữ liệu mẫu (`createInitialData()`):** Tự động tạo sẵn tài khoản `admin`, `user1`, `user2`, 2 biển LED (`LED01` gán cho `user1`, `LED02` gán cho `user2`) và 4 mẫu quảng cáo sẵn dùng.

### 4.3. Mã nguồn Máy chủ Backend (`server.js`)
* **Xác thực & Phân quyền (`requireAuth`, `requireAdmin`):** Kiểm tra `Authorization: Bearer <token>` trên mọi request HTTP và trong bước bắt tay (`io.use`) của Socket.IO. Kiểm tra trạng thái `user.active` để chặn ngay lập tức các tài khoản vừa bị Admin khóa.
* **Cầu nối MQTT (`mqttClient`):**
  * Kết nối tới `mqtt://broker.hivemq.com:1883`, bật `setNoDelay(true)` để giảm độ trễ gửi gói tin.
  * Đăng ký wildcard `hvktmm/ledads/+/state` để lắng nghe trạng thái từ mọi biển LED. Khi nhận được bản tin, cập nhật `data.json` và đẩy sự kiện `device_update` qua Socket.IO **chỉ tới đúng phòng `role:admin` và `user:<ownerId>`** để đảm bảo bảo mật dữ liệu giữa các người dùng.
  * Chạy bộ kiểm tra heartbeat mỗi 4 giây: nếu thiết bị quá 25 giây không gửi bản tin mới thì tự động đánh dấu `online = false` và thông báo xuống Web để dừng bảng LED.
* **REST API nghiệp vụ:**
  * `POST /api/auth/login` & `GET /api/bootstrap`: Đăng nhập và tải dữ liệu khởi tạo theo đúng quyền của người dùng.
  * `POST /api/devices/:id/cmd` & `POST /api/devices/broadcast/cmd`: Kiểm tra quyền sở hữu, chuẩn hóa chuỗi ASCII (`toAsciiLedText()`), lưu DB, publish lệnh xuống MQTT và ghi nhật ký.
  * Nhóm API CRUD cho `/api/devices`, `/api/templates`, `/api/users` và `/api/logs`.

---

## 5. Cấu trúc Payload MQTT (Publish & Subscribe)

Hệ thống sử dụng tiền tố chung `NAMESPACE = "hvktmm/ledads"`.

### 5.1. Khi Server gửi lệnh xuống ESP32 (Server Publish → ESP32 Subscribe)
* **Topic:** `hvktmm/ledads/<DEVICE_ID>/cmd` (gửi riêng 1 biển) hoặc `hvktmm/ledads/all/cmd` (Admin phát đồng loạt).
* **QoS:** `1` (đảm bảo bản tin tới đích ít nhất 1 lần).
* **Cấu trúc Payload JSON:** Chỉ cần chứa các trường thay đổi (hỗ trợ cập nhật từng phần):
  * *Ví dụ 1 — Cập nhật đầy đủ nội dung, hiệu ứng và tốc độ:*
    ```json
    {
      "text": "CHAO MUNG TAN SINH VIEN HVKTMM *",
      "effect": "scroll_left",
      "brightness": 12,
      "speed": 40,
      "power": true
    }
    ```
  * *Ví dụ 2 — Gạt nút tắt nguồn nhanh:*
    ```json
    {
      "power": false
    }
    ```
  * *Ví dụ 3 — Khởi động lại vi điều khiển từ xa:*
    ```json
    {
      "reboot": true
    }
    ```

### 5.2. Khi ESP32 gửi trạng thái về Server (ESP32 Publish → Server Subscribe)
* **Topic:** `hvktmm/ledads/<DEVICE_ID>/state` (Server subscribe bằng `hvktmm/ledads/+/state`).
* **Cờ Retained:** `true` (Broker lưu lại trạng thái gần nhất của biển LED).
* **Cấu trúc Payload JSON khi hoạt động bình thường (gửi khi khởi động, ngay sau khi thực thi lệnh, khi bấm nút cứng và định kỳ mỗi 15 giây):**
  ```json
  {
    "id": "LED01",
    "name": "Bien LED Cong truong KMA",
    "online": true,
    "power": true,
    "text": "CHAO MUNG TAN SINH VIEN HVKTMM *",
    "brightness": 12,
    "speed": 40,
    "effect": "scroll_left",
    "ip": "10.10.0.2",
    "rssi": -85,
    "uptime": 128
  }
  ```
* **Cấu trúc Payload Last Will (LWT) khi ESP32 mất kết nối đột ngột:**
  ```json
  {
    "id": "LED01",
    "online": false
  }
  ```

---

## 6. Mô tả chi tiết luồng xử lý khi người dùng thao tác

### 6.1. Luồng 1: Người dùng thao tác trực tiếp trên mạch Wokwi → Đồng bộ lên Server & Web
*Kịch bản: Nhân viên bấm nút cứng `ON/OFF` (chân `D15`) trên mạch `LED01` để tắt bảng quảng cáo.*

1. **Tầng thiết bị (Wokwi - `sketch.ino`):**
   * Hàm `pollButton()` phát hiện chân `D15` chuyển từ `HIGH` xuống `LOW` (đã qua kiểm tra chống dội `250 ms`).
   * Firmware đảo biến `st.power` từ `true` sang `false`.
   * Gọi `applyAll()`: xóa màn hình LED Matrix `MAX7219`, tạm dừng quét (`P.displaySuspend(true)`) và bật sáng đèn đỏ `ALERT` (`D4 = HIGH`).
   * Gọi `saveState()` để lưu `power = false` vào bộ nhớ NVS.
   * Gọi `publishState()` đóng gói toàn bộ trạng thái hiện tại thành JSON và publish lên topic `hvktmm/ledads/LED01/state` (kèm cờ `retain = true`).
2. **Tầng trung gian (MQTT Broker):**
   * `broker.hivemq.com` nhận bản tin từ `LED01`, lưu làm bản tin retained và chuyển tiếp ngay lập tức tới `server.js` (vốn đang subscribe `hvktmm/ledads/+/state`).
3. **Tầng máy chủ (`server.js` & `database.js`):**
   * Sự kiện `mqttClient.on('message')` trích xuất mã thiết bị `LED01` từ topic và parse JSON.
   * Cập nhật thuộc tính `device.power = false`, `device.online = true`, `device.lastSeen = Date.now()` trong bộ nhớ và gọi `saveDB()` ghi xuống `data.json`.
   * Dùng Socket.IO phát sự kiện `device_update` chứa bản ghi `LED01` mới tới đúng 2 phòng: `role:admin` và `user:u-user1` (chủ sở hữu `LED01`).
4. **Tầng ứng dụng (Web trên PC & Điện thoại):**
   * Trình duyệt nhận sự kiện `socket.on('device_update')`, cập nhật mảng `devices` và gọi `renderDevices()`.
   * Trên màn hình điện thoại và máy tính: công tắc gạt 3D của `LED01` tự động trượt sang **ĐÃ TẮT**, bảng LED mô phỏng tắt toàn bộ điểm sáng và hiện nhãn **"Đã tắt nguồn"**.

### 6.2. Luồng 2: Người dùng cập nhật nội dung từ Web/Điện thoại → Thực thi trên Wokwi
*Kịch bản: Tài khoản `user1` đăng nhập trên điện thoại, nhập nội dung `"Khuyến mãi 50%"`, chọn hiệu ứng `Chạy sang phải`, tốc độ `45 ms` và bấm "Phát lên Wokwi & Web".*

1. **Trình duyệt gửi yêu cầu:** Gửi `POST /api/devices/LED01/cmd` kèm `Authorization: Bearer <token>` và body JSON chứa các thông số mới.
2. **Server kiểm tra bảo mật & chuẩn hóa:**
   * Middleware `requireAuth` xác thực chữ ký Token và kiểm tra tài khoản `user1` chưa bị khóa.
   * Route kiểm tra `device.ownerId === req.user.id` (nếu `user1` cố tình gửi lệnh sang `LED02`, Server lập tức trả mã lỗi `403 Forbidden`).
   * Hàm `toAsciiLedText()` chuyển `"Khuyến mãi 50%"` thành `"KHUYEN MAI 50%"`.
3. **Server lưu trữ & phát lệnh MQTT:** Cập nhật `data.json`, ghi nhật ký vào `logs` và publish gói tin JSON xuống topic `hvktmm/ledads/LED01/cmd` (`QoS 1`).
4. **ESP32 nhận lệnh & thực thi:** Mạch `LED01` trên Wokwi nhận bản tin trong `onMqttMessage()`, cập nhật `st.text`, `st.effect`, `st.speed`, cho chữ `"KHUYEN MAI 50%"` chạy sang phải trên cụm 4 module `MAX7219`, lưu vào NVS và gọi `publishState()` gửi xác nhận ngược lại Server.
5. **Đồng bộ đa thiết bị:** Server nhận gói xác nhận từ `LED01/state` và phát `device_update` qua Socket.IO để mọi màn hình máy tính/điện thoại đang mở đều chạy chữ đồng bộ cùng tốc độ với Wokwi.