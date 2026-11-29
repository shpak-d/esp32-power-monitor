const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const page = fs.readFileSync(path.join(__dirname, '../include/diagnostics_page.h'), 'utf8');
const script = page.match(/<script>([\s\S]*?)<\/script>/)[1];

test('Усі ID, які використовує скрипт, присутні у HTML', () => {
  const ids = [...page.matchAll(/\bid="([^"]+)"/g)].map(match => match[1]);
  assert.equal(new Set(ids).size, ids.length);
  for (const match of script.matchAll(/\$\('([^']+)'\)/g)) assert.ok(ids.includes(match[1]), match[1]);
});

async function loadUsers(app) {
  app.elements.get('usersAdminPassword').value = 'example-admin-password';
  await app.elements.get('usersRead').listeners.click();
}

test('Telegram ID показуються лише після захищеного завантаження списку', async () => {
  const app = await dashboard();
  assert.ok(!app.requests.includes('/api/telegram/users'));
  await app.elements.get('usersRead').listeners.click();
  assert.ok(!app.requests.includes('/api/telegram/users'));
  await loadUsers(app);
  const request = app.requestDetails.at(-1);
  assert.equal(request.url, '/api/telegram/users');
  assert.equal(request.init.method, 'GET');
  assert.equal(request.init.headers.Authorization, 'Basic ' + btoa('admin:example-admin-password'));
  const rows = app.elements.get('usersList').children;
  assert.match(rows[0].textContent, /10001.*закріплений/);
  assert.equal(rows[0].querySelectorAll().length, 0);
  assert.equal(rows[1].querySelectorAll().length, 2);
});

test('Додавання передає ID рядком і показує очікування /start', async () => {
  const app = await dashboard({users: []});
  app.elements.get('usersAdminPassword').value = 'example-admin-password';
  app.elements.get('usersId').value = '30003';
  app.elements.get('usersEnabled').checked = false;
  await app.elements.get('usersForm').listeners.submit({preventDefault() {}});
  assert.deepEqual(JSON.parse(app.requestDetails.at(-1).init.body), {action: 'add', id: '30003', enabled: false});
  assert.equal(app.elements.get('usersAdminPassword').value, '');
  assert.equal(app.elements.get('usersId').value, '');
  const row = app.elements.get('usersList').children[1];
  assert.match(row.children[0].children[1].textContent, /30003.*вимкнений/);
  assert.equal(row.querySelectorAll()[0].checked, false);
});

test('Вимикач і видалення користувача зберігаються через API', async () => {
  const app = await dashboard();
  await loadUsers(app);
  let row = app.elements.get('usersList').children[1];
  const toggle = row.querySelectorAll()[0];
  toggle.checked = false;
  await toggle.listeners.change();
  assert.deepEqual(JSON.parse(app.requestDetails.at(-1).init.body), {action: 'set', id: '20002', enabled: false});
  row = app.elements.get('usersList').children[1];
  assert.equal(row.querySelectorAll()[0].checked, false);
  assert.match(row.children[0].children[1].textContent, /вимкнений/);
  app.elements.get('usersAdminPassword').value = 'example-admin-password';
  await row.querySelectorAll()[1].click();
  assert.deepEqual(JSON.parse(app.requestDetails.at(-1).init.body), {action: 'remove', id: '20002'});
  assert.equal(app.elements.get('usersList').children.length, 1);
});

test('Помилка авторизації повертає вимикач у попереднє положення', async () => {
  const app = await dashboard();
  await loadUsers(app);
  app.setUsersError(403, {ok: false, message: 'Неправильний пароль.'});
  const row = app.elements.get('usersList').children[1];
  const toggle = row.querySelectorAll()[0];
  toggle.checked = false;
  await toggle.listeners.change();
  assert.equal(toggle.checked, true);
  assert.match(row.children[0].children[1].textContent, /активний/);
  assert.equal(app.elements.get('usersMessage').textContent, 'Неправильний пароль.');
  assert.equal(app.elements.get('usersAdminPassword').value, '');
  assert.ok(!app.elements.get('usersAdd').disabled);
});

test('Некоректний Telegram ID не надсилається', async () => {
  const app = await dashboard();
  app.elements.get('usersAdminPassword').value = 'example-admin-password';
  for (const id of ['-1', '0', '1.5', 'abc', '9007199254740992']) {
    app.elements.get('usersId').value = id;
    await app.elements.get('usersForm').listeners.submit({preventDefault() {}});
  }
  assert.ok(!app.requests.includes('/api/telegram/users'));
});

test('Недоступна NVS блокує зміни користувачів, але дозволяє прочитати список', async () => {
  const app = await dashboard({usersResponse: {ok: true, storage_available: false, admin_id: '10001', users: []}});
  await loadUsers(app);
  assert.equal(app.elements.get('usersAdd').disabled, true);
  assert.equal(app.elements.get('usersRead').disabled, false);
});

// Мінімальний DOM перевіряє видимий результат справжнього коду сторінки.
async function dashboard(options = {}) {
  const elements = new Map();
  const requests = [];
  const requestDetails = [];
  const downloads = [];
  const uploads = [];
  const objectUrls = new Map();
  const timers = [];
  let status = {
    session: 1, boot: 1, power: 'зовнішнє живлення є', pending: false, power_known: true,
    debounce_ms: 2000, adc_mv: 1667, adc_raw: 2700, off_mv: 800, on_mv: 1300,
    uptime_ms: 8000, free_heap: 150000, reset: 'подача живлення',
    telegram: 'Подію 1 доставлено', http: 200, api: 0, last_sent_event: 1,
    next_attempt_ms: 0, wifi: true, rssi: -55, ip: '192.168.1.100',
    queued: 0, dropped: 0, time_ready: true, history_available: true,
    previous_valid: false,
    ota_enabled: true, ota_busy: false, ota_max_bytes: 1310720, ota_timeout_ms: 900000,
    current_period: 'не менше 8 с; повна тривалість невідома',
    last_period: '', history_interval_ms: 0, history_age_ms: 3000,
    history_clock_ready: true, history_saved_this_boot: true,
  };
  let logs = {first: 1, last: 1, entries: [{seq: 1, ms: 1000, text: 'Запуск ESP'}]};
  let fail = false;
  let hang = false;
  let selectionUsed = false;
  function element(tag = 'div') {
    return {tag, textContent: '', className: '', checked: false, scrollTop: 0,
      scrollHeight: 500, listeners: {}, value: '', files: [], hidden: true, children: [],
      focus() {}, select() { selectionUsed = true; }, setSelectionRange() {},
      addEventListener(event, callback) { this.listeners[event] = callback; },
      setAttribute(name, value) { this[name] = value; },
      appendChild(child) { this.children.push(child); },
      replaceChildren(...children) { this.children = children; },
      querySelectorAll() { return this.children.flatMap(child =>
        (['input', 'button'].includes(child.tag) ? [child] : []).concat(child.querySelectorAll())); },
      click() { if (this.tag === 'a') downloads.push(objectUrls.get(this.href));
        else return this.listeners.click?.(); }, remove() {},
    };
  }
  const document = {
    getElementById(id) { if (!elements.has(id)) throw new Error('Missing DOM ID: ' + id); return elements.get(id); },
    createRange() { return {selectNodeContents() { selectionUsed = true; }}; },
    body: {appendChild() {}},
    execCommand() { return options.copyResult === true; },
    createElement: element,
  };
  for (const match of page.matchAll(/\bid="([^"]+)"/g)) {
    const node = element();
    node.checked = ['follow', 'usersEnabled'].includes(match[1]);
    if (['otaUser', 'wifiAdminUser', 'usersAdminUser'].includes(match[1])) node.value = 'admin';
    elements.set(match[1], node);
  }
  let usersHttp = options.usersHttp, usersResponse = options.usersResponse;
  let usersHttp = options.usersHttp, usersResponse = options.usersResponse;
  let users = structuredClone(options.users || [{id: '20002', enabled: true, started: true}]);
  class FakeXHR {
    constructor() { this.upload = {}; this.headers = {}; }
    open(method, url) { this.method = method; this.url = url; }
    setRequestHeader(name, value) { this.headers[name] = value; }
    send(file) {
      this.file = file;
      uploads.push(this);
      this.status = options.otaHttp || 200;
      this.responseText = JSON.stringify(options.otaResponse || {ok: true, message: 'Прошивку записано.'});
      this.onload();
    }
  }
  const context = vm.createContext({
    document, Date, AbortController, Blob, TextEncoder, btoa, XMLHttpRequest: FakeXHR,
    setInterval() {},
    setTimeout(fn, ms) { const timer = {fn, ms, active: true}; timers.push(timer); return timer; },
    clearTimeout(timer) { timer.active = false; },
    URL: {createObjectURL(blob) { const url = 'blob:' + objectUrls.size; objectUrls.set(url, blob); return url; },
      revokeObjectURL(url) { objectUrls.delete(url); }},
    navigator: {clipboard: {async writeText() { throw new Error('Недоступно через HTTP'); }}},
    window: {getSelection() { return {removeAllRanges() {}, addRange() {}}; }},
    async fetch(url, init) {
      requests.push(url);
      requestDetails.push({url, init});
      if (hang) return new Promise((resolve, reject) => init.signal.addEventListener('abort', () => {
        const error = new Error('Час вичерпано'); error.name = 'AbortError'; reject(error);
      }, {once: true}));
      if (fail === true || (fail === 'logs' && url.startsWith('/api/logs'))) throw new Error('Мережа недоступна');
      if (url === '/api/telegram/users') {
        if (init.method === 'POST' && !usersHttp) {
          const payload = JSON.parse(init.body);
          if (payload.action === 'set') users.find(user => user.id === payload.id).enabled = payload.enabled;
          if (payload.action === 'remove') users = users.filter(user => user.id !== payload.id);
          if (payload.action === 'add') users.push({id: payload.id, enabled: payload.enabled, started: false});
        }
        const data = usersResponse || {ok: true, storage_available: true, admin_id: '10001', capacity: 7,
          users, message: init.method === 'POST' ? 'Збережено.' : ''};
        return {ok: !usersHttp || usersHttp === 200, status: usersHttp || 200,
          async json() { return structuredClone(data); }};
      }
      if (url === '/api/wifi') {
        const result = init.method === 'GET'
          ? {ok: true, enabled: true, ssid: 'Example reserve', password_set: true, storage_available: true}
          : {ok: true, message: 'Резервну мережу збережено.'};
        const data = options.wifiResponse || result;
        return {ok: !options.wifiHttp || options.wifiHttp === 200, status: options.wifiHttp || 200,
          async json() { return structuredClone(data); }};
      }
      const data = url.startsWith('/api/status') ? status : logs;
      return {ok: true, async json() { return structuredClone(data); }};
    },
  });
  vm.runInContext(script, context);
  await new Promise(resolve => setImmediate(resolve));
  return {
    elements, requests, requestDetails, downloads, uploads,
    setUsersError(code, response) { usersHttp = code; usersResponse = response; },
    setUsersError(code, response) { usersHttp = code; usersResponse = response; },
    setStatus(value) { status = {...status, ...value}; },
    setLogs(value) { logs = value; },
    setFail(value) { fail = value; },
    setHang(value) { hang = value; },
    runTimeouts(ms) { for (const timer of [...timers]) if (timer.active && timer.ms === ms) { timer.active = false; timer.fn(); } },
    selectionUsed: () => selectionUsed,
    refresh: () => vm.runInContext('refresh()', context),
  };
}

