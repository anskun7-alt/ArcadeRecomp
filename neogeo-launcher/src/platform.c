/* Operating system layer (see platform.h). */
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>

#ifdef _WIN32
/* ======================================= Windows ======================================= */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <mmsystem.h>

static char s_exe[MAX_PATH * 4], s_dir[MAX_PATH * 4];

static void slashes(char *p) { for (; *p; p++) if (*p == '\\') *p = '/'; }

/* UTF-8 <-> UTF-16 for the W functions (paths may contain non-ASCII characters) */
static wchar_t *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc((size_t)(n > 0 ? n : 1) * sizeof *w);
    if (!w) return NULL;
    if (n <= 0) { w[0] = 0; return w; }
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static void narrow(const wchar_t *w, char *out, size_t n)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL)) out[0] = 0;
}

static void exe_paths(void)
{
    if (s_exe[0]) return;
    wchar_t w[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, w, MAX_PATH * 2);
    if (!n || n >= MAX_PATH * 2) { strcpy(s_exe, "neogeo-launcher.exe"); strcpy(s_dir, "."); return; }
    narrow(w, s_exe, sizeof s_exe);
    slashes(s_exe);
    snprintf(s_dir, sizeof s_dir, "%s", s_exe);
    char *s = strrchr(s_dir, '/');
    if (s) *s = 0; else strcpy(s_dir, ".");
}
const char *plat_exe_path(void) { exe_paths(); return s_exe; }
const char *plat_exe_dir(void) { exe_paths(); return s_dir; }

int plat_mkdir(const char *path)
{
    wchar_t *w = wide(path);
    int r = w && CreateDirectoryW(w, NULL) ? 0 : -1;
    free(w);
    return r;
}

int plat_rename(const char *from, const char *to)
{
    wchar_t *a = wide(from), *b = wide(to);
    int r = a && b && MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) ? 0 : -1;
    free(a); free(b);
    return r;
}

bool plat_realpath(const char *path, char *out, size_t n)
{
    wchar_t *w = wide(path), full[MAX_PATH * 2];
    DWORD r = w ? GetFullPathNameW(w, MAX_PATH * 2, full, NULL) : 0;
    free(w);
    if (!r || r >= MAX_PATH * 2) return false;
    narrow(full, out, n);
    slashes(out);
    return GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES;
}

long long plat_mem_total(void)
{
    MEMORYSTATUSEX m = { .dwLength = sizeof m };
    return GlobalMemoryStatusEx(&m) ? (long long)m.ullTotalPhys : 0;
}

FILE *plat_fopen(const char *path, const char *mode)
{
    wchar_t *w = wide(path), *m = wide(mode);
    FILE *f = w && m ? _wfopen(w, m) : NULL;
    free(w); free(m);
    return f;
}

uint64_t plat_file_write_time(FILE *file)
{
    FILETIME modified;
    if (!GetFileTime((HANDLE)_get_osfhandle(_fileno(file)), NULL, NULL, &modified)) return 0;
    return (uint64_t)modified.dwHighDateTime << 32 | modified.dwLowDateTime;
}

int plat_setenv(const char *name, const char *value) { return _putenv_s(name, value) == 0 ? 0 : -1; }
int plat_unsetenv(const char *name) { return _putenv_s(name, "") == 0 ? 0 : -1; }
void plat_sleep_us(long us) { Sleep((DWORD)((us + 999) / 1000)); }
void plat_drives(char out[32])
{
    DWORD m = GetLogicalDrives();
    int n = 0;
    for (int i = 0; i < 26; i++) if (m & (1u << i)) out[n++] = (char)('A' + i);
    out[n] = 0;
}

static void bind_stdio(DWORD which, FILE *f)
{
    HANDLE h = GetStdHandle(which);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    int no = _fileno(f);
    if (no >= 0 && (HANDLE)_get_osfhandle(no) == h) return;            /* already connected */
    int fd = _open_osfhandle((intptr_t)h, _O_TEXT);
    if (fd < 0) return;
    if (no < 0) { if (!freopen("NUL", "w", f)) return; no = _fileno(f); }
    if (no >= 0 && _dup2(fd, no) == 0) setvbuf(f, NULL, f == stderr ? _IONBF : _IOFBF, 4096);
}

