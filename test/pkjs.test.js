// Phone-side (PebbleKit JS) tests. Run with: node --test
//
// Loads src/pkjs/index.js in Node with the Pebble runtime stubbed, drives its
// events, and asserts on what it sends to the watch and to Home Assistant.

const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');

const INDEX_JS = path.join(__dirname, '..', 'src', 'pkjs', 'index.js');
const CLAY_ID = require.resolve('@rebble/clay', { paths: [path.dirname(INDEX_JS)] });

// Home Assistant todo.get_items response for an entity service call.
// HA lists items oldest first.
const HA_ITEMS_RESPONSE = {
  service_response: {
    'todo.personal_tasks': {
      items: [
        { summary: 'Buy milk', uid: 'uid-milk', status: 'needs_action' },
        { summary: 'x'.repeat(80), uid: 'uid-long', status: 'needs_action' },
        { summary: 'Walk the dog', uid: 'uid-dog', status: 'needs_action' }
      ]
    }
  }
};

function itemsResponse(n) {
  const items = Array.from({ length: n }, (_, i) => ({ summary: `Task ${i + 1}`, uid: `uid-${i + 1}` }));
  return { service_response: { 'todo.personal_tasks': { items } } };
}

function makeXhr(responses) {
  const requests = [];
  class FakeXhr {
    constructor() {
      this.headers = {};
    }
    open(method, url) {
      this.method = method;
      this.url = url;
    }
    setRequestHeader(k, v) {
      this.headers[k] = v;
    }
    send(body) {
      this.body = body ? JSON.parse(body) : null;
      requests.push(this);
      const r = responses.shift() || { status: 200, text: '{}' };
      queueMicrotask(() => {
        this.status = r.status;
        this.responseText = r.text;
        if (r.error) this.onerror();
        else this.onload();
      });
    }
  }
  return { FakeXhr, requests };
}

function makeStorage(initial) {
  const data = new Map(Object.entries(initial));
  return {
    getItem: (k) => (data.has(k) ? data.get(k) : null),
    setItem: (k, v) => data.set(k, String(v)),
    removeItem: (k) => data.delete(k)
  };
}

// Loads a fresh copy of index.js with a stubbed Pebble runtime.
function loadApp({ token = 'secret-token', responses = [] } = {}) {
  const { FakeXhr, requests } = makeXhr(responses);
  const sent = [];
  const handlers = {};

  global.localStorage = makeStorage({
    ha_url: 'http://ha.local:8123',
    ha_token: token,
    ha_entity: 'todo.personal_tasks',
    ha_configured: '1'
  });
  global.XMLHttpRequest = FakeXhr;
  global.Pebble = {
    addEventListener: (name, fn) => (handlers[name] = fn),
    sendAppMessage: (msg, ok, fail) => sent.push({ msg, ok, fail }),
    openURL: () => {}
  };
  global.console = { log: () => {} };

  class StubClay {
    constructor(config) {
      assert(Array.isArray(config), 'Clay must receive the config array');
    }
    generateUrl() {
      return 'data:text/html,config';
    }
    getSettings() {
      return {
        HAUrl: { value: 'http://new:8123' },
        HAToken: { value: 'new-token' },
        HAEntity: { value: 'todo.work' }
      };
    }
  }
  require.cache[CLAY_ID] = { id: CLAY_ID, filename: CLAY_ID, loaded: true, exports: StubClay };

  delete require.cache[require.resolve(INDEX_JS)];
  require(INDEX_JS);

  return { sent, requests, handlers, fire: (name, e) => handlers[name](e) };
}

function lastMessage(app) {
  return app.sent.at(-1).msg;
}

// XHR callbacks run on a microtask; tests await setImmediate before asserting.

test('ready with a saved token tells the watch it is configured', () => {
  const app = loadApp({ token: 'abc' });
  app.fire('ready', {});
  assert.deepEqual(lastMessage(app), { HA_CONFIGURED: 1 });
});

test('ready without a token or config flag sends nothing', () => {
  const app = loadApp({ token: '' });
  global.localStorage.removeItem('ha_configured');
  app.fire('ready', {});
  assert.equal(app.sent.length, 0);
});

test('webviewclosed stores settings and tells the watch it is configured', () => {
  const app = loadApp();
  app.fire('webviewclosed', { response: '{"HAUrl":{"value":"x"}}' });
  assert.equal(localStorage.getItem('ha_url'), 'http://new:8123');
  assert.equal(localStorage.getItem('ha_token'), 'new-token');
  assert.equal(localStorage.getItem('ha_entity'), 'todo.work');
  assert.equal(localStorage.getItem('ha_configured'), '1');
  assert.deepEqual(lastMessage(app), { HA_CONFIGURED: 1 });
});

