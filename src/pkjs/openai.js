// OpenAI transcription: https://developers.openai.com/api/docs/guides/speech-to-text
//
// One request, answered with the text. There is no stored file or job to delete
// afterwards, so this service has no remove().
var http = require('./http');

var URL = 'https://api.openai.com/v1/audio/transcriptions';
var MODEL = 'gpt-transcribe';
// The one error that means this audio will never be transcribed.
var REJECTED = 'audio rejected';

// An error names the parameter it is about, so a 400 about the file is told
// apart from one about, for example, a language code.
function isRejected(status, error) {
  return status === 400 && (error.param === 'file' || error.code === 'audio_too_short');
}

// Calls done(error, transcript). Errors are short, because the watch shows them.
function transcribe(key, reference, wavBytes, languages, done) {
  var boundary = 'pebble' + Date.now();
  var parts = [
    { name: 'model', value: MODEL },
    { name: 'response_format', value: 'json' }
  ].concat(languages.map(function (language) {
    return { name: 'languages[]', value: language };
  }), { name: 'file', filename: reference + '.wav', type: 'audio/wav', bytes: wavBytes });
  var headers = {
    Authorization: 'Bearer ' + key,
    'Content-Type': 'multipart/form-data; boundary=' + boundary
  };

  http.request('POST', URL, headers, http.multipart(boundary, parts), null,
    function (error, status, text) {
      if (error) {
        console.log('OpenAI: ' + error);
        return done('no response');
      }
      var json = null;
      try {
        json = JSON.parse(text);
      } catch (parseError) {
        // Handled below: json stays null.
      }
      if (status < 200 || status >= 300) {
        var reason = (json && json.error) || {};
        // Not reason.message, which can quote part of the key.
        console.log('OpenAI HTTP ' + status + ': ' + reason.type + ', ' + reason.code + ', ' +
          reason.param);
        return done(isRejected(status, reason) ? REJECTED : 'HTTP ' + status);
      }
      if (!json) return done('response is not JSON');
      if (typeof json.text !== 'string') return done('transcript has no text');
      done(null, json.text);
    });
}

module.exports = { REJECTED: REJECTED, transcribe: transcribe };