/* portable: everything the launcher writes lives in <exe folder>/user */
void plat_init(void)
{
    exe_paths();
    /* a GUI program has no console: when started from one (cmd, PowerShell), print there (--version,
       --headless); output redirected by a parent (the translator, the library) is kept */
    HANDLE so = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((!so || so == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        if (!freopen("CONOUT$", "w", stdout)) { /* keep going without */ }
        if (!freopen("CONOUT$", "w", stderr)) { }
    }
    char p[MAX_PATH * 4 + 32];
    const char *sub[][2] = { { "XDG_CONFIG_HOME", "config" }, { "XDG_DATA_HOME", "data" },
                             { "XDG_CACHE_HOME", "cache" }, { "TMP", "tmp" }, { "TEMP", "tmp" } };
    snprintf(p, sizeof p, "%s/user", s_dir);
    plat_mkdir(p);
    for (size_t i = 0; i < sizeof sub / sizeof sub[0]; i++) {
        snprintf(p, sizeof p, "%s/user/%s", s_dir, sub[i][1]);
        plat_mkdir(p);
        plat_setenv(sub[i][0], p);
    }
    /* HOME: where folder browsing starts (the user's profile; nothing is written there) */
    const char *prof = getenv("USERPROFILE");
    if (!getenv("HOME") && prof) {
        snprintf(p, sizeof p, "%s", prof);
        slashes(p);
        plat_setenv("HOME", p);
    }
    /* a GUI program whose output a parent redirected (the library reads --print-id, the translator reads the
       log): connect the C runtime's stdout/stderr to those handles explicitly, the runtime does not always do
       it for GUI programs */
    bind_stdio(STD_OUTPUT_HANDLE, stdout);
    bind_stdio(STD_ERROR_HANDLE, stderr);
    /* no dialogs for empty drives, and a crashing child (translator, compiler) ends with an error code instead
       of waiting for a click on Windows' error report dialog; inherited by every process started from here */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX | SEM_NOGPFAULTERRORBOX);
    timeBeginPeriod(1);                       /* 1 ms Sleep resolution for the frame timer */
}

static char s_dlerr[256];
void *plat_dlopen(const char *path)
{
    wchar_t *w = wide(path);
    HMODULE h = w ? LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH) : NULL;
    free(w);
    if (!h) snprintf(s_dlerr, sizeof s_dlerr, "LoadLibrary error %lu", (unsigned long)GetLastError());
    return (void *)h;
}
void *plat_dlsym(void *lib, const char *name)
{
    return lib ? (void *)GetProcAddress((HMODULE)lib, name) : NULL;
}
const char *plat_dlerror(void) { return s_dlerr; }

const char *plat_strcasestr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) if (!_strnicmp(hay, needle, n)) return hay;
    return n ? NULL : hay;
}

struct plat_proc { HANDLE proc, job; DWORD pid; };
static char s_spawn_err[96];

static DWORD foreground_pid(void)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid;
}

static BOOL CALLBACK activate_game_window(HWND window, LPARAM param)
{
    const plat_proc *game = (const plat_proc *)param;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != game->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) return TRUE;
    if (foreground_pid() == GetCurrentProcessId()) SetForegroundWindow(window);
    return FALSE;
}

bool plat_game_has_foreground(plat_proc *p)
{
    DWORD pid = foreground_pid();
    if (pid == p->pid) return true;
    if (pid != GetCurrentProcessId()) return false;
    EnumWindows(activate_game_window, (LPARAM)p);
    return foreground_pid() == p->pid;
}

void plat_note_library_window(void *native_window)
{
    char text[32];
    snprintf(text, sizeof text, "%llx", (unsigned long long)(uintptr_t)native_window);
    plat_setenv("NGL_LIBRARY_WINDOW", text);
}

