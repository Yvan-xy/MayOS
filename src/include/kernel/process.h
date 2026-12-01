#ifndef MAY_PROCESS_H
#define MAY_PROCESS_H
#include <kernel/thread.h>
#include <arch/paging.h>

#define default_prio 31

struct task_struct* process_create(const char* path, char* name);
void process_start(struct task_struct* thread);
void process_execute(const char* path, char* name);
void start_process(void* filename_);
void create_user_vaddr_bitmap(struct task_struct* user_prog);

#endif