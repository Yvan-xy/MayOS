/* /bin/sh: the MayOS shell. Builtins: ls cd pwd ps clear mkdir rmdir rm.
 * Anything else is run as a program (fork + execv): a name with a '/' is a
 * path (absolute or from the current directory), a bare name is looked
 * for in the PATH directories, e.g. cat runs /bin/cat.
 *
 * Commands can be joined into a pipeline with |, and each can take its
 * input from a file (< file) and send its output to one (> file replaces
 * it, >> file appends): ls / | cat > /list. Spaces around | < > are
 * optional. A builtin with neither runs in the shell itself (so cd works);
 * otherwise every command runs in a child. */
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <assert.h>

#define cmd_len    128
#define MAX_ARG_NR 16
/* Where bare command names are looked for, in order, ':' between
 * directories. MayOS has no environment variables, so it is fixed. */
#define PATH       "/bin"
#define UNUSED __attribute__((unused))

// ANSI colours; the console understands these SGR codes
#define C_RESET     "\033[0m"
#define C_RED       "\033[31m"
#define C_GREEN     "\033[32m"
#define C_MAGENTA   "\033[35m"
#define C_CYAN      "\033[36m"
#define C_LGREEN    "\033[92m"
#define C_LBLUE     "\033[94m"

static void make_clear_abs_path(char* path, char* wash_buf);
static bool find_program(const char* name, char* out);
static void builtin_ls(uint32_t argc, char** argv);
static char* builtin_cd(uint32_t argc, char** argv);
static int32_t builtin_mkdir(uint32_t argc, char** argv);
static int32_t builtin_rmdir(uint32_t argc, char** argv);
static int32_t builtin_rm(uint32_t argc, char** argv);
static void builtin_pwd(uint32_t argc, char** argv);
static void builtin_ps(uint32_t argc, char** argv);
static void builtin_clear(uint32_t argc, char** argv);
static void builtin_jobs(uint32_t argc, char** argv);
static void builtin_fg(uint32_t argc, char** argv);
static void builtin_bg(uint32_t argc, char** argv);
static void builtin_kill(uint32_t argc, char** argv);
static volatile bool got_sigint;    // Ctrl-C reached the shell (job control below)

/* Copy the first component of pathname to name_res (a MAX_FILE_NAME_LEN
 * buffer, always NUL-terminated; longer names are cut), return the rest of
 * the path or NULL at the end. */
static char* path_parse(char* pathname, char* name_res) {
    uint32_t name_length = 0;
    if (pathname[0] == '/') {  // parse and skip root directory
        while (*(++pathname) == '/')
            ;
    }
    while (*pathname != '/' && *pathname != 0) {
        if (name_length < MAX_FILE_NAME_LEN - 1) {
            name_res[name_length++] = *pathname;
        }
        pathname++;
    }
    name_res[name_length] = 0;
    return pathname[0] == 0 ? NULL : pathname;
}

// true if pathname starts with the ELF magic (used to colour ls output)
static bool is_elf(const char* pathname) {
    char magic[4];
    int32_t fd = open(pathname, O_RDONLY);
    if (fd == -1) {
        return false;
    }
    int32_t n = read(fd, magic, sizeof(magic));
    close(fd);
    return n == sizeof(magic) && magic[0] == 0x7f && magic[1] == 'E'
           && magic[2] == 'L' && magic[3] == 'F';
}

static char cmd_line[cmd_len] = {0};

static char cwd_cache[MAX_PATH_LEN] = {0};   // must hold any final_path, see builtin_cd
static char final_path[MAX_PATH_LEN] = {0};  // path buffer

static void print_prompt(void) {
    printf(C_GREEN "dyf" C_RESET "@" C_CYAN "localhost" C_RESET ":"
           C_MAGENTA "%s" C_RED " >> " C_RESET, cwd_cache);
}

#define CTRL(c) ((c) & 0x1f)     // the ASCII code of Ctrl-c

/* Read one line into buf (at most count - 1 chars, NUL-terminated).
 * Ctrl-L redraws, Ctrl-U clears the line, Ctrl-C drops it (as SIGINT when
 * the shell has the console, else read as a character). Returns false at
 * the end of the input: stdin is a file or pipe that ran out, or Ctrl-D
 * was typed on an empty line. */
static bool readline(char* buf, int32_t count) {
    ASSERT(buf != NULL && count > 0);
    char* pos = buf;
    int32_t n;
    got_sigint = false;
    while (!got_sigint && (n = read(FD_STDIN, pos, 1)) != -1) {
        if (n == 0) {   // the end: a last line without its newline still runs
            *pos = 0;
            if (pos == buf) {
                return false;
            }
            putchar('\n');
            return true;
        }
        switch ((uint8_t)*pos) {
        case '\n':
        case '\r':
            *pos = 0;
            putchar('\n');
            return true;
        case '\b':
            if (pos > buf) {    // nothing to erase at the start of the line
                --pos;
                putchar('\b');
            }
            break;

        case CTRL('l'):
            *pos = 0;
            clear();            // syscall: ring 3 can't drive the VGA ports
            print_prompt();
            printf("%s", buf);
            break;
        case CTRL('u'):
            *pos = 0;
            while (pos > buf) {
                putchar('\b');
                *--pos = 0;
            }
            break;
        case CTRL('c'):
            printf("^C\n");
            buf[0] = 0;
            return true;
        default:
            if (pos - buf >= count - 1) {   // full: keep room for the NUL
                break;
            }
            putchar(*pos);
            pos++;
        }
    }
    if (got_sigint) {   // the handler ended the read
        printf("^C\n");
        buf[0] = 0;
        return true;
    }
    *pos = 0;
    return pos > buf;   // read failed: stdin is gone
}