/* Only the foreground process may hand the foreground to another process (SetForegroundWindow rules);
   a gamepad press does not unlock it the way a key press does. After the game window is gone the library
   is no longer allowed to raise itself, so the game shows and activates it while it still can. */
void plat_focus_before_close(bool to_library)
{
    if (foreground_pid() != GetCurrentProcessId()) return;
    const char *text = getenv("NGL_LIBRARY_WINDOW");
    HWND library = text && *text ? (HWND)(uintptr_t)strtoull(text, NULL, 16) : NULL;
    DWORD pid = 0;
    if (!to_library || !library || !IsWindow(library) ||
        !GetWindowThreadProcessId(library, &pid) || pid == GetCurrentProcessId()) {
        AllowSetForegroundWindow(ASFW_ANY);   /* restart: the new instance may take the foreground */
        return;
    }
    AllowSetForegroundWindow(pid);
    ShowWindow(library, IsIconic(library) ? SW_RESTORE : SW_SHOWNA);
    SetForegroundWindow(library);
}

bool plat_pid_alive(long pid)
{
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;          /* exists, but not ours to open */
    bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}
const char *plat_spawn_error(void) { return s_spawn_err; }

/* quoting for CreateProcess (the rules of CommandLineToArgvW / the C runtime) */
static void append_arg(wchar_t **cmd, size_t *len, size_t *cap, const char *arg)
{
    wchar_t *w = wide(arg);
    if (!w) return;
    size_t need = *len + wcslen(w) * 2 + 4;
    if (need > *cap) { *cap = need * 2; *cmd = realloc(*cmd, *cap * sizeof **cmd); }
    wchar_t *o = *cmd + *len;
    if (*len) *o++ = L' ';
    int q = !*w || wcspbrk(w, L" \t\"") != NULL;
    if (q) *o++ = L'"';
    for (const wchar_t *c = w; ; c++) {
        size_t bs = 0;
        while (*c == L'\\') { bs++; c++; }
        if (!*c) { for (size_t i = 0; i < (q ? bs * 2 : bs); i++) *o++ = L'\\'; break; }
        if (*c == L'"') { for (size_t i = 0; i < bs * 2 + 1; i++) *o++ = L'\\'; *o++ = L'"'; }
        else { for (size_t i = 0; i < bs; i++) *o++ = L'\\'; *o++ = *c; }
    }
    if (q) *o++ = L'"';
    *o = 0;
    *len = (size_t)(o - *cmd);
    free(w);
}

static plat_proc *spawn(const char *const *argv, HANDLE out, int flags)
{
    wchar_t *cmd = NULL;
    size_t len = 0, cap = 0;
    for (int i = 0; argv[i]; i++) append_arg(&cmd, &len, &cap, argv[i]);
    if (!cmd) return NULL;
    STARTUPINFOEXW si = { .StartupInfo.cb = sizeof si };
    PROCESS_INFORMATION pi;
    HANDLE nul = INVALID_HANDLE_VALUE;
    if (!out && (flags & PLAT_OUT_NULL)) {
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
        nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
        out = nul;
    }
    /* the child inherits exactly its output handle: with several processes started at the same time
       (the library's id workers), inheriting every inheritable handle would hand one child the write end
       of another one's pipe, and that pipe would not end with its own child */
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = NULL;
    if (out) {
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = NULL;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out;
        SIZE_T n = 0;
        InitializeProcThreadAttributeList(NULL, 1, 0, &n);
        attrs = malloc(n);
        if (attrs && InitializeProcThreadAttributeList(attrs, 1, 0, &n) &&
            UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out, sizeof out, NULL, NULL))
            si.lpAttributeList = attrs;
    }
    DWORD cf = CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED;
    if (si.lpAttributeList) cf |= EXTENDED_STARTUPINFO_PRESENT;
    if (flags & PLAT_NO_WINDOW) cf |= CREATE_NO_WINDOW;
    if (flags & PLAT_DETACH) cf |= CREATE_NEW_PROCESS_GROUP;
    BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, out != NULL, cf, NULL, NULL, &si.StartupInfo, &pi);
    DWORD err = ok ? 0 : GetLastError();
    free(cmd);
    if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    free(attrs);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) snprintf(s_spawn_err, sizeof s_spawn_err, "CreateProcess error %lu", (unsigned long)err);
    if (!ok) return NULL;
    plat_proc *p = calloc(1, sizeof *p);
    p->proc = pi.hProcess;
    p->pid = pi.dwProcessId;
    /* a job object holds the process and everything it starts, so plat_stop ends the whole tree */
    p->job = CreateJobObjectW(NULL, NULL);
    if (p->job) AssignProcessToJobObject(p->job, pi.hProcess);
    if ((flags & PLAT_GAME_WINDOW) && foreground_pid() == GetCurrentProcessId())
        AllowSetForegroundWindow(p->pid);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return p;
}

