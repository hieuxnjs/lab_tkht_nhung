const express = require('express');
const http = require('http');
const path = require('path');
const os = require('os');
const crypto = require('crypto');
const cors = require('cors');
const compression = require('compression');
const mqtt = require('mqtt');
const { Server } = require('socket.io');
const { VALID_EFFECTS, getDB, saveDB, hashPassword, verifyPassword, addLog } = require('./database');

const PORT       = process.env.PORT || 3000;
const MQTT_URL   = process.env.MQTT_URL || 'mqtt://broker.hivemq.com:1883';
const NAMESPACE  = process.env.NAMESPACE || 'hvktmm/ledads';
const JWT_SECRET = process.env.JWT_SECRET || 'kma-ledads-secret-key-2026';

const app = express();
const server = http.createServer(app);
const io = new Server(server, {
  cors: { origin: '*' },
  transports: ['websocket', 'polling']
});

app.use(cors());
app.use(compression());
app.use(express.json());
app.use(express.static(path.join(__dirname, 'public')));

function signToken(payload) {
  const data = Buffer.from(JSON.stringify({
    ...payload,
    exp: Date.now() + 24 * 60 * 60 * 1000
  })).toString('base64url');
  const sig = crypto.createHmac('sha256', JWT_SECRET).update(data).digest('base64url');
  return `${data}.${sig}`;
}

function verifyToken(token) {
  if (!token || !token.includes('.')) return null;
  const [data, sig] = token.split('.');
  const expected = crypto.createHmac('sha256', JWT_SECRET).update(data).digest('base64url');
  if (sig !== expected) return null;
  try {
    const parsed = JSON.parse(Buffer.from(data, 'base64url').toString('utf8'));
    if (parsed.exp < Date.now()) return null;
    return parsed;
  } catch {
    return null;
  }
}

function toAsciiLedText(str = '') {
  return String(str)
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .replace(/đ/g, 'd')
    .replace(/Đ/g, 'D')
    .replace(/[^\x20-\x7E]/g, ' ')
    .trim()
    .toUpperCase();
}

function sanitizeUser(u) {
  const db = getDB();
  return {
    id: u.id,
    username: u.username,
    fullName: u.fullName,
    role: u.role,
    active: u.active,
    createdAt: u.createdAt,
    deviceIds: db.devices.filter(d => d.ownerId === u.id).map(d => d.id)
  };
}

function getDevicesForUser(user) {
  const db = getDB();
  const list = user.role === 'admin'
    ? db.devices
    : db.devices.filter(d => d.ownerId === user.id);

  return list.map(d => {
    const owner = db.users.find(u => u.id === d.ownerId);
    return { ...d, ownerName: owner ? owner.fullName : 'Chưa gán người quản lý' };
  });
}

function requireAuth(req, res, next) {
  const auth = req.headers.authorization || '';
  const token = auth.startsWith('Bearer ') ? auth.slice(7) : '';
  const decoded = verifyToken(token);
  if (!decoded) return res.status(401).json({ error: 'Phiên đăng nhập hết hạn, vui lòng đăng nhập lại.' });

  const user = getDB().users.find(u => u.id === decoded.id);
  if (!user || !user.active) {
    return res.status(403).json({ error: 'Tài khoản không tồn tại hoặc đã bị khóa.' });
  }
  req.user = user;
  next();
}

function requireAdmin(req, res, next) {
  if (req.user.role !== 'admin') {
    return res.status(403).json({ error: 'Chức năng này chỉ dành cho Quản trị viên (Admin).' });
  }
  next();
}

// ====== MQTT BRIDGE ======
let mqttConnected = false;
const mqttClient = mqtt.connect(MQTT_URL, {
  clientId: `be-ledads-${Math.random().toString(16).slice(2, 8)}`,
  keepalive: 30,
  reconnectPeriod: 2000,
  clean: true
});

mqttClient.on('connect', () => {
  mqttConnected = true;
  if (mqttClient.stream && typeof mqttClient.stream.setNoDelay === 'function') {
    mqttClient.stream.setNoDelay(true);
  }
  console.log(`[MQTT] Đã kết nối tới ${MQTT_URL}`);
  mqttClient.subscribe(`${NAMESPACE}/+/state`, { qos: 1 });
  io.emit('broker_status', { mqttConnected: true });
});

