# Voice notes

Records voice notes on a Pebble Round 2 (gabbro). The phone transcribes them
with Soniox and posts the text to a webhook. Build with `pebble build`; the
result is a `.pbw` file in `build/`. Set the Soniox key and the webhook in the
app's settings on the phone.

When a Symphony ticket enters QA, `.symphony/serve` builds the app and installs
it on the watch through the CloudPebble relay. For this, turn on *Dev Connection*
in the watch's menu in the Pebble mobile app, and sign in to the same Pebble
account there and in `pebble login`.

The stored note format is described in `src/c/notes.h`, and the messages between
watch and phone in `src/pkjs/index.js`.

Buttons: Select records and stops. Up tries delivery again. On a note without
words, or with audio that Soniox cannot read, holding Down deletes it.

Each note is one `POST` to the webhook, with `Content-Type: application/json`.
The body comes from a template in the settings, which must be a JSON object. The
default is:

```json
{"message": "$transcript", "recordedAt": "$recordedAt", "id": "$id"}
```

Inside the template's text values, these are replaced:

- `$transcript`: the text. The template must use it.
- `$recordedAt`: when the recording started, as ISO 8601 in UTC, like
  `2026-12-25T10:40:00.000Z`.
- `$id`: the note's ID.

The `X-Index-Delivery` header also holds the ID, which is the same on every
attempt, so that the server can ignore repeats. The watch deletes the note after
any 2xx answer, so the server must store the note before it answers. A redirect
is not followed.

For Basic authentication, put the login in the URL, as in
`https://user:password@host/chat`, with special characters percent-encoded (`%40`
for `@`). The login is taken out of the URL before the request. The Android app
sends it only if both the user and the password are non-empty.

Keep "PKJS requests through app instead of Webview" on in the Android app (it is
the default). With it off, the WebView makes the request and sets its own
headers, so a server may refuse its `Origin` or never get the login.

Host tests of the PebbleKit JS, and of the note storage against the firmware's
settings file code: `PEBBLEOS=/path/to/PebbleOS tests/run_tests.sh`.

When the app closes with notes waiting, it arranges to deliver them: a background
worker reopens it when the phone reconnects, and wakeups retry after 10 minutes,
1 hour and then every 4 hours. An app that opened this way closes when it is
done. Pressing Select, Up or Down on it records.

## License

AGPL-3.0, see `LICENSE`.
