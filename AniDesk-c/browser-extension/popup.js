const $ = id => document.getElementById(id);
let current = {};
let pairingState = null;
async function call(type, extra = {}) {
  const result = await chrome.runtime.sendMessage({type, ...extra});
  if (!result?.ok) throw new Error(result?.error || '扩展服务未响应');
  return result.value;
}
async function status() {
  current = await call('status');
  $('connection').textContent = ({online: '● 已连接 AniDesk，可自动同步', offline: '● 已配对，等待 AniDesk 启动',
    invalid: '● 配对已失效，请从软件重新打开', unpaired: '● 尚未配对，可从软件打开播放地址自动连接'})[current.connection] || '正在检查连接…';
  if (pairingState !== current.connected) $('connectionDetails').open = !current.connected;
  pairingState = current.connected;
  $('page').textContent = current.route ? `当前第 ${current.route.episode} 集 · ${current.binding ? '已绑定' : '尚未绑定'}` : '当前页面暂不支持：试用版仅适配 AGE 播放页，尚未适配 Bilibili';
  $('enable').textContent = current.enabled ? '暂停自动检测' : '开启自动检测';
  $('detection').textContent = !current.route ? '此页面不会自动记录观看进度' : !current.binding ? '请先绑定当前作品' : !current.enabled ? '自动检测已暂停' : current.detected ? '已检测到视频，等待正常播放结束' : '尚未检测到视频：请播放视频，必要时刷新页面';
  $('enable').disabled = !current.route && !current.enabled;
  $('pending').textContent = current.pending ? `${current.pending} 条记录等待同步${current.failed.length ? '（含失效记录）' : ''}` : '没有待同步记录';
  $('history').textContent = current.lastStatus;
  $('discard').hidden = !current.failed.length;
  $('manual').disabled = !current.binding;
  $('bind').disabled = !current.route;
  $('unbind').disabled = !current.binding;
}
async function list() {
  const data = await call('list');
  $('anime').replaceChildren(new Option('请选择对应作品', ''));
  data.items.forEach(item => $('anime').add(new Option(`${item.title} · ${item.collection || '补番'}（已看 ${item.watched_episode} 集）`, item.id)));
  if (current.binding) $('anime').value = current.binding;
}
function action(id, fn) {
  $(id).addEventListener('click', async () => {
    $(id).disabled = true;
    try {
      const result = await fn();
      $('status').textContent = result?.message || '操作完成';
      await status();
    } catch (error) { $('status').textContent = error.message; }
    finally { $(id).disabled = false; await status().catch(() => {}); }
  });
}
action('connect', async () => {
  await call('connect', {token: $('token').value.trim()});
  $('token').value = '';
  await list();
  return {message: '已连接，接下来选择作品并绑定'};
});
action('reload', list);
action('bind', () => call('bind', {anime_id: $('anime').value}));
action('unbind', () => call('unbind'));
action('retry', () => call('flush'));
action('manual', () => call('manual'));
action('discard', () => call('discardFailed'));
action('enable', async () => {
  if (!current.enabled) {
    // Request permission directly from this user gesture, never silently.
    const granted = await chrome.permissions.request({origins: ['https://*/*', 'http://*/*']});
    if (!granted) throw new Error('未授权，仍可使用“标记当前集已看”');
  }
  return call('toggle', {enabled: !current.enabled});
});
(async () => {
  try {
    await status();
    if (current.connected) await list();
  } catch (error) { $('status').textContent = error.message; }
})();
setInterval(() => status().catch(() => {}), 3000);