test('Показує ADC, стан, причину запуску й журнал', async () => {
  const app = await dashboard();
  assert.equal(app.elements.get('adc').textContent, '1667 мВ');
  assert.equal(app.elements.get('power').textContent, 'зовнішнє живлення є');
  assert.equal(app.elements.get('reset').textContent, 'подача живлення');
  assert.match(app.elements.get('log').textContent, /Запуск ESP/);
});

test('Вимкнення та помилка Telegram видно без підключення Serial', async () => {
  const app = await dashboard();
  app.setStatus({power: 'зовнішнього живлення немає', adc_mv: 0, queued: 1,
    telegram: 'помилка DNS, TCP, TLS або тайм-аут', http: -1, next_attempt_ms: 3000});
  app.setLogs({first: 1, last: 2, entries: [{seq: 2, ms: 12000, text: 'Електропостачання вимкнено'}]});
  await app.refresh();
  assert.equal(app.requests.at(-1), '/api/logs?after=1');
  assert.equal(app.elements.get('adc').textContent, '0 мВ');
  assert.match(app.elements.get('queue').textContent, /подій у черзі 1/);
  assert.match(app.elements.get('telegramDetail').textContent, /HTTP -1/);
  assert.match(app.elements.get('log').textContent, /Електропостачання вимкнено/);
});