#define MAX_TOKENS  32
#define MAX_STAGES  8

/* One command of a pipeline. */
struct stage {
    char* argv[MAX_ARG_NR];     // NULL-terminated
    int32_t argc;
    char* in;                   // < file
    char* out;                  // > file or >> file
    bool append;                // >>
};

static char token_buf[2 * cmd_len];     // every char can be a token of its own
static char* tokens[MAX_TOKENS];
static struct stage stages[MAX_STAGES];

static bool is_operator(const char* t) {
    return !strcmp(t, "|") || !strcmp(t, "<") || !strcmp(t, ">") || !strcmp(t, ">>")
        || !strcmp(t, "&");
}

static bool is_operator_char(char c) {
    return c == '|' || c == '<' || c == '>' || c == '&';
}

/* Split line into words and the operators | < > >> & (which need no
 * spaces around them). Returns how many, -1 if too many. */
static int32_t tokenize(const char* line) {
    char* out = token_buf;
    int32_t n = 0;
    while (*line) {
        if (*line == ' ') {
            line++;
            continue;
        }
        if (n == MAX_TOKENS) {
            return -1;
        }
        tokens[n++] = out;
        if (is_operator_char(*line)) {
            *out++ = *line;
            if (line[0] == '>' && line[1] == '>') {
                *out++ = *++line;
            }
            line++;
        } else {
            while (*line && *line != ' ' && !is_operator_char(*line)) {
                *out++ = *line++;
            }
        }
        *out++ = 0;
    }
    return n;
}

/* Group the tokens into the commands of a pipeline: how many, or -1 after
 * saying what's wrong. A & that ends the line is already taken off. */
static int32_t parse_pipeline(int32_t n) {
    int32_t ns = 0, i;
    memset(&stages[0], 0, sizeof(stages[0]));
    for (i = 0; i < n; i++) {
        char* t = tokens[i];
        struct stage* st = &stages[ns];
        if (!strcmp(t, "|")) {
            if (st->argc == 0) {
                dprintf(2, "sh: syntax error: a | needs a command on each side\n");
                return -1;
            }
            if (++ns == MAX_STAGES) {
                dprintf(2, "sh: more than %d commands in a pipeline\n", MAX_STAGES);
                return -1;
            }
            memset(&stages[ns], 0, sizeof(stages[ns]));
        } else if (!strcmp(t, "&")) {
            dprintf(2, "sh: syntax error: & only ends a command line\n");
            return -1;
        } else if (is_operator(t)) {
            if (i + 1 == n || is_operator(tokens[i + 1])) {
                dprintf(2, "sh: syntax error: %s needs a file name\n", t);
                return -1;
            }
            if (t[0] == '<') {
                st->in = tokens[++i];
            } else {
                st->out = tokens[++i];
                st->append = t[1] == '>';
            }
        } else {
            // keep argv[MAX_ARG_NR - 1] for the NULL that ends argv (execv)
            if (st->argc >= MAX_ARG_NR - 1) {
                dprintf(2, "num of arguments exceed %d\n", MAX_ARG_NR - 1);
                return -1;
            }
            st->argv[st->argc++] = t;
        }
    }
    if (stages[ns].argc == 0) {
        dprintf(2, "sh: syntax error: a command is missing\n");
        return -1;
    }
    return ns + 1;
}

static bool is_builtin(const char* name) {
    static const char* const builtins[] = {
        "ls", "cd", "pwd", "ps", "clear", "mkdir", "rmdir", "rm",
        "jobs", "fg", "bg", "kill", NULL
    };
    int i;
    for (i = 0; builtins[i] != NULL; i++) {
        if (!strcmp(name, builtins[i])) {
            return true;
        }
    }
    return false;
}

static void run_builtin(int32_t argc, char** argv) {
    if (!strcmp("ls", argv[0])) {
        builtin_ls(argc, argv);
    } else if (!strcmp("cd", argv[0])) {
        if (builtin_cd(argc, argv) != NULL) {
            memset(cwd_cache, 0, MAX_PATH_LEN);
            strcpy(cwd_cache, final_path);
        }
    } else if (!strcmp("pwd", argv[0])) {
        builtin_pwd(argc, argv);
    } else if (!strcmp("ps", argv[0])) {
        builtin_ps(argc, argv);
    } else if (!strcmp("clear", argv[0])) {
        builtin_clear(argc, argv);
    } else if (!strcmp("mkdir", argv[0])) {
        builtin_mkdir(argc, argv);
    } else if (!strcmp("rmdir", argv[0])) {
        builtin_rmdir(argc, argv);
    } else if (!strcmp("rm", argv[0])) {
        builtin_rm(argc, argv);
    } else if (!strcmp("jobs", argv[0])) {
        builtin_jobs(argc, argv);
    } else if (!strcmp("fg", argv[0])) {
        builtin_fg(argc, argv);
    } else if (!strcmp("bg", argv[0])) {
        builtin_bg(argc, argv);
    } else if (!strcmp("kill", argv[0])) {
        builtin_kill(argc, argv);
    }
}

