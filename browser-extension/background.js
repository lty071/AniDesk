importScripts('core.js');
const API = 'http://127.0.0.1:18743';
const {parseEpisode} = AniDeskCore;
let serialized = Promise.resolve();
const exclusive = fn => {
  const task = serialized.then(fn, fn);
  serialized = task.catch(() => {});
  return task;
};
// The token never enters content scripts or a website's JavaScript context.
chrome.storage.local.setAccessLevel({accessLevel: 'TRUSTED_CONTEXTS'});
async function api(path, body) {
  const {token} = await chrome.storage.local.get('token');
  if (!token) throw new Error('先粘贴 AniDesk 连接码并连接');
  let response;
  try {
    response = await fetch(API + path, {method: body ? 'POST' : 'GET',
      headers: {Authorization: `Bearer ${token}`, 'Content-Type': 'application/json'},
      body: body ? JSON.stringify(body) : undefined, signal: AbortSignal.timeout(5000)});
  } catch {
    await chrome.storage.session.set({connection: {state: 'offline', at: Date.now()}});
    throw new Error('已保存连接，等待 AniDesk 启动；观看记录暂存本机');
  }
  const result = await response.json();
  if (!response.ok) {
    await chrome.storage.session.set({connection: {state: response.status === 401 ? 'invalid' : 'offline', at: Date.now()}});
    const error = new Error(result.error || '同步失败');
    error.status = response.status;
    error.permanent = [400, 409].includes(response.status);
    throw error;
  }
  await chrome.storage.session.set({connection: {state: 'online', at: Date.now()}});
  return result;
}

