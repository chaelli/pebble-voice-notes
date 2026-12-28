// The settings page, served as a data: URL. Saved secrets are never put in it.
var services = require('./services');
var webhook = require('./webhook');

function escapeHtml(text) {
  return String(text).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function page(settings) {
  var selected = services.selectedId(settings);
  var ids = Object.keys(services.SERVICES);
  function field(name, label, type, value, saved) {
    return '<label>' + label + '<input name="' + name + '" type="' + type + '" value="' +
      escapeHtml(value) + '" placeholder="' + (saved ? 'saved: leave empty to keep' : '') +
      '" autocomplete="off" autocapitalize="none" spellcheck="false"></label>';
  }
  var options = ids.map(function (id) {
    return '<option value="' + id + '"' + (id === selected ? ' selected' : '') + '>' +
      services.SERVICES[id].name + '</option>';
  }).join('');
  // Only the key of the selected service is shown.
  var keys = ids.map(function (id) {
    var service = services.SERVICES[id];
    return '<div id="key-' + id + '"' + (id === selected ? '' : ' hidden') + '>' +
      field(service.keySetting, service.name + ' API key', 'password', '',
        settings[service.keySetting]) + '</div>';
  }).join('');
  var names = ids.map(function (id) { return services.SERVICES[id].keySetting; })
    .concat('service', 'languages', 'webhookUrl', 'webhookTemplate');
  return '<!DOCTYPE html><html><head><meta charset="utf-8">' +
    '<meta name="viewport" content="width=device-width,initial-scale=1">' +
    // Every colour is set for both themes: the phone app's WebView can put its own
    // dark background behind a page that leaves one out.
    '<meta name="color-scheme" content="light dark">' +
    '<title>Surenote</title><style>' +
    'body{background:#fff;color:#111;font:16px/1.4 sans-serif;margin:0 auto;padding:16px;max-width:40em}' +
    'h1{font-size:20px;margin:0 0 16px}' +
    'label{display:block;margin:0 0 12px}' +
    'input,select,textarea,button{box-sizing:border-box;display:block;width:100%;font:inherit;padding:10px;' +
    'border:1px solid #767676;border-radius:6px;background:#fff;color:#111}' +
    'button{margin:0 0 8px;background:#eee}' +
    'textarea{resize:vertical}' +
    '.hint,.error{margin:-8px 0 12px}' +
    '.hint{color:#555}' +
    '.error{color:#b00020}' +
    '::placeholder{color:#666;opacity:1}' +
    '@media (prefers-color-scheme:dark){' +
    'body{background:#121212;color:#eee}' +
    'input,select,textarea,button{border-color:#8a8a8a;background:#1e1e1e;color:#eee}' +
    'button{background:#3a3a3a}' +
    '.hint,::placeholder{color:#bbb}' +
    '.error{color:#ff8a80}' +
    '}' +
    '</style></head><body>' +
    // The page checks the address itself: a WebView may not show the browser's
    // own messages.
    '<h1>Surenote settings</h1><form id="form" novalidate>' +
    '<label>Transcription service<select name="service">' + options + '</select></label>' +
    keys +
    field('languages', 'Languages (optional)', 'text', settings.languages || '') +
    '<p class="hint">Two-letter codes of what you speak, for example: de, en</p>' +
    '<p class="error" id="languagesError" role="alert" hidden>Not saved. Enter two-letter ' +
    'language codes, separated by commas.</p>' +
    field('webhookUrl', 'Webhook URL', 'url', '', settings.webhookUrl) +
    '<p class="hint">A login goes in the address: https://user:password@host/path</p>' +
    '<p class="error" id="urlError" role="alert" hidden>Not saved. Enter a full http:// or ' +
    'https:// address. Percent-encode special characters in the login, for example %40 ' +
    'for @ and %2F for /.</p>' +
    '<label>Webhook body (JSON)<textarea name="webhookTemplate" rows="7" autocomplete="off" ' +
    'autocapitalize="none" spellcheck="false">' +
    escapeHtml(settings.webhookTemplate || webhook.DEFAULT_TEMPLATE) + '</textarea></label>' +
    '<p class="hint">Inside text values, $transcript, $recordedAt and $id are replaced.</p>' +
    '<p class="error" id="templateError" role="alert" hidden>Not saved. The body must be a JSON ' +
    'object with $transcript in one of its text values.</p>' +
    '<button value="save">Save</button>' +
    '<button value="forget">Forget keys and URL</button>' +
    '</form><script>' +
    'var form=document.getElementById("form"),action="save";' +
    'form.addEventListener("click",function(e){if(e.target.value)action=e.target.value;});' +
    'form.addEventListener("change",function(){' +
    JSON.stringify(ids) + '.forEach(function(id){' +
    'document.getElementById("key-"+id).hidden=id!==form.elements.service.value;});});' +
    'form.addEventListener("submit",function(e){e.preventDefault();' +
    'var data={action:action};' +
    JSON.stringify(names) + '.forEach(function(n){' +
    'data[n]=form.elements[n].value.trim();});' +
    'function badUrl(url){' +
    'var parts=new RegExp(' + JSON.stringify(webhook.URL_PARTS.source) + ',"i").exec(url);' +
    'if(!parts)return true;' +
    'try{decodeURIComponent(parts[2]||"");}catch(e){return true;}' +
    'return false;}' +
    'function badTemplate(text){var body,found=false;' +
    'try{body=JSON.parse(text);}catch(e){return true;}' +
    'JSON.stringify(body,function(k,v){' +
    'if(typeof v==="string"&&v.indexOf("$transcript")!==-1)found=true;return v;});' +
    'return !found||typeof body!=="object"||Array.isArray(body);}' +
    'var bad={languages:action==="save"&&!/^([a-z]{2}([\\s,]+|$))*$/i.test(data.languages),' +
    'webhookUrl:action==="save"&&data.webhookUrl!==""&&badUrl(data.webhookUrl),' +
    'webhookTemplate:action==="save"&&badTemplate(data.webhookTemplate)};' +
    'document.getElementById("languagesError").hidden=!bad.languages;' +
    'document.getElementById("urlError").hidden=!bad.webhookUrl;' +
    'document.getElementById("templateError").hidden=!bad.webhookTemplate;' +
    'for(var name in bad)if(bad[name]){form.elements[name].focus();return;}' +
    'var back=/[?&]return_to=([^&]*)/.exec(location.search);' +
    'location.href=(back?decodeURIComponent(back[1]):"pebblejs://close#")+' +
    'encodeURIComponent(JSON.stringify(data));});' +
    '</script></body></html>';
}

function url(settings) {
  return 'data:text/html;charset=utf-8,' + encodeURIComponent(page(settings));
}

module.exports = { url: url };
