var audio = require('./audio');
var config = require('./config');
var services = require('./services');
var soniox = require('./soniox');
var webhook = require('./webhook');

// Messages with the watch. Must match src/c/delivery.c.
//
// Phone to watch: READY; NEED (send the audio of ID); DELIVERED (the webhook
// accepted ID, delete it); EMPTY (ID has no words); REJECTED (the transcription
// service cannot read the audio of ID); FAILED (ID stays, TEXT says why).
// Watch to phone: HELD (IDS: every note the watch holds); NOTE (ID, RECORDED,
// SIZE, CRC, RATE, RETRY); DATA (ID, OFFSET, DATA); END (ID).
var COMMAND_HELD = 1;
var COMMAND_NOTE = 2;
var COMMAND_DATA = 3;
var COMMAND_END = 4;
var COMMAND_READY = 5;
var COMMAND_NEED = 6;
var COMMAND_DELIVERED = 7;
var COMMAND_EMPTY = 8;
var COMMAND_FAILED = 9;
var COMMAND_REJECTED = 10;
var READY_RETRY_MS = 2000;

// localStorage holds three items:
// settings  {service, sonioxKey, openaiKey, languages, webhookUrl, webhookTemplate}
// notes     {id: {text, delivered} or {text: '', rejected}}, for notes the watch
//           may still hold
// uploads   [{reference, note}], what may still be stored on Soniox
function load(key, empty) {
  var text = localStorage.getItem(key);
  return text ? JSON.parse(text) : empty;
}

function save(key, value) {
  localStorage.setItem(key, JSON.stringify(value));
}

function saveNote(id, entry) {
  var notes = load('notes', {});
  notes[id] = entry;
  save('notes', notes);
}

function forgetNote(id) {
  var notes = load('notes', {});
  delete notes[id];
  save('notes', notes);
}

// The note whose audio is arriving.
var incoming = null;
// Notes being transcribed or posted: the reference of the transcription, or true.
var busy = {};
var cleaning = false;
var cleanAgain = false;

function send(command, id, text) {
  var message = { CMD: command };
  if (id) message.ID = id;
  if (text) message.TEXT = text;
  // The watch tries again by itself if this is lost.
  Pebble.sendAppMessage(message, function () {}, function () {
    console.log('The watch did not receive command ' + command);
  });
}

// Deletes from Soniox what is no longer needed: everything except the audio of
// a transcript that the webhook has not accepted yet, and the running
// transcription. This also runs after a change to another service.
function cleanup() {
  if (cleaning) {
    cleanAgain = true;
    return;
  }
  var key = load('settings', {}).sonioxKey;
  var notes = load('notes', {});
  var references = load('uploads', []).filter(function (upload) {
    var entry = notes[upload.note];
    var waiting = entry && entry.text.trim() && !entry.delivered;
    return !waiting && busy[upload.note] !== upload.reference;
  }).map(function (upload) { return upload.reference; });
  if (!key || !references.length) return;

  cleaning = true;
  soniox.remove(key, references, function (removed, error) {
    cleaning = false;
    save('uploads', load('uploads', []).filter(function (upload) {
      return removed.indexOf(upload.reference) === -1;
    }));
    if (error) console.log('Soniox deletion failed, to be retried: ' + error);
    if (cleanAgain) {
      cleanAgain = false;
      cleanup();
    }
  });
}

function fail(id, reason) {
  delete busy[id];
  console.log('Note ' + id + ': ' + reason);
  send(COMMAND_FAILED, id, reason);
  cleanup();
}

function post(id, recordedAt, text) {
  busy[id] = true;
  var note = { id: id, recordedAt: recordedAt, text: text };
  webhook.post(load('settings', {}), note, function (error) {
    if (error) return fail(id, 'Webhook: ' + error);
    delete busy[id];
    saveNote(id, { text: text, delivered: true });
    console.log('Note ' + id + ' delivered');
    send(COMMAND_DELIVERED, id);
    cleanup();
  });
}

function transcribe(note) {
  var settings = load('settings', {});
  var service = services.selected(settings);
  var key = settings[service.keySetting];
  var languages = services.languages(settings);
  var reference = 'pebble-' + note.id + '-' + Date.now();
  busy[note.id] = reference;
  if (service.api.remove) {
    save('uploads', load('uploads', []).concat({ reference: reference, note: note.id }));
  }
  var wav = audio.wav(audio.decodeAdpcm(note.bytes), note.rate);
  service.api.transcribe(key, reference, wav, languages, function (error, text) {
    if (error === service.api.REJECTED) {
      delete busy[note.id];
      saveNote(note.id, { text: '', rejected: true });
      send(COMMAND_REJECTED, note.id);
      return cleanup();
    }
    if (error) return fail(note.id, service.name + ': ' + error);
    // Saved before the post, so that nothing that happens to the post can cause
    // a second transcription.
    saveNote(note.id, { text: text, delivered: false });
    if (text.trim()) return post(note.id, note.recordedAt, text);
    delete busy[note.id];
    send(COMMAND_EMPTY, note.id);
    cleanup();
  });
}

