/* /bin/init: the first process (pid 1), started by the kernel.
 *
 * Runs the shell in a child, reaps orphaned processes (the kernel re-parents
 * them to init), and starts a new shell whenever the shell exits.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>

#define SHELL "/bin/sh"

int main(void) {
    while (1) {
        int32_t shell_pid = fork();
        if (shell_pid == 0) {
            const char* argv[] = {"sh", NULL};
            execv(SHELL, argv);
            printf("init: cannot run %s\n", SHELL);
            exit(-1);
        }
        if (shell_pid < 0) {
            printf("init: fork failed, retrying\n");
            continue;
        }

        while (1) {
            int32_t status;
            int32_t child_pid = wait(&status);
            if (child_pid == shell_pid) {
                if (WIFSIGNALED(status)) {
                    printf("init: shell (pid %d) killed by SIG%s, starting a new one\n",
                           child_pid, signame(WTERMSIG(status)));
                } else {
                    printf("init: shell (pid %d) exited with status %d, starting a new one\n",
                           child_pid, (int8_t)WEXITSTATUS(status));
                }
                break;
            }
            if (child_pid == -1) {      // no children: can't happen while the shell lives
                break;
            }
            /* otherwise an orphan was reaped */
        }
    }
}
