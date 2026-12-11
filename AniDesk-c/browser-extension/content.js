(() => {
  if (globalThis.__anideskWatcher) return;
  globalThis.__anideskWatcher = true;
  const {addRange, canComplete} = AniDeskCore;
  let context = null;
  const states = new WeakMap();
  const tracked = new Set();
  const send = async message => {
    try {
      const result = await chrome.runtime.sendMessage(message);
      return result?.ok ? result.value : null;
    } catch { return null; }
  };
  function report(video, state, force = false) {
    if (!Number.isFinite(video.duration) || video.duration < 120) return;
    if (!state.context || state.ranges.reduce((n, [a, b]) => n + b - a, 0) < 1) return;
    if (!force && Date.now() - state.lastReport < 15000) return;
    if (!Number.isFinite(video.currentTime) || video.currentTime < 0 || video.currentTime > 86400) return;
    state.lastReport = Date.now();
    send({type: 'progress', ...state.context, position_seconds: video.currentTime});
  }
  function attach(video) {
    if (states.has(video)) return;
    const state = {context: null, source: '', last: null, ranges: [], sent: false, lastReport: 0};
    states.set(video, state);
    tracked.add(video);
    const reset = () => { Object.assign(state, {context: null, source: video.currentSrc, last: null, ranges: [], sent: false, lastReport: 0}); };
    video.addEventListener('loadedmetadata', reset);
    video.addEventListener('seeking', () => { state.last = null; });
    video.addEventListener('timeupdate', () => {
      if (!context || video.seeking) { state.last = null; return; }
      if (state.source !== video.currentSrc || state.context?.url !== context.url || state.context?.anime_id !== context.anime_id) {
        reset();
        state.context = {...context};
      }
      const time = video.currentTime;
      if (state.last !== null && !video.paused) state.ranges = addRange(state.ranges, state.last, time);
      state.last = video.paused ? null : time;
      if (!video.paused) report(video, state);
    });
    video.addEventListener('pause', () => report(video, state, true));
    video.addEventListener('ended', async () => {
      if (state.sent || !state.context || !canComplete(video.duration, state.ranges, video.ended)) return;
      state.sent = true;
      const result = await send({type: 'ended', ...state.context, position_seconds: video.currentTime});
      if (!result) state.sent = false;
    });
  }
  // No browsing history is collected. Unbound tabs do not inspect their videos.
  async function scan() {
    context = await send({type: 'context'});
    if (!context) return;
    const videos = [...document.querySelectorAll('video')];
    for (const video of tracked) if (!video.isConnected) tracked.delete(video);
    videos.forEach(attach);
    if (videos.length) await send({type: 'detected'});
  }
  scan();
  setInterval(scan, 2000);
  const flush = () => { for (const video of tracked) report(video, states.get(video), true); };
  window.addEventListener('pagehide', flush);
  document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'hidden') flush(); });
})();