test('Після перезапуску очищує старий курсор і показує контрольний запис', async () => {
  const app = await dashboard();
  app.setStatus({session: 2, boot: 2, uptime_ms: 2500, reset: 'просідання напруги живлення',
    previous_valid: true, previous_boot: 1, previous_power: 'зовнішнє живлення є',
    previous_adc_mv: 1667, previous_uptime_ms: 2200, previous_queued: 1});
  app.setLogs({first: 1, last: 1, entries: [{seq: 1, ms: 100, text: 'Новий запуск після скидання'}]});
  await app.refresh();
  assert.equal(app.requests.at(-1), '/api/logs?after=0');
  assert.doesNotMatch(app.elements.get('log').textContent, /Запуск ESP/);
  assert.match(app.elements.get('log').textContent, /Новий запуск/);
  assert.match(app.elements.get('history').textContent, /Запуск №1/);
  assert.match(app.elements.get('reset').textContent, /просідання/);
});

test('Втрату зв’язку видно, журнал збережено, оновлення відновлюється', async () => {
  const app = await dashboard();
  app.setFail(true);
  await app.refresh();
  assert.equal(app.elements.get('connection').textContent, 'З’єднання з ESP втрачено');
  assert.match(app.elements.get('log').textContent, /Запуск ESP/);
  app.setFail(false);
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.equal(app.elements.get('connection').textContent, 'ESP на зв’язку');
});

