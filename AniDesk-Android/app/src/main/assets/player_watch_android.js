(() => {
  const KEY = '__anideskAndroidPlaybackV1';
  if (globalThis[KEY]) return;
  globalThis[KEY] = true;

  const FRAME_ID = String(performance.timeOrigin || Date.now());
  const PROJ_ROOT = 'anidesk-project';
  const PROJ_PARENT = 'data-anidesk-proj-parent';
  const PROJ_VIDEO = 'data-anidesk-proj-video';
  const states = new WeakMap();
  let serial = 0;
  let lastVideo = null;
  let bridgeBound = false;
  let projectedVideo = null;
  let projectedAncestors = [];

  function addRange(ranges, start, end) {
    if (!(start >= 0 && end > start && end - start <= 5)) return ranges;
    const result = [];
    for (const pair of [...ranges, [start, end]].sort((a, b) => a[0] - b[0])) {
      const last = result[result.length - 1];
      if (last && pair[0] <= last[1] + 0.25) last[1] = Math.max(last[1], pair[1]);
      else result.push([...pair]);
    }
    return result;
  }

  function canComplete(duration, ranges, ended) {
    return ended && Number.isFinite(duration) && duration >= 120 &&
      ranges.reduce((sum, [start, end]) => sum + end - start, 0) >= duration * 0.8;
  }

  function finishWait(state) {
    if (state.waitingAt === null) return;
    state.waitMs += Math.max(0, performance.now() - state.waitingAt);
    state.waitingAt = null;
  }

  function reset(video, state) {
    state.source = video.currentSrc;
    state.serial = ++serial;
    state.last = null;
    state.ranges = [];
    state.started = false;
    state.waitingAt = null;
    state.waits = 0;
    state.waitMs = 0;
  }

  function send(payload) {
    try {
      const bridge = globalThis.AniDeskBridge;
      if (bridge && typeof bridge.postMessage === 'function') {
        bridge.postMessage(JSON.stringify(payload));
      }
    } catch (_) {
      // 忽略桥接异常，不影响页面自身播放
    }
  }

  function projectionStyle() {
    if (document.getElementById('anidesk-project-style')) return;
    const root = document.documentElement;
    if (!root) return;
    const style = document.createElement('style');
    style.id = 'anidesk-project-style';
    style.textContent = `
      html.anidesk-project, html.anidesk-project body {
        overflow: hidden !important; background: #000 !important;
        margin: 0 !important; padding: 0 !important;
        width: 100% !important; height: 100% !important;
      }
      html.anidesk-project body * { visibility: hidden !important; }
      html.anidesk-project::before, html.anidesk-project::after,
      html.anidesk-project *::before, html.anidesk-project *::after { visibility: hidden !important; }
      html.anidesk-project [data-anidesk-proj-parent] {
        transform: none !important; translate: none !important; rotate: none !important;
        scale: none !important; perspective: none !important; filter: none !important;
        backdrop-filter: none !important; opacity: 1 !important; overflow: visible !important;
        clip: auto !important; clip-path: none !important; contain: none !important;
        z-index: auto !important; will-change: auto !important;
      }
      html.anidesk-project [data-anidesk-proj-video] {
        visibility: visible !important; position: fixed !important; inset: 0 !important;
        display: block !important; width: 100vw !important; height: 100vh !important;
        min-width: 0 !important; min-height: 0 !important; max-width: none !important; max-height: none !important;
        margin: 0 !important; padding: 0 !important; border: none !important; border-radius: 0 !important;
        box-shadow: none !important; transform: none !important; translate: none !important;
        scale: none !important; rotate: none !important; object-fit: contain !important;
        background: #000 !important; pointer-events: auto !important; z-index: 2147483647 !important;
      }
    `;
    (document.head || root).appendChild(style);
  }

  function restoreProjection() {
    if (projectedVideo) {
      try { projectedVideo.removeAttribute(PROJ_VIDEO); } catch (_) {}
    }
    for (const node of projectedAncestors) {
      try { node.removeAttribute(PROJ_PARENT); } catch (_) {}
    }
    projectedVideo = null;
    projectedAncestors = [];
    try { document.documentElement?.classList.remove(PROJ_ROOT); } catch (_) {}
  }

  function projectVideo(video) {
    if (projectedVideo === video) return;
    restoreProjection();
    const root = document.documentElement;
    const body = document.body;
    if (!root || !body || !video || !video.isConnected) return;
    try {
      if (video.controls) video.controls = false;
      video.setAttribute('playsinline', '');
    } catch (_) {}
    projectionStyle();
    const ancestors = [];
    for (let node = video.parentElement; node && node !== root; node = node.parentElement) {
      node.setAttribute(PROJ_PARENT, '');
      ancestors.push(node);
    }
    video.setAttribute(PROJ_VIDEO, '');
    projectedVideo = video;
    projectedAncestors = ancestors;
    root.classList.add(PROJ_ROOT);
  }

  function tickSoon() {
    tick();
    setTimeout(tick, 150);
    setTimeout(tick, 400);
  }

  function observe(video) {
    if (states.has(video)) return states.get(video);
    const state = {};
    reset(video, state);
    states.set(video, state);
    video.addEventListener('loadedmetadata', () => reset(video, state));
    video.addEventListener('playing', () => {
      finishWait(state);
      state.started = true;
    });
    video.addEventListener('waiting', () => {
      if (state.started && !video.paused && !video.ended && !video.seeking && state.waitingAt === null) {
        state.waitingAt = performance.now();
        ++state.waits;
      }
    });
    for (const event of ['pause', 'seeking', 'emptied', 'ended', 'error']) {
      video.addEventListener(event, () => {
        finishWait(state);
        state.last = null;
        state.started = false;
      });
    }
    video.addEventListener('error', () => {
      send({kind: 'videoError', key: FRAME_ID + ':' + state.serial, error: video.error?.code || 1});
    });
    video.addEventListener('timeupdate', () => {
      if (state.source !== video.currentSrc) reset(video, state);
      if (video.paused || video.seeking) { state.last = null; return; }
      const time = video.currentTime;
      if (state.last !== null && time > state.last) {
        state.started = true;
        if (video.readyState >= 3) finishWait(state);
        state.ranges = addRange(state.ranges, state.last, time);
      }
      state.last = time;
    });
    return state;
  }

  function candidates() {
    const list = [];
    for (const video of document.querySelectorAll('video')) {
      const state = observe(video);
      if (!Number.isFinite(video.duration) || video.duration < 120 || video.duration > 86400) continue;
      if (!Number.isFinite(video.currentTime) || video.currentTime < 0) continue;
      const rect = video.getBoundingClientRect();
      const area = Math.max(0, rect.width) * Math.max(0, rect.height);
      const covered = state.ranges.reduce((sum, [start, end]) => sum + end - start, 0);
      list.push({video, state, area, covered});
    }
    list.sort((a, b) =>
      Number(!b.video.paused || b.covered >= 1) - Number(!a.video.paused || a.covered >= 1) ||
      b.area - a.area || b.covered - a.covered);
    return list;
  }

  function sampleOf(chosen) {
    const {video, state, area, covered} = chosen;
    const ranges = video.buffered;
    let buffered = video.currentTime;
    for (let i = 0; i < (ranges ? ranges.length : 0); ++i) {
      if (ranges.start(i) <= video.currentTime + 0.25 && ranges.end(i) > buffered) {
        buffered = Math.min(video.duration, ranges.end(i));
      }
    }
    const quality = typeof video.getVideoPlaybackQuality === 'function' ? video.getVideoPlaybackQuality() : null;
    const waitingMs = state.waitingAt === null ? 0 : Math.max(0, performance.now() - state.waitingAt);
    const waiting = state.waitingAt !== null || (!video.paused && !video.ended && video.readyState < 3);
    return {
      kind: 'sample',
      key: FRAME_ID + ':' + state.serial,
      duration: video.duration,
      position: video.currentTime,
      covered,
      area: Math.round(Math.min(area, 100000000)),
      buffered,
      paused: !!video.paused,
      ended: canComplete(video.duration, state.ranges, video.ended),
      frameReady: video.readyState >= 2 && !video.seeking,
      waiting,
      waitingMs: Math.round(waitingMs),
      waitMs: Math.round(state.waitMs + waitingMs),
      waits: state.waits,
      width: video.videoWidth || 0,
      height: video.videoHeight || 0,
      dropped: quality?.droppedVideoFrames ?? 0,
      frames: quality?.totalVideoFrames ?? 0,
      error: video.error?.code || 0,
      seeking: !!video.seeking,
      volume: Number.isFinite(video.volume) ? video.volume : 1,
      muted: !!video.muted,
    };
  }

  function onCommand(raw) {
    let command = raw;
    if (typeof raw === 'string') {
      try { command = JSON.parse(raw); } catch (_) { return; }
    }
    if (!command || !command.cmd) return;
    let chosen = null;
    if (lastVideo && lastVideo.isConnected) chosen = candidates().find(item => item.video === lastVideo) || null;
    if (!chosen) chosen = candidates()[0] || null;
    if (!chosen) return;
    lastVideo = chosen.video;
    const video = chosen.video;
    const state = chosen.state;
    if (command.cmd === 'seek' && Number.isFinite(command.seconds)) {
      state.last = null;
      const limit = Number.isFinite(video.duration) ? Math.max(0, video.duration - 0.5) : command.seconds;
      const target = Math.max(0, Math.min(command.seconds, limit));
      try { video.currentTime = target; } catch (_) {}
    } else if (command.cmd === 'play') {
      try {
        if (video.ended || (Number.isFinite(video.duration) && video.currentTime >= video.duration - 0.25)) {
          state.last = null;
          video.currentTime = 0;
        }
        const result = video.play();
        if (result && typeof result.then === 'function') result.then(tickSoon, tickSoon);
      } catch (_) {}
    } else if (command.cmd === 'pause') {
      try { video.pause(); } catch (_) {}
    } else if (command.cmd === 'mute') {
      try {
        video.muted = !video.muted;
        if (!video.muted && !video.volume) video.volume = 0.65;
      } catch (_) {}
    } else if (command.cmd === 'volume' && Number.isFinite(command.value)) {
      try {
        const value = Math.max(0, Math.min(1, command.value > 1 ? command.value / 100 : command.value));
        video.volume = value;
        video.muted = value <= 0;
      } catch (_) {}
    } else {
      return;
    }
    tickSoon();
  }

  function bindBridge() {
    if (bridgeBound) return;
    const bridge = globalThis.AniDeskBridge;
    if (!bridge) return;
    try {
      bridge.onmessage = event => onCommand(event && event.data !== undefined ? event.data : event);
      bridgeBound = true;
    } catch (_) {}
  }

  function theaterEligible() {
    return location.hostname === 'agedm.io' || location.hostname.endsWith('.agedm.io');
  }

  function applyTheater() {
    if (!theaterEligible()) return;
    if (document.documentElement && document.documentElement.hasAttribute('data-anidesk-shell')) return;
    if (!location.pathname.startsWith('/play/')) return;
    const root = document.documentElement;
    if (!root || !document.body) return;
    if (!document.getElementById('anidesk-theater-style')) {
      const style = document.createElement('style');
      style.id = 'anidesk-theater-style';
      style.textContent = `
        html.anidesk-theater, html.anidesk-theater body {
          overflow: hidden !important; background: #000 !important;
          margin: 0 !important; padding: 0 !important;
          width: 100% !important; height: 100% !important;
        }
        html.anidesk-theater body * { visibility: hidden !important; }
        html.anidesk-theater body *::before, html.anidesk-theater body *::after { visibility: hidden !important; }
        html.anidesk-theater .video_play_wrapper,
        html.anidesk-theater .video_play_wrapper * { visibility: visible !important; }
        html.anidesk-theater .video_play_wrapper {
          position: fixed !important; inset: 0 !important;
          width: 100vw !important; height: 100vh !important;
          margin: 0 !important; padding: 0 !important;
          border: 0 !important; border-radius: 0 !important;
          background: #000 !important; z-index: 2147483646 !important;
          overflow: hidden !important;
        }
        html.anidesk-theater .video_play_wrapper > .ratio {
          width: 100% !important; height: 100% !important;
          aspect-ratio: auto !important; position: static !important;
        }
        html.anidesk-theater .video_play_wrapper iframe#iframeForVideo {
          position: absolute !important; inset: 0 !important;
          width: 100% !important; height: 100% !important;
          border: 0 !important; display: block !important;
        }
        html.anidesk-theater .video_play_wrapper .video-switch-icon { display: none !important; }
      `;
      (document.head || root).appendChild(style);
    }
    root.classList.add('anidesk-theater');
  }

  try {
    document.addEventListener('click', event => {
      if (!projectedVideo || !projectedVideo.isConnected) return;
      if (event.target !== projectedVideo) return;
      event.preventDefault();
      event.stopPropagation();
      if (typeof event.stopImmediatePropagation === 'function') event.stopImmediatePropagation();
      send({kind: 'tap'});
      tickSoon();
    }, true);
  } catch (_) {}

  try {
    if (document.readyState === 'loading') {
      document.addEventListener('DOMContentLoaded', applyTheater, {once: true});
    } else {
      applyTheater();
    }
  } catch (_) {}

  function tick() {
    try {
      bindBridge();
      applyTheater();
      if (projectedVideo && !projectedVideo.isConnected) restoreProjection();
      const chosen = candidates()[0];
      if (!chosen) return;
      lastVideo = chosen.video;
      projectVideo(chosen.video);
      send(sampleOf(chosen));
    } catch (_) {}
  }

  setInterval(tick, 500);
  tick();
})();