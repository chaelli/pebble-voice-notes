// Soniox async transcription: https://soniox.com/docs/api-reference/stt
var http = require('./http');

var BASE_URL = 'https://api.soniox.com';
var MODEL = 'stt-async-v6';
// Used when the user has set no languages.
var DEFAULT_LANGUAGES = ['el', 'en'];
var POLL_MS = 1000;
var MAX_POLLS = 120;
// The one error that means this audio will never be transcribed.
var REJECTED = 'audio rejected';
var REJECTED_TYPE = 'invalid_audio_file';

// Errors are short, because the watch shows them.
function call(key, method, path, headers, body, done) {
  headers.Authorization = 'Bearer ' + key;
  http.request(method, BASE_URL + path, headers, body, null, function (error, status, text) {
    if (error) {
      console.log('Soniox ' + method + ' ' + path + ': ' + error);
      return done('no response');
    }
    var json = {};
    if (text) {
      try {
        json = JSON.parse(text);
      } catch (parseError) {
        return done(status < 300 ? 'response is not JSON' : 'HTTP ' + status);
      }
    }
    if (status < 200 || status >= 300) {
      return done(json.error_type === REJECTED_TYPE ? REJECTED : 'HTTP ' + status);
    }
    done(null, json);
  });
}

// Calls done(error, transcript). Whatever it creates on Soniox carries
// reference, also when the app closes halfway, so that remove() can find it.
function transcribe(key, reference, wavBytes, languages, done) {
  var boundary = 'pebble' + Date.now();
  var body = http.multipart(boundary, [
    { name: 'client_reference_id', value: reference },
    { name: 'file', filename: reference + '.wav', type: 'audio/wav', bytes: wavBytes }
  ]);
  var headers = { 'Content-Type': 'multipart/form-data; boundary=' + boundary };

  function poll(id, count) {
    call(key, 'GET', '/v1/transcriptions/' + id, {}, null, function (error, job) {
      if (error) return done(error);
      if (job.status === 'completed') {
        return call(key, 'GET', '/v1/transcriptions/' + id + '/transcript', {}, null,
          function (transcriptError, result) {
            if (transcriptError) return done(transcriptError);
            if (typeof result.text !== 'string') return done('transcript has no text');
            done(null, result.text);
          });
      }
      // The API description says "error" and the error reference "failed".
      if (job.status === 'error' || job.status === 'failed') {
        console.log('Soniox failed: ' + job.error_type + ': ' + job.error_message);
        return done(job.error_type === REJECTED_TYPE ? REJECTED : 'transcription failed');
      }
      if (count >= MAX_POLLS) return done('transcription too slow');
      setTimeout(function () { poll(id, count + 1); }, POLL_MS);
    });
  }

  call(key, 'POST', '/v1/files', headers, body, function (error, file) {
    if (error) return done(error);
    if (!file.id) return done('upload returned no id');
    var job = JSON.stringify({
      model: MODEL,
      file_id: file.id,
      language_hints: languages.length ? languages : DEFAULT_LANGUAGES,
      client_reference_id: reference
    });
    call(key, 'POST', '/v1/transcriptions', { 'Content-Type': 'application/json' }, job,
      function (createError, created) {
        if (createError) return done(createError);
        if (!created.id) return done('create returned no id');
        poll(created.id, 1);
      });
  });
}

// Every item of a list endpoint, over all its pages.
function list(key, kind, done) {
  var items = [];
  function page(cursor) {
    var query = cursor ? '?cursor=' + encodeURIComponent(cursor) : '';
    call(key, 'GET', '/v1/' + kind + query, {}, null, function (error, result) {
      if (error) return done(error);
      items = items.concat(result[kind]);
      if (result.next_page_cursor) return page(result.next_page_cursor);
      done(null, items);
    });
  }
  page(null);
}

// Deletes the items that carry one of the references. Calls done with the
// references that still have an item, and why.
function removeKind(key, kind, references, done) {
  var left = {};
  var reason = null;
  list(key, kind, function (error, items) {
    if (error) {
      references.forEach(function (reference) { left[reference] = true; });
      return done(left, error);
    }
    var found = items.filter(function (item) {
      return references.indexOf(item.client_reference_id) !== -1;
    });
    function next(index) {
      if (index === found.length) return done(left, reason);
      call(key, 'DELETE', '/v1/' + kind + '/' + found[index].id, {}, null, function (deleteError) {
        if (deleteError) {
          left[found[index].client_reference_id] = true;
          reason = deleteError;
        }
        next(index + 1);
      });
    }
    next(0);
  });
}

// Deletes the transcriptions and files of the references. Calls
// done(removed, error): the references nothing is left of.
function remove(key, references, done) {
  removeKind(key, 'transcriptions', references, function (left, transcriptionError) {
    // Soniox fails a transcription whose file is deleted before it finishes, so
    // a file stays as long as its transcription does.
    var free = references.filter(function (reference) { return !left[reference]; });
    removeKind(key, 'files', free, function (filesLeft, fileError) {
      done(free.filter(function (reference) { return !filesLeft[reference]; }),
        transcriptionError || fileError);
    });
  });
}

module.exports = { REJECTED: REJECTED, remove: remove, transcribe: transcribe };
