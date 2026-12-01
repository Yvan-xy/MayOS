#ifndef MAY_EXIT_H
#define MAY_EXIT_H

#include <system.h>
#include <kernel/thread.h>
#include <arch/paging.h>     // release_user_memory
void sys_exit(int32_t status);
int32_t sys_wait(int32_t* status);     // the child's pid, -1 if there are no children

#endif
