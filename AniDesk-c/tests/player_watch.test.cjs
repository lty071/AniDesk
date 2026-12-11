const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const root = path.join(__dirname, '..');
const core = fs.readFileSync(path.join(root, 'browser-extension', 'core.js'), 'utf8');
const observer = fs.readFileSync(path.join(root, 'src', 'player_watch.js'), 'utf8');
const monitor = new vm.Script('if(!globalThis.__anideskCPlaybackV1){' + core + '}\n' + observer);

class Element extends EventTarget {
  constructor(tagName, parentElement = null) {
    super();
    Object.assign(this, {tagName, parentElement, isConnected: true, attributes: new Map()});
  }
  setAttribute(name, value) { this.attributes.set(name, value); }
  removeAttribute(name) { this.attributes.delete(name); }
}

class Video extends Element {
  constructor(duration = 120, width = 640, height = 360) {
    super('VIDEO');
    Object.assign(this, {duration, width, height, currentTime: 0, currentSrc: 'clip',
      controls: true, volume: 1, muted: false, paused: false, seeking: false, ended: false, readyState: 4});
  }
  getBoundingClientRect() { return {width: this.width, height: this.height}; }
  play() { this.paused = false; return Promise.resolve(); }
  pause() { this.paused = true; this.dispatchEvent(new Event('pause')); }
  advance(time) {
    this.currentTime = time;
    this.dispatchEvent(new Event('timeupdate'));
  }
}

function page(videos, iframes = [], parent = undefined, links = []) {
  const documentElement = new Element('HTML');
  const body = new Element('BODY', documentElement);
  for (const node of [...videos, ...iframes]) node.parentElement = body;
  const existingStyle = {};
  const document = {documentElement, adoptedStyleSheets: [existingStyle],
    querySelectorAll: selector => ({video: videos, iframe: iframes, 'a[href]': links})[selector] ?? []};
  const events = new EventTarget();
  const CSSStyleSheet = class { replaceSync(text) { this.text = text; } };
  const location = new URL('https://www.agedm.io/play/123/1/2');
  const context = vm.createContext({document, CSSStyleSheet, parent, location, performance: {timeOrigin: 123456},
    addEventListener: events.addEventListener.bind(events)});
  return {context, document, existingStyle, events, sample: () => monitor.runInContext(context)};
}

test('short previews and negative positions are excluded', () => {
  const short = new Video(30);
  const invalid = new Video();
  invalid.currentTime = -1;
  const reading = page([short, invalid]);
  assert.equal(reading.sample().media, 0);
});

test('only continuous playback contributes to completion', () => {
  const video = new Video();
  const reading = page([video]);
  assert.equal(reading.sample().document, 123456);
  video.advance(0);
  video.advance(3);
  video.dispatchEvent(new Event('seeking'));
  video.advance(110);
  video.advance(112);
  video.ended = true;
  assert.equal(reading.sample().covered, 5);
  assert.equal(reading.sample().ended, false);

  video.dispatchEvent(new Event('loadedmetadata'));
  video.ended = false;
  for (let seconds = 0; seconds <= 120; seconds += 2) video.advance(seconds);
  video.ended = true;
  const complete = reading.sample();
  assert.equal(complete.covered, 120);
  assert.equal(complete.ended, true);
});

test('resume selects the relevant video and does not turn a seek into watched time', () => {
  const poster = new Video(120, 800, 600);
  poster.paused = true;
  const active = new Video();
  const reading = page([poster, active]);
  const selected = reading.sample();
  assert.equal(selected.area, 640 * 360);
  assert.equal(reading.context.__anideskCPlaybackV1.seek(selected.media, 44), true);
  assert.equal(active.currentTime, 44);
  assert.equal(poster.currentTime, 0);
  active.advance(45);
  active.advance(46);
  assert.equal(reading.sample().covered, 1);
  assert.equal(reading.context.__anideskCPlaybackV1.seek(selected.media, 120), false);
});

