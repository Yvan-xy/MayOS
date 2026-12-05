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
 * Ctrl-L redraws, Ctrl-U clears the line, Ctrl-C drops it. Returns false
 * at the end of the input: stdin is a file or pipe that ran out, or
 * Ctrl-D was typed on an empty line. */
static bool readline(char* buf, int32_t count) {
    ASSERT(buf != NULL && count > 0);
    char* pos = buf;
    int32_t n;
    while ((n = read(FD_STDIN, pos, 1)) != -1) {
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
    return !strcmp(t, "|") || !strcmp(t, "<") || !strcmp(t, ">") || !strcmp(t, ">>");
}

/* Split line into words and the operators | < > >> (which need no spaces
 * around them). Returns how many, -1 if too many. */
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
        if (*line == '|' || *line == '<' || *line == '>') {
            *out++ = *line;
            if (line[0] == '>' && line[1] == '>') {
                *out++ = *++line;
            }
            line++;
        } else {
            while (*line && *line != ' ' && *line != '|' && *line != '<' && *line != '>') {
                *out++ = *line++;
            }
        }
        *out++ = 0;
    }
    return n;
}

/* Group the tokens into the commands of a pipeline: how many, or -1 after
 * saying what's wrong. */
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
        "ls", "cd", "pwd", "ps", "clear", "mkdir", "rmdir", "rm", NULL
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

/* Run the n commands, each in a child, stdout of one into stdin of the
 * next through a pipe, and wait for all of them. */
static void run_pipeline(int32_t n) {
    int32_t prev_read = -1, started = 0, i;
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
            if (is_builtin(stages[i].argv[0])) {
                run_builtin(stages[i].argc, stages[i].argv);
                exit(0);
            }
            exec_program(stages[i].argv);
        }
        // the shell keeps no pipe ends: only the children use them
        if (prev_read != -1) {
            close(prev_read);
        }
        if (fds[1] != -1) {
            close(fds[1]);
        }
        prev_read = fds[0];
        started++;
    }
    if (prev_read != -1) {
        close(prev_read);
    }
    while (started-- > 0) {
        int32_t status;
        int32_t child_pid = wait(&status);
        if (child_pid == -1) {
            dprintf(2, "sh: wait failed\n");
            break;
        }
        if (WIFSIGNALED(status)) {
            printf("child_pid %d, %s\n", child_pid, strsignal(WTERMSIG(status)));
        } else {
            printf("child_pid %d, status: %d\n", child_pid, (int8_t)WEXITSTATUS(status));
        }
    }
}

int main(void) {
    // a restarted shell starts in / again: clear what the last one left here
    memset(cwd_cache, 0, sizeof(cwd_cache));
    cwd_cache[0] = '/';
    while (1) {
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
        if (ntokens == 0) {    // only spaces
            continue;
        }
        int32_t nstages = parse_pipeline(ntokens);
        if (nstages == -1) {
            continue;
        }
        struct stage* st = &stages[0];
        if (nstages == 1 && st->in == NULL && st->out == NULL && is_builtin(st->argv[0])) {
            run_builtin(st->argc, st->argv);    // in the shell: cd must change its directory
        } else {
            run_pipeline(nstages);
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