/* In a child: run the program argv names. Doesn't return. */
static void exec_program(char** argv) {
    if (!find_program(argv[0], final_path)) {
        if (strchr(argv[0], '/') != NULL) {
            dprintf(2, "sh: cannot access %s: No such file or directory\n", argv[0]);
        } else {
            dprintf(2, "sh: %s: command not found\n", argv[0]);
        }
        exit(-1);
    }
    argv[0] = final_path;
    if (!is_elf(final_path)) {
        dprintf(2, "sh: %s: is not a executable file\n", argv[0]);
        exit(-1);
    }
    execv(argv[0], (const char**)argv);
    dprintf(2, "sh: cannot execute %s\n", argv[0]);
    exit(-1);
}

/* In a child: point fd 0 and 1 at the command's < and > files. */
static bool redirect(struct stage* st) {
    char path[MAX_PATH_LEN];
    if (st->in != NULL) {
        make_clear_abs_path(st->in, path);
        int32_t fd = path[0] ? open(path, O_RDONLY) : -1;
        if (fd == -1) {
            dprintf(2, "sh: cannot open %s\n", st->in);
            return false;
        }
        dup2(fd, 0);
        close(fd);
    }
    if (st->out != NULL) {
        make_clear_abs_path(st->out, path);
        STAT info;
        bool exists = path[0] && stat(path, &info) == 0;
        if (exists && info.st_filetype != FT_REGULAR) {
            dprintf(2, "sh: %s is not a file\n", st->out);
            return false;
        }
        if (exists && !st->append) {    // > starts the file afresh
            unlink(path);
            exists = false;
        }
        int32_t fd = !path[0] ? -1 : exists ? open(path, O_WRONLY) : open(path, O_CREAT | O_WRONLY);
        if (fd == -1) {
            dprintf(2, "sh: cannot write %s\n", st->out);
            return false;
        }
        if (exists) {
            lseek(fd, 0, SEEK_END);
        }
        dup2(fd, 1);
        close(fd);
    }
    return true;
}

// ---------------------------------------------------------- job control --

/* With the console as stdin, the shell does job control: each pipeline
 * runs in a process group of its own (a job), and the console's foreground
 * group is the job the shell waits for, or else the shell itself. Ctrl-C
 * and Ctrl-Z reach the foreground job (SIGINT, SIGTSTP); a job started with
 * & or stopped runs on, or stays stopped, while the shell reads the next
 * command, and fg and bg continue it. Without the console (stdin a file or
 * a pipe), jobs are just the children, in the shell's group. */
static bool interactive;
static int32_t shell_pgid;

static void on_sigint(int sig UNUSED) {
    got_sigint = true;
}

#define MAX_JOBS 8

enum proc_state { P_RUNNING, P_STOPPED, P_DONE };

struct job {
    int32_t pgid;                   // 0: a free slot (job n is jobs[n - 1])
    int32_t nprocs;
    int32_t pids[MAX_STAGES];
    uint8_t state[MAX_STAGES];
    int32_t status;                 // how its last command ended
    int32_t stop_sig;               // what stopped it last
    bool notified;                  // that it stopped has been said
    char cmd[cmd_len];
};

static struct job jobs[MAX_JOBS];
static int32_t current_job;         // the '+' job, which fg and bg default to; 0: none

static enum proc_state job_state(struct job* j) {
    enum proc_state st = P_DONE;
    int32_t i;
    for (i = 0; i < j->nprocs; i++) {
        if (j->state[i] == P_RUNNING) {
            return P_RUNNING;
        }
        if (j->state[i] == P_STOPPED) {
            st = P_STOPPED;
        }
    }
    return st;
}

static void job_free(int32_t n) {
    jobs[n - 1].pgid = 0;
    if (current_job == n) {     // the newest job left becomes the current one
        current_job = 0;
        int32_t i;
        for (i = MAX_JOBS; i > 0; i--) {
            if (jobs[i - 1].pgid != 0) {
                current_job = i;
                break;
            }
        }
    }
}

/* The job process pid belongs to, after recording its new status; 0 if
 * none. A process already reaped doesn't count: its pid may be another's
 * now. */
static int32_t job_update(int32_t pid, int32_t status) {
    int32_t n, i;
    for (n = 1; n <= MAX_JOBS; n++) {
        struct job* j = &jobs[n - 1];
        for (i = 0; j->pgid != 0 && i < j->nprocs; i++) {
            if (j->pids[i] != pid || j->state[i] == P_DONE) {
                continue;
            }
            if (WIFSTOPPED(status)) {
                j->state[i] = P_STOPPED;
                j->stop_sig = WSTOPSIG(status);
            } else {
                j->state[i] = P_DONE;
                if (i == j->nprocs - 1) {
                    j->status = status;
                }
            }
            return n;
        }
    }
    return 0;
}

static void job_signal(struct job* j, int32_t sig) {
    if (interactive) {
        kill(-j->pgid, sig);
        return;
    }
    int32_t i;
    for (i = 0; i < j->nprocs; i++) {
        if (j->state[i] != P_DONE) {
            kill(j->pids[i], sig);
        }
    }
}

