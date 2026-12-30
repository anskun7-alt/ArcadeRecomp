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
/* the clipboard (a test keeps one of its own in the file NGL_TEST_CLIPBOARD: the person's is left alone) */
int plat_clipboard_set(const char *text);
char *plat_clipboard_get(void);   /* SDL_free it */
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
    PLAT_QUIET = 32,        /* Windows: it gives way to everything else that runs */
    PLAT_ERR_NULL = 16,     /* Windows, with an output of its own: what the program says of errors goes nowhere */
};
plat_proc *plat_spawn(const char *const *argv, const char *log, int flags);  /* log: stdout+stderr file */
/* For the next plat_spawn on this thread only: these "NAME=value" words (NULL ends them) are set in the program's
   environment. The launcher's own stays as it is. For a program that would write into the player's profile otherwise. */
void plat_spawn_env(const char *const *words);
int  plat_poll(plat_proc *p, int *code);       /* 1 = finished (code set), 0 = running */
int  plat_wait(plat_proc *p, int *code);
void plat_stop(plat_proc *p);                  /* ends the process (and its group / children) */
void plat_free(plat_proc *p);
const char *plat_spawn_error(void);
long plat_pid(void);                           /* this program's own */
bool plat_pid_alive(long pid);                 /* a process with this id is running */           /* why the last plat_spawn/plat_capture failed */
#ifdef _WIN32
bool plat_game_has_foreground(plat_proc *p);   /* transfer focus from this process if the game window is visible */
void plat_steady(plat_proc *p);                /* a game that must keep its time also when none of its windows is seen (NULL: this program) */
void plat_close(plat_proc *p);                 /* asks its windows to close, as their X does */
void plat_dress(plat_proc *p, const char *title);   /* its windows get this title and our logo, if they are another program's */
bool plat_game_in_front(plat_proc *p);         /* only asks: a window of it, or of a program it started */
unsigned long plat_proc_id(const plat_proc *p);   /* Windows' number of it */
#endif
/* Windows focus handoff back to the library (issue #40): the library names its window for the game it starts;
   the game, while it is still the foreground process, shows and activates that window before it closes its
   own (to_library), or lets any process take the foreground (restart). No-ops elsewhere. */
void plat_note_library_window(void *native_window);
void plat_focus_before_close(bool to_library);
/* runs argv and returns its stdout (malloc'd, NUL-terminated; stderr discarded), NULL on failure */
char *plat_capture(const char *const *argv);
/* the same, and never with what the program says of errors in it (on Windows plat_capture has that in it) */
char *plat_capture_out(const char *const *argv);
/* the same, but only the first `most` bytes of it (malloc'd, not ended with a NUL; *got: how many there are). The
   program is ended when it has said that much: for one that would unpack a whole disc to show how it begins.
   stop (may be NULL): asked again and again while waiting; true ends the program and the waiting */
char *plat_capture_some(const char *const *argv, size_t most, size_t *got, bool (*stop)(void));

#ifdef __cplusplus
}
#endif
