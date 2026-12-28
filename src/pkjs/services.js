// The transcription services the user can choose from. Each api has REJECTED and
// transcribe(key, reference, wavBytes, languages, done). One that leaves audio on
// its server also has remove(key, references, done).
var SERVICES = {
  soniox: { name: 'Soniox', keySetting: 'sonioxKey', api: require('./soniox') },
  openai: { name: 'OpenAI', keySetting: 'openaiKey', api: require('./openai') }
};
// Also what settings saved before there was a choice mean.
var DEFAULT = 'soniox';

function selectedId(settings) {
  return SERVICES.hasOwnProperty(settings.service) ? settings.service : DEFAULT;
}

function selected(settings) {
  return SERVICES[selectedId(settings)];
}

// The language codes of the setting, such as "de, en".
function languages(settings) {
  return (settings.languages || '').toLowerCase().split(/[\s,]+/).filter(Boolean);
}

module.exports = {
  SERVICES: SERVICES,
  languages: languages,
  selected: selected,
  selectedId: selectedId
};
