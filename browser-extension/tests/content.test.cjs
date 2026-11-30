const test = require('node:test');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const fs = require('node:fs');
const path = require('node:path');

test('video end reports bound context after coverage, not opening/short playback/seeking', async () => {
  const listeners = {};
  const lifecycle = {};
  const video = {currentSrc: 'https://player.test/video.mp4', currentTime: 0, duration: 1200,
    paused: false, seeking: false, ended: false, isConnected: true, addEventListener(type, fn) {listeners[type] = fn;}};
  const sent = [];
  const bound = {url: 'https://www.agedm.io/play/20260066/1/13', anime_id: 'bgm:1', episode: 13};
  const context = vm.createContext({window: {addEventListener: (type, fn) => {lifecycle[type] = fn;}},
    document: {querySelectorAll: () => [video], addEventListener() {}},
    chrome: {runtime: {sendMessage: async message => {
      sent.push(message);
      return {ok: true, value: message.type === 'context' ? bound : {ok: true}};
    }}}, setInterval() {}});
  for (const file of ['core.js', 'content.js']) vm.runInContext(fs.readFileSync(path.join(__dirname, '..', file), 'utf8'), context);
  await new Promise(resolve => setImmediate(resolve));
  assert.ok(listeners.ended);
  assert.equal(sent.filter(item => item.type === 'ended').length, 0);
  listeners.timeupdate();
  video.currentTime = 1199;
  video.seeking = true;
  listeners.seeking();
  video.seeking = false;
  listeners.timeupdate();
  video.ended = true;
  await listeners.ended();
  assert.equal(sent.filter(item => item.type === 'ended').length, 0);
  listeners.loadedmetadata();
  video.ended = false;
  for (let time = 0; time <= 1000; time++) {video.currentTime = time; listeners.timeupdate();}
  video.ended = true;
  await listeners.ended();
  await listeners.ended();
  const completed = sent.filter(item => item.type === 'ended');
  assert.equal(completed.length, 1);
  assert.equal(completed[0].url, bound.url);
  assert.equal(completed[0].anime_id, bound.anime_id);
  const before = sent.filter(item => item.type === 'progress').length;
  video.currentTime = 1001;
  lifecycle.pagehide();
  assert.equal(sent.filter(item => item.type === 'progress').length, before + 1);
  assert.equal(sent.at(-1).position_seconds, 1001);
  assert.equal(sent.at(-1).type, 'progress');
});
