const express = require('express');
const http = require('http');
const path = require('path');
const os = require('os');
const cors = require('cors');
const compression = require('compression');
const mqtt = require('mqtt');
const { Server } = require('socket.io');

// ====== CẤU HÌNH (KHỚP VỚI FARM_ID = "hieu" TRÊN WOKWI) ======
const PORT       = process.env.PORT || 3000;
const MQTT_URL   = process.env.MQTT_URL || 'mqtt://broker.hivemq.com:1883';
const FARM_ID    = process.env.FARM_ID || 'hieu';
const BASE_TOPIC = `tkhtnhung/${FARM_ID}/lab3.1_smartfarm`;

const TOPIC_TELEMETRY = `${BASE_TOPIC}/telemetry`;
const TOPIC_STATE     = `${BASE_TOPIC}/state`;
const TOPIC_STATUS    = `${BASE_TOPIC}/status`;
const TOPIC_CMD       = `${BASE_TOPIC}/cmd`;

const app = express();
const server = http.createServer(app);
const io = new Server(server, {
  cors: { origin: '*' },
  transports: ['websocket', 'polling'],
  pingInterval: 10000,
  pingTimeout: 5000
});

app.use(cors());
app.use(compression());
app.use(express.json());
app.use(express.static(path.join(__dirname, 'public')));

// ====== TRẠNG THÁI HỆ THỐNG ======
const state = {
  online: false,
  mqttConnected: false,
  updatedAt: null,
  sensors: { temp: 0, humi: 0, soil: 0, lux: 0, tank: 0, rain: false },
  mode: 'auto',
  dev: { pump: false, light: false, fan: false, roof: 0 },
  cfg: { soilMin: 40, tempMax: 33, luxMin: 300, luxMax: 1500, tankMin: 20 },
  alarm: ''
};

const history = [];
const MAX_HISTORY = 50;
let lastPacketTs = 0;

// ====== KẾT NỐI MQTT ======
const mqttClient = mqtt.connect(MQTT_URL, {
  clientId: `be-smartfarm-${FARM_ID}-${Math.random().toString(16).slice(2, 8)}`,
  keepalive: 30,
  reconnectPeriod: 1500,
  connectTimeout: 5000,
  clean: true
});

mqttClient.on('connect', () => {
  state.mqttConnected = true;
  if (mqttClient.stream && typeof mqttClient.stream.setNoDelay === 'function') {
    mqttClient.stream.setNoDelay(true);
  }
  console.log(`[MQTT] Đã kết nối tới ${MQTT_URL}`);
  mqttClient.subscribe([TOPIC_TELEMETRY, TOPIC_STATE, TOPIC_STATUS], { qos: 0 }, (err) => {
    if (!err) console.log(`[MQTT] Đang theo dõi vườn: ${FARM_ID}`);
  });
});

mqttClient.on('close', () => {
  state.mqttConnected = false;
});

mqttClient.on('error', (err) => {
  console.error('[MQTT] Lỗi:', err.message);
});

mqttClient.on('message', (topic, buf) => {
  const raw = buf.toString();
  const nowStr = new Date().toLocaleTimeString('vi-VN');

  if (topic === TOPIC_STATUS) {
    state.online = (raw.trim() === 'online');
    io.emit('state_sync', state);
    return;
  }

  let d;
  try {
    d = JSON.parse(raw);
  } catch {
    return;
  }

  lastPacketTs = Date.now();
  state.online = true;
  state.updatedAt = nowStr;

  if (topic === TOPIC_TELEMETRY) {
    state.sensors = {
      temp: Number(d.temp ?? state.sensors.temp),
      humi: Number(d.humi ?? state.sensors.humi),
      soil: Number(d.soil ?? state.sensors.soil),
      lux:  Number(d.lux  ?? state.sensors.lux),
      tank: Number(d.tank ?? state.sensors.tank),
      rain: Boolean(d.rain)
    };
    if (d.mode) state.mode = d.mode;
    if (d.dev) {
      state.dev = {
        pump:  Boolean(d.dev.pump),
        light: Boolean(d.dev.light),
        fan:   Boolean(d.dev.fan),
        roof:  Number(d.dev.roof ?? 0)
      };
    }
    state.alarm = d.alarm ?? '';

    const point = {
      t: nowStr,
      temp: state.sensors.temp,
      humi: state.sensors.humi,
      soil: state.sensors.soil,
      tank: state.sensors.tank
    };
    history.push(point);
    if (history.length > MAX_HISTORY) history.shift();

    io.emit('telemetry', { state, point });
  } else if (topic === TOPIC_STATE) {
    if (d.mode) state.mode = d.mode;
    if (d.pump  !== undefined) state.dev.pump  = Boolean(d.pump);
    if (d.light !== undefined) state.dev.light = Boolean(d.light);
    if (d.fan   !== undefined) state.dev.fan   = Boolean(d.fan);
    if (d.roof  !== undefined) state.dev.roof  = Number(d.roof);
    if (d.alarm !== undefined) state.alarm     = d.alarm;

    io.emit('state_ack', { state });
  }
});

