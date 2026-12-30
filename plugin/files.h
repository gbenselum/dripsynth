// Files on the disk. Paths are UTF-8 on every system.
#ifndef DRIP_FILES_H
#define DRIP_FILES_H

#include <stdbool.h>
#include <stddef.h>

enum { PATH_ROOM = 4096 };

unsigned char *file_read(const char *path, size_t *length); // NULL if it is missing, empty or huge; free it
bool file_write(const char *path, const void *bytes, size_t length);
bool file_replace(const char *path, const void *bytes, size_t length); // nobody ever sees half of it
bool file_move(const char *path, const char *to); // unless there is something already
bool file_exists(const char *path);
unsigned long long file_changed(const char *path); // a number that differs after each change, 0 if it is missing
// The path of a file in the folder drip has for this person, which it makes if needed. `folder` is
// one inside that, or NULL.
bool file_own(char out[PATH_ROOM], const char *folder, const char *name);

#endif
