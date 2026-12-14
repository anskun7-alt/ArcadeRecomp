/* Operating system layer: the few things Linux and Windows do differently (processes, libraries, paths).
 * POSIX implementation for Linux, Win32 for Windows (MinGW). Paths use '/' on both; Windows accepts it.
 *
 * Windows is portable: plat_init() points the XDG folders, HOME's data and the temporary folder to
 * <exe folder>/user/..., so settings, saves, caches and temporary files stay next to the .exe. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

void plat_init(void);                          /* first thing in main() */
const char *plat_exe_path(void);               /* absolute path of the running executable */
const char *plat_exe_dir(void);                /* its folder, without a trailing '/' */
int  plat_mkdir(const char *path);             /* one level; 0 or -1 (also if it exists) */
int  plat_rename(const char *from, const char *to);   /* replaces an existing target */
bool plat_realpath(const char *path, char *out, size_t n);
long long plat_mem_total(void);                /* bytes of physical memory, 0 = unknown */
FILE *plat_fopen(const char *path, const char *mode);   /* UTF-8 path (Windows: _wfopen) */
uint64_t plat_file_write_time(FILE *file);     /* high-resolution timestamp for ordering files, 0 on error */
int  plat_setenv(const char *name, const char *value);
int  plat_unsetenv(const char *name);
const char *plat_strcasestr(const char *hay, const char *needle);
void plat_sleep_us(long us);
void plat_drives(char out[32]);                /* Windows: drive letters ("CDE"), elsewhere "" */

/* shared libraries */
void *plat_dlopen(const char *path);
void *plat_dlsym(void *lib, const char *name);
const char *plat_dlerror(void);

/* processes. argv[0] is the program (a path, or a name looked up in PATH). */
typedef struct plat_proc plat_proc;
enum {
    PLAT_OUT_NULL = 1,      /* stdout and stderr to the null device (log == NULL) */
    PLAT_DETACH   = 2,      /* own session / process group: survives the parent, can be stopped as a group */
    PLAT_NO_WINDOW = 4,     /* Windows: no console window for console programs */
    PLAT_GAME_WINDOW = 8,   /* Windows: let a game started by the foreground launcher activate its window */
};
plat_proc *plat_spawn(const char *const *argv, const char *log, int flags);  /* log: stdout+stderr file */
int  plat_poll(plat_proc *p, int *code);       /* 1 = finished (code set), 0 = running */
int  plat_wait(plat_proc *p, int *code);
void plat_stop(plat_proc *p);                  /* ends the process (and its group / children) */
void plat_free(plat_proc *p);
const char *plat_spawn_error(void);
bool plat_pid_alive(long pid);                 /* a process with this id is running */           /* why the last plat_spawn/plat_capture failed */
#ifdef _WIN32
bool plat_game_has_foreground(plat_proc *p);   /* transfer focus from this process if the game window is visible */
#endif
/* Windows focus handoff back to the library (issue #40): the library names its window for the game it starts;
   the game, while it is still the foreground process, shows and activates that window before it closes its
   own (to_library), or lets any process take the foreground (restart). No-ops elsewhere. */
void plat_note_library_window(void *native_window);
void plat_focus_before_close(bool to_library);
/* runs argv and returns its stdout (malloc'd, NUL-terminated; stderr discarded), NULL on failure */
char *plat_capture(const char *const *argv);

#ifdef __cplusplus
}
#endif
