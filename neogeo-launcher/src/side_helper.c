/* ArcadeRecomp, the wider view: the helpers' shared memory, events and life - see side_helper.h */
#include "side_helper.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

#define MARK 0x41475331u                 /* "AGS1" */
#define STATE_MOST (1 << 20)
typedef struct {
    volatile LONG up, asked, answered, ok;
    double ms;
    SideRun run;
    uint32_t len;
    uint8_t state[STATE_MOST];
    SidePicture out;
} Desk;
typedef struct {
    uint32_t mark, size, game, prom_at, machine_at;
    volatile LONG end;
    SideStart start;
    Desk desk[2];
} Board;

static Board *board;
static HANDLE map, go[2], done[2];

static void name_of(char *out, size_t n, const char *name, const char *what, int e) { snprintf(out, n, "Local\\%s-%s%d", name, what, e); }

void sides_rank(void)
{
    typedef BOOL (WINAPI *set_information)(HANDLE, int, void *, DWORD);
    struct { ULONG version, control, state; } fast = { 1, 1 | 4 /* PROCESS_POWER_THROTTLING_EXECUTION_SPEED, .._IGNORE_TIMER_RESOLUTION */, 0 };
    set_information set = (set_information)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation");
    if (set) set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &fast, sizeof fast);
    if (GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS) SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
}

/* ---------- in the game ---------- */
static plat_proc *helper[2];
static bool gone[2];

void sides_end(void)
{
    if (!board) return;
    InterlockedExchange(&board->end, 1);
    for (int e = 0; e < 2; e++) {
        if (go[e]) { SetEvent(go[e]); CloseHandle(go[e]); }
        if (done[e]) CloseHandle(done[e]);
        plat_free(helper[e]);
        go[e] = done[e] = NULL; helper[e] = NULL; gone[e] = true;
    }
    UnmapViewOfFile(board); CloseHandle(map);
    board = NULL; map = NULL;
}

bool sides_start(const SideStart *s, const uint8_t *prom, const void *machine)
{
    static unsigned round;
    if (board) return true;
    char name[64], full[96];
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    snprintf(name, sizeof name, "AGSides-%lu-%u-%llx", GetCurrentProcessId(), ++round, (unsigned long long)t.QuadPart);
    const uint32_t prom_at = (uint32_t)(sizeof(Board) + 0xFFF) & ~0xFFFu, machine_at = (prom_at + s->prom_size + 0xFFF) & ~0xFFFu, size = machine_at + s->machine_size;
    snprintf(full, sizeof full, "Local\\%s", name);
    map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, size, full);
    if (!map) return false;
    board = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!board) { CloseHandle(map); map = NULL; return false; }
    board->mark = MARK; board->size = size; board->game = GetCurrentProcessId();
    board->prom_at = prom_at; board->machine_at = machine_at;
    board->start = *s;
    memcpy((uint8_t *)board + prom_at, prom, s->prom_size);
    memcpy((uint8_t *)board + machine_at, machine, s->machine_size);
    for (int e = 0; e < 2; e++) {
        name_of(full, sizeof full, name, "go", e); go[e] = CreateEventA(NULL, FALSE, FALSE, full);
        name_of(full, sizeof full, name, "done", e); done[e] = CreateEventA(NULL, FALSE, FALSE, full);
        const char *argv[] = { plat_exe_path(), "--sides-for", name, e ? "1" : "0", NULL };
        helper[e] = go[e] && done[e] ? plat_spawn(argv, NULL, PLAT_NO_WINDOW | PLAT_OUT_NULL) : NULL;
        gone[e] = !helper[e];
    }
    if (gone[0] || gone[1]) { sides_end(); return false; }
    return true;
}

bool sides_up(int e)
{
    if (!board || gone[e] || !board->desk[e].up) return false;
    if (plat_poll(helper[e], NULL)) { gone[e] = true; return false; }
    return true;
}

