#pragma once

#include <pebble.h>

// Arranges for the waiting notes to be delivered after the app closes: by the
// background worker when the phone reconnects, and by wakeups.

// Whether the worker or a wakeup opened the app.
bool sync_launched_automatically(void);
// Makes sure that a retry is scheduled if notes are waiting, so that a crash or
// restart does not leave them without one. Call at launch, where unattended says
// whether the app opened automatically, and when a note is saved.
void sync_arm(bool unattended);
// Call when the app closes. unattended: it opened automatically and no button
// was pressed.
void sync_schedule(bool unattended);