static void job_continue(int32_t n) {
    struct job* j = &jobs[n - 1];
    int32_t i;
    for (i = 0; i < j->nprocs; i++) {
        if (j->state[i] == P_STOPPED) {
            j->state[i] = P_RUNNING;
        }
    }
    j->notified = false;
    current_job = n;
    job_signal(j, SIGCONT);
}

// "[n]+  what<padding>cmd"
static void job_print(int32_t n, const char* what, const char* suffix) {
    char line[48];
    int32_t len = snprintf(line, sizeof(line), "[%d]%c  %s", n, n == current_job ? '+' : ' ', what);
    if (len > (int32_t)sizeof(line) - 1) {
        len = sizeof(line) - 1;
    }
    while (len < 30) {
        line[len++] = ' ';
    }
    line[len] = 0;
    printf("%s%s%s\n", line, jobs[n - 1].cmd, suffix);
}

static const char* how_it_ended(int32_t status, char* buf, int32_t size) {
    if (WIFSIGNALED(status)) {
        return strsignal(WTERMSIG(status));
    }
    if (WEXITSTATUS(status) == 0) {
        return "Done";
    }
    snprintf(buf, size, "Exit %d", (int8_t)WEXITSTATUS(status));
    return buf;
}

// collect what happened to the background jobs
static void collect_jobs(void) {
    int32_t pid, status;
    while ((pid = waitpid(-1, &status, WNOHANG | WUNTRACED)) > 0) {
        job_update(pid, status);
    }
}

/* Say which background jobs ended or stopped since the last time. Before
 * every prompt. */
static void report_jobs(void) {
    int32_t n;
    collect_jobs();
    for (n = 1; n <= MAX_JOBS; n++) {
        struct job* j = &jobs[n - 1];
        if (j->pgid == 0) {
            continue;
        }
        enum proc_state st = job_state(j);
        if (st == P_DONE) {
            char buf[16];
            job_print(n, how_it_ended(j->status, buf, sizeof(buf)), "");
            job_free(n);
        } else if (st == P_STOPPED && !j->notified) {
            job_print(n, strsignal(j->stop_sig), "");
            j->notified = true;
        }
    }
}

/* Wait until job n ends or stops. It's the foreground job (if
 * interactive, the console's foreground group is already its own). */
static void wait_job(int32_t n) {
    struct job* j = &jobs[n - 1];
    bool echoed = false;
    int32_t i;
    for (i = 0; i < j->nprocs; i++) {
        while (j->state[i] == P_RUNNING) {
            int32_t status;
            int32_t pid = waitpid(j->pids[i], &status, WUNTRACED);
            if (pid == -1) {
                if (got_sigint) {   // a SIGINT for the shell itself: keep waiting
                    got_sigint = false;
                    continue;
                }
                j->state[i] = P_DONE;   // not ours any more
                break;
            }
            job_update(pid, status);
            if (WIFSIGNALED(status)) {
                if (WTERMSIG(status) == SIGINT && !echoed) {
                    printf("^C\n");     // the console doesn't echo it
                    echoed = true;
                }
                printf("child_pid %d, %s\n", pid, strsignal(WTERMSIG(status)));
            } else if (WIFEXITED(status)) {
                printf("child_pid %d, status: %d\n", pid, (int8_t)WEXITSTATUS(status));
            }
        }
    }
    if (job_state(j) == P_STOPPED) {
        current_job = n;
        printf("%s\n", j->stop_sig == SIGTSTP ? "^Z" : "");
        job_print(n, strsignal(j->stop_sig), "");
        j->notified = true;
    } else {
        job_free(n);
    }
}

/* Run job n in the foreground: the console goes to it while the shell
 * waits, then back to the shell. */
static void foreground_job(int32_t n) {
    if (interactive) {
        tcsetpgrp(0, jobs[n - 1].pgid);
    }
    wait_job(n);
    if (interactive) {
        tcsetpgrp(0, shell_pgid);
    }
}

// a child of the shell gets the default actions back (exec keeps ignored ones)
static void default_signals(void) {
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
}

/* Take over the console if it's stdin. A shell started in the background
 * waits (stopped by SIGTTIN) until it is brought to the foreground; the
 * one init starts takes it from whatever has it (e.g. a job of the shell
 * before it). */
