#include <stdint.h>
#include <system.h>
#include <fs/fs.h>
#include <fs/dir.h>
#include <fs/file.h>
#include <lib/user/assert.h>  // the shell runs in ring 3: no kernel PANIC/ASSERT
#include <lib/printk.h>
#include <lib/exec.h>
#include <kernel/shell.h>
#include <lib/user/syscall.h>

static char cmd_line[cmd_len] = {0};
char* argv[MAX_ARG_NR];

char cwd_cache[MAX_PATH_LEN] = {0};   // must hold any final_path, see builtin_cd
char final_path[MAX_PATH_LEN] = {0};  // path buffer

void print_prompt(void) {
    settextcolor(GREEN, BLACK);
    printf("dyf");
    settextcolor(WHITE, BLACK);
    printf("@");
    settextcolor(CYAN, BLACK);
    printf("localhost");
    settextcolor(WHITE, BLACK);
    printf(":");
    settextcolor(MAGENTA, BLACK);
    printf("%s", cwd_cache);
    settextcolor(RED, BLACK);
    printf(" >> ");
    settextcolor(WHITE, BLACK);
}

#define KEY_CTRL_C 255    // TTY_INT from the keyboard driver

/* Read one line into buf (at most count - 1 chars, NUL-terminated).
 * Ctrl-L redraws, Ctrl-U clears the line, Ctrl-C drops it. */
void readline(char* buf, int32_t count) {
    ASSERT(buf != NULL && count > 0);
    char* pos = buf;
    while (read(FD_STDIN, pos, 1) != -1) {
        switch ((uint8_t)*pos) {
        case '\n':
        case '\r':
            *pos = 0;
            putchar('\n');
            return;
        case '\b':
            if (pos > buf) {    // nothing to erase at the start of the line
                --pos;
                putchar('\b');
            }
            break;

        case 'l' - 'a':
            *pos = 0;
            clear();            // syscall: ring 3 can't drive the VGA ports
            print_prompt();
            printf("%s", buf);
            break;
        case 'u' - 'a':
            *pos = 0;
            while (pos > buf) {
                putchar('\b');
                *--pos = 0;
            }
            break;
        case KEY_CTRL_C:
            printf("^C\n");
            buf[0] = 0;
            return;
        default:
            if (pos - buf >= count - 1) {   // full: keep room for the NUL
                break;
            }
            putchar(*pos);
            pos++;
        }
    }
    *pos = 0;
}

// parse cmd_str with token ( split word ), save pointers to argv table
int32_t cmd_parse( char* cmd_str, char** argv, char token ) {
    ASSERT( cmd_str != NULL );
    int32_t arg_idx = 0;
    while ( arg_idx < MAX_ARG_NR ) {
        argv[ arg_idx ] = NULL;
        arg_idx++;
    }
    char* next = cmd_str;
    int32_t argc = 0;
    while ( *next ) {
        // strip token
        while ( *next == token ) {
            next++;
        }
        if ( *next == 0 ) {
            break;
        }
        // keep argv[MAX_ARG_NR - 1] for the NULL that ends argv (execv)
        if ( argc >= MAX_ARG_NR - 1 ) {
            return -1;
        }
        argv[ argc ] = next;

        // find next token pos
        while ( *next && *next != token ) {
            next++;
        }

        // set token as 0 to close the last word string
        if ( *next ) {
            *next++ = 0;
        }
        argc++;
    }
    return argc;
}

int32_t argc = -1;

