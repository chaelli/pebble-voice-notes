// Runs the PebbleKit JS against a fake watch, Soniox and webhook. It covers
// what must survive the app closing at any moment: no second transcription, the
// same delivery ID, and nothing left on Soniox.
var assert = require('assert');
var path = require('path');

var audio = require('../src/pkjs/audio');

var SECRETS = ['SONIOXSECRET', 'PASSWORDSECRET', 'hooksecret.example'];
var READY = 5, NEED = 6, DELIVERED = 7, EMPTY = 8, FAILED = 9, REJECTED = 10;

var storage = {};
var listeners;
var sent = [];
var consoleLines = [];
var opened;

// The fake server.
var soniox = { files: [], transcriptions: [], uploads: 0, text: 'Καλημέρα κόσμε, hello' };
var posts = [];
// 'ok', 'fail' (HTTP 500), 'lost' (accepted, no answer) or 'hang'.
var hook = 'ok';
var sonioxFault = null;
// The responseURL a WebView would report, if the answer came after a redirect.
var answeredBy;
var nextId = 1;

function answer(request) {
  if (request.url.indexOf(SECRETS[2]) !== -1) {
    posts.push(request);
    return { ok: [200, { ok: true }], fail: [500, {}], lost: null, hang: 'hang' }[hook];
  }
  var target = request.url.replace('https://api.soniox.com/v1/', '').split('?')[0].split('/');
  if (sonioxFault) {
    var fault = sonioxFault(request.method, target);
    if (fault !== undefined) return fault;
  }
  var kind = target[0];
  if (request.method === 'POST') {
    var text = Buffer.from(request.body).toString('latin1');
    var reference = /pebble-[0-9a-f]+-\d+/.exec(text)[0];
    var item = { id: 'id' + nextId++, client_reference_id: reference };
    if (kind === 'files') soniox.uploads++;
    soniox[kind].push(item);
    return [201, item];
  }
  if (request.method === 'DELETE') {
    soniox[kind] = soniox[kind].filter(function (item) { return item.id !== target[1]; });
    return [204, null];
  }
  if (target.length === 3) return [200, { text: soniox.text }];
  if (target.length === 2) return [200, { status: 'completed' }];
  var body = { next_page_cursor: null };
  body[kind] = soniox[kind];
  return [200, body];
}

global.localStorage = {
  getItem: function (key) { return key in storage ? storage[key] : null; },
  setItem: function (key, value) { storage[key] = String(value); }
};
global.XMLHttpRequest = function () {
  var xhr = this;
  var request = { headers: {} };
  var dead = false;
  var instance = listeners;
  this.open = function (method, url, async, user, password) {
    request.method = method;
    request.url = url;
    request.login = user === undefined ? null : user + ':' + password;
  };
  this.setRequestHeader = function (name, value) { request.headers[name] = value; };
  this.abort = function () { dead = true; };
  this.send = function (body) {
    request.body = body;
    var response = answer(request);
    setImmediate(function () {
      // The app closed, so this instance of the JavaScript no longer runs.
      if (dead || instance !== listeners || response === 'hang') return;
      if (!response) return xhr.onerror();
      xhr.status = response[0];
      xhr.responseText = response[1] ? JSON.stringify(response[1]) : '';
      xhr.responseURL = answeredBy;
      xhr.onload();
    });
  };
};
var realLog = console.log;
console.log = function (line) { consoleLines.push(String(line)); };
var realTimeout = global.setTimeout;
// Guard timers of requests must not keep the process or fire. Polls and the
// resending of READY run at once.
global.setTimeout = function (callback, delay) {
  return delay === 1000 || delay === 2000 ? realTimeout(callback, 0) : 0;
};
global.clearTimeout = function () {};

function settle() {
  return new Promise(function (resolve) { realTimeout(resolve, 20); });
}

// How many messages the watch does not receive.
var lost = 0;