plat_proc *plat_spawn(const char *const *argv, const char *log, int flags)
{
    HANDLE out = NULL;
    if (log) {
        SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
        wchar_t *w = wide(log);
        out = w ? CreateFileW(w, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
        free(w);
        if (out == INVALID_HANDLE_VALUE) out = NULL;
    }
    plat_proc *p = spawn(argv, out, flags);
    if (out) CloseHandle(out);
    return p;
}

int plat_poll(plat_proc *p, int *code)
{
    if (!p || WaitForSingleObject(p->proc, 0) != WAIT_OBJECT_0) return 0;
    DWORD c = 0;
    GetExitCodeProcess(p->proc, &c);
    if (code) *code = (int)c;
    return 1;
}
int plat_wait(plat_proc *p, int *code)
{
    if (!p) return 0;
    WaitForSingleObject(p->proc, INFINITE);
    return plat_poll(p, code);
}
void plat_stop(plat_proc *p)
{
    if (!p) return;
    if (p->job) TerminateJobObject(p->job, 1);
    else TerminateProcess(p->proc, 1);
}
void plat_free(plat_proc *p)
{
    if (!p) return;
    CloseHandle(p->proc);
    if (p->job) CloseHandle(p->job);
    free(p);
}

char *plat_capture(const char *const *argv)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return NULL;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    plat_proc *p = spawn(argv, wr, PLAT_NO_WINDOW);
    CloseHandle(wr);
    if (!p) { CloseHandle(rd); return NULL; }
    size_t len = 0, cap = 4096;
    char *buf = malloc(cap);
    DWORD n;
    while (buf && ReadFile(rd, buf + len, (DWORD)(cap - len - 1), &n, NULL) && n > 0) {
        len += n;
        if (cap - len < 1024) { cap *= 2; char *b = realloc(buf, cap); if (!b) { free(buf); buf = NULL; break; } buf = b; }
    }
    CloseHandle(rd);
    plat_wait(p, NULL);
    plat_free(p);
    if (buf) buf[len] = 0;
    return buf;
}

#else
/* ======================================= POSIX ======================================= */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

static char s_exe[4096], s_dir[4096];

static void exe_paths(void)
{
    if (s_exe[0]) return;
#ifdef __APPLE__
    /* NGL macOS: no /proc; _NSGetExecutablePath may return a symlinked or relative path */
    uint32_t size = sizeof s_exe;
    if (_NSGetExecutablePath(s_exe, &size) != 0) { strcpy(s_exe, "neogeo-launcher"); strcpy(s_dir, "."); return; }
    { char rp[4096]; if (realpath(s_exe, rp)) snprintf(s_exe, sizeof s_exe, "%s", rp); }
#else
    ssize_t n = readlink("/proc/self/exe", s_exe, sizeof s_exe - 1);
    if (n <= 0) { strcpy(s_exe, "neogeo-launcher"); strcpy(s_dir, "."); return; }
    s_exe[n] = 0;
#endif
    snprintf(s_dir, sizeof s_dir, "%s", s_exe);
    char *s = strrchr(s_dir, '/');
    if (s && s != s_dir) *s = 0; else strcpy(s_dir, "/");
}
const char *plat_exe_path(void) { exe_paths(); return s_exe; }
const char *plat_exe_dir(void) { exe_paths(); return s_dir; }
void plat_init(void) { exe_paths(); }

