const assert = require('node:assert/strict');
const test = require('node:test');
require('../core.js');
const {parseEpisode, addRange, canComplete} = globalThis.AniDeskCore;
test('AGE route, alternate line, invalid hosts', () => {
  const route = parseEpisode('https://www.agedm.io/play/20260066/1/13?from=link');
  assert.equal(route.episode, 13);
  assert.equal(route.key, parseEpisode('https://agedm.io/play/20260066/2/14').key);
  assert.equal(route.url, 'https://www.agedm.io/play/20260066/1/13');
  for (const url of ['https://agedm.io.evil.test/play/1/1/13', 'https://agedm.io/play/1/1/0', 'https://user@agedm.io/play/1/1/13']) {
    assert.equal(parseEpisode(url), null);
  }
});
test('completion requires end and coverage, ignores seeks, duplicate replay and short ads', () => {
  let ranges = [];
  for (let time = 0; time < 1000; time++) ranges = addRange(ranges, time, time + 1);
  assert.equal(canComplete(1200, ranges, true), true);
  assert.equal(canComplete(1200, ranges, false), false);
  assert.equal(canComplete(1200, addRange([], 0, 1199), true), false);
  assert.equal(canComplete(60, [[0, 60]], true), false);
  assert.equal(canComplete(Infinity, ranges, true), false);
  let repeated = [];
  for (let i = 0; i < 500; i++) repeated = addRange(repeated, 0, 4);
  assert.equal(canComplete(1200, repeated, true), false);
});