mqttClient.on('close', () => {
  mqttConnected = false;
  io.emit('broker_status', { mqttConnected: false });
});

mqttClient.on('message', (topic, buf) => {
  const match = topic.match(new RegExp(`^${NAMESPACE}/([^/]+)/state$`));
  if (!match) return;

  let data;
  try {
    data = JSON.parse(buf.toString());
  } catch {
    return;
  }

  const devId = (data.id || match[1]).toUpperCase();
  const db = getDB();
  let device = db.devices.find(d => d.id === devId);

  if (!device) {
    device = {
      id: devId,
      name: data.name || `Biển LED ${devId}`,
      location: 'Tự động phát hiện từ Wokwi',
      ownerId: 'u-admin',
      online: false,
      power: true,
      text: '',
      brightness: 10,
      speed: 45,
      effect: 'scroll_left',
      ip: '--',
      rssi: 0,
      uptime: 0,
      lastSeen: null
    };
    db.devices.push(device);
  }

  if (data.online === false) {
    device.online = false;
  } else {
    device.online = true;
    device.lastSeen = Date.now();
    if (data.power !== undefined) device.power = Boolean(data.power);
    if (data.text !== undefined) device.text = String(data.text);
    if (data.brightness !== undefined) device.brightness = Number(data.brightness);
    if (data.speed !== undefined) device.speed = Number(data.speed);
    if (VALID_EFFECTS.includes(data.effect)) device.effect = data.effect;
    if (data.ip !== undefined) device.ip = String(data.ip);
    if (data.rssi !== undefined) device.rssi = Number(data.rssi);
    if (data.uptime !== undefined) device.uptime = Number(data.uptime);
  }

  saveDB();

  const owner = db.users.find(u => u.id === device.ownerId);
  const enriched = { ...device, ownerName: owner ? owner.fullName : 'Chưa gán' };

  io.to('role:admin').emit('device_update', enriched);
  if (device.ownerId) {
    io.to(`user:${device.ownerId}`).emit('device_update', enriched);
  }
});

// Quá 25 giây không nhận heartbeat -> đánh dấu Offline và dừng bảng LED trên Web
setInterval(() => {
  const db = getDB();
  let changed = false;
  for (const d of db.devices) {
    if (d.online && d.lastSeen && Date.now() - d.lastSeen > 25000) {
      d.online = false;
      changed = true;
      const owner = db.users.find(u => u.id === d.ownerId);
      const enriched = { ...d, ownerName: owner ? owner.fullName : 'Chưa gán' };
      io.to('role:admin').emit('device_update', enriched);
      if (d.ownerId) io.to(`user:${d.ownerId}`).emit('device_update', enriched);
    }
  }
  if (changed) saveDB();
}, 4000);

function emitLog(entry) {
  io.emit('new_log', entry);
}

// ====== AUTH & BOOTSTRAP ======
app.post('/api/auth/login', (req, res) => {
  const { username, password } = req.body || {};
  const db = getDB();
  const user = db.users.find(u => u.username.toLowerCase() === String(username || '').trim().toLowerCase());

  if (!user || !verifyPassword(password, user.passwordHash)) {
    return res.status(401).json({ error: 'Tên đăng nhập hoặc mật khẩu không chính xác.' });
  }
  if (!user.active) {
    return res.status(403).json({ error: 'Tài khoản của bạn đang bị khóa. Vui lòng liên hệ Admin.' });
  }

  const token = signToken({ id: user.id, role: user.role });
  emitLog(addLog(user.username, 'Đăng nhập', `${user.fullName} đã truy cập hệ thống`, 'success'));
  res.json({ token, user: sanitizeUser(user) });
});

app.get('/api/bootstrap', requireAuth, (req, res) => {
  const db = getDB();
  res.json({
    user: sanitizeUser(req.user),
    devices: getDevicesForUser(req.user),
    templates: db.templates,
    users: req.user.role === 'admin' ? db.users.map(sanitizeUser) : [],
    logs: db.logs.slice(0, 60),
    mqttConnected
  });
});

