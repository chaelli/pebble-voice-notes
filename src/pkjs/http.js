// XMLHttpRequest helpers that work in the Android app's PebbleKit JS, which has
// no FormData.
var TIMEOUT_MS = 60000;

function utf8(text) {
  var binary = unescape(encodeURIComponent(text));
  var bytes = new Uint8Array(binary.length);
  for (var i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
  return bytes;
}

// parts: [{name, value}] or [{name, filename, type, bytes}].
function multipart(boundary, parts) {
  var chunks = [];
  parts.forEach(function (part) {
    var header = '--' + boundary + '\r\nContent-Disposition: form-data; name="' + part.name + '"';
    if (part.filename) {
      header += '; filename="' + part.filename + '"\r\nContent-Type: ' + part.type;
    }
    chunks.push(utf8(header + '\r\n\r\n'));
    chunks.push(part.bytes || utf8(part.value));
    chunks.push(utf8('\r\n'));
  });
  chunks.push(utf8('--' + boundary + '--\r\n'));

  var length = chunks.reduce(function (sum, chunk) { return sum + chunk.length; }, 0);
  var body = new Uint8Array(length);
  var offset = 0;
  chunks.forEach(function (chunk) {
    body.set(chunk, offset);
    offset += chunk.length;
  });
  return body;
}

// Calls done(error, status, text, responseURL) once. error is set only when there is no HTTP
// status. It never contains the URL, the headers or the login, which hold
// secrets.
//
// login is {user, password} or nothing. It goes through open() because the
// Android app adds its own Basic header from open()'s arguments, so a second one
// set as a header would be sent beside it.
function request(method, url, headers, body, login, done) {
  var xhr = new XMLHttpRequest();
  var finished = false;
  var timer = null;
  function finish(error, status, text, responseURL) {
    if (finished) return;
    finished = true;
    clearTimeout(timer);
    done(error, status, text, responseURL);
  }
  try {
    if (login) {
      xhr.open(method, url, true, login.user, login.password);
    } else {
      xhr.open(method, url, true);
    }
    Object.keys(headers).forEach(function (name) {
      xhr.setRequestHeader(name, headers[name]);
    });
    xhr.onload = function () {
      finish(null, xhr.status, xhr.responseText || '', xhr.responseURL);
    };
    xhr.onerror = function () {
      finish('network error (no HTTP response)');
    };
    // The Android app has no xhr.timeout.
    timer = setTimeout(function () {
      finish('no response in ' + TIMEOUT_MS / 1000 + ' s');
      xhr.abort();
    }, TIMEOUT_MS);
    xhr.send(body);
  } catch (error) {
    finish('request not sent: ' + error.name);
  }
}

module.exports = { utf8: utf8, multipart: multipart, request: request };