setInterval(() => {
  if (state.online && lastPacketTs > 0 && Date.now() - lastPacketTs > 7000) {
    state.online = false;
    io.emit('state_sync', state);
  }
}, 2000);

// ====== GỬI LỆNH ĐIỀU KHIỂN ======
function dispatchCommand(rawCmd = {}) {
  if (!state.mqttConnected) {
    return { ok: false, error: 'Máy chủ đang kết nối lại, vui lòng thử lại sau vài giây.' };
  }

  const payload = {};

  if (rawCmd.mode === 'auto' || rawCmd.mode === 'manual') {
    payload.mode = rawCmd.mode;
  }

  const hasDeviceCmd =
    rawCmd.pump !== undefined ||
    rawCmd.light !== undefined ||
    rawCmd.fan !== undefined ||
    rawCmd.roof !== undefined;

  if (hasDeviceCmd && state.mode === 'auto' && !payload.mode) {
    payload.mode = 'manual';
  }

  if (rawCmd.pump  !== undefined) payload.pump  = rawCmd.pump  ? 1 : 0;
  if (rawCmd.light !== undefined) payload.light = rawCmd.light ? 1 : 0;
  if (rawCmd.fan   !== undefined) payload.fan   = rawCmd.fan   ? 1 : 0;
  if (rawCmd.roof  !== undefined) {
    payload.roof = Math.max(0, Math.min(180, Math.round(Number(rawCmd.roof))));
  }

  let hasCfg = false;
  for (const key of ['soilMin', 'tempMax', 'luxMin', 'luxMax', 'tankMin']) {
    if (rawCmd[key] !== undefined && !Number.isNaN(Number(rawCmd[key]))) {
      const val = Math.round(Number(rawCmd[key]));
      payload[key] = val;
      state.cfg[key] = val;
      hasCfg = true;
    }
  }

  if (Object.keys(payload).length === 0) {
    return { ok: false, error: 'Không có thay đổi nào để gửi.' };
  }

  const jsonStr = JSON.stringify(payload);
  mqttClient.publish(TOPIC_CMD, jsonStr, { qos: 0, retain: false });
  console.log(`[LỆNH -> VƯỜN] ${jsonStr}`);

  if (hasCfg) {
    io.emit('cfg_sync', state.cfg);
  }
  return { ok: true, sent: payload };
}

// ====== REST API & SOCKET.IO ======
app.get('/api/state', (_req, res) => res.json(state));
app.get('/api/history', (_req, res) => res.json(history));
app.post('/api/cmd', (req, res) => {
  const result = dispatchCommand(req.body);
  res.status(result.ok ? 200 : 400).json(result);
});

io.on('connection', (socket) => {
  socket.emit('init', { state, history });

  socket.on('cmd', (cmd, ackCb) => {
    const res = dispatchCommand(cmd);
    if (typeof ackCb === 'function') ackCb(res);
  });
});

function getLanIP() {
  for (const list of Object.values(os.networkInterfaces())) {
    for (const net of list) {
      if (net.family === 'IPv4' && !net.internal) return net.address;
    }
  }
  return 'localhost';
}

server.listen(PORT, '0.0.0.0', () => {
  console.log('=====================================================');
  console.log(`Vườn đang theo dõi : ${FARM_ID}`);
  console.log(`Mở trên máy tính   : http://localhost:${PORT}`);
  console.log(`Mở trên điện thoại : http://${getLanIP()}:${PORT}`);
  console.log('=====================================================');
});