static void init_job_control(void) {
    int32_t foreground;
    while ((foreground = tcgetpgrp(0)) > 0 && foreground != getpgrp() && getppid() != 1) {
        kill(0, SIGTTIN);
    }
    interactive = foreground != -1;
    if (!interactive) {
        return;
    }
    signal(SIGTERM, SIG_IGN);   // kill 0 mustn't end it
    signal(SIGQUIT, SIG_IGN);
    signal(SIGTSTP, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
    struct sigaction act = {on_sigint, 0, 0, NULL};     // no SA_RESTART: it ends a read
    sigaction(SIGINT, &act, NULL);
    setpgid(0, 0);
    shell_pgid = getpid();
    tcsetpgrp(0, shell_pgid);
}

/* Run the n commands as a job, each in a child, stdout of one into stdin
 * of the next through a pipe. Wait for it, unless in the background. */
static void run_pipeline(int32_t n, bool background, const char* cmd) {
    int32_t job_n, prev_read = -1, i;
    for (job_n = 1; job_n <= MAX_JOBS && jobs[job_n - 1].pgid != 0; job_n++) {
    }
    if (job_n > MAX_JOBS) {
        dprintf(2, "sh: more than %d jobs\n", MAX_JOBS);
        return;
    }
    struct job* j = &jobs[job_n - 1];
    memset(j, 0, sizeof(*j));
    strcpy(j->cmd, cmd);
    for (i = 0; i < n; i++) {
        int32_t fds[2] = {-1, -1};
        if (i < n - 1 && pipe(fds) == -1) {
            dprintf(2, "sh: pipe failed\n");
            break;
        }
        int32_t pid = fork();
        if (pid < 0) {
            dprintf(2, "sh: fork failed\n");
            if (fds[0] != -1) {
                close(fds[0]);
                close(fds[1]);
            }
            break;
        }
        if (pid == 0) {
            if (interactive) {  // both sides do this, so it's done before either goes on
                int32_t pgid = j->pgid != 0 ? j->pgid : getpid();
                setpgid(0, pgid);
                if (!background) {
                    tcsetpgrp(0, pgid);
                }
                default_signals();
            }
            if (prev_read != -1) {
                dup2(prev_read, 0);
                close(prev_read);
            }
            if (fds[1] != -1) {
                dup2(fds[1], 1);
                close(fds[0]);
                close(fds[1]);
            }
            if (!redirect(&stages[i])) {
                exit(-1);
            }
            if (!strcmp(stages[i].argv[0], "fg") || !strcmp(stages[i].argv[0], "bg")) {
                dprintf(2, "sh: %s: only on its own\n", stages[i].argv[0]);
                exit(1);    // the jobs are the shell's children, not this one's
            }
            if (is_builtin(stages[i].argv[0])) {
                run_builtin(stages[i].argc, stages[i].argv);
                exit(0);
            }
            exec_program(stages[i].argv);
        }
        if (j->pgid == 0) {
            j->pgid = interactive ? pid : shell_pgid != 0 ? shell_pgid : getpgrp();
        }
        if (interactive) {
            setpgid(pid, j->pgid);
        }
        j->pids[j->nprocs] = pid;
        j->state[j->nprocs] = P_RUNNING;
        j->nprocs++;
        // the shell keeps no pipe ends: only the children use them
        if (prev_read != -1) {
            close(prev_read);
        }
        if (fds[1] != -1) {
            close(fds[1]);
        }
        prev_read = fds[0];
    }
    if (prev_read != -1) {
        close(prev_read);
    }
    if (j->nprocs == 0) {
        j->pgid = 0;
        return;
    }
    if (background) {
        current_job = job_n;
        printf("[%d] %d\n", job_n, j->pids[j->nprocs - 1]);
        return;
    }
    foreground_job(job_n);
}

/* The job a fg/bg/kill argument names: %n or n, or the current job; 0
 * if none, or it has ended (the next prompt says how). */
static int32_t job_arg(const char* who, const char* arg) {
    collect_jobs();     // what each is doing now
    int32_t n = current_job;
    if (arg != NULL) {
        n = atoi(arg[0] == '%' ? arg + 1 : arg);
    }
    const char* name = arg != NULL ? arg : "current";
    if (n < 1 || n > MAX_JOBS || jobs[n - 1].pgid == 0) {
        dprintf(2, "%s: %s: no such job\n", who, name);
        return 0;
    }
    if (job_state(&jobs[n - 1]) == P_DONE) {
        dprintf(2, "%s: %s: job has ended\n", who, name);
        return 0;
    }
    return n;
}

static void builtin_jobs(uint32_t argc UNUSED, char** argv UNUSED) {
    int32_t n;
    collect_jobs();
    for (n = 1; n <= MAX_JOBS; n++) {
        struct job* j = &jobs[n - 1];
        if (j->pgid == 0) {
            continue;
        }
        enum proc_state st = job_state(j);
        if (st == P_RUNNING) {
            job_print(n, "Running", " &");
        } else if (st == P_STOPPED) {
            job_print(n, strsignal(j->stop_sig), "");
            j->notified = true;
        } else {
            char buf[16];
            job_print(n, how_it_ended(j->status, buf, sizeof(buf)), "");
            job_free(n);
        }
    }
}

static void builtin_fg(uint32_t argc, char** argv) {
    int32_t n = job_arg("fg", argc > 1 ? argv[1] : NULL);
    if (n == 0) {
        return;
    }
    if (interactive) {  // before it runs: it may read the console at once
        tcsetpgrp(0, jobs[n - 1].pgid);
    }
    printf("%s\n", jobs[n - 1].cmd);
    job_continue(n);
    foreground_job(n);
}

static void builtin_bg(uint32_t argc, char** argv) {
    int32_t n = job_arg("bg", argc > 1 ? argv[1] : NULL);
    if (n == 0) {
        return;
    }
    job_continue(n);
    job_print(n, "Running", " &");
}

// [-]digits
static bool is_number(const char* s) {
    if (*s == '-') {
        s++;
    }
    if (*s == 0) {
        return false;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9') {
            return false;
        }
    }
    return true;
}