void my_shell(void) {
    // a restarted shell starts in / again: clear what the last one left here
    memset(cwd_cache, 0, sizeof(cwd_cache));
    cwd_cache[0] = '/';
    while (1) {
        print_prompt();
        memset(cmd_line, 0, cmd_len);
        memset(final_path, 0, MAX_PATH_LEN);
        readline(cmd_line, cmd_len);
        if (cmd_line[0] == 0) {
            continue;
        }
        argc = -1;
        argc = cmd_parse(cmd_line, argv, ' ');
        if (argc == -1) {
            printf("num of arguments exceed %d\n", MAX_ARG_NR - 1);
            continue;
        }
        if (argc == 0) {    // only spaces
            continue;
        }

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
        } else {
            int32_t pid = fork();
            if (pid < 0) {
                printf("my_shell: fork failed\n");
            } else if (pid) {
                /* parent process */
                int32_t status;
                int32_t child_pid = wait(&status);
                if (child_pid == -1) {
                    printf("my_shell: wait failed\n");
                    continue;
                }
                printf("child_pid %d, status: %d\n", child_pid, status);
            } else {
                make_clear_abs_path(argv[0], final_path);
                argv[0] = final_path;
                /* Check if file exist */
                STAT file_stat;
                memset(&file_stat, 0, sizeof(STAT));
                if (stat(argv[0], &file_stat) == -1) {
                    printf("my_shell: cannot access %s: No such file or directory\n", argv[0]);
                    exit(-1);
                } else {
                    if (!is_elf(final_path)) {
                        printf("my_shell: %s: is not a executable file\n", argv[0]);
                        exit(-1);
                    }
                    execv(argv[0], (const char**)argv);
                    printf("my_shell: cannot execute %s\n", argv[0]);
                    exit(-1);
                }
            }
#if 0
            printf("Command not found\n");
#endif
        }
    }
}


// TODO : buf length check
// parse .. and . of old_abs_path to real_path, and store to new_abs_path
void wash_path( char* old_abs_path, char* new_abs_path ) {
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

void make_clear_abs_path( char* path, char* final_path ) {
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

void builtin_pwd( uint32_t argc, char** argv UNUSED ) {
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

char* builtin_cd( uint32_t argc, char** argv ) {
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
void builtin_ls( uint32_t argc, char** argv ) {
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
                    settextcolor( LIGHT_BLUE, BLACK );
                    printf( "%s\n", dir_e->filename );
                    settextcolor( WHITE, BLACK );
                } else if ( is_elf(sub_pathname) ) {
                    settextcolor( LIGHT_GREEN, BLACK );
                    printf( "%s\n", dir_e->filename );
                    settextcolor( WHITE, BLACK );
                } else {
                    printf( "%s\n", dir_e->filename );
                }
            }
        } else {
            while ( ( dir_e = readdir( dir ) ) ) {
                sub_pathname[ pathname_len ] = 0;
                strcat( sub_pathname, dir_e->filename );
                if ( dir_e->f_type == FT_DIRECTORY ) {
                    settextcolor( LIGHT_BLUE, BLACK );
                    printf( "%s", dir_e->filename );
                    settextcolor( WHITE, BLACK );
                } else if ( is_elf(sub_pathname) ) {
                    settextcolor( LIGHT_GREEN, BLACK );
                    printf( "%s", dir_e->filename );
                    settextcolor( WHITE, BLACK );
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
                settextcolor( LIGHT_GREEN, BLACK );
                printf( "%s\n", pathname );
                settextcolor( WHITE, BLACK );
            } else {
                printf( "%s\n", pathname );
            }
        } else {
            if ( is_elf(pathname) ) {
                settextcolor( LIGHT_GREEN, BLACK );
                printf( "%s\n", pathname );
                settextcolor( WHITE, BLACK );
            } else {
                printf( "%s\n", pathname );
            }
        }
    }
}

void builtin_ps( uint32_t argc, char** argv UNUSED ) {
    if ( argc != 1 ) {
        printf( "ps: no argument support!\n" );
        return;
    }
    ps();
}

void builtin_clear( uint32_t argc, char** argv UNUSED ) {
    if ( argc != 1 ) {
        printf( "clear: no argument support!\n" );
        return;
    }
    clear();
}

int32_t builtin_mkdir( uint32_t argc, char** argv ) {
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

int32_t builtin_rmdir( uint32_t argc, char** argv ) {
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

int32_t builtin_rm( uint32_t argc, char** argv ) {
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