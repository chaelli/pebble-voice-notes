#pragma once

#include <pebble.h>

#include "note_format.h"

// Stored note format, version 1. Delivery and sync build on it.
//
// Persist key NOTES_INDEX_KEY holds an array of Note, oldest first; the key is absent when no
// note is waiting. The audio of a note is in the keys NOTE_AUDIO_KEY(slot, 0),
// NOTE_AUDIO_KEY(slot, 1) and so on: NOTE_CHUNK_SIZE bytes each, except that
// the last one may be shorter. It is headerless IMA ADPCM, mono, two samples
// per byte with the first one in the low nibble. The decoder starts each note
// with predictor 0 and step index 0.
//
// A slot is used again after its note is removed, so a note's audio keys are
// deleted before its entry in the array.

#define NOTE_SAMPLE_RATE 8000
#define NOTE_CHUNK_SIZE PERSIST_DATA_MAX_LENGTH
#define NOTE_AUDIO_KEY(slot, chunk) ((((uint32_t)(slot) + 1) << 16) | (chunk))
// The other keys, each an int32_t, see sync.c.
#define SYNC_ASKED_KEY 1
#define SYNC_RETRY_KEY 2

_Static_assert(sizeof(Note) * NOTES_MAX <= PERSIST_DATA_MAX_LENGTH, "the index is one value");

// Reads the index, and completes a note that a crash or restart cut short.
status_t notes_load(void);
// A note is held once recorded, until it is deleted. The functions below that
// say "note" mean a held one.
int notes_count(void);
// The held notes that a sync can still deliver.
int notes_waiting(void);
bool notes_has_room(void);
// The index-th note, oldest first. The pointer is valid until the next
// call that changes the notes.
const Note *notes_get(int index);
// The note with that ID, or NULL.
const Note *notes_find(uint64_t id);
// Reads the chunk of audio that starts at offset, a multiple of
// NOTE_CHUNK_SIZE. Returns its size or a negative status_t.
int notes_read(const Note *note, uint32_t offset, uint8_t data[NOTE_CHUNK_SIZE]);
// Sets a note to NoteComplete, NoteEmpty or NoteRejected.
status_t notes_set_state(uint64_t id, NoteState state);
// Marks a note as deleted. notes_delete_step() frees its storage.
status_t notes_delete(uint64_t id);
// Deletes a few chunks of deleted notes, so that buttons are handled in between.
// Returns 1 while there is more to do, 0 when done or a negative status_t. Not
// to be called while recording.
int notes_delete_step(void);
// Starts a note. Call only when notes_has_room().
status_t notes_begin(time_t seconds, uint16_t milliseconds);
// Fails with E_OUT_OF_STORAGE when no more audio fits. After a failure only
// notes_finish() may be called.
status_t notes_append(const uint8_t *data, size_t length);
// Completes the note and copies it to saved. A note without audio is dropped,
// and saved->length is then 0.
status_t notes_finish(Note *saved);
