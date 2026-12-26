#include "notes.h"

#include "crc32.h"

#define CHUNKS_PER_DELETE_STEP 4

// On-flash sizes from PebbleOS subsys/settings: an 8 byte header and a 4 byte
// key per value, and a file header plus an end marker of 8 bytes each. The
// firmware rejects a write once the live values would exceed
// persist_get_max_size().
#define RECORD_OVERHEAD 12
// The last term keeps room to write and replace SYNC_ASKED_KEY and
// SYNC_RETRY_KEY.
#define FILE_OVERHEAD (16 + 2 * 2 * (RECORD_OVERHEAD + sizeof(int32_t)))
// Replacing the index needs room for the new copy while the old one still
// counts, so audio must never take this.
#define INDEX_RESERVE (RECORD_OVERHEAD + NOTES_MAX * sizeof(Note))
// Less than this is not worth starting a recording for.
#define MIN_ROOM_BYTES (2 * NOTE_SAMPLE_RATE / 2)

static Note s_notes[NOTES_MAX];
static int s_count;

// State of the note being recorded, which is the last one.
static bool s_failed;
static uint8_t s_chunk[NOTE_CHUNK_SIZE];
static size_t s_chunk_length;

static bool prv_is_held(const Note *note) {
  return note->state == NoteComplete || note->state == NoteEmpty || note->state == NoteRejected;
}

static size_t prv_audio_size(uint32_t length) {
  return length + (length + NOTE_CHUNK_SIZE - 1) / NOTE_CHUNK_SIZE * RECORD_OVERHEAD;
}

static size_t prv_used(void) {
  size_t used = FILE_OVERHEAD;
  if (s_count) used += RECORD_OVERHEAD + s_count * sizeof(Note);
  for (int i = 0; i < s_count; i++) used += prv_audio_size(s_notes[i].length);
  return used;
}

static bool prv_fits(size_t audio_length) {
  return prv_used() + prv_audio_size(audio_length) + INDEX_RESERVE <= persist_get_max_size();
}

static status_t prv_save_index(void) {
  if (!s_count) return persist_delete(NOTES_INDEX_KEY);
  const int size = s_count * sizeof(Note);
  const int result = persist_write_data(NOTES_INDEX_KEY, s_notes, size);
  if (result < 0) return result;
  return result == size ? S_SUCCESS : E_INTERNAL;
}

static void prv_remove(int index) {
  s_count--;
  memmove(s_notes + index, s_notes + index + 1, (s_count - index) * sizeof(Note));
}

static status_t prv_recover(Note *note) {
  note->length = 0;
  note->crc = 0;
  int size;
  uint32_t chunk = 0;
  while ((size = persist_read_data(NOTE_AUDIO_KEY(note->slot, chunk), s_chunk,
                                   sizeof(s_chunk))) > 0) {
    note->length += size;
    note->crc = crc32_update(note->crc, s_chunk, size);
    chunk++;
  }
  if (size != E_DOES_NOT_EXIST) return size;
  note->state = NoteComplete;
  return S_SUCCESS;
}

status_t notes_load(void) {
  s_count = 0;
  // Not persist_exists(), which also says no when the storage cannot be read.
  const int size = persist_read_data(NOTES_INDEX_KEY, s_notes, sizeof(s_notes));
  if (size == E_DOES_NOT_EXIST) return S_SUCCESS;
  if (size < 0) return size;
  s_count = size / sizeof(Note);

  bool changed = false;
  for (int i = 0; i < s_count; i++) {
    Note *note = &s_notes[i];
    if (note->state != NoteRecording) continue;
    const status_t status = prv_recover(note);
    if (status < 0) return status;
    changed = true;
    APP_LOG(APP_LOG_LEVEL_INFO, "recovered note %08lx%08lx: %lu bytes",
            (unsigned long)(note->id >> 32), (unsigned long)note->id,
            (unsigned long)note->length);
    if (!note->length) prv_remove(i--);
  }
  return changed ? prv_save_index() : S_SUCCESS;
}

int notes_count(void) {
  int count = 0;
  for (int i = 0; i < s_count; i++) count += prv_is_held(&s_notes[i]);
  return count;
}

int notes_waiting(void) {
  int count = 0;
  for (int i = 0; i < s_count; i++) count += s_notes[i].state == NoteComplete;
  return count;
}

bool notes_has_room(void) { return s_count < NOTES_MAX && prv_fits(MIN_ROOM_BYTES); }

