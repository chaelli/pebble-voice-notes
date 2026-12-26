// Opens the app when the phone reconnects while notes are waiting. The app
// starts this worker when it closes with notes waiting, and kills it when it
// closes with none.
#include <pebble_worker.h>

#include "../../src/c/note_format.h"

static bool prv_notes_waiting(void) {
  Note notes[NOTES_MAX];
  const int size = persist_read_data(NOTES_INDEX_KEY, notes, sizeof(notes));
  if (size == E_DOES_NOT_EXIST) return false;
  // Notes may be waiting. The app reports what is wrong with the storage.
  if (size < 0) return true;
  for (int i = 0; i < size / (int)sizeof(Note); i++) {
    // A recording cut short by a crash is only completed by the app.
    if (notes[i].state == NoteComplete || notes[i].state == NoteRecording) return true;
  }
  return false;
}

static void prv_connection_changed(bool connected) {
  if (connected && prv_notes_waiting()) worker_launch_app();
}

int main(void) {
  // The watch also starts its background app at boot, when nothing may be
  // waiting. Leaving frees the slot.
  if (!prv_notes_waiting()) return 0;
  connection_service_subscribe(
      (ConnectionHandlers){.pebble_app_connection_handler = prv_connection_changed});
  worker_event_loop();
}