/* kill [-SIG] pid|%job ...: SIG a name (INT, SIGINT) or number, TERM by
 * default; a negative pid is a process group. kill -l lists the signals. */
static void builtin_kill(uint32_t argc, char** argv) {
    int32_t sig = SIGTERM;
    uint32_t i = 1;
    if (argc > 1 && !strcmp(argv[1], "-l")) {
        for (sig = 1; sig < NSIG; sig++) {
            if (signame(sig) != NULL) {
                printf("%d) SIG%s\n", sig, signame(sig));
            }
        }
        return;
    }
    if (argc > 1 && argv[1][0] == '-') {
        const char* name = argv[1] + 1;
        sig = name[0] >= '0' && name[0] <= '9' ? atoi(name) : signum(name);
        if (sig <= 0 || sig >= NSIG) {
            dprintf(2, "kill: %s: invalid signal\n", name);
            return;
        }
        i = 2;
    }
    if (i == argc) {
        dprintf(2, "usage: kill [-SIG] pid|%%job ...\n");
        return;
    }
    for (; i < argc; i++) {
        if (argv[i][0] == '%') {
            int32_t n = job_arg("kill", argv[i]);
            if (n == 0) {
                continue;
            }
            job_signal(&jobs[n - 1], sig);
            // a stopped job only acts on it once continued (SIGKILL needs no help)
            if (job_state(&jobs[n - 1]) == P_STOPPED && sig != SIGKILL && sig != SIGSTOP
                    && sig != SIGTSTP && sig != SIGTTIN && sig != SIGTTOU) {
                job_continue(n);
            }
        } else if (!is_number(argv[i])) {
            dprintf(2, "kill: %s: not a pid or %%job\n", argv[i]);
        } else if (kill(atoi(argv[i]), sig) == -1) {
            dprintf(2, "kill: (%s): no such process\n", argv[i]);
        }
    }
}

// the command line without a trailing & and spaces, for the job list
static void job_command(const char* line, char* out) {
    int32_t len = strlen(line);
    while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '&')) {
        len--;
    }
    memcpy(out, line, len);
    out[len] = 0;
}

int main(void) {
    // a restarted shell starts in / again: clear what the last one left here
    memset(cwd_cache, 0, sizeof(cwd_cache));
    cwd_cache[0] = '/';
    init_job_control();
    while (1) {
        report_jobs();
        print_prompt();
        memset(cmd_line, 0, cmd_len);
        memset(final_path, 0, MAX_PATH_LEN);
        if (!readline(cmd_line, cmd_len)) {
            exit(0);    // init starts a new shell if this was the console's
        }
        if (cmd_line[0] == 0) {
            continue;
        }
        int32_t ntokens = tokenize(cmd_line);
        if (ntokens == -1) {
            dprintf(2, "sh: more than %d words\n", MAX_TOKENS);
            continue;
        }
        bool background = ntokens > 0 && !strcmp(tokens[ntokens - 1], "&");
        if (background) {
            ntokens--;
        }
        if (ntokens == 0) {    // only spaces
            if (background) {
                dprintf(2, "sh: syntax error: & needs a command\n");
            }
            continue;
        }
        int32_t nstages = parse_pipeline(ntokens);
        if (nstages == -1) {
            continue;
        }
        struct stage* st = &stages[0];
        if (nstages == 1 && !background && st->in == NULL && st->out == NULL
                && is_builtin(st->argv[0])) {
            run_builtin(st->argc, st->argv);    // in the shell: cd must change its directory
        } else {
            char cmd[cmd_len];
            job_command(cmd_line, cmd);
            run_pipeline(nstages, background, cmd);
        }
    }
}


/* The program a command names: a path if the name has a '/', else the
 * first PATH directory holding a file of that name. Its absolute path goes
 * to out (MAX_PATH_LEN bytes); false if there is no such file. */
static bool find_program(const char* name, char* out) {
    STAT st;
    if (strchr(name, '/') != NULL) {
        make_clear_abs_path((char*)name, out);
        return out[0] != 0 && stat(out, &st) == 0;
    }
    const char* dir = PATH;
    while (*dir) {
        const char* end = strchr(dir, ':');
        int len = end ? end - dir : (int)strlen(dir);
        if (len + 1 + strlen(name) < MAX_PATH_LEN) {    // dir/name and the NUL
            memcpy(out, dir, len);
            out[len] = '/';
            strcpy(out + len + 1, name);
            if (stat(out, &st) == 0 && st.st_filetype == FT_REGULAR) {
                return true;
            }
        }
        dir += len + (end ? 1 : 0);
    }
    return false;
}