// Starts a fresh instance of the JavaScript, as opening the watch app does.
async function start() {
  var own = listeners = {};
  global.Pebble = {
    addEventListener: function (name, listener) { own[name] = listener; },
    sendAppMessage: function (message, success, failure) {
      if (lost) {
        lost--;
        return failure();
      }
      if (own === listeners) sent.push(message);
      success();
    },
    openURL: function (url) { opened = url; }
  };
  var directory = path.resolve(__dirname, '../src/pkjs') + path.sep;
  Object.keys(require.cache).forEach(function (key) {
    if (key.indexOf(directory) === 0) delete require.cache[key];
  });
  require('../src/pkjs/index.js');
  sent = [];
  listeners.ready();
  await settle();
  assert.strictEqual(sent.pop().CMD, READY, 'READY given up');
}

// Submits the settings page with the given fields and button, and returns
// whether it was saved.
function submit(data, action) {
  listeners.showConfiguration();
  var page = decodeURIComponent(opened);
  var script = /<script>([\s\S]*)<\/script>/.exec(page)[1];
  var handlers = {};
  var fields = {};
  ['sonioxKey', 'webhookUrl', 'webhookTemplate'].forEach(function (name) {
    fields[name] = { value: data[name] || '', focus: function () {} };
  });
  if (data.webhookTemplate === undefined) fields.webhookTemplate.value = shownTemplate();
  var form = {
    elements: fields,
    addEventListener: function (name, handler) { handlers[name] = handler; }
  };
  var errors = { urlError: { hidden: true }, templateError: { hidden: true } };
  var location = { search: '', href: '' };
  new Function('document', 'location', script)({
    getElementById: function (id) { return id === 'form' ? form : errors[id]; }
  }, location);
  handlers.click({ target: { value: action } });
  handlers.submit({ preventDefault: function () {} });
  assert.strictEqual(errors.urlError.hidden && errors.templateError.hidden,
    location.href !== '', 'no message for ' + JSON.stringify(data));
  if (location.href) listeners.webviewclosed({ response: location.href.split('#')[1] });
  return location.href !== '';
}

// The template in the settings page's text area, as a browser would read it.
function shownTemplate() {
  listeners.showConfiguration();
  return /<textarea[^>]*>([\s\S]*?)<\/textarea>/.exec(decodeURIComponent(opened))[1]
    .replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&amp;/g, '&');
}

async function watch(message) {
  listeners.appmessage({ payload: message });
  await settle();
}

var bytes = new Uint8Array(3000).map(function (_, i) { return i * 37; });

// What the watch does for one note. Returns the phone's answers.
async function offer(id, retry) {
  sent = [];
  await watch({ CMD: 2, ID: id, RECORDED: 1798200000, SIZE: bytes.length,
    CRC: audio.crc32(bytes), RATE: 8000, RETRY: retry ? 1 : 0 });
  if (sent.length === 1 && sent[0].CMD === NEED) {
    for (var offset = 0; offset < bytes.length; offset += 1024) {
      await watch({ CMD: 3, ID: id, OFFSET: offset,
        DATA: Array.from(bytes.subarray(offset, offset + 1024)) });
    }
    await watch({ CMD: 4, ID: id });
  }
  sent.forEach(function (message) { assert.strictEqual(message.ID, id); });
  return sent.map(function (message) { return message.CMD; }).filter(function (command) {
    return command !== NEED;
  });
}

function held(ids) { return watch({ CMD: 1, IDS: ids.join(',') }); }
function stored() { return JSON.parse(storage.notes || '{}'); }
function leftOnSoniox() { return soniox.files.length + soniox.transcriptions.length; }

function configure(data) {
  listeners.webviewclosed({ response: encodeURIComponent(JSON.stringify(data)) });
}

