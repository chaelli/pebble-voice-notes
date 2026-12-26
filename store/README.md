# Store listing

## Publish version 1.0.0

**The first publish makes the app public at once.** For a new app, the tool
always sends `isPublished=true`. It ignores the `--is-published` flag.

Log in once with `pebble login`. Then run this from the root of the repository,
with the code that you want to release. The command builds it first.

```sh
pebble publish \
  --non-interactive \
  --name "Surenote" \
  --description "$(cat store/description.txt)" \
  --category tools \
  --source https://github.com/skorokithakis/pebble-voice-notes \
  --icon-small store/icon-80.png \
  --icon-large store/icon-144.png \
  --screenshots store/gabbro_*.png store/emery_*.png \
  --no-gif-all-platforms \
  --release-notes "First release."
```

After it finishes, check the screenshots on the app's page. If the server rejects
a screenshot, the tool uploads again without any screenshots, and still
publishes.

This command is for the first release only. For an app that exists, the tool
ignores the name, description, category, source and icons, and it adds the
screenshots to the ones already there.

## Publish an update

Version 1.0.0 is in the store. For a later version, raise `version` in
`package.json`, then run this. The update is public at once, and the listing and
its screenshots stay as they are.

```sh
pebble publish --non-interactive --no-gif-all-platforms --release-notes "What changed."
```

To change the listing or the icons, use `pebble app-update`.

## Screenshots

They come from the `gabbro` and `emery` emulators. The answers from Soniox and
from the webhook were faked in the JavaScript, with delays, to hold each state
long enough to capture it. The screens are the ones that the app draws.

The file name of each screenshot must start with the platform name and `_`.