test('webviewclosed with an empty response (user cancelled) changes nothing', () => {
  const app = loadApp();
  app.fire('webviewclosed', { response: '' });
  assert.equal(app.sent.length, 0);
  assert.equal(localStorage.getItem('ha_url'), 'http://ha.local:8123');
});

test('showConfiguration opens the Clay-generated page', () => {
  const app = loadApp();
  let opened = null;
  global.Pebble.openURL = (url) => (opened = url);
  app.fire('showConfiguration', {});
  assert.equal(opened, 'data:text/html,config');
});

test('SEND_TO_HA posts the text to todo/add_item and reports success', async () => {
  const app = loadApp({ responses: [{ status: 200, text: '' }] });
  app.fire('appmessage', { payload: { SEND_TO_HA: 1, VOICE_TEXT: 'Call the dentist' } });
  await new Promise((r) => setImmediate(r));

  assert.equal(app.requests.length, 1);
  const req = app.requests[0];
  assert.equal(req.method, 'POST');
  assert.equal(req.url, 'http://ha.local:8123/api/services/todo/add_item');
  assert.deepEqual(req.body, { entity_id: 'todo.personal_tasks', item: 'Call the dentist' });
  assert.equal(req.headers.Authorization, 'Bearer secret-token');
  assert.deepEqual(lastMessage(app), { HA_STATUS: 1 });
});

test('SEND_TO_HA reports an HTTP error to the watch', async () => {
  const app = loadApp({ responses: [{ status: 401, text: 'Unauthorized' }] });
  app.fire('appmessage', { payload: { SEND_TO_HA: 1, VOICE_TEXT: 'Call the dentist' } });
  await new Promise((r) => setImmediate(r));
  assert.deepEqual(lastMessage(app), { ERROR_MSG: 'HTTP 401: Unauthorized' });
});

test('SEND_TO_HA without a token tells the user to open settings', () => {
  const app = loadApp({ token: '' });
  app.fire('appmessage', { payload: { SEND_TO_HA: 1, VOICE_TEXT: 'x' } });
  assert.equal(app.requests.length, 0);
  assert.deepEqual(lastMessage(app), { ERROR_MSG: 'No token. Open Settings.' });
});

test('SEND_TO_HA with a very long text is not truncated below the watch buffer', async () => {
  const app = loadApp({ responses: [{ status: 200, text: '' }] });
  const text = 'y'.repeat(250);
  app.fire('appmessage', { payload: { SEND_TO_HA: 1, VOICE_TEXT: text } });
  await new Promise((r) => setImmediate(r));
  assert.equal(app.requests[0].body.item, text);
});

test('REQUEST_TASKS fetches needs_action items and sends summaries plus uids, newest first', async () => {
  const app = loadApp({ responses: [{ status: 200, text: JSON.stringify(HA_ITEMS_RESPONSE) }] });
  app.fire('appmessage', { payload: { REQUEST_TASKS: 1 } });
  await new Promise((r) => setImmediate(r));

  const req = app.requests[0];
  assert.equal(req.url, 'http://ha.local:8123/api/services/todo/get_items?return_response');
  assert.deepEqual(req.body, { entity_id: 'todo.personal_tasks', status: ['needs_action'] });

  assert.deepEqual(lastMessage(app), {
    TASK_COUNT: 3,
    TASK_TOTAL: 3,
    TASK_1: 'Walk the dog',
    TASK_2: 'x'.repeat(60),
    TASK_3: 'Buy milk',
    TASK_1_UID: 'uid-dog',
    TASK_2_UID: 'uid-long',
    TASK_3_UID: 'uid-milk'
  });
});

test('REQUEST_TASKS with more than twenty items keeps the newest twenty and reports the total', async () => {
  const app = loadApp({ responses: [{ status: 200, text: JSON.stringify(itemsResponse(25)) }] });
  app.fire('appmessage', { payload: { REQUEST_TASKS: 1 } });
  await new Promise((r) => setImmediate(r));

  const msg = lastMessage(app);
  assert.equal(msg.TASK_COUNT, 20);
  assert.equal(msg.TASK_TOTAL, 25);
  assert.equal(msg.TASK_1, 'Task 25');
  assert.equal(msg.TASK_20, 'Task 6');
  assert.equal(msg.TASK_20_UID, 'uid-6');
  assert.equal('TASK_21' in msg, false);
});

