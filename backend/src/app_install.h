/* The Flan Saves app, carried inside this payload: written to /data/homebrew/PPSA99801 (the modes ShadowMountPlus
 * needs) when it isn't there or is another version, with the console's own UI sounds copied next to it (the app's
 * sandbox can't read /system_ex; nothing of the system is carried in the payload). A running copy of the app is
 * closed first so its next start maps the new files. */
#ifndef FLAN_APP_INSTALL_H
#define FLAN_APP_INSTALL_H

#include <stddef.h>

/* 0 already this version (or no app carried), 1 installed, 2 updated, -1 failed (msg says why) */
int flan_app_install(const char *version, char *msg, size_t cap);

/* One time: what an earlier build kept in /data/garlic (game item lists, learned game names, cloud settings, the
 * editors' backups) into /data/flan-saves. */
void flan_data_migrate(void);

#endif