// ====== ĐIỀU KHIỂN BIỂN LED ======
app.post('/api/devices/:id/cmd', requireAuth, (req, res) => {
  const devId = req.params.id.toUpperCase();
  const db = getDB();
  const device = db.devices.find(d => d.id === devId);

  if (!device) return res.status(404).json({ error: 'Không tìm thấy biển LED này.' });
  if (req.user.role !== 'admin' && device.ownerId !== req.user.id) {
    return res.status(403).json({ error: 'Bạn không có quyền điều khiển biển LED của người khác.' });
  }
  if (!mqttConnected) {
    return res.status(503).json({ error: 'Máy chủ đang kết nối lại MQTT Broker, thử lại sau vài giây.' });
  }

  const body = req.body || {};
  const cmd = {};

  if (body.power !== undefined) {
    cmd.power = Boolean(body.power);
    device.power = cmd.power;
  }
  if (body.text !== undefined) {
    const cleanText = toAsciiLedText(body.text);
    if (!cleanText) return res.status(400).json({ error: 'Nội dung quảng cáo không được để trống.' });
    cmd.text = cleanText.slice(0, 155);
    device.text = cmd.text;
  }
  if (body.brightness !== undefined) {
    cmd.brightness = Math.max(0, Math.min(15, Number(body.brightness)));
    device.brightness = cmd.brightness;
  }
  if (body.speed !== undefined) {
    cmd.speed = Math.max(15, Math.min(200, Number(body.speed)));
    device.speed = cmd.speed;
  }
  if (VALID_EFFECTS.includes(body.effect)) {
    cmd.effect = body.effect;
    device.effect = cmd.effect;
  }
  if (body.reboot) cmd.reboot = true;

  saveDB();

  mqttClient.publish(`${NAMESPACE}/${devId}/cmd`, JSON.stringify(cmd), { qos: 1 });

  const owner = db.users.find(u => u.id === device.ownerId);
  const enriched = { ...device, ownerName: owner ? owner.fullName : 'Chưa gán' };
  io.to('role:admin').emit('device_update', enriched);
  if (device.ownerId) io.to(`user:${device.ownerId}`).emit('device_update', enriched);

  emitLog(addLog(req.user.username, `Điều khiển ${devId}`, JSON.stringify(cmd), 'info'));
  res.json({ ok: true, device: enriched });
});

app.post('/api/devices/broadcast/cmd', requireAuth, requireAdmin, (req, res) => {
  if (!mqttConnected) return res.status(503).json({ error: 'Chưa kết nối MQTT Broker.' });

  const body = req.body || {};
  const cmd = {};
  if (body.power !== undefined) cmd.power = Boolean(body.power);
  if (body.text !== undefined) cmd.text = toAsciiLedText(body.text).slice(0, 155);
  if (body.brightness !== undefined) cmd.brightness = Math.max(0, Math.min(15, Number(body.brightness)));
  if (body.speed !== undefined) cmd.speed = Math.max(15, Math.min(200, Number(body.speed)));
  if (VALID_EFFECTS.includes(body.effect)) cmd.effect = body.effect;

  const db = getDB();
  for (const d of db.devices) {
    Object.assign(d, cmd);
    const owner = db.users.find(u => u.id === d.ownerId);
    io.emit('device_update', { ...d, ownerName: owner ? owner.fullName : 'Chưa gán' });
  }
  saveDB();

  mqttClient.publish(`${NAMESPACE}/all/cmd`, JSON.stringify(cmd), { qos: 1 });
  emitLog(addLog(req.user.username, 'Phát toàn hệ thống', JSON.stringify(cmd), 'warn'));
  res.json({ ok: true });
});

