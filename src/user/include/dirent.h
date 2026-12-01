#ifndef MAYOS_USER_DIRENT_H
#define MAYOS_USER_DIRENT_H

#include <stdint.h>
#include <mayos/fs.h>

/* Directory streams. The PDIR handle belongs to the process that opened it:
 * a forked child can't use or close its parent's. */
PDIR opendir(const char* name);
int32_t closedir(PDIR dir);
PDIR_ENTRY readdir(PDIR dir);           // NULL at the end
void rewinddir(PDIR dir);

#endif
