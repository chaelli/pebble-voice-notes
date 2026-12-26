#!/bin/sh
# Host tests. PEBBLEOS must point at a PebbleOS source checkout.
set -e
cd "$(dirname "$0")"
: "${PEBBLEOS:?set PEBBLEOS to a PebbleOS source checkout}"
node phone_test.js
out=$(mktemp)
gcc -g -O2 -std=gnu2x -Wall -D_GNU_SOURCE -Istubs -I"$PEBBLEOS/include" \
  -I"$PEBBLEOS/subsys/settings" notes_test.c ../src/c/notes.c \
  "$PEBBLEOS/subsys/settings/settings.c" "$PEBBLEOS/subsys/settings/raw_iter.c" \
  -o "$out"
"$out"