async function watchLibrary() {
  try {
    return await api('/v1/library');
  } catch (error) {
    if (error.status !== 404) throw error;
    return api('/v1/backlog');
  }
}
let probing;
async function connectionState() {
  const {token} = await chrome.storage.local.get('token');
  if (!token) return 'unpaired';
  const {connection} = await chrome.storage.session.get('connection');
  if (connection && Date.now() - connection.at < 8000) return connection.state;
  if (!probing) probing = api('/v1/ping').catch(() => null).finally(() => { probing = null; });
  await probing;
  return (await chrome.storage.session.get('connection')).connection?.state || 'offline';
}
async function contextFor(tab) {
  const route = parseEpisode(tab?.url);
  const {bindings = {}, enabled = false} = await chrome.storage.local.get(['bindings', 'enabled']);
  return enabled && route && bindings[route.key] ? {...route, anime_id: bindings[route.key]} : null;
}
async function flushUnlocked() {
  const {queue = []} = await chrome.storage.local.get('queue');
  const remaining = [];
  let message = '';
  for (const event of queue) {
    if (event.error) { remaining.push(event); continue; }
    try {
      await api(event.kind === 'progress' ? '/v1/progress' : '/v1/complete', event);
      message = `已同步：第 ${event.episode} 集${event.kind === 'progress' ? '观看位置' : '已看完'} · ${new Date(event.completed_at).toLocaleString()}`;
    } catch (error) {
      remaining.push({...event, ...(error.permanent ? {error: error.message} : {})});
      message = error.message;
      if (!error.permanent) {
        remaining.push(...queue.slice(queue.indexOf(event) + 1));
        break;
      }
    }
  }
  await chrome.storage.local.set({queue: remaining, ...(message ? {lastStatus: message} : {})});
  chrome.action.setBadgeText({text: remaining.length ? String(remaining.length) : ''});
  chrome.action.setBadgeBackgroundColor({color: '#00838c'});
  return {pending: remaining.length, message};
}
async function complete(context, manual, kind = 'complete', position = 0) {
  if (!Number.isFinite(position) || position < 0 || position > 86400) throw new Error('播放位置无效');
  const event = {anime_id: context.anime_id, episode: context.episode, url: context.url,
    completed_at: new Date().toISOString(), event_id: crypto.randomUUID(), kind, position_seconds: position};
  return exclusive(async () => {
    const {queue = [], recent = {}} = await chrome.storage.local.get(['queue', 'recent']);
    const key = `${kind}|${event.anime_id}|${event.url}`;
    if (kind === 'complete' && !manual && recent[key] && Date.now() - recent[key] < 60000) return {message: '已记录，无需重复同步'};
    const retained = kind === 'progress' ? queue.filter(item => !(item.kind === 'progress' && item.anime_id === event.anime_id && !item.error)) : queue;
    if (retained.length >= 500) throw new Error('待同步记录已满，请先同步或处理失败记录');
    const cleaned = Object.fromEntries(Object.entries(recent).filter(([, time]) => Date.now() - time < 60000));
    cleaned[key] = Date.now();
    await chrome.storage.local.set({queue: [...retained, event], recent: cleaned});
    return flushUnlocked();
  });
}
async function registerDetection() {
  const {enabled} = await chrome.storage.local.get('enabled');
  await chrome.scripting.unregisterContentScripts().catch(() => {});
  if (!enabled) return;
  const allowed = await chrome.permissions.contains({origins: ['http://*/*', 'https://*/*']});
  if (allowed) await chrome.scripting.registerContentScripts([{
    id: 'anidesk-watcher', matches: ['http://*/*', 'https://*/*'],
    js: ['core.js', 'content.js', 'widget.js'], allFrames: true, matchOriginAsFallback: true, runAt: 'document_idle'
  }]);
}
async function launch(message, sender) {
  const page = sender.url ? new URL(sender.url) : null;
  if (sender.id !== chrome.runtime.id || sender.frameId !== 0 || page?.origin !== API || page.pathname !== '/launch' ||
      !/^[A-Za-z0-9_-]{40,100}$/.test(message.ticket) || (page.hash && page.hash.slice(1) !== message.ticket)) {
    throw new Error('无效启动页面');
  }
  return exclusive(async () => {
    const response = await fetch(API + '/v1/claim', {method: 'POST', headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({ticket: message.ticket}), signal: AbortSignal.timeout(5000)});
    const value = await response.json();
    if (!response.ok) throw new Error(value.error || '自动连接失败，请从软件重新打开');
    const route = parseEpisode(value.url);
    if (!route || !/^[A-Za-z0-9_-]{40,100}$/.test(value.token) || typeof value.anime_id !== 'string') throw new Error('无效启动信息');
    const old = await chrome.storage.local.get(['token', 'bindings', 'queue']);
    if (old.token && old.token !== value.token && old.queue?.length) throw new Error('另一份 AniDesk 尚有待同步记录，请先同步后再切换');
    const bindings = old.token === value.token ? (old.bindings || {}) : {};
    bindings[route.key] = value.anime_id;
    await chrome.storage.local.set({token: value.token, bindings, enabled: true,
      ...(old.token !== value.token ? {queue: [], recent: {}} : {})});
    await chrome.storage.session.set({connection: {state: 'online', at: Date.now()}});
    const allowed = await chrome.permissions.contains({origins: ['https://*/*', 'http://*/*']});
    if (allowed) {
      await registerDetection();
      await chrome.tabs.update(sender.tab.id, {url: route.url});
    } else {
      await chrome.storage.session.set({['launch:' + sender.tab.id]: route.url});
      await chrome.tabs.update(sender.tab.id, {url: chrome.runtime.getURL('setup.html')});
    }
    return {ok: true};
  });
}
async function handle(message, sender) {
  const extensionPage = sender.id === chrome.runtime.id &&
    [chrome.runtime.getURL('popup.html'), chrome.runtime.getURL('setup.html')].includes(sender.url);
  if (message.type === 'launch' && sender.tab) return launch(message, sender);
  if (sender.tab && !extensionPage) {
    const route = parseEpisode(sender.tab.url);
    if (message.type === 'widget' && route && sender.frameId === 0) {
      const data = await chrome.storage.local.get(['bindings', 'enabled', 'queue', 'lastStatus', 'widgetPosition']);
      return {connection: await connectionState(), bound: !!data.bindings?.[route.key], enabled: !!data.enabled,
        pending: data.queue?.length || 0, lastStatus: data.lastStatus || '', position: data.widgetPosition};
    }
    if (message.type === 'widgetPosition' && route && sender.frameId === 0) {
      if (![message.x, message.y].every(n => Number.isFinite(n) && n >= 0 && n <= 1)) throw new Error('位置无效');
      await chrome.storage.local.set({widgetPosition: {x: message.x, y: message.y}});
      return {ok: true};
    }
    const context = await contextFor(sender.tab);
    if (message.type === 'context') return context;
    if (!context) return null;
    if (message.type === 'detected') {
      await chrome.storage.session.set({['tab:' + sender.tab.id]: {url: context.url, at: Date.now()}});
      return {ok: true};
    }
    if (message.type === 'widgetSync' && sender.frameId === 0) return exclusive(flushUnlocked);
    if (message.type === 'ended' || message.type === 'progress') {
      if (context.url !== message.url || context.anime_id !== message.anime_id) return {message: '页面已切换，忽略上一页面事件'};
      return complete(context, false, message.type === 'progress' ? 'progress' : 'complete', message.position_seconds || 0);
    }
    throw new Error('不支持的页面请求');
  }
  // Only the extension popup can connect, bind, or manually mark an episode.
  if (!extensionPage) throw new Error('无效来源');
  if (message.type === 'finishSetup') {
    if (sender.url !== chrome.runtime.getURL('setup.html') || !sender.tab) throw new Error('无效设置页');
    const key = 'launch:' + sender.tab.id;
    const target = (await chrome.storage.session.get(key))[key];
    if (!parseEpisode(target)) throw new Error('启动信息已失效，请从软件重新打开');
    if (!message.skipDetection) {
      if (!await chrome.permissions.contains({origins: ['http://*/*', 'https://*/*']})) throw new Error('请先允许检测权限');
      await registerDetection();
    }
    await chrome.storage.session.remove(key);
    await chrome.tabs.update(sender.tab.id, {url: target});
    return {ok: true};
  }
  const tabs = await chrome.tabs.query({active: true, currentWindow: true});
  const tab = tabs[0];
  const route = parseEpisode(tab?.url);
  switch (message.type) {
    case 'connect': return exclusive(async () => {
      if (!/^[A-Za-z0-9_-]{40,100}$/.test(message.token)) throw new Error('连接码格式不正确');
      const previous = await chrome.storage.local.get('token');
      await chrome.storage.local.set({token: message.token});
      try {
        const result = await watchLibrary();
        if (previous.token && previous.token !== message.token) {
          // Never send a previous installation's pending events to another library.
          await chrome.storage.local.set({bindings: {}, queue: [], recent: {}});
        }
        return result;
      } catch (error) {
        if (previous.token) await chrome.storage.local.set({token: previous.token});
        else await chrome.storage.local.remove('token');
        throw error;
      }
    });
    case 'status': {
      const data = await chrome.storage.local.get(['bindings', 'queue', 'lastStatus', 'enabled', 'token']);
      const detected = (await chrome.storage.session.get('tab:' + tab?.id))['tab:' + tab?.id];
      return {route, binding: route && data.bindings?.[route.key], pending: data.queue?.length || 0,
        failed: (data.queue || []).filter(item => item.error), lastStatus: data.lastStatus || '',
        enabled: !!data.enabled, connected: !!data.token,
        connection: await connectionState(),
        detected: !!(route && detected && detected.url === route.url &&
          Number.isFinite(detected.at) && Date.now() - detected.at >= 0 && Date.now() - detected.at < 15000)};
    }
    case 'list': return watchLibrary();
    case 'bind': {
      if (!route) throw new Error('请先进入 AGE 的具体集数播放页');
      const list = await watchLibrary();
      if (!list.items.some(item => item.id === message.anime_id)) throw new Error('请先选择追更或补番作品');
      const {bindings = {}} = await chrome.storage.local.get('bindings');
      bindings[route.key] = message.anime_id;
      await chrome.storage.local.set({bindings});
      return {message: `已绑定第 ${route.episode} 集所在作品，请刷新播放页`};
    }
    case 'toggle':
      await chrome.storage.local.set({enabled: !!message.enabled});
      await registerDetection();
      return {message: message.enabled ? '自动检测已开启，请刷新播放页' : '自动检测已暂停'};
    case 'manual': {
      // Manual marking remains available when automatic detection is paused.
      const {bindings = {}} = await chrome.storage.local.get('bindings');
      if (!route || !bindings[route.key]) throw new Error('请先绑定当前作品');
      return complete({...route, anime_id: bindings[route.key]}, true);
    }
    case 'flush': return exclusive(flushUnlocked);
    case 'discardFailed': return exclusive(async () => {
      const {queue = []} = await chrome.storage.local.get('queue');
      await chrome.storage.local.set({queue: queue.filter(item => !item.error)});
      return flushUnlocked();
    });
    case 'unbind': {
      if (!route) throw new Error('当前不是受支持的播放页');
      const {bindings = {}} = await chrome.storage.local.get('bindings');
      delete bindings[route.key];
      await chrome.storage.local.set({bindings});
      return {message: '已解除当前作品绑定'};
    }
    default: throw new Error('未知操作');
  }
}
chrome.runtime.onMessage.addListener((message, sender, respond) => {
  handle(message, sender).then(value => respond({ok: true, value}), error => respond({ok: false, error: error.message}));
  return true;
});
chrome.alarms.onAlarm.addListener(alarm => { if (alarm.name === 'sync') exclusive(flushUnlocked).catch(() => {}); });
chrome.tabs.onRemoved.addListener(tabId => {
  chrome.storage.session.remove(['tab:' + tabId, 'launch:' + tabId]).catch(() => {});
  exclusive(flushUnlocked).catch(() => {});
});
chrome.runtime.onInstalled.addListener(() => {
  chrome.alarms.create('sync', {periodInMinutes: 1});
  registerDetection().catch(() => {});
});
chrome.runtime.onStartup.addListener(() => {
  chrome.alarms.create('sync', {periodInMinutes: 1});
  registerDetection().catch(() => {});
});