// TODO : buf length check
// parse .. and . of old_abs_path to real_path, and store to new_abs_path
static void wash_path( char* old_abs_path, char* new_abs_path ) {
    ASSERT( old_abs_path[ 0 ] == '/' );
    char name[ MAX_FILE_NAME_LEN ] = {0};
    char* sub_path = old_abs_path;
    sub_path = path_parse( sub_path, name );
    if ( name[ 0 ] == 0 ) {  // only / dir
        new_abs_path[ 0 ] = '/';
        new_abs_path[ 1 ] = 0;
        return;
    }
    new_abs_path[ 0 ] = 0;  // clear buf
    strcat( new_abs_path, "/" );
    while ( name[ 0 ] ) {
        // .. dir
        if ( !strcmp( "..", name ) ) {
            char* slash_ptr = strrchr( new_abs_path, '/' );
            if ( slash_ptr != new_abs_path ) {
                *slash_ptr = 0;
            } else {
                // reach top / dir , add 0 to str end
                *( slash_ptr + 1 ) = 0;
            }
        } else if ( strcmp( ".", name ) ) {       // strcat current name to path
            if ( strcmp( new_abs_path, "/" ) ) {  // avoid // case
                strcat( new_abs_path, "/" );
            }
            strcat( new_abs_path, name );
        }

        memset( name, 0, MAX_FILE_NAME_LEN );
        if ( sub_path ) {
            sub_path = path_parse( sub_path, name );
        }
    }
}

// parse to absolute path without . or .. , store to final_path
// TODO : path buf length ensure MAX_PATH_LEN
// true if every component of path fits in a directory entry
static bool components_fit( const char* path ) {
    uint32_t len = 0;
    for ( ; *path; path++ ) {
        len = ( *path == '/' ) ? 0 : len + 1;
        if ( len > MAX_FILE_NAME_LEN - 1 ) {
            return false;
        }
    }
    return true;
}

static void make_clear_abs_path( char* path, char* final_path ) {
    char abs_path[ MAX_PATH_LEN ] = {0};
    // judge whether abs path
    if ( path[ 0 ] != '/' ) {
        // strcat to make abs path
        memset( abs_path, 0, MAX_PATH_LEN );
        if ( getcwd( abs_path, MAX_PATH_LEN ) != NULL ) {
            if ( !( ( abs_path[ 0 ] == '/' ) && ( abs_path[ 1 ] == 0 ) ) ) {  // not root dir
                strcat( abs_path, "/" );
            }
        }
    }
    if ( strlen( abs_path ) + strlen( path ) >= MAX_PATH_LEN ) {
        final_path[ 0 ] = 0;    // too long: syscalls reject the empty path
        return;
    }
    strcat( abs_path, path );
    // path_parse cuts long names, so wash_path would turn a too-long name
    // into a different, valid one. Leave such a path alone for the kernel
    // to reject.
    if ( !components_fit( abs_path ) ) {
        strcpy( final_path, abs_path );
        return;
    }
    wash_path( abs_path, final_path );
}

static void builtin_pwd( uint32_t argc, char** argv UNUSED ) {
    if ( argc != 1 ) {
        printf( "pwd: no argument support!\n" );
        return;
    } else {
        if ( NULL != getcwd( final_path, MAX_PATH_LEN ) ) {
            printf( "%s\n", final_path );
        } else {
            printf( "pwd: get current work directory failed.\n" );
        }
    }
}

static char* builtin_cd( uint32_t argc, char** argv ) {
    if ( argc > 2 ) {
        printf( "cd: only support 1 argument!\n" );
        return NULL;
    }

    // if cd without arg, turn to root dir
    if ( argc == 1 ) {
        final_path[ 0 ] = '/';
        final_path[ 1 ] = 0;
    } else {
        make_clear_abs_path( argv[ 1 ], final_path );
    }

    if ( chdir( final_path ) == -1 ) {
        printf( "cd: no such directory %s\n", final_path );
        return NULL;
    }
    return final_path;
}

