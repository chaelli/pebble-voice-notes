#pragma once

#include <pebble.h>

#include "notes.h"

// Sends the waiting notes to PebbleKit JS, oldest first, and deletes each one
// the phone confirms by ID. src/pkjs/index.js documents the messages.

typedef enum {
  DeliveryIdle,
  DeliverySending,
  DeliveryTranscribing,
  // Every note of the run has been tried.
  DeliveryDone,
  DeliveryNoPhone,
} DeliveryPhase;

// Call after notes_load(). changed is called whenever something below changes.
void delivery_open(void (*changed)(void));
// An automatic sync skips the notes that only the user can do something about.
void delivery_set_automatic(bool automatic);
// Tries every note once. retry_empty asks for a new transcription of
// notes that had an empty or unreadable one.
void delivery_start(bool retry_empty);
// Stops at once, and ignores the phone until delivery_start().
void delivery_stop(void);

DeliveryPhase delivery_phase(void);
// Why the first note that failed in this run failed, or NULL.
const char *delivery_failure(void);
// A NoteEmpty or NoteRejected note, once the run is over, or NULL.
const Note *delivery_stuck(void);
void delivery_delete_stuck(void);
// True when this launch has delivered notes, none is left and nothing has failed.
// It stays true through later runs and lost connections, which have nothing to
// do then.
bool delivery_all_delivered(void);
// True when nothing is left to send or delete.
bool delivery_settled(void);
