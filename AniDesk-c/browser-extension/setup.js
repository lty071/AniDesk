async function finishSetup(skipDetection) {
  try {
    if (!skipDetection && !await chrome.permissions.request({origins: ['https://*/*', 'http://*/*']})) throw new Error('未授权，可以重试或直接进入播放页');
    const result = await chrome.runtime.sendMessage({type: 'finishSetup', skipDetection});
    if (!result?.ok) throw new Error(result?.error || '启动失败');
  } catch (error) { document.getElementById('status').textContent = error.message; }
}
document.getElementById('allow').addEventListener('click', () => finishSetup(false));
document.getElementById('skip').addEventListener('click', () => finishSetup(true));
