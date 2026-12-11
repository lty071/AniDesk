(() => {
  if (location.origin !== 'http://127.0.0.1:18744' || location.pathname !== '/launch' || window.top !== window) return;
  const ticket = location.hash.slice(1);
  if (!/^[A-Za-z0-9_-]{40,100}$/.test(ticket)) return;
  chrome.runtime.sendMessage({type: 'launch', ticket}).then(result => {
    history.replaceState(null, '', '/launch');
    if (!result?.ok) document.getElementById('status').textContent = result?.error || '连接失败，请从软件重新打开';
  }).catch(() => {
    document.getElementById('status').textContent = '扩展未就绪，请重新加载扩展后，从软件打开地址';
  });
})();