test('player controls operate on the same video and restore the original page', () => {
  const video = new Video();
  const reading = page([video]);
  const {media} = reading.sample();
  const player = reading.context.__anideskCPlaybackV1;
  const parent = video.parentElement;
  assert.equal(player.present(media, 16), true);
  assert.equal(reading.sample().projection, 16);
  assert.equal(video.controls, false);
  assert.equal(video.parentElement, parent);
  assert.equal(reading.document.adoptedStyleSheets[0], reading.existingStyle);
  assert.equal(reading.document.adoptedStyleSheets.length, 2);
  assert.equal(player.command(media, 'pause'), true);
  assert.equal(reading.sample().paused, true);
  assert.equal(player.command(media, 'seek', 35), true);
  assert.equal(reading.sample().position, 35);
  assert.equal(player.command(media, 'volume', 24), true);
  assert.equal(reading.sample().volume, .24);
  assert.equal(player.command(media, 'mute'), true);
  assert.equal(reading.sample().muted, true);
  assert.equal(player.command(media, 'play'), true);
  assert.equal(reading.sample().paused, false);
  player.restore();
  assert.equal(reading.sample().projection, 0);
  assert.equal(video.attributes.size, 0);
  assert.equal(parent.attributes.size, 0);
  assert.equal(reading.document.adoptedStyleSheets.length, 1);
  assert.equal(video.controls, true);
  assert.equal(video.currentTime, 35);
});

test('an embedding page only shows the designated child frame', () => {
  const frame = new Element('IFRAME');
  frame.contentWindow = {};
  const reading = page([], [frame]);
  reading.sample();
  reading.context.__anideskCPlaybackV1.expect(21);
  function message(source, stamp) {
    const event = new Event('message');
    Object.assign(event, {source, data: {anideskPicture: stamp}});
    reading.events.dispatchEvent(event);
  }
  message({}, 21);
  message(frame.contentWindow, 20);
  assert.equal(reading.sample().projection, 0);
  message(frame.contentWindow, 21);
  assert.equal(reading.sample().projection, 21);
  assert.equal(frame.attributes.size, 1);
  reading.context.__anideskCPlaybackV1.restore();
  assert.equal(frame.attributes.size, 0);
});

test('episode lists use the links for the current show and line and preserve gaps', () => {
  const base = 'https://www.agedm.io';
  const routes = ['/play/123/1/4?view=1', '/play/123/1/01/', '/play/123/1/1', '/play/123/1/special',
    '/play/123/1/0', '/play/123/1/100001', '/play/123/2/3', '/play/999/1/3', 'https://elsewhere.test/play/123/1/3'];
  const reading = page([], [], undefined, routes.map(route => new URL(route, base)));
  reading.sample();
  const player = reading.context.__anideskCPlaybackV1;
  assert.deepEqual(Array.from(player.episodes()), ['01', '2', '4']);
  reading.context.location = new URL('/play/123/2/3', base);
  assert.deepEqual(Array.from(player.episodes()), ['3']);
  reading.context.location = new URL('/detail/123', base);
  assert.deepEqual(Array.from(player.episodes()), []);
});

test('AGE detail pages resolve only published episodes of the bound series', () => {
  const base = 'https://www.agedm.io';
  const routes = ['/play/999/1/8', 'https://other.test/play/123/1/8', 'https://www.agedm.io:8443/play/123/1/8',
    '/play/123/1/special', '/play/123/1/0', '/play/123/1/4', '/play/123/1/2', '/play/123/2/1',
    'http://agedm.io/play/123/2/08/?from=detail'];
  const reading = page([], [], undefined, routes.map(route => new URL(route, base)));
  reading.sample();
  const player = reading.context.__anideskCPlaybackV1;
  assert.equal(player.episodeFromDetail(8), null);
  reading.context.location = new URL('/detail/123', base);
  assert.equal(player.episodeFromDetail(0), '/play/123/1/2');
  assert.equal(player.episodeFromDetail(8), '/play/123/2/08');
  assert.equal(player.episodeFromDetail(3), null);
});

test('playing picture is ready only after current video data is available', () => {
  const video = new Video();
  const reading = page([video]);
  video.readyState = 1;
  assert.equal(reading.sample().frameReady, false);
  video.readyState = 2;
  assert.equal(reading.sample().frameReady, true);
  video.seeking = true;
  assert.equal(reading.sample().frameReady, false);
});
