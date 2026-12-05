/* Signal names and descriptions, for messages and for kill -NAME. */
#include <signal.h>
#include <string.h>

static const struct {
    const char* name;       // without the SIG
    const char* text;
} signals[NSIG] = {
    [SIGHUP]  = {"HUP",  "Hangup"},
    [SIGINT]  = {"INT",  "Interrupt"},
    [SIGQUIT] = {"QUIT", "Quit"},
    [SIGILL]  = {"ILL",  "Illegal instruction"},
    [SIGTRAP] = {"TRAP", "Trace/breakpoint trap"},
    [SIGABRT] = {"ABRT", "Aborted"},
    [SIGBUS]  = {"BUS",  "Bus error"},
    [SIGFPE]  = {"FPE",  "Floating point exception"},
    [SIGKILL] = {"KILL", "Killed"},
    [SIGUSR1] = {"USR1", "User defined signal 1"},
    [SIGSEGV] = {"SEGV", "Segmentation fault"},
    [SIGUSR2] = {"USR2", "User defined signal 2"},
    [SIGPIPE] = {"PIPE", "Broken pipe"},
    [SIGALRM] = {"ALRM", "Alarm clock"},
    [SIGTERM] = {"TERM", "Terminated"},
    [SIGCHLD] = {"CHLD", "Child exited"},
    [SIGCONT] = {"CONT", "Continued"},
    [SIGSTOP] = {"STOP", "Stopped (signal)"},
    [SIGTSTP] = {"TSTP", "Stopped"},
    [SIGTTIN] = {"TTIN", "Stopped (tty input)"},
    [SIGTTOU] = {"TTOU", "Stopped (tty output)"},
};

const char* strsignal(int32_t sig) {
    if (sig > 0 && sig < NSIG && signals[sig].text != NULL) {
        return signals[sig].text;
    }
    return "Unknown signal";
}

const char* signame(int32_t sig) {
    if (sig > 0 && sig < NSIG && signals[sig].name != NULL) {
        return signals[sig].name;
    }
    return NULL;
}

int32_t signum(const char* name) {
    if (name[0] == 'S' && name[1] == 'I' && name[2] == 'G') {
        name += 3;
    }
    int32_t sig;
    for (sig = 1; sig < NSIG; sig++) {
        if (signals[sig].name != NULL && !strcmp(name, signals[sig].name)) {
            return sig;
        }
    }
    return -1;
}
