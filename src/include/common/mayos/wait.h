#ifndef MAYOS_WAIT_H
#define MAYOS_WAIT_H

/* waitpid's options, and what the status it gives back means (Linux's
 * encoding): a child that exited, was killed by a signal or stopped. */

#define WNOHANG     1       // don't wait: 0 if no child is ready
#define WUNTRACED   2       // report stopped children too

#define WIFEXITED(s)    (((s) & 0x7f) == 0)
#define WEXITSTATUS(s)  (((s) >> 8) & 0xff)         // exit()'s status, as an unsigned byte
#define WIFSIGNALED(s)  (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WTERMSIG(s)     ((s) & 0x7f)
#define WIFSTOPPED(s)   (((s) & 0xff) == 0x7f)
#define WSTOPSIG(s)     (((s) >> 8) & 0xff)

#endif