static uint8_t prv_free_slot(void) {
  uint8_t slot = 0;
  for (int i = 0; i < s_count; i++) {
    if (s_notes[i].slot == slot) {
      slot++;
      i = -1;
    }
  }
  return slot;
}

status_t notes_begin(time_t seconds, uint16_t milliseconds) {
  s_notes[s_count] = (Note){
      .id = (uint64_t)seconds * 1000 + milliseconds,
      .recorded_at = seconds,
      .sample_rate = NOTE_SAMPLE_RATE,
      .slot = prv_free_slot(),
  };
  s_count++;
  const status_t status = prv_save_index();
  if (status < 0) {
    s_count--;
    return status;
  }
  s_failed = false;
  s_chunk_length = 0;
  return S_SUCCESS;
}

static status_t prv_write_chunk(void) {
  Note *note = &s_notes[s_count - 1];
  // All earlier chunks are full, so note->length is a multiple of the chunk size.
  if (!prv_fits(s_chunk_length)) return E_OUT_OF_STORAGE;
  const int result = persist_write_data(NOTE_AUDIO_KEY(note->slot, note->length / NOTE_CHUNK_SIZE),
                                        s_chunk, s_chunk_length);
  if (result < 0) return result;
  if (result != (int)s_chunk_length) return E_INTERNAL;
  note->crc = crc32_update(note->crc, s_chunk, s_chunk_length);
  note->length += s_chunk_length;
  s_chunk_length = 0;
  return S_SUCCESS;
}

status_t notes_append(const uint8_t *data, size_t length) {
  while (length) {
    const size_t space = NOTE_CHUNK_SIZE - s_chunk_length;
    const size_t taken = length < space ? length : space;
    memcpy(s_chunk + s_chunk_length, data, taken);
    s_chunk_length += taken;
    data += taken;
    length -= taken;
    if (s_chunk_length == NOTE_CHUNK_SIZE) {
      const status_t status = prv_write_chunk();
      if (status < 0) {
        s_failed = true;
        return status;
      }
    }
  }
  return S_SUCCESS;
}

status_t notes_finish(Note *saved) {
  status_t status = S_SUCCESS;
  if (s_chunk_length && !s_failed) status = prv_write_chunk();

  Note *note = &s_notes[s_count - 1];
  note->state = NoteComplete;
  *saved = *note;
  if (!note->length) s_count--;
  // If this fails, the entry in storage is still incomplete and the next launch
  // recovers the note from its audio.
  const status_t index_status = prv_save_index();
  return status < 0 ? status : index_status < 0 ? index_status : S_SUCCESS;
}

const Note *notes_get(int index) {
  for (int i = 0; i < s_count; i++) {
    if (prv_is_held(&s_notes[i]) && index-- == 0) return &s_notes[i];
  }
  return NULL;
}

const Note *notes_find(uint64_t id) {
  for (int i = 0; i < s_count; i++) {
    if (prv_is_held(&s_notes[i]) && s_notes[i].id == id) return &s_notes[i];
  }
  return NULL;
}

int notes_read(const Note *note, uint32_t offset, uint8_t data[NOTE_CHUNK_SIZE]) {
  return persist_read_data(NOTE_AUDIO_KEY(note->slot, offset / NOTE_CHUNK_SIZE), data,
                           NOTE_CHUNK_SIZE);
}

status_t notes_set_state(uint64_t id, NoteState state) {
  Note *note = (Note *)notes_find(id);
  if (note->state == state) return S_SUCCESS;
  const NoteState previous = note->state;
  note->state = state;
  const status_t status = prv_save_index();
  if (status < 0) note->state = previous;
  return status;
}

status_t notes_delete(uint64_t id) { return notes_set_state(id, NoteDeleting); }

int notes_delete_step(void) {
  int index = 0;
  while (index < s_count && s_notes[index].state != NoteDeleting) index++;
  if (index == s_count) return 0;

  Note *note = &s_notes[index];
  for (int i = 0; i < CHUNKS_PER_DELETE_STEP && note->length; i++) {
    const uint32_t chunk = (note->length - 1) / NOTE_CHUNK_SIZE;
    const status_t status = persist_delete(NOTE_AUDIO_KEY(note->slot, chunk));
    // Already gone if the app closed after deleting it and before saving.
    if (status < 0 && status != E_DOES_NOT_EXIST) return status;
    note->length = chunk * NOTE_CHUNK_SIZE;
  }
  if (!note->length) prv_remove(index);
  const status_t status = prv_save_index();
  return status < 0 ? status : 1;
}