test('REQUEST_TASKS with an empty summary sends an empty string for that slot', async () => {
  const resp = { service_response: { 'todo.personal_tasks': { items: [{ summary: '', uid: 'uid-1' }] } } };
  const app = loadApp({ responses: [{ status: 200, text: JSON.stringify(resp) }] });
  app.fire('appmessage', { payload: { REQUEST_TASKS: 1 } });
  await new Promise((r) => setImmediate(r));
  assert.deepEqual(lastMessage(app), { TASK_COUNT: 1, TASK_TOTAL: 1, TASK_1: '', TASK_1_UID: 'uid-1' });
});

test('REQUEST_TASKS with an empty list sends counts of zero', async () => {
  const resp = { service_response: { 'todo.personal_tasks': { items: [] } } };
  const app = loadApp({ responses: [{ status: 200, text: JSON.stringify(resp) }] });
  app.fire('appmessage', { payload: { REQUEST_TASKS: 1 } });
  await new Promise((r) => setImmediate(r));
  assert.deepEqual(lastMessage(app), { TASK_COUNT: 0, TASK_TOTAL: 0 });
});

test('REQUEST_TASKS with malformed JSON reports a parse error', async () => {
  const app = loadApp({ responses: [{ status: 200, text: 'not json' }] });
  app.fire('appmessage', { payload: { REQUEST_TASKS: 1 } });
  await new Promise((r) => setImmediate(r));
  assert.deepEqual(lastMessage(app), { ERROR_MSG: 'Parse error' });
});

test('COMPLETE_TASK updates by uid, not by the (possibly truncated) summary', async () => {
  const app = loadApp({
    responses: [{ status: 200, text: '' }, { status: 200, text: JSON.stringify(HA_ITEMS_RESPONSE) }]
  });
  app.fire('appmessage', { payload: { COMPLETE_TASK: 1, TASK_UID: 'uid-long' } });
  await new Promise((r) => setImmediate(r));
  await new Promise((r) => setImmediate(r));

  const req = app.requests[0];
  assert.equal(req.url, 'http://ha.local:8123/api/services/todo/update_item');
  assert.deepEqual(req.body, { entity_id: 'todo.personal_tasks', item: 'uid-long', status: 'completed' });

  // After completing, the list is refreshed.
  assert.equal(app.requests.length, 2);
  assert.ok(app.requests[1].url.endsWith('/api/services/todo/get_items?return_response'));
});

test('COMPLETE_TASK with no uid falls back to the summary', async () => {
  const app = loadApp({ responses: [{ status: 200, text: '' }] });
  app.fire('appmessage', { payload: { COMPLETE_TASK: 1, TASK_UID: '', VOICE_TEXT: 'Buy milk' } });
  await new Promise((r) => setImmediate(r));
  assert.equal(app.requests[0].body.item, 'Buy milk');
});

test('COMPLETE_TASK failure reports the error and does not refresh', async () => {
  const app = loadApp({ responses: [{ status: 400, text: 'Item not found' }] });
  app.fire('appmessage', { payload: { COMPLETE_TASK: 1, TASK_UID: 'missing' } });
  await new Promise((r) => setImmediate(r));
  assert.equal(app.requests.length, 1);
  assert.deepEqual(lastMessage(app), { ERROR_MSG: 'HTTP 400: Item not found' });
});

test('COMPLETE_TASK without a uid or summary sends nothing', () => {
  const app = loadApp();
  app.fire('appmessage', { payload: { COMPLETE_TASK: 1 } });
  assert.equal(app.requests.length, 0);
  assert.equal(app.sent.length, 0);
});

test('a network error is reported to the watch', async () => {
  const app = loadApp({ responses: [{ status: 0, text: '', error: true }] });
  app.fire('appmessage', { payload: { SEND_TO_HA: 1, VOICE_TEXT: 'x' } });
  await new Promise((r) => setImmediate(r));
  assert.deepEqual(lastMessage(app), { ERROR_MSG: 'Network error' });
});

test('error messages are capped at 60 characters', async () => {
  const app = loadApp({ responses: [{ status: 500, text: 'e'.repeat(500) }] });
  app.fire('appmessage', { payload: { SEND_TO_HA: 1, VOICE_TEXT: 'x' } });
  await new Promise((r) => setImmediate(r));
  assert.ok(lastMessage(app).ERROR_MSG.length <= 60);
});

test('appmessage payloads without a known action are ignored', () => {
  const app = loadApp();
  app.fire('appmessage', { payload: { UNKNOWN: 1 } });
  assert.equal(app.requests.length, 0);
  assert.equal(app.sent.length, 0);
});