async function main() {
  lost = 3;
  await start();
  ['', 'http://a', 'HTTPS://a.example:8/x?y', 'https://u:p%40%2F%3A%23%25@a.example/x',
    'https://token@[::1]:8/x', 'https://a.example/x@y'].forEach(function (url) {
    assert(submit({ webhookUrl: url }, 'save'), 'refused ' + url);
  });
  ['ftp://a', 'a.example/x', 'http://', 'https:///x', 'http://a b', 'https://u:p@',
    'https://u:p/q@a.example', 'https://u:p?q@a.example', 'https://u:100%@a.example',
    'https://u:%E9@a.example'].forEach(function (url) {
    assert(!submit({ webhookUrl: url }, 'save'), 'saved ' + url);
  });
  var saved = storage.settings;
  ['', '{', '"$transcript"', '["$transcript"]', 'null', '{"message": "$id"}',
    '{"$transcript": 1}', '{"message": $transcript}'].forEach(function (template) {
    assert(!submit({ webhookTemplate: template, sonioxKey: 'x' }, 'save'), 'saved ' + template);
  });
  assert.strictEqual(storage.settings, saved, 'saved with a bad template');
  var template = '{"a": [{"b": "</textarea>&amp; \\"$transcript\\""}]}';
  assert(submit({ webhookTemplate: template }, 'save'));
  assert.strictEqual(shownTemplate(), template);
  assert(submit({ webhookUrl: 'ftp://a' }, 'forget'), 'cannot forget');
  assert.strictEqual(shownTemplate(), template);
  storage.settings = '{}';
  assert.deepStrictEqual(await offer('a1'), [FAILED]);
  // As saved by an earlier version: no template, and login fields to be ignored.
  storage.settings = JSON.stringify({ sonioxKey: SECRETS[0], webhookUser: 'old',
    webhookPassword: 'old', webhookUrl: 'https://' + SECRETS[2] + '/x' });
  assert.deepStrictEqual(await offer('a0'), [DELIVERED]);
  assert.strictEqual(posts.pop().login, null);
  configure({ action: 'save',
    webhookUrl: 'https://us%C3%A9r:' + SECRETS[1] + '%40%3A%25@' + SECRETS[2] + '/x' });

  assert.deepStrictEqual(await offer('a1'), [DELIVERED]);
  var post = posts.pop();
  assert.strictEqual(post.headers['X-Index-Delivery'], 'a1');
  assert.strictEqual(post.url, 'https://' + SECRETS[2] + '/x');
  assert.strictEqual(post.login, 'usér:' + SECRETS[1] + '@:%');
  assert(!post.headers.Authorization, 'two Authorization headers on Android');
  assert.strictEqual(post.headers['Content-Type'], 'application/json');
  assert.deepStrictEqual(JSON.parse(Buffer.from(post.body).toString('utf8')),
    { message: 'Καλημέρα κόσμε, hello', recordedAt: '2026-12-25T12:00:00.000Z', id: 'a1' });
  assert.strictEqual(leftOnSoniox(), 0);
  // The confirmation was lost: the watch offers the note again.
  assert.deepStrictEqual(await offer('a1'), [DELIVERED]);
  assert.strictEqual(posts.length, 0);
  await held([]);
  assert.deepStrictEqual(stored(), {});

  // Webhook down, then accepting without the answer arriving, then fine.
  var uploads = soniox.uploads;
  hook = 'fail';
  assert.deepStrictEqual(await offer('b2'), [FAILED]);
  assert.strictEqual(stored().b2.text, soniox.text);
  assert(leftOnSoniox() > 0, 'kept until the webhook accepts');
  await start();
  hook = 'lost';
  assert.deepStrictEqual(await offer('b2'), [FAILED]);
  hook = 'ok';
  await start();
  await held(['b2']);
  assert.deepStrictEqual(await offer('b2'), [DELIVERED]);
  assert.strictEqual(soniox.uploads, uploads + 1, 'transcribed twice');
  assert.deepStrictEqual(posts.map(function (p) { return p.headers['X-Index-Delivery']; }),
    ['b2', 'b2', 'b2']);
  assert.strictEqual(leftOnSoniox(), 0);

  // The app closes during the post. The transcript is already saved.
  posts = [];
  uploads = soniox.uploads;
  hook = 'hang';
  assert.deepStrictEqual(await offer('c3'), []);
  await start();
  hook = 'ok';
  assert.deepStrictEqual(await offer('c3'), [DELIVERED]);
  assert.strictEqual(soniox.uploads, uploads + 1);
  assert.strictEqual(leftOnSoniox(), 0);

  // The app closes during the upload and during the transcription.
  var stops = [
    function (method, target) {
      if (method === 'POST' && target[0] === 'transcriptions') return 'hang';
    },
    function (method, target) {
      if (method === 'GET' && target.length === 2) return 'hang';
    }
  ];
  for (var i = 0; i < stops.length; i++) {
    sonioxFault = stops[i];
    assert.deepStrictEqual(await offer('d4'), []);
    assert(leftOnSoniox() > 0);
    sonioxFault = null;
    await start();
    await held(['d4']);
    assert.strictEqual(leftOnSoniox(), 0, 'upload left behind');
  }

  // A failed deletion is retried at the next sync.
  sonioxFault = function (method) {
    if (method === 'DELETE') return [500, {}];
  };
  assert.deepStrictEqual(await offer('e5'), [DELIVERED]);
  assert(leftOnSoniox() === 2, 'the file stays while its transcription does');
  sonioxFault = null;
  await held([]);
  assert.strictEqual(leftOnSoniox(), 0);
  assert.strictEqual(storage.uploads, '[]');

  // No words: nothing is posted, and only a retry transcribes again.
  posts = [];
  soniox.text = ' ';
  uploads = soniox.uploads;
  assert.deepStrictEqual(await offer('f6'), [EMPTY]);
  assert.deepStrictEqual(await offer('f6'), [EMPTY]);
  assert.strictEqual(soniox.uploads, uploads + 1);
  assert.strictEqual(leftOnSoniox(), 0);
  soniox.text = 'τώρα';
  assert.deepStrictEqual(await offer('f6', true), [DELIVERED]);
  assert.strictEqual(posts.length, 1);

  sonioxFault = function () { return [401, { message: SECRETS[0] }]; };
  assert.deepStrictEqual(await offer('g7'), [FAILED]);
  assert(sent.pop().TEXT === 'Soniox: HTTP 401');
  sonioxFault = null;

  // A redirected answer is not a delivery, but a WebView's spelling of the same
  // URL is not a redirect.
  posts = [];
  answeredBy = 'https://' + SECRETS[2] + '/login';
  assert.deepStrictEqual(await offer('a8'), [FAILED]);
  assert.strictEqual(sent.pop().TEXT, 'Webhook: redirected');
  answeredBy = 'https://' + SECRETS[2] + ':443/x';
  configure({ action: 'save', webhookUrl: 'HTTPS://user:pass%2Fword@' + SECRETS[2] + '/x' });
  assert.deepStrictEqual(await offer('a8'), [DELIVERED]);
  answeredBy = undefined;
  await held([]);

  // Nothing in a transcript can break the JSON or be replaced in turn.
  posts = [];
  soniox.text = 'είπε "ναι"\n\\ $id $recordedAt $& $transcript';
  configure({ action: 'save', webhookTemplate: '{"m": "$transcript $id$id", "n": [1.5, true, ' +
    'null, {"$id": "$transcript"}], "cost": "$5"}' });
  assert.deepStrictEqual(await offer('ab'), [DELIVERED]);
  assert.deepStrictEqual(JSON.parse(Buffer.from(posts[0].body).toString('utf8')),
    { m: soniox.text + ' abab', n: [1.5, true, null, { $id: soniox.text }], cost: '$5' });
  await held([]);

  // Only audio that Soniox cannot read is rejected for good.
  var failure = 'internal_error';
  sonioxFault = function (method, target) {
    if (method === 'GET' && target.length === 2) {
      return [200, { status: 'error', error_type: failure }];
    }
  };
  assert.deepStrictEqual(await offer('a9'), [FAILED]);
  failure = 'invalid_audio_file';
  uploads = soniox.uploads;
  assert.deepStrictEqual(await offer('a9'), [REJECTED]);
  assert.deepStrictEqual(await offer('a9'), [REJECTED]);
  assert.strictEqual(soniox.uploads, uploads + 1);
  assert.strictEqual(leftOnSoniox(), 0);
  assert.deepStrictEqual(await offer('a9', true), [REJECTED]);
  assert.strictEqual(soniox.uploads, uploads + 2);
  sonioxFault = function (method) {
    if (method === 'POST') return [400, { error_type: 'invalid_audio_file' }];
  };
  assert.deepStrictEqual(await offer('a10'), [REJECTED]);
  sonioxFault = null;

  listeners.showConfiguration();
  var visible = decodeURIComponent(opened) + consoleLines.join('\n');
  SECRETS.forEach(function (secret) {
    assert.strictEqual(visible.indexOf(secret), -1, 'secret shown: ' + secret);
  });
  realLog('OK');
}

main().then(function () { process.exit(0); }, function (error) {
  realLog(error);
  process.exit(1);
});