app.post('/api/devices', requireAuth, requireAdmin, (req, res) => {
  const { id, name, location, ownerId } = req.body || {};
  const cleanId = String(id || '').trim().toUpperCase();
  if (!cleanId || !name) {
    return res.status(400).json({ error: 'Vui lòng nhập Mã thiết bị (VD: LED03) và Tên biển LED.' });
  }
  const db = getDB();
  if (db.devices.some(d => d.id === cleanId)) {
    return res.status(409).json({ error: `Mã biển LED "${cleanId}" đã tồn tại.` });
  }

  const newDev = {
    id: cleanId,
    name: String(name).trim(),
    location: String(location || 'Chưa cập nhật vị trí').trim(),
    ownerId: ownerId || req.user.id,
    online: false,
    power: true,
    text: `XIN CHAO - ${cleanId} *`,
    brightness: 10,
    speed: 45,
    effect: 'scroll_left',
    ip: '--',
    rssi: 0,
    uptime: 0,
    lastSeen: null
  };
  db.devices.push(newDev);
  saveDB();

  emitLog(addLog(req.user.username, 'Thêm biển LED', `${cleanId} - ${newDev.name}`, 'success'));
  res.json({ ok: true, devices: getDevicesForUser(req.user) });
});

app.put('/api/devices/:id', requireAuth, requireAdmin, (req, res) => {
  const devId = req.params.id.toUpperCase();
  const db = getDB();
  const device = db.devices.find(d => d.id === devId);
  if (!device) return res.status(404).json({ error: 'Không tìm thấy biển LED.' });

  const { name, location, ownerId } = req.body || {};
  if (name) device.name = String(name).trim();
  if (location !== undefined) device.location = String(location).trim();
  if (ownerId !== undefined) device.ownerId = ownerId;
  saveDB();

  emitLog(addLog(req.user.username, 'Cập nhật biển LED', `Đã cập nhật cấu hình ${devId}`, 'info'));
  res.json({ ok: true, devices: getDevicesForUser(req.user) });
});

app.delete('/api/devices/:id', requireAuth, requireAdmin, (req, res) => {
  const devId = req.params.id.toUpperCase();
  const db = getDB();
  const idx = db.devices.findIndex(d => d.id === devId);
  if (idx === -1) return res.status(404).json({ error: 'Không tìm thấy biển LED.' });
  db.devices.splice(idx, 1);
  saveDB();

  emitLog(addLog(req.user.username, 'Xóa biển LED', `Đã xóa thiết bị ${devId}`, 'warn'));
  res.json({ ok: true, devices: getDevicesForUser(req.user) });
});

// ====== KHO MẪU NỘI DUNG ======
app.post('/api/templates', requireAuth, (req, res) => {
  const { title, text, effect, speed, brightness } = req.body || {};
  if (!title || !text) return res.status(400).json({ error: 'Vui lòng nhập tiêu đề và nội dung mẫu.' });
  const db = getDB();
  const tpl = {
    id: 'tpl-' + Date.now(),
    title: String(title).trim(),
    text: toAsciiLedText(text).slice(0, 155),
    effect: VALID_EFFECTS.includes(effect) ? effect : 'scroll_left',
    speed: Math.max(15, Math.min(200, Number(speed || 45))),
    brightness: Math.max(0, Math.min(15, Number(brightness || 10)))
  };
  db.templates.unshift(tpl);
  saveDB();

  emitLog(addLog(req.user.username, 'Thêm mẫu quảng cáo', tpl.title, 'success'));
  res.json({ ok: true, templates: db.templates });
});

app.delete('/api/templates/:id', requireAuth, (req, res) => {
  const db = getDB();
  const idx = db.templates.findIndex(t => t.id === req.params.id);
  if (idx !== -1) {
    db.templates.splice(idx, 1);
    saveDB();
  }
  res.json({ ok: true, templates: db.templates });
});

