const test = require('node:test');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const base = path.join(__dirname, '..');
const id = 'a'.repeat(32), origin = `chrome-extension://${id}/`;

function worker(local = {}, permission = true) {
  let listener;
  let offline = false;
  const posted = [];
  const navigated = [];
  const tab = {id: 1, url: 'https://www.agedm.io/play/20260066/1/13'};
  const storage = data => ({get: async keys => {
    if (typeof keys === 'string') keys = [keys];
    return structuredClone(Object.fromEntries(keys.filter(key => key in data).map(key => [key, data[key]])));
  }, set: async obj => Object.assign(data, structuredClone(obj)), remove: async key => delete data[key], setAccessLevel() {}});
  const noop = {addListener() {}};
  const chrome = {storage: {local: storage(local), session: storage({})},
    tabs: {query: async () => [tab], update: async (id, options) => navigated.push(options.url), onRemoved: noop}, permissions: {contains: async () => permission},
    scripting: {unregisterContentScripts: async () => {}, registerContentScripts: async () => {}},
    action: {setBadgeText() {}, setBadgeBackgroundColor() {}}, alarms: {onAlarm: noop, create() {}},
    runtime: {id, getURL: file => origin + file, onInstalled: noop, onStartup: noop,
      onMessage: {addListener(fn) {listener = fn;}}}};
  const context = vm.createContext({chrome, URL, console, AbortSignal, crypto, structuredClone,
    fetch: async (url, options) => {
      if (offline) throw new Error('offline');
      if (url.endsWith('/v1/claim')) return {ok: true, json: async () => ({token: 'x'.repeat(43), anime_id: 'bgm:1', url: 'https://www.agedm.io/play/20260066/1/13'})};
      assert.equal(options.headers.Authorization, 'Bearer ' + 'x'.repeat(43));
      if (url.endsWith('/v1/ping')) return {ok: true, json: async () => ({ok: true})};
      if (url.endsWith('/v1/library')) return {ok: true, json: async () => ({items: [{id: 'bgm:1', title: '作品', watched_episode: 0, collection: '追更'}]})};
      posted.push(JSON.parse(options.body));
      return {ok: true, json: async () => ({ok: true})};
    }});
  context.importScripts = file => vm.runInContext(fs.readFileSync(path.join(base, file), 'utf8'), context);
  vm.runInContext(fs.readFileSync(path.join(base, 'background.js'), 'utf8'), context);
  const send = (message, sender = {id, url: origin + 'popup.html'}) => new Promise(resolve => listener(message, sender, resolve));
  return {local, tab, posted, navigated, send, setOffline(value) {offline = value;}};
}

test('bind, trusted tab completion, durable offline retry and worker restart', async () => {
  const first = worker();
  assert.equal((await first.send({type: 'connect', token: 'x'.repeat(43)})).ok, true);
  assert.equal((await first.send({type: 'list'})).value.items[0].collection, '追更');
  assert.equal((await first.send({type: 'bind', anime_id: 'bgm:1'})).ok, true);
  await first.send({type: 'toggle', enabled: true});
  const sender = {id, tab: first.tab};
  const context = (await first.send({type: 'context'}, sender)).value;
  assert.equal(context.episode, 13);
  first.setOffline(true);
  assert.equal((await first.send({type: 'ended', ...context}, sender)).ok, true);
  assert.equal(first.local.queue.length, 1);
  const originalId = first.local.queue[0].event_id;
  const restarted = worker(first.local);
  await restarted.send({type: 'flush'});
  assert.equal(restarted.posted[0].event_id, originalId);
  assert.equal(restarted.posted[0].url, context.url);
  assert.equal(first.local.queue.length, 0);
  assert.equal((await restarted.send({type: 'status'})).value.pending, 0);
});

test('ignore unbound tab, stale route and privileged requests from content scripts', async () => {
  const w = worker({token: 'x'.repeat(43), enabled: true, bindings: {'agedm.io:20260066': 'bgm:1'}});
  assert.equal((await w.send({type: 'context'}, {id, tab: {id: 2, url: 'https://example.com/'}})).value, null);
  await w.send({type: 'ended', url: 'https://www.agedm.io/play/20260066/1/12', anime_id: 'bgm:1'}, {id, tab: w.tab});
  assert.equal(w.posted.length, 0);
  assert.equal((await w.send({type: 'connect', token: 'y'.repeat(43)}, {id, tab: w.tab})).ok, false);
  assert.equal(w.local.token, 'x'.repeat(43));
});

test('status is safe on Bilibili, blank tabs and AGE before video detection', async () => {
  const w = worker({token: 'x'.repeat(43), enabled: true});
  for (const url of ['https://www.bilibili.com/bangumi/play/ep123', 'about:blank', undefined,
    'https://www.agedm.io/play/20260066/1/13']) {
    w.tab.url = url;
    const result = await w.send({type: 'status'});
    assert.equal(result.ok, true);
    assert.equal(result.value.detected, false);
  }
});

test('video detection is true only for the same supported page', async () => {
  const w = worker({enabled: true, bindings: {'agedm.io:20260066': 'bgm:1'}});
  await w.send({type: 'detected'}, {id, tab: w.tab});
  assert.equal((await w.send({type: 'status'})).value.detected, true);
  w.tab.url = 'https://www.agedm.io/play/20260066/1/14';
  assert.equal((await w.send({type: 'status'})).value.detected, false);
  w.tab.url = 'https://www.bilibili.com/';
  assert.equal((await w.send({type: 'status'})).value.detected, false);
});

test('one-time local launch pairs and binds automatically; websites cannot claim', async () => {
  const w = worker();
  const ticket = 't'.repeat(43);
  const sender = {id, frameId: 0, tab: {id: 4}, url: 'http://127.0.0.1:18743/launch#' + ticket};
  assert.equal((await w.send({type: 'launch', ticket}, {...sender, url: 'https://agedm.io/'})).ok, false);
  assert.equal((await w.send({type: 'launch', ticket}, {...sender, frameId: 1})).ok, false);
  assert.equal((await w.send({type: 'launch', ticket}, sender)).ok, true);
  assert.equal(w.local.token, 'x'.repeat(43));
  assert.equal(w.local.bindings['agedm.io:20260066'], 'bgm:1');
  assert.equal(w.local.enabled, true);
  assert.equal(w.navigated[0], 'https://www.agedm.io/play/20260066/1/13');
  const fresh = worker({}, false);
  await fresh.send({type: 'launch', ticket}, sender);
  assert.equal(fresh.navigated[0], origin + 'setup.html');
});

test('progress coalesces offline, completion remains separate and widget shows offline', async () => {
  const w = worker({token: 'x'.repeat(43), enabled: true, bindings: {'agedm.io:20260066': 'bgm:1'}});
  const sender = {id, tab: w.tab, frameId: 0};
  const context = (await w.send({type: 'context'}, sender)).value;
  w.setOffline(true);
  await w.send({type: 'progress', ...context, position_seconds: 10}, sender);
  await w.send({type: 'progress', ...context, position_seconds: 30}, sender);
  assert.equal(w.local.queue.length, 1);
  assert.equal(w.local.queue[0].position_seconds, 30);
  assert.equal(w.local.queue[0].kind, 'progress');
  await w.send({type: 'ended', ...context, position_seconds: 1200}, sender);
  assert.equal(w.local.queue.length, 2);
  const state = (await w.send({type: 'widget'}, sender)).value;
  assert.equal(state.connection, 'offline');
  assert.equal(state.pending, 2);
  w.setOffline(false);
  await w.send({type: 'widgetSync'}, sender);
  assert.equal(w.local.queue.length, 0);
});
