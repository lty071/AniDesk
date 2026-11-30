(() => {
  if (window.top !== window || !AniDeskCore.parseEpisode(location.href) || globalThis.__anideskBadge) return;
  globalThis.__anideskBadge = true;
  const host = document.createElement('div');
  host.style.cssText = 'position:fixed!important;z-index:2147483647!important;top:120px!important;left:12px!important;width:36px!important;height:36px!important;display:block!important;';
  const root = host.attachShadow({mode: 'closed'});
  const style = document.createElement('style');
  style.textContent = `:host{all:initial}button{font:600 15px/1 Arial,sans-serif;cursor:pointer;border:0}#badge{width:36px;height:36px;border-radius:50%;color:white;background:#64748b;box-shadow:0 2px 9px #0004;touch-action:none;position:relative;padding:0}#dot{position:absolute;right:0;bottom:0;width:10px;height:10px;border:2px solid white;border-radius:50%;background:#94a3b8}#panel{position:absolute;top:42px;left:0;width:220px;background:#fff;color:#17394a;border:1px solid #c6dce3;border-radius:10px;padding:12px;font:13px/1.6 "Microsoft YaHei",sans-serif;box-shadow:0 3px 15px #0003;box-sizing:border-box}p{margin:6px 0;overflow-wrap:anywhere}#sync{font-size:12px;padding:8px;border-radius:6px;background:#00838c;color:white}#hint{color:#64748b;font-size:12px}[hidden]{display:none!important}`;
  const badge = document.createElement('button'); badge.id = 'badge'; badge.textContent = 'A'; badge.setAttribute('aria-label', 'AniDesk 连接状态；拖动可移动，点击查看');
  const dot = document.createElement('span'); dot.id = 'dot'; badge.append(dot);
  const panel = document.createElement('div'); panel.id = 'panel'; panel.hidden = true;
  const title = document.createElement('strong'); title.textContent = 'AniDesk';
  const status = document.createElement('p'); status.textContent = '正在检查连接…';
  const historyText = document.createElement('p'); historyText.id = 'hint';
  const sync = document.createElement('button'); sync.id = 'sync'; sync.textContent = '立即同步';
  const hint = document.createElement('p'); hint.id = 'hint'; hint.textContent = '播放中定期保存；关闭页面不代表看完。';
  panel.append(title, status, historyText, sync, hint); root.append(style, badge, panel); document.documentElement.append(host);
  const request = async message => {
    const result = await chrome.runtime.sendMessage(message);
    if (!result?.ok) throw new Error(result?.error || '扩展未就绪');
    return result.value;
  };
  let initialized = false, dragging = null, moved = false;
  function place(x, y) {
    x = Math.max(4, Math.min(x, window.innerWidth - 40));
    y = Math.max(4, Math.min(y, window.innerHeight - 40));
    host.style.setProperty('left', x + 'px', 'important'); host.style.setProperty('top', y + 'px', 'important');
    panel.style.left = x + 220 > window.innerWidth ? '-184px' : '0';
    panel.style.top = y + 240 > window.innerHeight ? 'auto' : '42px';
    panel.style.bottom = y + 240 > window.innerHeight ? '42px' : 'auto';
  }
  async function refresh() {
    try {
      const data = await request({type: 'widget'});
      host.style.setProperty('display', data ? 'block' : 'none', 'important');
      if (!data) return;
      if (!initialized) {
        if (data.position) place(data.position.x * window.innerWidth, data.position.y * window.innerHeight);
        initialized = true;
      }
      const state = !data.bound ? 'unbound' : !data.enabled ? 'paused' : data.connection;
      const labels = {online: data.pending ? `已连接 · ${data.pending} 条待同步` : '已连接 · 自动保存中', offline: `等待软件启动 · ${data.pending} 条待同步`,
        invalid: '配对已失效，请从软件重新打开', unpaired: '未配对，请从软件打开地址', unbound: '未绑定，请从追更或补番列表打开本作品', paused: '自动检测已暂停'};
      const color = state === 'online' ? (data.pending ? '#e79a24' : '#10b981') : state === 'offline' ? '#e79a24' : '#64748b';
      dot.style.background = color; badge.style.background = state === 'online' ? '#00838c' : '#64748b';
      status.textContent = labels[state] || '正在连接'; badge.title = status.textContent;
      historyText.textContent = data.lastStatus || '等待观看记录';
      sync.disabled = !data.bound;
    } catch { status.textContent = '扩展已更新或暂不可用，请刷新页面'; dot.style.background = '#64748b'; }
  }
  badge.addEventListener('pointerdown', event => {
    if (event.button !== 0) return;
    dragging = {x: event.clientX, y: event.clientY, left: parseFloat(host.style.left), top: parseFloat(host.style.top)};
    moved = false; badge.setPointerCapture(event.pointerId);
  });
  badge.addEventListener('pointermove', event => {
    if (!dragging) return;
    const dx = event.clientX - dragging.x, dy = event.clientY - dragging.y;
    if (Math.abs(dx) + Math.abs(dy) > 4) moved = true;
    if (moved) place(dragging.left + dx, dragging.top + dy);
  });
  badge.addEventListener('pointerup', () => {
    dragging = null;
    if (moved) request({type: 'widgetPosition', x: parseFloat(host.style.left) / window.innerWidth, y: parseFloat(host.style.top) / window.innerHeight}).catch(() => {});
  });
  badge.addEventListener('pointercancel', () => { dragging = null; });
  badge.addEventListener('click', () => { if (!moved) {panel.hidden = !panel.hidden; refresh();} moved = false; });
  sync.addEventListener('click', async () => {
    sync.disabled = true;
    try { await request({type: 'widgetSync'}); await refresh(); }
    catch (error) { status.textContent = error.message; }
    finally { sync.disabled = false; }
  });
  window.addEventListener('resize', () => place(parseFloat(host.style.left), parseFloat(host.style.top)));
  // Keep the icon visible in page/element fullscreen where DOM overlays are supported.
  document.addEventListener('fullscreenchange', () => {
    const target = document.fullscreenElement;
    (target && target.tagName !== 'VIDEO' ? target : document.documentElement).append(host);
  });
  refresh(); setInterval(refresh, 8000);
})();