// ====== QUẢN LÝ NGƯỜI DÙNG (ADMIN) ======
app.post('/api/users', requireAuth, requireAdmin, (req, res) => {
  const { username, password, fullName, role, deviceIds } = req.body || {};
  const cleanUser = String(username || '').trim().toLowerCase();
  if (!cleanUser || !password || !fullName) {
    return res.status(400).json({ error: 'Vui lòng điền đầy đủ tên đăng nhập, mật khẩu và họ tên.' });
  }
  const db = getDB();
  if (db.users.some(u => u.username.toLowerCase() === cleanUser)) {
    return res.status(409).json({ error: `Tên đăng nhập "${cleanUser}" đã được sử dụng.` });
  }

  const newUser = {
    id: 'u-' + Date.now(),
    username: cleanUser,
    passwordHash: hashPassword(password),
    fullName: String(fullName).trim(),
    role: role === 'admin' ? 'admin' : 'user',
    active: true,
    createdAt: new Date().toISOString()
  };
  db.users.push(newUser);

  if (Array.isArray(deviceIds)) {
    for (const devId of deviceIds) {
      const dev = db.devices.find(d => d.id === devId);
      if (dev) dev.ownerId = newUser.id;
    }
  }
  saveDB();

  emitLog(addLog(req.user.username, 'Tạo người dùng', `Tạo tài khoản ${cleanUser} (${newUser.role})`, 'success'));
  res.json({ ok: true, users: db.users.map(sanitizeUser), devices: getDevicesForUser(req.user) });
});

app.put('/api/users/:id', requireAuth, requireAdmin, (req, res) => {
  const db = getDB();
  const target = db.users.find(u => u.id === req.params.id);
  if (!target) return res.status(404).json({ error: 'Không tìm thấy người dùng.' });

  const { fullName, role, active, password, deviceIds } = req.body || {};
  if (target.id === req.user.id && active === false) {
    return res.status(400).json({ error: 'Không thể tự khóa tài khoản Admin đang đăng nhập.' });
  }

  if (fullName !== undefined) target.fullName = String(fullName).trim();
  if (role === 'admin' || role === 'user') target.role = role;
  if (active !== undefined) target.active = Boolean(active);
  if (password && String(password).trim().length >= 4) {
    target.passwordHash = hashPassword(String(password).trim());
  }

  if (Array.isArray(deviceIds)) {
    for (const d of db.devices) {
      if (deviceIds.includes(d.id)) d.ownerId = target.id;
      else if (d.ownerId === target.id) d.ownerId = 'u-admin';
    }
  }

  saveDB();
  emitLog(addLog(req.user.username, 'Cập nhật người dùng', `Cập nhật tài khoản ${target.username}`, 'info'));
  res.json({ ok: true, users: db.users.map(sanitizeUser), devices: getDevicesForUser(req.user) });
});

app.delete('/api/users/:id', requireAuth, requireAdmin, (req, res) => {
  const db = getDB();
  const target = db.users.find(u => u.id === req.params.id);
  if (!target) return res.status(404).json({ error: 'Không tìm thấy người dùng.' });
  if (target.id === req.user.id || target.username === 'admin') {
    return res.status(400).json({ error: 'Không thể xóa tài khoản quản trị gốc.' });
  }

  for (const d of db.devices) {
    if (d.ownerId === target.id) d.ownerId = 'u-admin';
  }
  db.users = db.users.filter(u => u.id !== target.id);
  saveDB();

  emitLog(addLog(req.user.username, 'Xóa người dùng', `Đã xóa tài khoản ${target.username}`, 'warn'));
  res.json({ ok: true, users: db.users.map(sanitizeUser), devices: getDevicesForUser(req.user) });
});

app.delete('/api/logs', requireAuth, requireAdmin, (req, res) => {
  const db = getDB();
  db.logs = [];
  saveDB();
  res.json({ ok: true });
});

// ====== SOCKET.IO ======
io.use((socket, next) => {
  const token = socket.handshake.auth && socket.handshake.auth.token;
  const decoded = verifyToken(token);
  if (!decoded) return next(new Error('Unauthorized'));
  const user = getDB().users.find(u => u.id === decoded.id);
  if (!user || !user.active) return next(new Error('Forbidden'));
  socket.user = user;
  next();
});

io.on('connection', (socket) => {
  socket.join(`user:${socket.user.id}`);
  if (socket.user.role === 'admin') socket.join('role:admin');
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
  console.log('==========================================================');
  console.log(`LED Ads MAX7219 Server : http://localhost:${PORT}`);
  console.log(`Mở trên điện thoại     : http://${getLanIP()}:${PORT}`);
  console.log('==========================================================');
});