/* ls命令的内建函数 */
static void builtin_ls( uint32_t argc, char** argv ) {
    char* pathname = NULL;
    STAT file_stat;
    memset( &file_stat, 0, sizeof( STAT ) );
    bool long_info = false;
    uint32_t arg_path_nr = 0;
    uint32_t arg_idx = 1;  // argv[0] is ls cmd
    while ( arg_idx < argc ) {
        if ( argv[ arg_idx ][ 0 ] == '-' ) {           // options start with -
            // now support -h -l
            if ( !strcmp( "-l", argv[ arg_idx ] ) ) {  // -l option
                long_info = true;
            } else if ( !strcmp( "-h", argv[ arg_idx ] ) ) {  // -h option
                printf( "usage: -l list all infomation about the file.\n-h for help\nlist all files in the current dirctory if no option\n" );
                return;
            } else {  //
                printf( "ls: invalid option %s\nTry 'ls -h' for more information.\n", argv[ arg_idx ] );
                return;
            }
        } else {  // path arg
            if ( arg_path_nr == 0 ) {
                pathname = argv[ arg_idx ];
                arg_path_nr = 1;
            } else {
                printf( "ls: only support one path\n" );
                return;
            }
        }
        arg_idx++;
    }

    if ( pathname == NULL ) {  // default set current path as arg
        if ( NULL != getcwd( final_path, MAX_PATH_LEN ) ) {
            pathname = final_path;
        } else {
            printf( "ls: getcwd for default path failed\n" );
            return;
        }
    } else {
        make_clear_abs_path( pathname, final_path );
        pathname = final_path;
    }

    if ( stat( pathname, &file_stat ) == -1 ) {
        printf( "ls: cannot access %s: No such file or directory\n", pathname );
        return;
    }
    if ( file_stat.st_filetype == FT_DIRECTORY ) {
        PDIR dir = opendir( pathname );
        PDIR_ENTRY dir_e = NULL;
        if ( dir == NULL ) {
            printf( "ls: cannot open directory %s\n", pathname );
            return;
        }
        char sub_pathname[ MAX_PATH_LEN ] = {0};
        uint32_t pathname_len = strlen( pathname );
        uint32_t last_char_idx = pathname_len - 1;
        memcpy( sub_pathname, pathname, pathname_len );
        if ( sub_pathname[ last_char_idx ] != '/' ) {
            sub_pathname[ pathname_len ] = '/';
            pathname_len++;
        }
        rewinddir( dir );
        if ( long_info ) {
            char ftype;
            printf( "total: %d\n", file_stat.st_size );
            printf( "Type\tNo.\tSize\tName\n" );
            while ( ( dir_e = readdir( dir ) ) ) {
                ftype = 'd';
                if ( dir_e->f_type == FT_REGULAR ) {
                    ftype = '-';
                }
                sub_pathname[ pathname_len ] = 0;
                strcat( sub_pathname, dir_e->filename );
                memset( &file_stat, 0, sizeof( STAT ) );
                if ( stat( sub_pathname, &file_stat ) == -1 ) {
                    printf( "ls: cannot access %s: No such file or directory\n", dir_e->filename );
                    return;
                }
                printf( "%c\t%d\t%d\t", ftype, dir_e->i_no, file_stat.st_size );
                if ( dir_e->f_type == FT_DIRECTORY ) {
                    printf( C_LBLUE );
                    printf( "%s\n", dir_e->filename );
                    printf( C_RESET );
                } else if ( is_elf(sub_pathname) ) {
                    printf( C_LGREEN );
                    printf( "%s\n", dir_e->filename );
                    printf( C_RESET );
                } else {
                    printf( "%s\n", dir_e->filename );
                }
            }
        } else {
            while ( ( dir_e = readdir( dir ) ) ) {
                sub_pathname[ pathname_len ] = 0;
                strcat( sub_pathname, dir_e->filename );
                if ( dir_e->f_type == FT_DIRECTORY ) {
                    printf( C_LBLUE );
                    printf( "%s", dir_e->filename );
                    printf( C_RESET );
                } else if ( is_elf(sub_pathname) ) {
                    printf( C_LGREEN );
                    printf( "%s", dir_e->filename );
                    printf( C_RESET );
                } else {
                    printf( "%s", dir_e->filename );
                }
                putchar( ' ' );
            }
            putchar( '\n' );
        }
        closedir( dir );
    } else {
        if ( long_info ) {
            printf( "Type\tNo.\tSize\tName\n" );
            printf( "-\t%d\t%d\t", file_stat.st_ino, file_stat.st_size );
            if ( is_elf(pathname) ) {
                printf( C_LGREEN );
                printf( "%s\n", pathname );
                printf( C_RESET );
            } else {
                printf( "%s\n", pathname );
            }
        } else {
            if ( is_elf(pathname) ) {
                printf( C_LGREEN );
                printf( "%s\n", pathname );
                printf( C_RESET );
            } else {
                printf( "%s\n", pathname );
            }
        }
    }
}

static void builtin_ps( uint32_t argc, char** argv UNUSED ) {
    if ( argc != 1 ) {
        printf( "ps: no argument support!\n" );
        return;
    }
    ps();
}

static void builtin_clear( uint32_t argc, char** argv UNUSED ) {
    if ( argc != 1 ) {
        printf( "clear: no argument support!\n" );
        return;
    }
    clear();
}

static int32_t builtin_mkdir( uint32_t argc, char** argv ) {
    int32_t ret = -1;
    if ( argc != 2 ) {
        printf( "mkdir: only support 1 argument!\n" );
    } else {
        make_clear_abs_path( argv[ 1 ], final_path );
        if ( strcmp( "/", final_path ) ) {
            if ( mkdir( final_path ) == 0 ) {
                ret = 0;
            } else {
                printf( "mkdir: create directory %s failed.\n", argv[ 1 ] );
            }
        } else {
            printf( "mkdir: Cannot create root dir. dir exists" );
        }
    }
    return ret;
}

static int32_t builtin_rmdir( uint32_t argc, char** argv ) {
    int32_t ret = -1;
    if ( argc != 2 ) {
        printf( "rmdir: only support 1 argument!\n" );
    } else {
        make_clear_abs_path( argv[ 1 ], final_path );
        if ( strcmp( "/", final_path ) ) {
            if ( rmdir( final_path ) == 0 ) {
                ret = 0;
            } else {
                printf( "rmdir: remove %s failed.\n", argv[ 1 ] );
            }
        } else {
            printf( "rmdir: Cannot remove %s dir.\n", argv[ 1 ] );
        }
    }
    return ret;
}

static int32_t builtin_rm( uint32_t argc, char** argv ) {
    int32_t ret = -1;
    if ( argc != 2 ) {
        printf( "rm: only support 1 argument!\n" );
    } else {
        make_clear_abs_path( argv[ 1 ], final_path );

        if ( strcmp( "/", final_path ) ) {
            if ( unlink( final_path ) == 0 ) {
                ret = 0;
            } else {
                printf( "rm: delete %s failed.\n", argv[ 1 ] );
            }
        }
    }
    return ret;
}