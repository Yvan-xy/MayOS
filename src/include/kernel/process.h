#ifndef MAY_PROCESS_H
#define MAY_PROCESS_H
#include <kernel/thread.h>

#define default_prio 31

struct task_struct* process_create(const char* path, char* name);
void process_start(struct task_struct* thread);
void process_execute(const char* path, char* name);
void start_process(void* filename_);

#endif