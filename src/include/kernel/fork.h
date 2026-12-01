#ifndef MAY_KERNEL_FORK_H
#define MAY_KERNEL_FORK_H

#include <system.h>

/* Returns the child's pid to the parent, 0 to the child, -1 on failure. */
int32_t sys_fork(void);

#endif