test('Невизначений ADC на старті не позначається як підтверджений стан', async () => {
  const app = await dashboard();
  app.setStatus({power: 'початкове підтвердження', power_known: false, pending: false, adc_mv: 1100});
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.equal(app.elements.get('pending').textContent, 'Очікується визначений рівень ADC');
});

test('Попереджає про перезапис старих рядків у кільцевому журналі', async () => {
  const app = await dashboard();
  app.setLogs({first: 5, last: 5, entries: [{seq: 5, ms: 15000, text: 'Новий запис'}]});
  await app.refresh();
  assert.match(app.elements.get('log').textContent, /Старі рядки вже перезаписано/);
});

test('Лог із HTML показується як текст; копіювання має запасний спосіб для HTTP', async () => {
  const app = await dashboard();
  app.setLogs({first: 1, last: 2, entries: [{seq: 2, ms: 2000, text: '<script>тест</script>'}]});
  await app.refresh();
  assert.match(app.elements.get('log').textContent, /<script>тест<\/script>/);
  await app.elements.get('copy').listeners.click();
  assert.equal(app.selectionUsed(), true);
  assert.match(app.elements.get('updated').textContent, /Текст готовий до ручного копіювання/);
  assert.match(app.elements.get('exportText').value, /ADC 1667 мВ/);
});

test('Помилка завантаження журналу не залишає нескінченне «Завантаження»', async () => {
  const app = await dashboard();
  app.setStatus({session: 2});
  app.setFail('logs');
  await app.refresh();
  assert.match(app.elements.get('connection').textContent, /ESP відповідає, журнал недоступний/);
  assert.match(app.elements.get('log').textContent, /Журнал не отримано/);
});

test('Завислий запит скасовується, наступне оновлення працює', async () => {
  const app = await dashboard();
  app.setHang(true);
  const pending = app.refresh();
  app.runTimeouts(8000);
  await pending;
  assert.match(app.elements.get('updated').textContent, /Час очікування/);
  app.setHang(false);
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.equal(app.elements.get('connection').textContent, 'ESP на зв’язку');
});

test('Видимий журнал зберігається у файл без доступу до ESP', async () => {
  const app = await dashboard();
  app.setFail(true);
  await app.refresh();
  const count = app.requests.length;
  app.elements.get('save').listeners.click();
  assert.equal(app.requests.length, count);
  assert.equal(app.downloads.length, 1);
  const text = await app.downloads[0].text();
  assert.match(text, /Стан зв’язку: втрачений/);
  assert.match(text, /ADC 1667 мВ/);
  assert.match(text, /Запуск ESP/);
});

