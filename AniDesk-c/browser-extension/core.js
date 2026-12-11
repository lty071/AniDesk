(() => {
  function parseEpisode(raw) {
    try {
      const url = new URL(raw);
      const match = url.pathname.match(/^\/play\/(\d+)\/(\d+)\/(\d+)\/?$/);
      if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password || url.port ||
          !(url.hostname === 'agedm.io' || url.hostname.endsWith('.agedm.io')) || !match) return null;
      const episode = Number(match[3]);
      if (!Number.isSafeInteger(episode) || episode < 1 || episode > 100000) return null;
      return {key: `agedm.io:${match[1]}`, episode, url: `${url.origin}${url.pathname.replace(/\/$/, '')}`};
    } catch { return null; }
  }
  function addRange(ranges, start, end) {
    if (!(start >= 0 && end > start && end - start <= 5)) return ranges;
    const result = [];
    for (const pair of [...ranges, [start, end]].sort((a, b) => a[0] - b[0])) {
      const last = result.at(-1);
      if (last && pair[0] <= last[1] + .25) last[1] = Math.max(last[1], pair[1]);
      else result.push([...pair]);
    }
    return result;
  }
  function canComplete(duration, ranges, ended) {
    return ended && Number.isFinite(duration) && duration >= 120 &&
      ranges.reduce((sum, [start, end]) => sum + end - start, 0) >= duration * .8;
  }
  globalThis.AniDeskCore = {parseEpisode, addRange, canComplete};
})();
