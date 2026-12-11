(() => {
  const key = '__anideskCPlaybackV1';
  if (globalThis[key]) return globalThis[key].sample();
  const {addRange, canComplete} = globalThis.AniDeskCore;
  const states = new WeakMap();
  let serial = 0;
  let expected = 0;
  let presentation = null;
  let waitForClick = false;

  const rootMark = 'data-anidesk-playing';
  const pathMark = 'data-anidesk-picture-parent';
  const pictureMark = 'data-anidesk-picture';
  const styleText = [
    'html[data-anidesk-playing],html[data-anidesk-playing] body{overflow:hidden!important;background:#080b11!important;',
    'margin:0!important;width:100%!important;height:100%!important;}',
    'html[data-anidesk-playing] body *{visibility:hidden!important;}',
    'html[data-anidesk-playing]::before,html[data-anidesk-playing]::after,',
    'html[data-anidesk-playing] *::before,html[data-anidesk-playing] *::after{visibility:hidden!important;}',
    'html[data-anidesk-playing] [data-anidesk-picture-parent]{transform:none!important;translate:none!important;',
    'rotate:none!important;scale:none!important;perspective:none!important;filter:none!important;opacity:1!important;',
    'overflow:visible!important;clip:auto!important;clip-path:none!important;contain:none!important;z-index:auto!important;}',
    'html[data-anidesk-playing] [data-anidesk-picture]{visibility:visible!important;position:fixed!important;',
    'inset:0!important;display:block!important;width:100%!important;height:100%!important;',
    'min-width:0!important;min-height:0!important;max-width:none!important;max-height:none!important;',
    'margin:0!important;padding:0!important;border:none!important;border-radius:0!important;box-shadow:none!important;',
    'transform:none!important;translate:none!important;scale:none!important;rotate:none!important;object-fit:contain!important;',
    'background:#080b11!important;pointer-events:auto!important;z-index:2147483647!important;}'
  ].join('');

  function restorePicture() {
    if (presentation) {
      const {target, ancestors, sheet, controls} = presentation;
      target.removeAttribute(pictureMark);
      for (const ancestor of ancestors) ancestor.removeAttribute(pathMark);
      document.documentElement.removeAttribute(rootMark);
      document.adoptedStyleSheets = document.adoptedStyleSheets.filter(item => item !== sheet);
      if (target.tagName === 'VIDEO') target.controls = controls;
      presentation = null;
    }
    waitForClick = false;
  }

  function showPicture(target, stamp) {
    if (presentation?.target === target && presentation.stamp === stamp) return true;
    restorePicture();
    if (!target.isConnected || !document.documentElement || typeof CSSStyleSheet !== 'function') return false;
    const sheet = new CSSStyleSheet();
    sheet.replaceSync(styleText);
    const ancestors = [];
    for (let node = target.parentElement; node && node !== document.documentElement; node = node.parentElement) {
      node.setAttribute(pathMark, '');
      ancestors.push(node);
    }
    const controls = target.tagName === 'VIDEO' && target.controls;
    if (target.tagName === 'VIDEO') target.controls = false;
    target.setAttribute(pictureMark, '');
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet];
    document.documentElement.setAttribute(rootMark, '');
    presentation = {target, ancestors, sheet, controls, stamp};
    return true;
  }

  function notifyParent(stamp) {
    const parent = globalThis.parent;
    if (parent && parent !== globalThis) parent.postMessage({anideskPicture: stamp}, '*');
  }

  globalThis.addEventListener?.('message', event => {
    if (!expected || event.data?.anideskPicture !== expected || !event.source) return;
    const frame = [...document.querySelectorAll('iframe')].find(candidate => candidate.contentWindow === event.source);
    if (frame && showPicture(frame, expected)) notifyParent(expected);
  });

  function play(video) {
    const result = video.play();
    result?.then(() => { waitForClick = false; }, () => {
      if (presentation?.target === video && video.paused) waitForClick = true;
    });
  }

  function reset(video, state) {
    Object.assign(state, {source: video.currentSrc, serial: ++serial, last: null, ranges: []});
  }

  function observe(video) {
    if (states.has(video)) return states.get(video);
    const state = {};
    reset(video, state);
    states.set(video, state);
    video.addEventListener('loadedmetadata', () => reset(video, state));
    for (const event of ['pause', 'seeking', 'emptied']) {
      video.addEventListener(event, () => { state.last = null; });
    }
    video.addEventListener('timeupdate', () => {
      if (state.source !== video.currentSrc) reset(video, state);
      if (video.paused || video.seeking) { state.last = null; return; }
      const time = video.currentTime;
      if (state.last !== null) state.ranges = addRange(state.ranges, state.last, time);
      state.last = time;
    });
    video.addEventListener('click', event => {
      if (presentation?.target !== video) return;
      event.preventDefault();
      event.stopPropagation();
      if (video.paused) play(video);
      else video.pause();
    }, true);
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
    list.sort((a, b) => Number(b.video === presentation?.target) - Number(a.video === presentation?.target)
      || Number(!b.video.paused || b.covered >= 1) - Number(!a.video.paused || a.covered >= 1)
      || b.area - a.area || b.covered - a.covered);
    return list;
  }

  const observer = {
    episodeFromDetail(wanted) {
      const series = /^\/detail\/(\d+)\/?$/.exec(location.pathname)?.[1];
      if (!series) return null;
      const prefix = `/play/${series}/`;
      let first = null;
      for (const link of document.querySelectorAll('a[href]')) {
        if (!['http:', 'https:'].includes(link.protocol) || !['agedm.io', 'www.agedm.io'].includes(link.hostname) ||
            link.port || link.username || link.password || !link.pathname.startsWith(prefix)) continue;
        const route = /^(\d+)\/(\d{1,6})\/?$/.exec(link.pathname.slice(prefix.length));
        if (!route) continue;
        const episode = Number(route[2]);
        if (episode < 1 || episode > 100000) continue;
        const path = `${prefix}${route[1]}/${route[2]}`;
        if (wanted && episode === wanted) return path;
        if (!wanted && (!first || (route[1] === first.line && episode < first.episode))) first = {line: route[1], episode, path};
      }
      return first?.path || null;
    },
    episodes() {
      const route = /^\/play\/(\d+\/\d+\/)(\d{1,6})\/?$/.exec(location.pathname);
      if (!route) return [];
      const prefix = `/play/${route[1]}`;
      const numbers = new Map([[Number(route[2]), route[2]]]);
      for (const link of document.querySelectorAll('a[href]')) {
        if (link.origin !== location.origin || !link.pathname.startsWith(prefix)) continue;
        const suffix = /^(\d{1,6})\/?$/.exec(link.pathname.slice(prefix.length))?.[1];
        const episode = Number(suffix);
        if (episode > 0 && episode <= 100000 && !numbers.has(episode)) numbers.set(episode, suffix);
      }
      return Array.from(numbers).sort(([a], [b]) => a - b).map(([, suffix]) => suffix);
    },
    sample() {
      if (presentation && !presentation.target.isConnected) restorePicture();
      const chosen = candidates()[0];
      const projection = presentation?.stamp || 0;
      if (!chosen) return {media: 0, projection};
      const {video, state, area, covered} = chosen;
      let buffered = video.currentTime;
      for (let i = 0; i < (video.buffered?.length || 0); ++i) {
        if (video.buffered.start(i) <= video.currentTime + .25 && video.buffered.end(i) > buffered)
          buffered = video.buffered.end(i);
      }
      return {media: state.serial, document: performance.timeOrigin, duration: video.duration, position: video.currentTime,
        area: Math.round(Math.min(area, 100000000)), covered, projection, buffered,
        volume: Number.isFinite(video.volume) ? video.volume : 1, muted: !!video.muted,
        paused: video.paused, ended: canComplete(video.duration, state.ranges, video.ended),
        frameReady: video.readyState >= 2 && !video.seeking, waitForClick};
    },
    expect(stamp) {
      if (stamp !== expected) { restorePicture(); expected = stamp; }
    },
    present(media, stamp) {
      const chosen = candidates().find(item => item.state.serial === media);
      if (!chosen || !showPicture(chosen.video, stamp)) return false;
      notifyParent(stamp);
      return true;
    },
    restore() {
      expected = 0;
      restorePicture();
    },
    seek(media, seconds) {
      const chosen = candidates().find(item => item.state.serial === media);
      if (!chosen || !Number.isFinite(seconds) || seconds <= 0 || seconds >= chosen.video.duration - 2) return false;
      chosen.state.last = null;
      chosen.video.currentTime = seconds;
      return true;
    },
    command(media, action, value) {
      const chosen = candidates().find(item => item.state.serial === media);
      if (!chosen) return false;
      const {video, state} = chosen;
      if (action === 'play') play(video);
      else if (action === 'pause') video.pause();
      else if (action === 'seek' && Number.isFinite(value)) {
        state.last = null;
        video.currentTime = Math.max(0, Math.min(value, video.duration));
      } else if (action === 'volume' && Number.isFinite(value)) {
        video.volume = Math.max(0, Math.min(value / 100, 1));
        video.muted = value <= 0;
      } else if (action === 'mute') {
        video.muted = !video.muted;
        if (!video.muted && !video.volume) video.volume = .65;
      } else return false;
      return true;
    }
  };
  Object.defineProperty(globalThis, key, {value: observer});
  return observer.sample();
})()
