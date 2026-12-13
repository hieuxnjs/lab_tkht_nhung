const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const DB_FILE = path.join(__dirname, 'data.json');
const VALID_EFFECTS = ['scroll_left', 'scroll_right', 'static', 'blink'];

function hashPassword(password) {
  const salt = crypto.randomBytes(16).toString('hex');
  const hash = crypto.scryptSync(String(password), salt, 64).toString('hex');
  return `${salt}:${hash}`;
}

function verifyPassword(password, stored) {
  if (!stored || !stored.includes(':')) return false;
  const [salt, key] = stored.split(':');
  const hashBuffer = crypto.scryptSync(String(password), salt, 64);
  const keyBuffer = Buffer.from(key, 'hex');
  if (hashBuffer.length !== keyBuffer.length) return false;
  return crypto.timingSafeEqual(hashBuffer, keyBuffer);
}

function createInitialData() {
  return {
    users: [
      {
        id: 'u-admin',
        username: 'admin',
        passwordHash: hashPassword('admin123'),
        fullName: 'Quản trị viên Hệ thống',
        role: 'admin',
        active: true,
        createdAt: new Date().toISOString()
      },
      {
        id: 'u-user1',
        username: 'user1',
        passwordHash: hashPassword('123456'),
        fullName: 'Nguyễn Văn An (Khu vực Cổng trường)',
        role: 'user',
        active: true,
        createdAt: new Date().toISOString()
      },
      {
        id: 'u-user2',
        username: 'user2',
        passwordHash: hashPassword('123456'),
        fullName: 'Trần Thị Bình (Khu vực Giảng đường)',
        role: 'user',
        active: true,
        createdAt: new Date().toISOString()
      }
    ],
    devices: [
      {
        id: 'LED01',
        name: 'Biển LED Cổng trường KMA',
        location: 'Cổng chính - 141 Chiến Thắng',
        ownerId: 'u-user1',
        online: false,
        power: true,
        text: 'CHAO MUNG DEN HVKTMM * LIEN HE 0900 000 000 *',
        brightness: 10,
        speed: 45,
        effect: 'scroll_left',
        ip: '--',
        rssi: 0,
        uptime: 0,
        lastSeen: null
      },
      {
        id: 'LED02',
        name: 'Biển LED Giảng đường TA1',
        location: 'Tầng 1 Tòa nhà TA1',
        ownerId: 'u-user2',
        online: false,
        power: true,
        text: 'GIANG DUONG TA1 - HOC VIEN KY THUAT MAT MA *',
        brightness: 10,
        speed: 45,
        effect: 'scroll_left',
        ip: '--',
        rssi: 0,
        uptime: 0,
        lastSeen: null
      }
    ],
    templates: [
      {
        id: 'tpl-1',
        title: 'Chào mừng Tân sinh viên',
        text: 'CHAO MUNG TAN SINH VIEN HOC VIEN KY THUAT MAT MA *',
        effect: 'scroll_left',
        speed: 40,
        brightness: 12
      },
      {
        id: 'tpl-2',
        title: 'Thông báo Tuyển sinh 2026',
        text: 'TUYEN SINH DAI HOC CHINH QUY 2026 - KMA *',
        effect: 'scroll_right',
        speed: 45,
        brightness: 12
      },
      {
        id: 'tpl-3',
        title: 'Khuyến mãi Căn-tin',
        text: 'SALE 20%',
        effect: 'blink',
        speed: 55,
        brightness: 14
      },
      {
        id: 'tpl-4',
        title: 'Biển chào tĩnh',
        text: 'KMA',
        effect: 'static',
        speed: 45,
        brightness: 12
      }
    ],
    logs: []
  };
}

let db = null;

function migrateDB() {
  let dirty = false;
  for (const d of db.devices || []) {
    if ('color' in d) { delete d.color; dirty = true; }
    if ('ledColor' in d) { delete d.ledColor; dirty = true; }
    if (!VALID_EFFECTS.includes(d.effect)) { d.effect = 'scroll_left'; dirty = true; }
  }
  for (const t of db.templates || []) {
    if ('color' in t) { delete t.color; dirty = true; }
    if (!VALID_EFFECTS.includes(t.effect)) { t.effect = 'scroll_left'; dirty = true; }
  }
  if (dirty) saveDB();
}

function loadDB() {
  if (!fs.existsSync(DB_FILE)) {
    db = createInitialData();
    saveDB();
    return db;
  }
  try {
    db = JSON.parse(fs.readFileSync(DB_FILE, 'utf8'));
    migrateDB();
  } catch {
    db = createInitialData();
    saveDB();
  }
  return db;
}

function saveDB() {
  const tmp = DB_FILE + '.tmp';
  fs.writeFileSync(tmp, JSON.stringify(db, null, 2), 'utf8');
  fs.renameSync(tmp, DB_FILE);
}

function addLog(actor, action, detail, level = 'info') {
  const entry = {
    id: 'log-' + Date.now() + '-' + Math.random().toString(16).slice(2, 6),
    time: new Date().toLocaleString('vi-VN'),
    actor,
    action,
    detail,
    level
  };
  db.logs.unshift(entry);
  if (db.logs.length > 120) db.logs.length = 120;
  saveDB();
  return entry;
}

loadDB();

module.exports = {
  VALID_EFFECTS,
  getDB: () => db,
  saveDB,
  hashPassword,
  verifyPassword,
  addLog
};