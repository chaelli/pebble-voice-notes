// Posts a transcript as JSON in the layout the user sets.
var http = require('./http');

var DEFAULT_TEMPLATE = '{"message": "$transcript", "recordedAt": "$recordedAt", "id": "$id"}';

// Scheme, login, and the rest of an address. The settings page checks addresses
// with it too. A port must be digits, so that a password with an unencoded
// slash is refused instead of being read as part of the path.
var URL_PARTS = new RegExp('^(https?://)(?:([^/?#\\s]*)@)?' +
  '((?:\\[[0-9a-f:.]+\\]|[^/?#\\s@:\\[\\]]+)(?::\\d*)?(?:[/?#]\\S*)?)$', 'i');

// Takes the login out of an address, because request URLs can get logged.
// Returns {url, login}, or nothing for an address that cannot be used.
function splitLogin(address) {
  var parts = URL_PARTS.exec(address);
  if (!parts) return null;
  var login = null;
  if (parts[2]) {
    var colon = (parts[2] + ':').indexOf(':');
    try {
      login = {
        user: decodeURIComponent(parts[2].slice(0, colon)),
        password: decodeURIComponent(parts[2].slice(colon + 1))
      };
    } catch (error) {
      return null;
    }
  }
  return { url: parts[1] + parts[3], login: login };
}

// Placeholders are replaced in the parsed strings, all in one pass, so that
// nothing in a transcript can break the JSON or be replaced in turn.
function fill(template, note) {
  var values = {
    transcript: note.text,
    recordedAt: new Date(note.recordedAt * 1000).toISOString(),
    id: note.id
  };
  return JSON.stringify(JSON.parse(template), function (key, value) {
    if (typeof value !== 'string') return value;
    return value.replace(/\$(transcript|recordedAt|id)/g, function (match, name) {
      return values[name];
    });
  });
}

// The form in which a WebView reports a URL, as far as ordinary URLs go.
function canonical(url) {
  var parts = /^([a-z]+):\/\/(?:[^\/?#]*@)?([^\/?#]*)([^#]*)/i.exec(url);
  if (!parts) return url;
  var scheme = parts[1].toLowerCase();
  var host = parts[2].toLowerCase().replace(scheme === 'https' ? /:443$/ : /:80$/, '');
  var path = parts[3].charAt(0) === '/' ? parts[3] : '/' + parts[3];
  return scheme + '://' + host + path.replace(/[^\x21-\x7e]+/g, encodeURIComponent);
}

// note is {id, recordedAt, text}, with recordedAt in seconds. Calls
// done(error), where only a 2xx answer is no error. Every attempt for a note
// sends the same X-Index-Delivery, so that the server can drop repeats.
function post(settings, note, done) {
  var target = splitLogin(settings.webhookUrl);
  if (!target) return done('bad URL, set it again');
  var body = http.utf8(fill(settings.webhookTemplate || DEFAULT_TEMPLATE, note));
  var headers = { 'Content-Type': 'application/json', 'X-Index-Delivery': note.id };
  http.request('POST', target.url, headers, body, target.login,
    function (error, status, text, responseURL) {
      if (error) {
        console.log('webhook: ' + error);
        return done('no response');
      }
      // A redirected POST can turn into a GET that succeeds without the note
      // having been stored. The Android app's own requests have no responseURL,
      // but do not follow a redirected POST.
      if (responseURL && canonical(responseURL) !== canonical(target.url)) {
        return done('redirected');
      }
      done(status >= 200 && status < 300 ? null : 'HTTP ' + status);
    });
}

module.exports = { DEFAULT_TEMPLATE: DEFAULT_TEMPLATE, URL_PARTS: URL_PARTS, post: post };
