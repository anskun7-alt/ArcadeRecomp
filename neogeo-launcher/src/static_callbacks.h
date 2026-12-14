/* Callback pilot (generation 6), included only by recomp_rt.c. The translator chooses the
 * operation at each producer. RAM is compared only as an integrity guard.
 * Keep event boundaries while the surrounding scheduler still uses cycles. */
typedef struct {
    uint32_t base, target[3], writer[9];
    const ngl_callback_edge_t *edge[3];
    uint64_t checked[3];
    uint8_t bytes[18];
    unsigned valid;
    bool optional, padding;
} Callback;

static Callback callbacks[64];
uint8_t ngl_callback_pages[32];
static uint64_t cb_calls, cb_skips, cb_tails, cb_cycles;
static bool cb_trace;
static uint64_t cb_linked, cb_table, cb_rechecks;

typedef struct {
    ng_func_t entry;
    uint32_t target;
    uint64_t version;
} CallbackTransfer;

/* Allow a time slice to end between scheduling a target and entering it.
 * Never save a host function pointer. IRQ, restore and reset cancel it. */
static CallbackTransfer scheduled_callback;

static ng_func_t take_transfer(CallbackTransfer *pending, uint32_t pc)
{
    ng_func_t fn = pending->entry;
    pending->entry = NULL;
    if (!fn || pc != pending->target || pending->version != callback_map_version) return NULL;
    cb_linked++;
    return fn;
}

/* Source is exact for new writes. Generation 5 saves carry the writer and
 * target but no table address. Only admit an edge in the active module. */
static const ngl_callback_edge_t *resolve_edge(uint32_t writer, unsigned offset,
                                              uint32_t source, uint32_t target, bool restoring)
{
    ng_func_t producer = lookup(writer);
    if (!producer) return NULL;
    for (int i = 0; i < nmodules; i++) {
        const ngl_module_t *m = &modules[i];
        if (writer < m->base || writer - m->base >= m->size) continue;
        size_t lo = 0, hi = *m->edge_count;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            const ngl_callback_edge_t *e = &m->edges[mid];
            if (e->writer < writer || (!restoring && e->writer == writer && e->source < source))
                lo = mid + 1;
            else hi = mid;
        }
        for (; lo < *m->edge_count; lo++) {
            const ngl_callback_edge_t *e = &m->edges[lo];
            if (e->writer != writer || (!restoring && e->source != source)) break;
            if (e->producer == producer && e->offset == offset && e->target == target) return e;
        }
    }
    return NULL;
}

static void clear_callbacks(void)
{
    scheduled_callback = (CallbackTransfer){0};
    memset(callbacks, 0, sizeof callbacks);
    memset(ngl_callback_pages, 0, sizeof ngl_callback_pages);
    const char *trace = getenv("NGL_TRACE_CALLBACKS");
    cb_trace = trace && !strcmp(trace, "1");
}

void ngl_callback_invalidate(uint32_t address)
{
    for (size_t i = 0; i < sizeof callbacks / sizeof *callbacks; i++) {
        Callback *c = &callbacks[i];
        unsigned delta = address - c->base;
        if (c->valid && delta < 18) c->valid &= ~(1u << (delta / 2));
    }
}

static void invalidate_loaded_callbacks(uint32_t address, size_t size)
{
    for (size_t i = 0; i < sizeof callbacks / sizeof *callbacks; i++) {
        Callback *c = &callbacks[i];
        if (c->valid && c->base < (uint64_t)address + size && address < c->base + 18)
            c->valid = 0;
    }
}

static Callback *bind_field(uint32_t address, unsigned offset, unsigned size, uint32_t writer)
{
    address &= 0xFFFFFF;
    if ((address & 1) || address >= 0x200000 || (ngl_cart && address < 0x100000)) return NULL;
    address = ngl_mirror(address);
    uint32_t base = address - offset;
    if (base > (ngl_cart ? 0x110000u : 0x200000u) - 18 || (ngl_cart && base < 0x100000)) return NULL;
    Callback *c = NULL;
    for (size_t i = 0; i < sizeof callbacks / sizeof *callbacks; i++) {
        Callback *other = &callbacks[i];
        if (!other->valid) { if (!c) c = other; continue; }
        if (other->base == base) c = other;
        else if (base < other->base + 18 && other->base < base + 18) {
            strict_stop(writer, "overlapping callback objects");
            return NULL;
        }
    }
    if (!c) { strict_stop(writer, "callback capacity exceeded"); return NULL; }
    if (!c->valid) *c = (Callback){ .base = base };
    ngl_callback_pages[base >> 16] = ngl_callback_pages[(base + 17) >> 16] = 1;
    memcpy(c->bytes + offset, ngl_ram + address, size);
    for (unsigned j = offset / 2; j < (offset + size) / 2; j++) {
        c->valid |= 1u << j;
        c->writer[j] = writer;
    }
    return c;
}