function onNote(message) {
  var id = message.ID;
  incoming = null;
  // The running job answers for this note.
  if (busy[id]) return;

  var entry = load('notes', {})[id];
  if (entry && entry.delivered) return send(COMMAND_DELIVERED, id);
  if (entry && !entry.text.trim()) {
    if (!message.RETRY) return send(entry.rejected ? COMMAND_REJECTED : COMMAND_EMPTY, id);
    forgetNote(id);
    entry = null;
  }

  var settings = load('settings', {});
  if (!settings.webhookUrl) return fail(id, 'Set the webhook URL in settings');
  if (entry && entry.text.trim()) return post(id, message.RECORDED, entry.text);
  var service = services.selected(settings);
  if (!settings[service.keySetting]) {
    return fail(id, 'Set the ' + service.name + ' key in settings');
  }

  incoming = {
    id: id,
    recordedAt: message.RECORDED,
    rate: message.RATE,
    bytes: new Uint8Array(message.SIZE),
    crc: message.CRC >>> 0,
    offset: 0
  };
  send(COMMAND_NEED, id);
}

// Data of a transfer that was given up is ignored: the watch has moved on.
function onData(message) {
  if (!incoming || incoming.id !== message.ID) return;
  if (message.OFFSET !== incoming.offset ||
      incoming.offset + message.DATA.length > incoming.bytes.length) {
    incoming = null;
    return fail(message.ID, 'Transfer failed');
  }
  incoming.bytes.set(message.DATA, incoming.offset);
  incoming.offset += message.DATA.length;
}

function onEnd(message) {
  var note = incoming;
  if (!note || note.id !== message.ID) return;
  incoming = null;
  if (note.offset !== note.bytes.length || audio.crc32(note.bytes) !== note.crc) {
    return fail(note.id, 'Transfer failed');
  }
  transcribe(note);
}

// The watch no longer holds any other note, so their transcripts can go.
function onHeld(message) {
  var held = message.IDS.split(',');
  var notes = load('notes', {});
  Object.keys(notes).forEach(function (id) {
    if (held.indexOf(id) === -1 && !busy[id]) delete notes[id];
  });
  save('notes', notes);
  cleanup();
}

function onMessage(event) {
  var message = event.payload;
  if (message.CMD === COMMAND_HELD) onHeld(message);
  if (message.CMD === COMMAND_NOTE) onNote(message);
  if (message.CMD === COMMAND_DATA) onData(message);
  if (message.CMD === COMMAND_END) onEnd(message);
}

function onConfigClosed(event) {
  var response = event.response;
  if (!response || response === 'CANCELLED') return;
  var data = JSON.parse(response.charAt(0) === '{' ? response : decodeURIComponent(response));
  var settings = load('settings', {});
  if (data.action === 'forget') {
    return save('settings', { service: settings.service, languages: settings.languages,
      webhookTemplate: settings.webhookTemplate });
  }

  if (data.service) settings.service = data.service;
  if (data.sonioxKey) settings.sonioxKey = data.sonioxKey;
  if (data.openaiKey) settings.openaiKey = data.openaiKey;
  // Shown in the page, so an empty one was emptied by the user.
  if (data.languages !== undefined) settings.languages = data.languages;
  if (data.webhookUrl) settings.webhookUrl = data.webhookUrl;
  if (data.webhookTemplate) settings.webhookTemplate = data.webhookTemplate;
  save('settings', settings);
}

// The watch starts delivering on READY, so it is sent until it arrives. This
// ends when the app closes, with the JavaScript.
function sendReady() {
  Pebble.sendAppMessage({ CMD: COMMAND_READY }, function () {}, function () {
    console.log('The watch did not receive READY');
    setTimeout(sendReady, READY_RETRY_MS);
  });
}

Pebble.addEventListener('ready', sendReady);
Pebble.addEventListener('appmessage', onMessage);
Pebble.addEventListener('showConfiguration', function () {
  Pebble.openURL(config.url(load('settings', {})));
});
Pebble.addEventListener('webviewclosed', onConfigClosed);