int plat_mkdir(const char *path) { return mkdir(path, 0755); }
int plat_rename(const char *from, const char *to) { return rename(from, to); }
bool plat_realpath(const char *path, char *out, size_t n)
{
    char buf[4096];
    if (!realpath(path, buf)) return false;
    snprintf(out, n, "%s", buf);
    return true;
}
long long plat_mem_total(void)
{
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? (long long)pages * size : 0;
}
FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }

uint64_t plat_file_write_time(FILE *file)
{
    struct stat info;
    if (fstat(fileno(file), &info) != 0) return 0;
#ifdef __APPLE__
    return (uint64_t)info.st_mtimespec.tv_sec * 1000000000 + info.st_mtimespec.tv_nsec;
#else
    return (uint64_t)info.st_mtim.tv_sec * 1000000000 + info.st_mtim.tv_nsec;
#endif
}

int plat_setenv(const char *name, const char *value) { return setenv(name, value, 1); }
int plat_unsetenv(const char *name) { return unsetenv(name); }
void plat_drives(char out[32]) { out[0] = 0; }
void plat_sleep_us(long us) { struct timespec ts = { us / 1000000, (us % 1000000) * 1000 }; nanosleep(&ts, NULL); }

void *plat_dlopen(const char *path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
void *plat_dlsym(void *lib, const char *name) { return lib ? dlsym(lib, name) : NULL; }
const char *plat_dlerror(void) { const char *e = dlerror(); return e ? e : ""; }

const char *plat_strcasestr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) if (!strncasecmp(hay, needle, n)) return hay;
    return n ? NULL : hay;
}

struct plat_proc { pid_t pid; int done, code; };
const char *plat_spawn_error(void) { return strerror(errno); }
bool plat_pid_alive(long pid) { return pid > 0 && (kill((pid_t)pid, 0) == 0 || errno == EPERM); }
void plat_note_library_window(void *native_window) { (void)native_window; }
void plat_focus_before_close(bool to_library) { (void)to_library; }

plat_proc *plat_spawn(const char *const *argv, const char *log, int flags)
{
    pid_t pid = fork();
    if (pid < 0) return NULL;
    if (pid == 0) {
        if (flags & PLAT_DETACH) setsid();
        int fd = log ? open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644)
                     : (flags & PLAT_OUT_NULL) ? open("/dev/null", O_WRONLY) : -1;
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    plat_proc *p = calloc(1, sizeof *p);
    p->pid = pid;
    return p;
}
int plat_poll(plat_proc *p, int *code)
{
    if (!p) return 0;
    if (!p->done) {
        int st;
        if (waitpid(p->pid, &st, WNOHANG) != p->pid) return 0;
        p->done = 1;
        p->code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    }
    if (code) *code = p->code;
    return 1;
}
int plat_wait(plat_proc *p, int *code)
{
    if (!p) return 0;
    if (!p->done) {
        int st;
        if (waitpid(p->pid, &st, 0) == p->pid) { p->done = 1; p->code = WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
    }
    if (code) *code = p->code;
    return p->done;
}
void plat_stop(plat_proc *p) { if (p && !p->done) { kill(-p->pid, SIGTERM); kill(p->pid, SIGTERM); } }
void plat_free(plat_proc *p) { free(p); }

char *plat_capture(const char *const *argv)
{
    int fd[2];
    if (pipe(fd)) return NULL;
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return NULL; }
    if (pid == 0) {
        dup2(fd[1], 1);
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) dup2(nul, 2);
        close(fd[0]); close(fd[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fd[1]);
    size_t len = 0, cap = 4096;
    char *buf = malloc(cap);
    ssize_t n;
    while (buf && (n = read(fd[0], buf + len, cap - len - 1)) > 0) {
        len += (size_t)n;
        if (cap - len < 1024) { cap *= 2; char *b = realloc(buf, cap); if (!b) { free(buf); buf = NULL; break; } buf = b; }
    }
    close(fd[0]);
    int st;
    waitpid(pid, &st, 0);
    if (buf) buf[len] = 0;
    return buf;
}
#endif