void ngl_bind_pointer(uint32_t a, unsigned offset, uint32_t value, uint32_t writer, uint32_t source)
{
    Callback *c = bind_field(a, offset, 4, writer);
    if (!c) return;
    unsigned slot = offset / 6;
    c->target[slot] = value;
    c->edge[slot] = resolve_edge(writer, offset, source, value, false);
    c->checked[slot] = 0;
    if (!c->edge[slot] && cb_trace)
        port_log("Unbound callback writer=%06x source=%08x target=%08x\n", writer, source, value);
    if (offset == 8) c->padding = false;
}

void ngl_bind_branch(uint32_t a, unsigned offset, uint32_t value, uint32_t writer)
{
    (void)value;
    Callback *c = bind_field(a, offset, 2, writer);
    if (c && offset == 6) c->optional = true;
}

void ngl_bind_skip(uint32_t a, unsigned offset, uint32_t value, uint32_t writer)
{
    (void)value;
    Callback *c = bind_field(a, offset, 2, writer);
    if (!c) return;
    if (offset == 6) c->optional = false;
    else {
        /* Switching from a pointer to padding requires both words. */
        if (!c->padding) c->valid &= ~(1u << (offset == 8 ? 5 : 4));
        c->padding = true;
    }
}

static bool run_callback(uint32_t pc, CallbackTransfer *pending)
{
    if ((pc & 1) || pc >= 0x200000 || !ngl_callback_pages[pc >> 16]) return false;
    for (size_t i = 0; i < sizeof callbacks / sizeof *callbacks; i++) {
        Callback *c = &callbacks[i];
        unsigned offset = pc - c->base;
        if (!c->valid || offset >= 18) continue;
        unsigned slot = offset / 6, start = slot * 6;
        bool skip = slot == 1 && !c->optional;
        if ((!skip && start != offset) || (slot == 1 && c->optional == c->padding) ||
            ((c->valid >> (start / 2)) & 7) != 7 ||
            memcmp(c->bytes + start, ngl_ram + c->base + start, 6)) {
            strict_stop(pc, "incomplete or modified callback");
            return false;
        }
        int cycles;
        if (skip) {
            CPU.pc = (pc + 2) | ng_pc_hi;
            cycles = 4 + NGL_WZD(pc);
            cb_skips++;
        } else {
            uint32_t target = c->target[slot];
            const ngl_callback_edge_t *edge = c->edge[slot];
            if (!edge) { strict_stop(pc, "callback outside compiled domain"); return false; }
            if (c->checked[slot] != callback_map_version) {
                if (lookup(target) != edge->entry || lookup(edge->writer) != edge->producer) {
                    strict_stop(pc, "callback mapping changed");
                    return false;
                }
                c->checked[slot] = callback_map_version;
                cb_rechecks++;
            }
            if (edge->source != UINT32_MAX) cb_table++;
            *pending = (CallbackTransfer){edge->entry, target, callback_map_version};
            if (slot != 2) {
                ng_push32((pc + 6) | ng_pc_hi);
                cb_calls++;
            } else cb_tails++;
            CPU.pc = target;
            cycles = (slot == 2 ? 12 : 20) + NGL_WZD(pc) + NGL_WZD(target) + NGL_WZD(target + 2);
        }
        if (cb_trace)
            port_log("Callback pc=%06x target=%08x writers=%06x,%06x,%06x cycles=%d\n",
                     pc, CPU.pc, c->writer[start/2], c->writer[start/2+1], c->writer[start/2+2], cycles);
        cb_cycles += cycles;
        ng_cycles += cycles;
        return true;
    }
    return false;
}