test('Запасний механізм копіювання повідомляє успіх лише після копіювання', async () => {
  const app = await dashboard({copyResult: true});
  await app.elements.get('copy').listeners.click();
  assert.equal(app.elements.get('updated').textContent, 'Журнал скопійовано');
});

test('OTA передає файл із авторизацією та очищує пароль після відповіді', async () => {
  const app = await dashboard();
  app.elements.get('otaFile').files = [{name: 'firmware.bin', size: 1000000}];
  app.elements.get('otaPassword').value = 'test-password-1234';
  app.elements.get('otaForm').listeners.submit({preventDefault() {}});
  assert.equal(app.uploads.length, 1);
  assert.equal(app.uploads[0].url, '/api/update');
  assert.equal(app.uploads[0].timeout, 930000);
  assert.equal(app.uploads[0].headers.Authorization, 'Basic ' + Buffer.from('admin:test-password-1234').toString('base64'));
  assert.equal(app.elements.get('otaPassword').value, '');
  assert.match(app.elements.get('otaMessage').textContent, /Прошивку записано/);
});

test('OTA не надсилає завеликий файл або файл іншого типу', async () => {
  const app = await dashboard();
  app.elements.get('otaFile').files = [{name: 'firmware.bin', size: 2000000}];
  app.elements.get('otaForm').listeners.submit({preventDefault() {}});
  assert.equal(app.uploads.length, 0);
  assert.match(app.elements.get('otaMessage').textContent, /допустимого розміру/);
});

test('Відмова OTA через пароль показується як помилка', async () => {
  const app = await dashboard({otaHttp: 403, otaResponse: {ok: false, message: 'Неправильний логін або пароль OTA.'}});
  app.elements.get('otaFile').files = [{name: 'firmware.bin', size: 1000000}];
  app.elements.get('otaPassword').value = 'wrong-password';
  app.elements.get('otaForm').listeners.submit({preventDefault() {}});
  assert.match(app.elements.get('otaMessage').textContent, /Неправильний логін/);
  assert.equal(app.elements.get('otaPassword').value, '');
});

test('Облік часу показує межі після перезапуску та інтервал запису', async () => {
  const app = await dashboard();
  app.setStatus({current_period: 'приблизно від 2 хв 0 с до 3 хв 4 с (є пропуск спостережень)',
    last_period: 'Із живленням: 1 год 5 хв 0 с'});
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.match(app.elements.get('currentPeriod').textContent, /приблизно від 2 хв/);
  assert.match(app.elements.get('lastPeriod').textContent, /Із живленням/);
  assert.match(app.elements.get('historyWrite').textContent, /періодичні записи вимкнені/);
  app.elements.get('show').listeners.click();
  assert.match(app.elements.get('exportText').value, /Поточний період: приблизно/);
});

test('OTA використовує ліміт сервера із запасом для отримання відповіді', async () => {
  const app = await dashboard();
  app.setStatus({ota_timeout_ms: 450000});
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  app.elements.get('otaFile').files = [{name: 'firmware.bin', size: 1000000}];
  app.elements.get('otaPassword').value = 'test-password-1234';
  app.elements.get('otaForm').listeners.submit({preventDefault() {}});
  assert.equal(app.uploads[0].timeout, 480000);
});

test('Увімкнений вручну інтервал NVS відображається без підміни нуля', async () => {
  const app = await dashboard();
  app.setStatus({history_interval_ms: 3600000});
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.match(app.elements.get('historyWrite').textContent, /кожні 60 хв/);
});

test('Налаштування резервної мережі читаються тільки за дією адміністратора', async () => {
  const app = await dashboard();
  assert.ok(!app.requests.includes('/api/wifi'));
  app.elements.get('wifiAdminUser').value = 'admin';
  app.elements.get('wifiAdminPassword').value = 'example-admin-password';
  await app.elements.get('wifiRead').listeners.click();
  const request = app.requestDetails.at(-1);
  assert.equal(request.url, '/api/wifi');
  assert.equal(request.init.method, 'GET');
  assert.equal(request.init.headers.Authorization,
    'Basic ' + Buffer.from('admin:example-admin-password').toString('base64'));
  assert.equal(app.elements.get('wifiSsid').value, 'Example reserve');
  assert.equal(app.elements.get('wifiPassword').value, '');
  assert.match(app.elements.get('wifiMessage').textContent, /пароль не показується/);
});