bool sides_post(int e, const SideRun *r, const uint8_t *state, size_t len)
{
    if (!sides_up(e) || len > STATE_MOST) return false;
    Desk *d = &board->desk[e];
    if (d->asked != d->answered) return false;
    ResetEvent(done[e]);
    d->run = *r; d->len = (uint32_t)len;
    memcpy(d->state, state, len);
    InterlockedIncrement(&d->asked);
    SetEvent(go[e]);
    return true;
}

bool sides_done(int e, double ms)
{
    if (!board || gone[e]) return true;                          /* (nothing will come any more: sides_picture says so) */
    Desk *d = &board->desk[e];
    LARGE_INTEGER hz, t0, t; QueryPerformanceFrequency(&hz); QueryPerformanceCounter(&t0);
    while (d->asked != d->answered) {
        QueryPerformanceCounter(&t);
        const double left = ms - (t.QuadPart - t0.QuadPart) * 1e3 / hz.QuadPart;
        if (left <= 0) return false;
        /* the last half millisecond is waited for awake: Windows does not wake anybody that exactly */
        if (left > 0.5) WaitForSingleObject(done[e], (DWORD)(left < 1 ? 1 : left)); else YieldProcessor();
        if (d->asked != d->answered && plat_poll(helper[e], NULL)) { gone[e] = true; return true; }
    }
    return true;
}

const SidePicture *sides_picture(int e, double *ms)
{
    if (!board || gone[e]) return NULL;
    const Desk *d = &board->desk[e];
    if (d->asked != d->answered || !d->ok) return NULL;
    MemoryBarrier();
    if (ms) *ms = d->ms;
    return &d->out;
}

/* ---------- in a helper ---------- */
static HANDLE game;
static int mine;

const SideStart *sides_open(const char *name, int e, const uint8_t **prom, const void **machine)
{
    char full[96];
    snprintf(full, sizeof full, "Local\\%s", name);
    map = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, full);
    board = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
    if (!board || board->mark != MARK || e < 0 || e > 1) return NULL;
    mine = e;
    name_of(full, sizeof full, name, "go", e); go[e] = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, full);
    name_of(full, sizeof full, name, "done", e); done[e] = OpenEventA(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, full);
    game = OpenProcess(SYNCHRONIZE, FALSE, board->game);
    if (!go[e] || !done[e] || !game) return NULL;
    *prom = (const uint8_t *)board + board->prom_at;
    *machine = (const uint8_t *)board + board->machine_at;
    sides_rank();
    return &board->start;
}

void sides_ready(void) { InterlockedExchange(&board->desk[mine].up, 1); }

const SideRun *sides_next(const uint8_t **state, size_t *len)
{
    Desk *d = &board->desk[mine];
    const HANDLE both[2] = { game, go[mine] };
    while (d->asked == d->answered) {
        if (board->end || WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) return NULL;
        if (board->end) return NULL;
    }
    MemoryBarrier();
    *state = d->state; *len = d->len;
    return &d->run;
}

void sides_answer(const SidePicture *p, double ms)
{
    Desk *d = &board->desk[mine];
    if (p) d->out = *p;
    d->ms = ms;
    InterlockedExchange(&d->ok, p != NULL);
    InterlockedIncrement(&d->answered);
    SetEvent(done[mine]);
}

#else
bool sides_start(const SideStart *s, const uint8_t *prom, const void *machine) { (void)s; (void)prom; (void)machine; return false; }
bool sides_up(int e) { (void)e; return false; }
bool sides_post(int e, const SideRun *r, const uint8_t *state, size_t len) { (void)e; (void)r; (void)state; (void)len; return false; }
bool sides_done(int e, double ms) { (void)e; (void)ms; return true; }
const SidePicture *sides_picture(int e, double *ms) { (void)e; (void)ms; return NULL; }
void sides_end(void) { }
void sides_rank(void) { }
const SideStart *sides_open(const char *name, int e, const uint8_t **prom, const void **machine) { (void)name; (void)e; (void)prom; (void)machine; return NULL; }
void sides_ready(void) { }
const SideRun *sides_next(const uint8_t **state, size_t *len) { (void)state; (void)len; return NULL; }
void sides_answer(const SidePicture *p, double ms) { (void)p; (void)ms; }
#endif