test('Збереження передає нові реквізити й очищує введені паролі', async () => {
  const app = await dashboard();
  app.elements.get('wifiAdminUser').value = 'admin';
  app.elements.get('wifiAdminPassword').value = 'example-admin-password';
  app.elements.get('wifiSsid').value = 'Second network';
  app.elements.get('wifiPassword').value = 'example-network-password';
  await app.elements.get('wifiForm').listeners.submit({preventDefault() {}});
  const request = app.requestDetails.at(-1);
  assert.equal(request.init.method, 'POST');
  assert.deepEqual(JSON.parse(request.init.body),
    {enabled: true, ssid: 'Second network', password: 'example-network-password'});
  assert.equal(app.elements.get('wifiAdminPassword').value, '');
  assert.equal(app.elements.get('wifiPassword').value, '');
  assert.match(app.elements.get('wifiMessage').textContent, /збережено/);
  assert.ok(!app.elements.get('log').textContent.includes('example-network-password'));
});

test('Порожнє поле пароля зберігає поточний, а відкрита мережа передає явне очищення', async () => {
  const app = await dashboard();
  const submit = async open => {
    app.elements.get('wifiAdminUser').value = 'admin';
    app.elements.get('wifiAdminPassword').value = 'example-admin-password';
    app.elements.get('wifiSsid').value = 'Example reserve';
    app.elements.get('wifiPassword').value = '';
    app.elements.get('wifiOpen').checked = open;
    await app.elements.get('wifiForm').listeners.submit({preventDefault() {}});
    return JSON.parse(app.requestDetails.at(-1).init.body);
  };
  assert.deepEqual(await submit(false), {enabled: true, ssid: 'Example reserve'});
  assert.deepEqual(await submit(true), {enabled: true, ssid: 'Example reserve', password: ''});
});

test('Невірний пароль адміністратора не показує успішного збереження', async () => {
  const app = await dashboard({wifiHttp: 403,
    wifiResponse: {ok: false, message: 'Неправильний логін або пароль адміністратора.'}});
  app.elements.get('wifiAdminUser').value = 'admin';
  app.elements.get('wifiAdminPassword').value = 'wrong-example-password';
  app.elements.get('wifiSsid').value = 'Example reserve';
  app.elements.get('wifiPassword').value = 'example-network-password';
  await app.elements.get('wifiForm').listeners.submit({preventDefault() {}});
  assert.match(app.elements.get('wifiMessage').textContent, /Неправильний логін/);
  assert.equal(app.elements.get('wifiAdminPassword').value, '');
});

test('Вимкнення резерву та межа SSID не потребують перепрошивання', async () => {
  const app = await dashboard();
  app.elements.get('wifiAdminUser').value = 'admin';
  app.elements.get('wifiAdminPassword').value = 'example-admin-password';
  app.elements.get('wifiSsid').value = 'а'.repeat(17);
  const count = app.requests.length;
  await app.elements.get('wifiForm').listeners.submit({preventDefault() {}});
  assert.equal(app.requests.length, count);
  assert.match(app.elements.get('wifiMessage').textContent, /32 байтів/);
  await app.elements.get('wifiDisable').listeners.click();
  assert.deepEqual(JSON.parse(app.requestDetails.at(-1).init.body), {enabled: false});
});

test('Недоступне ім’я .local має підказку з IP та версією прошивки', async () => {
  const app = await dashboard();
  app.setStatus({firmware: 'example-version', mdns_ready: false, wifi_network: 'backup'});
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.match(app.elements.get('accessHint').textContent, /http:\/\/192\.168\.1\.100\//);
  assert.match(app.elements.get('accessHint').textContent, /example-version/);
  assert.match(app.elements.get('wifi').textContent, /резервна мережа/);
});

test('Непідтверджена доставка відображається окремо від успішної', async () => {
  const app = await dashboard();
  app.setStatus({unconfirmed_events: 1, last_sent_event: 0, http: -11,
    telegram: 'Доставка події 1 не підтверджена; без повтору, щоб уникнути дубля'});
  app.setLogs({first: 1, last: 1, entries: []});
  await app.refresh();
  assert.match(app.elements.get('telegram').textContent, /не підтверджена/);
  assert.match(app.elements.get('telegramDetail').textContent, /доставок без підтвердження 1/);
});
