#!/usr/bin/env python3
"""Generate Z80 instructions from the reference core: every encoding (--generic), or the static
translation table of one cartridge M1 ROM (every instruction the static analysis finds)."""

import argparse
import re
import zlib
from pathlib import Path


REGISTERS = ("b", "c", "d", "e", "h", "l", None, "a")
ALU = ("add", "adc", "sub", "sbc", "and", "xor", "or", "cp")
CHIPS_Z80 = Path(__file__).resolve().parents[1] / "third_party/chips/chips/z80.h"
BUS_OPS = (
    {0x01, 0x11, 0x21, 0x31, 0x02, 0x0A, 0x12, 0x1A, 0x22, 0x2A, 0x32, 0x3A,
     0x34, 0x35, 0xD3, 0xDB}
    | set(range(0x06, 0x40, 8))  # LD r,n and LD (HL),n
    | ({op for op in range(0x40, 0xC0) if (op & 7) == 6 or (op & 0xF8) == 0x70} - {0x76})
    | set(range(0xC6, 0x100, 8))  # immediate ALU
    | {op for op in range(0xC0, 0x100) if (op & 0x0F) in (1, 5)}  # PUSH and POP
)
CONTROL_OPS = {0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x76, 0xC3, 0xC9, 0xCD} | {
    op for op in range(0xC0, 0x100) if (op & 7) in (0, 2, 4, 7)
}
# 16-bit arithmetic with internal cycles, EX AF,AF', EX (SP),HL, LD SP,HL and EI.
# HALT rewinds PC to repeat its own fetch, so it is a control operation.
INTERNAL_OPS = {0x03, 0x08, 0x09, 0x0B, 0x13, 0x19, 0x1B, 0x23, 0x29, 0x2B, 0x33, 0x39, 0x3B,
                0xE3, 0xF9, 0xFB}
PREFIX_OPS = {0xCB, 0xDD, 0xED, 0xFD}
PC_CHANGED = 0xFF
# Instruction keys: 0x000-0x0FF unprefixed, 0x100 ED, 0x200 DD, 0x300 FD, 0x400 CB,
# 0x500 DD CB d op, 0x600 FD CB d op (low byte: the final opcode byte).
KEY_ED, KEY_DD, KEY_FD, KEY_CB, KEY_DDCB, KEY_FDCB = 0x100, 0x200, 0x300, 0x400, 0x500, 0x600


def read_reference_steps() -> dict[int, tuple[str, str]]:
    source = CHIPS_Z80.read_text(encoding="utf-8")
    start = source.index("// <% decoder")
    end = source.index("// %>", start)
    return {int(step): (body.strip(), name.strip()) for step, body, name in re.findall(
        r"^[ \t]*case[ \t]+(\d+):[ \t]*(.*?)//[ \t]*(.*?)\s+\(\d+\)[ \t]*$",
        source[start:end], re.MULTILINE
    )}


def read_reference_constants() -> tuple[dict[str, int], list[int]]:
    source = CHIPS_Z80.read_text(encoding="utf-8")
    constants = {name: int(value) for name, value in
                 re.findall(r"^#define\s+(Z80_\w+(?:_T\d|_STEP|_WR_T\d|_OVERLAPPED))\s+(\d+)\s*$",
                            source, re.MULTILINE)}
    start = source.index("_z80_indirect_table[256]")
    table = source[source.index("{", start) + 1:source.index("};", start)]
    indirect = [int(value) for value in re.findall(r"\b[01]\b", re.sub(r"//.*", "", table))]
    if len(indirect) != 256:
        raise ValueError("Unexpected Z80 indirect table")
    return constants, indirect


def lower_cycles(entry: int, steps: dict[int, tuple[str, str]],
                 allow_pc_change: bool, initial_delta: int = 1) -> list[tuple[int, int, str]]:
    # All selected branch edges go forward in the reference state numbering.
    # At merges where PC can no longer identify the instruction, use the saved
    # origin instead. Even the not-taken path may reach such a merge.
    cycles = []
    pending = {entry: initial_delta}
    name = steps[entry][1]
    while pending:
        step = min(pending)
        delta = pending.pop(step)
        code, phase_name = steps[step]
        if phase_name != name:
            raise ValueError(f"Z80 {name} jumps into {phase_name}")
        advance = code.count("_mread(cpu->pc++)")
        changes_pc = re.search(r"(?:\+\+|--)cpu->pc\b|cpu->(?:pc|pch|pcl)\s*(?:\+=|-=|=(?!=)|\+\+|--)",
                               code.replace("_mread(cpu->pc++)", ""))
        if changes_pc and not allow_pc_change:
            raise ValueError(f"Unexpected PC change for Z80 {name}")
        next_delta = PC_CHANGED if changes_pc or delta == PC_CHANGED else delta + advance
        outgoing = []
        for transition in re.finditer(r"_goto\((\d+)(?:\+(\d+))?\);", code):
            target = int(transition[1]) + int(transition[2] or 0)
            if target < 256 or target <= step:
                raise ValueError(f"Unexpected Z80 cycle transition for {name}")
            if pending.setdefault(target, next_delta) != next_delta:
                pending[target] = PC_CHANGED
            outgoing.append((transition[0], target))
        # RETI/RETN and EI start the next fetch themselves and then adjust the
        # interrupt flip-flops, so the following fetch still sees the old state.
        fetch_then_flags = ("pins=_z80_fetch(cpu,pins);cpu->iff1=cpu->iff2;goto step_to;",
                            "cpu->iff1=cpu->iff2=false;pins=_z80_fetch(cpu,pins);"
                            "cpu->iff1=cpu->iff2=true;goto step_to;")
        if code in fetch_then_flags:
            code = code[:-len("goto step_to;")] + "return pins;"
        elif not (code.endswith("_fetch();") or (outgoing and code.endswith(outgoing[-1][0]))):
            raise ValueError(f"Unterminated Z80 cycle for {name}")
        if code.startswith("_wait();"):
            code = "if (pins & Z80_WAIT) return pins; " + code[len("_wait();"):]
        for transition, target in outgoing:
            code = code.replace(transition, f"cpu->step = {target}; return pins;")
        code = code.replace("_fetch();", "return _z80_fetch(cpu, pins);")
        if re.search(r"_goto|_fetch\(\)|_wait", code):
            raise ValueError(f"Unsupported Z80 control operation for {name}")
        cycles.append((step, delta, code))
    if any(right[0] != left[0] + 1 for left, right in zip(cycles[1:], cycles[2:])):
        raise ValueError(f"Non-consecutive continuation phases for Z80 {name}")
    return cycles


def instruction_cycles(opcode: int, steps: dict[int, tuple[str, str]]) -> list[tuple[int, int, str]]:
    body = instruction_body(opcode)
    if body is not None:
        return [(opcode, 1, body + " return _z80_fetch(cpu, pins);")]
    if opcode in BUS_OPS or opcode in CONTROL_OPS or opcode in INTERNAL_OPS:
        return lower_cycles(opcode, steps, opcode in CONTROL_OPS)
    return []


def instruction_body(opcode: int) -> str | None:
    if opcode == 0:
        return ""
    source = REGISTERS[opcode & 7]
    target = REGISTERS[(opcode >> 3) & 7]
    if 0x40 <= opcode < 0x80 and source and target:
        return "" if source == target else f"cpu->{target} = cpu->{source};"
    if 0x80 <= opcode < 0xC0 and source:
        return f"_z80_{ALU[(opcode >> 3) & 7]}8(cpu, cpu->{source});"
    if opcode < 0x40 and (opcode & 7) in (4, 5) and target:
        op = "inc" if (opcode & 7) == 4 else "dec"
        return f"cpu->{target} = _z80_{op}8(cpu, cpu->{target});"
    return {
        0x07: "_z80_rlca(cpu);",
        0x0F: "_z80_rrca(cpu);",
        0x17: "_z80_rla(cpu);",
        0x1F: "_z80_rra(cpu);",
        0x27: "_z80_daa(cpu);",
        0x2F: "_z80_cpl(cpu);",
        0x37: "_z80_scf(cpu);",
        0x3F: "_z80_ccf(cpu);",
        0xD9: "_z80_exx(cpu);",
        0xE9: "cpu->pc = cpu->hl;",
        0xEB: "_z80_ex_de_hl(cpu);",
        0xF3: "cpu->iff1 = cpu->iff2 = false;",
    }.get(opcode)


def prefixed_cycles(key: int, steps: dict[int, tuple[str, str]], constants: dict[str, int],
                    indirect: list[int]) -> tuple[list[tuple[int, str]], list[tuple[int, int]]]:
    """Phases after the prefix step of a CB, DD, FD, DD CB or FD CB instruction.

    The reference core reuses the unprefixed phase numbers for DD and FD and
    selects IX or IY at run time. Each generated instruction fixes the index
    register, the displacement phases and the guard bytes it was built for."""
    c = constants
    family, op = key & 0xF00, key & 0xFF
    wait = "if (pins & Z80_WAIT) return pins; "
    if family == KEY_CB:
        hl = (op & 7) == 6
        cycles = [
            (c["Z80_CB_M1_T2"], wait + "cpu->opcode = _gd(); cpu->step = Z80_CB_M1_T3; return pins;"),
            (c["Z80_CB_M1_T3"], "pins = _z80_refresh(cpu, pins); cpu->step = Z80_CB_M1_T4; return pins;"),
            (c["Z80_CB_M1_T4"], "cpu->addr = cpu->hl; cpu->step = Z80_CBHL_STEP; return pins;" if hl
             else "cpu->step = Z80_CB_STEP; return pins;"),
        ]
        body = lower_cycles(c["Z80_CBHL_STEP"] if hl else c["Z80_CB_STEP"], steps, allow_pc_change=True)
        return cycles + [(step, code) for step, _, code in body], [(c["Z80_CB_M1_T2"], op)]
    index = 1 if family in (KEY_DD, KEY_DDCB) else 2
    second = 0xCB if family in (KEY_DDCB, KEY_FDCB) else op
    if second in (0xDD, 0xED, 0xFD):
        raise ValueError("chained prefixes stay on the reference path")
    displaced = bool(indirect[second])
    cycles = [
        (c["Z80_DDFD_M1_T2"], wait + "cpu->opcode = _gd(); cpu->step = Z80_DDFD_M1_T3; return pins;"),
        (c["Z80_DDFD_M1_T3"], "pins = _z80_refresh(cpu, pins); cpu->step = Z80_DDFD_M1_T4; return pins;"),
        (c["Z80_DDFD_M1_T4"], f"cpu->addr = cpu->hlx[{index}].hl; cpu->step = "
                              f"{'Z80_DDFD_D_T1' if displaced else second}; return pins;"),
    ]
    guards = [(c["Z80_DDFD_M1_T2"], second)]
    if displaced:
        immediate = second == 0x36
        cycles += [
            (c["Z80_DDFD_D_T1"], "cpu->step = Z80_DDFD_D_T2; return pins;"),
            (c["Z80_DDFD_D_T2"], wait + "_mread(cpu->pc++); cpu->step = Z80_DDFD_D_T3; return pins;"),
            (c["Z80_DDFD_D_T3"], "cpu->addr += (int8_t)_gd(); cpu->wz = cpu->addr; "
                                 "cpu->step = Z80_DDFD_D_T4; return pins;"),
            (c["Z80_DDFD_D_T4"], "cpu->step = Z80_DDFD_D_T5; return pins;"),
            (c["Z80_DDFD_D_T5"], (wait + "_mread(cpu->pc++); " if immediate else "")
             + "cpu->step = Z80_DDFD_D_T6; return pins;"),
            (c["Z80_DDFD_D_T6"], ("cpu->dlatch = _gd(); " if immediate else "")
             + "cpu->step = Z80_DDFD_D_T7; return pins;"),
            (c["Z80_DDFD_D_T7"], "cpu->step = Z80_DDFD_D_T8; return pins;"),
            (c["Z80_DDFD_D_T8"], f"cpu->step = {'Z80_DDFD_LDHLN_WR_T1' if immediate else second}; return pins;"),
        ]
        if immediate:
            return cycles + [
                (c["Z80_DDFD_LDHLN_WR_T1"], "cpu->step = Z80_DDFD_LDHLN_WR_T2; return pins;"),
                (c["Z80_DDFD_LDHLN_WR_T2"], wait + "_mwrite(cpu->addr, cpu->dlatch); "
                                                   "cpu->step = Z80_DDFD_LDHLN_WR_T3; return pins;"),
                (c["Z80_DDFD_LDHLN_WR_T3"], "cpu->step = Z80_DDFD_LDHLN_OVERLAPPED; return pins;"),
                (c["Z80_DDFD_LDHLN_OVERLAPPED"], "return _z80_fetch(cpu, pins);"),
            ], guards
    if second == 0xCB:
        body = lower_cycles(c["Z80_DDFDCB_STEP"], steps, allow_pc_change=True)
        opcode_step = body[4][0]
        if steps[opcode_step][0] != "cpu->opcode=_gd();_goto(1626);".replace("1626", str(opcode_step + 1)):
            raise ValueError("Unexpected DD CB opcode phase")
        guards.append((opcode_step, op))
        cycles.append((0xCB, "return _z80_fetch_cb(cpu, pins);"))
    else:
        body = lower_cycles(second, steps, allow_pc_change=True)
    for step, _, code in body:
        cycles.append((step, code.replace("cpu->hlx[cpu->hlx_idx]", f"cpu->hlx[{index}]")))
    return cycles, guards


def first_byte(key: int) -> int:
    return {KEY_ED: 0xED, KEY_DD: 0xDD, KEY_FD: 0xFD, KEY_CB: 0xCB,
            KEY_DDCB: 0xDD, KEY_FDCB: 0xFD}.get(key & 0xF00, key)


def instruction_key(image: bytes, pc: int) -> int:
    byte = image[pc]
    if pc + 1 >= len(image) or byte not in (0xCB, 0xDD, 0xED, 0xFD):
        return byte
    following = image[pc + 1]
    if byte == 0xED:
        return KEY_ED + following
    if byte == 0xCB:
        return KEY_CB + following
    if following == 0xCB:
        return (KEY_DDCB if byte == 0xDD else KEY_FDCB) + image[pc + 3] if pc + 3 < len(image) else byte
    return (KEY_DD if byte == 0xDD else KEY_FD) + following



# ---------------------------------------------------------------------------
# Native instructions: one C function per statically discovered instruction
# address. Each function runs the reference phases of its encoding as
# straight-line code. The runtime counts the ticks, synchronizes the YM2610 and
# the command latch before I/O and before the interrupt check of the final
# fetch, and resolves memory cycles directly. Addresses that discovery misses
# keep the per-tick phases above.

INDIRECT_BYTES = {0x34, 0x35, 0x36, 0x46, 0x4E, 0x56, 0x5E, 0x66, 0x6E, 0x77, 0x7E, 0x86, 0x8E,
                  0x96, 0x9E, 0xA6, 0xAE, 0xB6, 0xBE} | set(range(0x70, 0x76))
LENGTH_2 = ({0x06, 0x0E, 0x16, 0x1E, 0x26, 0x2E, 0x36, 0x3E, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0xD3, 0xDB}
            | set(range(0xC6, 0x100, 8)))
JP_CC = {0xC2 + 8 * i for i in range(8)}
CALL_CC = {0xC4 + 8 * i for i in range(8)}
LENGTH_3 = {0x01, 0x11, 0x21, 0x31, 0x22, 0x2A, 0x32, 0x3A, 0xC3, 0xCD} | JP_CC | CALL_CC


def unprefixed_length(op: int) -> int:
    return 3 if op in LENGTH_3 else 2 if op in LENGTH_2 else 1


def decode_flow(image: bytes, pc: int) -> tuple[int, list[int], str]:
    """Length, static successors and kind of the instruction at pc."""
    byte = image[pc]
    if byte == 0xCB:
        return 2, [pc + 2], "seq"
    if byte == 0xED:
        op = image[pc + 1]
        length = 4 if op in (0x43, 0x4B, 0x53, 0x5B, 0x63, 0x6B, 0x73, 0x7B) else 2
        if op & 0xC7 == 0x45:  # RETN and RETI with their mirrors
            return length, [], "return"
        return length, [pc + length], "seq"
    if byte in (0xDD, 0xFD):
        op = image[pc + 1]
        if op == 0xCB:
            return 4, [pc + 4], "seq"
        if op in (0xDD, 0xED, 0xFD):
            return 1, [pc + 1], "chained"
        length = 1 + unprefixed_length(op) + (1 if op in INDIRECT_BYTES else 0)
        if op == 0xE9:
            return length, [], "indirect"
        return length, [pc + length], "seq"
    length = unprefixed_length(byte)
    word = image[pc + 1] | image[pc + 2] << 8 if length == 3 else 0
    relative = (pc + 2 + ((image[pc + 1] ^ 0x80) - 0x80)) & 0xFFFF if length == 2 else 0
    if byte == 0xC3:
        return length, [word], "jump"
    if byte == 0xCD or byte in JP_CC or byte in CALL_CC:
        return length, [word, pc + length], "branch"
    if byte == 0x18:
        return length, [relative], "jump"
    if byte in (0x10, 0x20, 0x28, 0x30, 0x38):
        return length, [relative, pc + length], "branch"
    if byte == 0xC9:
        return length, [], "return"
    if byte & 0xC7 == 0xC7:  # RST
        return length, [byte & 0x38, pc + length], "branch"
    if byte == 0xE9:
        return length, [], "indirect"
    return length, [pc + length], "seq"


def block_before(found: dict[int, int], jump: int, limit: int = 16, leaders=()) -> list[int]:
    """Straight-line instructions that end at jump, oldest first. The walk stops at a
    leader (a branch target), where other paths join with other register values."""
    ends = {pc + length: pc for pc, length in found.items()}
    block = []
    at = jump
    while at in ends and len(block) < limit and at not in leaders:
        at = ends[at]
        block.append(at)
    return block[::-1]


R8 = ("b", "c", "d", "e", "h", "l", None, "a")
PAIRS = {0x01: ("b", "c"), 0x11: ("d", "e"), 0x21: ("h", "l")}


def paths_before(preds: dict[int, list[int]], end: int, depth: int = 32, limit: int = 32) -> list[list[int]]:
    """Instruction paths that lead to end (exclusive), oldest first, following both
    fallthrough and branches backwards up to depth instructions; at most limit paths.
    A path stops early at an instruction without known predecessors."""
    paths = []
    stack = [(end, [])]
    while stack and len(paths) < limit:
        at, path = stack.pop()
        before = preds.get(at, [])
        if not before or len(path) >= depth:
            paths.append(path[::-1])
            continue
        for pc in before:
            if pc in path or pc == end:                   # loop: stop here
                paths.append(path[::-1])
            else:
                stack.append((pc, path + [pc]))
    return paths


def straight_routine(image, entry: int, limit: int = 12) -> list[int]:
    """Instructions of a short subroutine without branches that ends in RET (without the
    RET); empty if the routine is longer or branches."""
    body, pc = [], entry
    try:
        while len(body) <= limit:
            length, _, kind = decode_flow(image, pc)
            if kind == "return" and image[pc] == 0xC9:
                return body
            if kind != "seq":
                return []
            body.append(pc)
            pc += length
    except (KeyError, IndexError):
        pass
    return []


ALL_REGISTERS = frozenset(("a", "b", "c", "d", "e", "h", "l", "ix", "iy"))


def routine_writes(image, entry: int, limit: int = 4096, active=None) -> frozenset:
    """Registers a subroutine may change: every instruction reachable from entry up to its
    returns, called routines included. All registers when it jumps indirectly, runs into RAM,
    recurses or is longer than limit. Pushes and pops count as writes (a PUSH HL ... POP HL
    pair is taken as changing HL); the routine is assumed to return with a balanced stack."""
    memo = getattr(image, "writes_memo", None)
    if memo is not None and entry in memo:
        return memo[entry]
    active = set() if active is None else active
    ram_start = getattr(image, "ram_start", 0xF800)
    if entry in active or entry >= ram_start:
        return ALL_REGISTERS
    active.add(entry)
    written: set = set()
    seen: set = set()
    work = [entry]
    try:
        while work:
            pc = work.pop()
            if pc in seen:
                continue
            if pc >= ram_start or len(seen) >= limit:
                written = set(ALL_REGISTERS)
                break
            seen.add(pc)
            length, successors, kind = decode_flow(image, pc)
            if kind in ("indirect", "chained"):
                written = set(ALL_REGISTERS)
                break
            b0 = image[pc]
            written.update(registers_written(image, pc))
            if b0 in (0xDD, 0xFD):
                written.add("ix" if b0 == 0xDD else "iy")
            if kind == "branch" and (b0 == 0xCD or b0 in CALL_CC or b0 & 0xC7 == 0xC7):
                written |= routine_writes(image, successors[0], limit, active)
                work.append(successors[1])
            elif kind != "return":
                work.extend(successors)
    except (KeyError, IndexError):
        written = set(ALL_REGISTERS)
    active.discard(entry)
    result = frozenset(written)
    if memo is not None:
        memo[entry] = result
    return result


def computed_target(image, block: list[int], jump: int):
    """See evaluate_block; the value of HL at the indirect jump."""
    return evaluate_block(image, block, jump)[0]


def summarize_loop(path: list[int], at: int, image, reg: dict, stores: dict) -> bool:
    """A counted loop closed by DJNZ, or by DEC B; JR NZ, at path[at], whose body appears once
    on the path before it: apply the remaining iterations. The body may advance HL by INC HL /
    DEC HL and store a constant through (HL); an inner DEC C; JR NZ loop to the same start nests
    256-step passes. Returns False (no change) for any other loop.
    mslugx $1F3F clears Z80 RAM with LD HL,F800; LD BC,0880; XOR A; LD (HL),A; INC HL; DEC C;
    JR NZ; DEC B; JR NZ and then runs code it stores at the final HL."""
    pc = path[at]
    target = (pc + 2 + ((image[pc + 1] ^ 0x80) - 0x80)) & 0xFFFF
    if target not in path[:at]:
        return False
    body = path[path.index(target):at]
    decremented = image[pc] == 0x20                        # DEC B already applied to B
    if decremented:
        if not body or image[body[-1]] != 0x05:
            return False
        body = body[:-1]
    step, value, inner = 0, None, False
    for index, instruction in enumerate(body):
        b0 = image[instruction]
        if b0 == 0x23:
            step += 1
        elif b0 == 0x2B:
            step -= 1
        elif b0 == 0x77 or b0 == 0x36:
            value = "a" if b0 == 0x77 else image[instruction + 1]
        elif b0 == 0x0D and index + 1 < len(body) and image[body[index + 1]] == 0x20:
            inner = True
        elif b0 == 0x20 and inner:
            jr = body[index]
            if (jr + 2 + ((image[jr + 1] ^ 0x80) - 0x80)) & 0xFFFF != target:
                return False
        else:
            return False
    b, c = reg.get("b"), reg.get("c")
    if not b or len(b) != 3 or b[1]:
        return False
    passes = ((b[0] + 1) & 0xFF if decremented else b[0]) or 256   # B before the decrement
    if inner:
        if not c or len(c) != 3 or c[1]:
            return False
        first = (c[0] + 1) & 0xFF or 256                   # C at loop entry (one DEC C done)
        total = first + 256 * (passes - 1)
    else:
        total = passes
    h, l = reg.get("h"), reg.get("l")
    if step and not (h and l and len(h) == 3 and len(l) == 3 and not h[1] and not l[1]):
        return False
    if step:
        hl = (h[0] << 8 | l[0]) - step                    # value at loop entry
        if value is not None:
            fill = reg.get("a") if value == "a" else (value, 0, None)
            if fill and len(fill) == 3 and not fill[1] and total <= 0x800:
                for i in range(total):
                    stores[(hl + i * step) & 0xFFFF] = fill[0] & 0xFF
        end = (hl + total * step) & 0xFFFF
        reg["h"], reg["l"] = (end >> 8, 0, None), (end & 0xFF, 0, None)
    reg["b"], reg["c"] = (0, 0, None), (0, 0, None) if inner else c
    return True


def evaluate_block(image, block: list[int], end: int):
    """Value of HL at a JP (HL), evaluated over the straight-line block before it.
    Also returns the constant stores of the block and a constant stack pointer, if any.
    Registers hold linear forms (base, scale, symbol): base + scale * symbol, where a symbol
    is an unknown value (a register's value at block entry, or a result the evaluation does
    not model), or ("mem", form): the byte at that address. Constant bank selections
    (LD A,n; IN A,(08h-0Bh)) are collected. Returns (kind, base, stride, banks):
    "code" with stride 0 for a single target, "code" with a stride for a table of code stubs
    at base + index * stride, "pointer" for a table of 16-bit targets at base + index * stride;
    None when HL holds none of these."""
    reg: dict = {}
    shadow: dict = {}                      # BC', DE', HL' (EXX)
    banks: dict[int, int] = {}
    stores: dict[int, int] = {}            # constant bytes written to constant addresses
    sp = None                              # constant stack pointer
    pushed: list | None = []               # values pushed on the path (stack relative to its start)

    def get(name):
        return reg[name] if name in reg else (0, 1, name)

    def fresh(pc, name):
        return (0, 1, f"{name}@{pc:x}")

    def linear(v):
        return len(v) == 3

    def add(x, y, mask, pc):
        if not linear(x) or not linear(y) or x[1] and y[1] and x[2] != y[2]:
            return fresh(pc, "sum")
        return ((x[0] + y[0]) & mask, x[1] + y[1], x[2] if x[1] else y[2])

    def pair(hi, lo, pc):
        h, l = get(hi), get(lo)
        if not linear(h) and not linear(l):
            ha, la = h[1], l[1]
            if linear(ha) and linear(la) and ha[1:] == la[1:] and ha[0] == la[0] + 1:
                return ("ptr", la)
            return fresh(pc, hi + lo)
        if not linear(h) or not linear(l) or h[1]:
            return fresh(pc, hi + lo)
        return ((h[0] << 8) + l[0], l[1], l[2])

    def set_pair(hi, lo, value):
        """A symbolic part stays in the low byte: a table is assumed not to cross a
        256-byte page boundary (each entry is checked when it is used)."""
        if not linear(value):
            reg[hi], reg[lo] = fresh(0, hi), fresh(0, lo)
            return
        reg[hi], reg[lo] = (value[0] >> 8, 0, None), (value[0] & 0xFF, value[1], value[2])

    def const(v):
        return v[0] if linear(v) and not v[1] else None

    def store(address, value):
        if address is not None and value is not None:
            stores[address & 0xFFFF] = value & 0xFF

    queue, position = list(block), 0
    while position < len(queue):
        pc = queue[position]
        position += 1
        b0, b1 = image[pc], image[pc + 1]
        word = b1 | image[pc + 2] << 8
        if b0 == 0x36:                                               # LD (HL),n
            store(const(pair("h", "l", pc)), b1)
        elif 0x70 <= b0 < 0x78 and b0 != 0x76:                       # LD (HL),r
            store(const(pair("h", "l", pc)), const(get(R8[b0 & 7])))
        elif b0 == 0x32:                                             # LD (nn),A
            store(word, const(get("a")))
        elif b0 == 0x22:                                             # LD (nn),HL
            store(word, const(get("l")))
            store(word + 1, const(get("h")))
        elif b0 == 0x31:                                             # LD SP,nn
            sp = word
        elif b0 == 0xF9:                                             # LD SP,HL
            sp = const(pair("h", "l", pc))
        elif b0 in (0xC5, 0xD5, 0xE5) and sp is not None:           # PUSH rr onto a known stack
            sp = (sp - 2) & 0xFFFF
            hi, lo = {0xC5: ("b", "c"), 0xD5: ("d", "e"), 0xE5: ("h", "l")}[b0]
            for address, value in ((sp, const(get(lo))), (sp + 1, const(get(hi)))):
                if value is None:
                    stores.pop(address & 0xFFFF, None)
                else:
                    store(address, value)
        elif b0 in (0xC1, 0xD1, 0xE1, 0xF1) and sp is not None:
            sp = (sp + 2) & 0xFFFF
        elif b0 in (0xF5, 0x33, 0x3B, 0xE3) or b0 in (0xDD, 0xFD) and b1 in (0xE1, 0xE5, 0xE3, 0xF9) \
                or b0 == 0xED and b1 == 0x7B:
            sp = None                                                # stack moved in a way not modelled
        if pushed is not None:
            if b0 in (0xC5, 0xD5, 0xE5):
                pushed.append(pair(*{0xC5: ("b", "c"), 0xD5: ("d", "e"), 0xE5: ("h", "l")}[b0], pc))
            elif b0 == 0xF5:
                pushed.append(fresh(pc, "af"))
            elif b0 in (0xDD, 0xFD) and b1 == 0xE5:
                pushed.append(get("ix" if b0 == 0xDD else "iy"))
            elif b0 in (0xC1, 0xD1, 0xE1) and pushed:
                set_pair(*{0xC1: ("b", "c"), 0xD1: ("d", "e"), 0xE1: ("h", "l")}[b0], pushed.pop())
                continue
            elif b0 == 0xF1 or b0 in (0xDD, 0xFD) and b1 == 0xE1:
                if pushed:
                    pushed.pop()
            elif b0 in (0x31, 0xF9, 0x33, 0x3B, 0xE3) or b0 == 0xED and b1 == 0x7B \
                    or b0 in (0xDD, 0xFD) and b1 in (0xE3, 0xF9):
                pushed = None                                        # stack moved in a way not modelled
        if (b0 == 0xE9 or b0 in (0xDD, 0xFD) and b1 == 0xE9) and pc != end and position < len(queue):
            # the path continues through a computed jump into one table entry: the table
            # index had the value that selects this entry
            value = get("ix" if b0 == 0xDD else "iy") if b0 != 0xE9 else pair("h", "l", pc)
            following = queue[position]
            if linear(value) and value[1] and value[2]:
                for k in range(256):
                    if (value[0] + value[1] * k) & 0xFFFF == following \
                            or value[0] + (value[1] * k & 0xFF) == following:
                        for name, held in list(reg.items()):
                            if linear(held) and held[1] and held[2] == value[2]:
                                mask = 0xFFFF if name in ("ix", "iy") else 0xFF
                                reg[name] = ((held[0] + held[1] * k) & mask, 0, None)
                        for name in ("b", "c", "d", "e", "h", "l", "a"):
                            if name not in reg and value[2] == name:
                                reg[name] = (k & 0xFF, 0, None)
                        break
            continue
        if b0 in (0xDD, 0xFD):                                       # IX and IY as 16-bit values
            index = "ix" if b0 == 0xDD else "iy"
            if b1 == 0x21:
                reg[index] = (image[pc + 2] | image[pc + 3] << 8, 0, None)
                continue
            if b1 in (0x09, 0x19, 0x29, 0x39):
                other = {0x09: pair("b", "c", pc), 0x19: pair("d", "e", pc),
                         0x29: get(index), 0x39: fresh(pc, "sp")}[b1]
                reg[index] = add(get(index), other, 0xFFFF, pc)
                continue
            if b1 in (0xE1, 0x23, 0x2B, 0xE3, 0x2A):
                reg[index] = fresh(pc, index)
        if b0 == 0xD9:                                               # EXX
            for name in ("b", "c", "d", "e", "h", "l"):
                reg[name], shadow[name] = shadow.get(name, (0, 1, name + "'")), get(name)
            continue
        if b0 in (0x36, 0x32, 0x22, 0x31, 0xF9) or 0x70 <= b0 < 0x78 and b0 != 0x76:
            continue
        if b0 == 0xED and b1 == 0xB0:                                # LDIR with known HL, DE, BC
            source, target, count = (const(pair(*names, pc)) for names in (("h", "l"), ("d", "e"), ("b", "c")))
            if source is not None and target is not None and count is not None and 0 < count <= 0x800:
                for i in range(count):
                    address = (source + i) & 0xFFFF
                    try:
                        value = stores[address] if address in stores else image[address]
                    except KeyError:
                        value = None                                 # byte not known statically
                    if value is None:
                        stores.pop((target + i) & 0xFFFF, None)
                    else:
                        store(target + i, value)
                set_pair("h", "l", ((source + count) & 0xFFFF, 0, None))
                set_pair("d", "e", ((target + count) & 0xFFFF, 0, None))
                set_pair("b", "c", (0, 0, None))
                continue
        if b0 == 0xAF:                                               # XOR A
            reg["a"] = (0, 0, None)
            continue
        if b0 & 0xC6 == 0x04 and b0 & 0x38 != 0x30:                  # INC r / DEC r
            name = R8[b0 >> 3 & 7]
            value = get(name)
            reg[name] = (value[0] + (1 if b0 & 1 == 0 else -1) & 0xFF, 0, None) \
                if linear(value) and not value[1] else fresh(pc, name)
            continue
        if (b0 == 0x10 or b0 == 0x20 and position >= 2 and image[queue[position - 2]] == 0x05) \
                and summarize_loop(queue, position - 1, image, reg, stores):
            continue                                                 # DJNZ / DEC B; JR NZ: counted loop summarised
        if b0 in PAIRS:
            set_pair(*PAIRS[b0], (word, 0, None))
        elif b0 & 0xC7 == 0x06 and b0 != 0x36:                 # LD r,n
            reg[R8[b0 >> 3 & 7]] = (b1, 0, None)
        elif b0 in (0x0A, 0x1A):                                     # LD A,(BC) / LD A,(DE)
            reg["a"] = ("mem", pair("b", "c", pc) if b0 == 0x0A else pair("d", "e", pc))
        elif b0 in (0x03, 0x13):                                     # INC BC / INC DE
            names = ("b", "c") if b0 == 0x03 else ("d", "e")
            set_pair(*names, add(pair(*names, pc), (1, 0, None), 0xFFFF, pc))
        elif 0x40 <= b0 < 0x80 and b0 & 7 == 6 and b0 != 0x76:   # LD r,(HL)
            reg[R8[b0 >> 3 & 7]] = ("mem", pair("h", "l", pc))
        elif 0x40 <= b0 < 0x80 and b0 != 0x76 and b0 & 0x38 != 0x30:
            reg[R8[b0 >> 3 & 7]] = get(R8[b0 & 7])                 # LD r,r'
        elif 0x80 <= b0 < 0x88 and b0 != 0x86:                       # ADD A,r
            reg["a"] = add(get("a"), get(R8[b0 & 7]), 0xFF, pc)
        elif b0 in (0xC6, 0xCE, 0xD6):
            # ADD A,n / SUB n; ADC A,n as the high byte of a 16-bit add whose low byte
            # does not carry (tables are assumed not to cross a page, see set_pair)
            # on an index the result is a new index (the code rebases it to the table start)
            a = get("a")
            reg["a"] = fresh(pc, "a") if not linear(a) or a[1] else \
                add(a, ((-b1 if b0 == 0xD6 else b1) & 0xFF, 0, None), 0xFF, pc)
        elif b0 == 0xCB and b1 == 0x27:                              # SLA A
            reg["a"] = add(get("a"), get("a"), 0xFF, pc)
        elif b0 in (0x09, 0x19, 0x29):                               # ADD HL,rr
            other = {0x09: ("b", "c"), 0x19: ("d", "e"), 0x29: ("h", "l")}[b0]
            set_pair("h", "l", add(pair("h", "l", pc), pair(*other, pc), 0xFFFF, pc))
        elif b0 == 0x23:                                             # INC HL
            set_pair("h", "l", add(pair("h", "l", pc), (1, 0, None), 0xFFFF, pc))
        elif b0 == 0xEB:                                             # EX DE,HL
            hl, de = (get("h"), get("l")), (get("d"), get("e"))
            reg["h"], reg["l"], reg["d"], reg["e"] = de[0], de[1], hl[0], hl[1]
        elif b0 == 0xDB and 0x08 <= b1 <= 0x0B:                      # IN A,(n): bank select
            if linear(get("a")) and not get("a")[1]:
                banks[b1 - 0x08] = get("a")[0]
            reg["a"] = fresh(pc, "a")
        elif b0 == 0xCD and (body := straight_routine(image, word)):
            queue[position:position] = body                           # short helper: evaluate inline
        elif b0 == 0xCD or b0 in CALL_CC or b0 & 0xC7 == 0xC7:       # other calls: what they write
            callee = word if b0 & 0xC7 != 0xC7 else b0 & 0x38
            for name in routine_writes(image, callee):
                reg[name] = fresh(pc, name)
        else:
            for name in registers_written(image, pc):
                reg[name] = (0, 1, f"{name}@{pc:x}")                 # (fresh)
    hl = pair("h", "l", end)
    if image[end] in (0xDD, 0xFD) and image[end + 1] == 0xE9:      # JP (IX), JP (IY)
        hl = get("ix" if image[end] == 0xDD else "iy")
    if hl[0] == "ptr":
        base, stride, _ = hl[1]
        target = ("pointer", base, stride, banks) if base >= 0x100 and 0 < stride <= 16 else None
    else:
        base, stride, _ = hl
        target = None if base < 0x100 or stride > 16 else ("code", base, stride, banks)
    top = pushed[-1] if pushed else None
    return target, stores, sp, top


def pointer_table(image, base: int, stride: int, known) -> list[int]:
    """Targets of a table of 16-bit code addresses at base + index * stride, for every 8-bit
    index value (see stub_table); targets in RAM are left to the RAM analysis."""
    targets = set()
    for index in range(256):
        for offset in {stride * index, stride * index & 0xFF}:
            entry = base + offset
            ram_start = getattr(image, "ram_start", 0xF800)
            if entry + 1 >= ram_start:
                continue
            try:
                target = image[entry] | image[entry + 1] << 8
            except KeyError:
                continue                                     # byte not known statically
            if target < ram_start:
                targets.add(target)
    return sorted(targets)


REGISTER_WRITES = {
    "a": {0x3E, 0x3A, 0x0A, 0x1A, 0x7E, 0xF1, 0xDB, 0x2F, 0x17, 0x1F, 0x07, 0x0F, 0x27, 0x3C, 0x3D}
         | set(range(0x78, 0x80)) | set(range(0x80, 0xB8)) | {0xC6, 0xCE, 0xD6, 0xDE, 0xE6, 0xEE, 0xF6},
    "l": {0x2E, 0x6E, 0xE1, 0x2C, 0x2D, 0x2A, 0x21, 0x23, 0x2B, 0x09, 0x19, 0x29, 0x39, 0xEB, 0xE3}
         | set(range(0x68, 0x70)),
    "h": {0x26, 0x66, 0xE1, 0x24, 0x25, 0x2A, 0x21, 0x23, 0x2B, 0x09, 0x19, 0x29, 0x39, 0xEB, 0xE3}
         | set(range(0x60, 0x68)),
    "bc": {0x01, 0x03, 0x0B, 0xC1, 0x06, 0x0E, 0x04, 0x05, 0x0C, 0x0D} | set(range(0x40, 0x50)),
    "de": {0x11, 0x13, 0x1B, 0xD1, 0x16, 0x1E, 0x14, 0x15, 0x1C, 0x1D, 0xEB} | set(range(0x50, 0x60)),
}
REGISTER_WRITES["hl"] = REGISTER_WRITES["l"] | REGISTER_WRITES["h"]


def writes_register(image: bytes, pc: int, name: str) -> bool:
    """Whether the instruction at pc may write the register (a, h, l, bc, de). ED and
    exchanges count as writing everything."""
    b0, b1 = image[pc], image[pc + 1]
    if b0 in (0xED, 0xD9, 0x08, 0xF1):
        return True
    names = {"bc": ("b", "c"), "de": ("d", "e")}.get(name, (name,))
    if b0 == 0xCB or (b0 in (0xDD, 0xFD) and b1 == 0xCB):
        op = b1 if b0 == 0xCB else image[pc + 3]
        return not 0x40 <= op < 0x80 and R8[op & 7] in names    # BIT only reads
    if b0 in (0xDD, 0xFD):
        if b1 & 0xC7 == 0x46 and b1 != 0x76:                     # LD r,(IX+d)
            return R8[b1 >> 3 & 7] in names
        if 0x86 <= b1 <= 0xBE and b1 & 7 == 6:                   # ALU A,(IX+d)
            return "a" in names and b1 < 0xB8
        if b1 in (0xE1, 0xE3, 0xE9):
            return False
        return False                                             # IX/IY or memory only
    return b0 in REGISTER_WRITES[name]


WRITTEN: dict = {}


def registers_written(image, pc: int) -> tuple:
    """The single registers that the instruction at pc may write: writes_register for each of them. It goes
    by the instruction's own bytes, so each kind is looked at once."""
    b0, b1 = image[pc], image[pc + 1]
    kind = b0 if b0 not in (0xCB, 0xDD, 0xFD) else (b0, b1, image[pc + 3] if b1 == 0xCB and b0 != 0xCB else 0)
    names = WRITTEN.get(kind)
    if names is None:
        names = WRITTEN[kind] = tuple(
            name for name in R8 if name and writes_register(image, pc, {"b": "bc", "c": "bc", "d": "de", "e": "de"}.get(name, name)))
    return names


def stub_table(image, base: int, stride: int, limit: int) -> list[int]:
    """Entries of a table of code stubs at base + index * stride. The index is an 8-bit value
    the code computes at run time, so every one of the 256 values is a possible target: all
    are translated (a value past the real table end runs whatever code follows, which is still
    ROM). Each entry also counts with an 8-bit wrapped offset, for scaling done in A."""
    entries = set()
    for index in range(256):
        for offset in {stride * index, stride * index & 0xFF}:
            entry = base + offset
            if entry < limit:
                entries.add(entry)
    return sorted(entries)


def discover_code(image: bytes, limit: int | None = None) -> set[int]:
    """Recursive descent from reset, IM 1 and NMI. Static patterns add entries behind
    indirect control flow: tables of fixed-size code stubs addressed by base + index * stride
    before JP (HL), pointer tables addressed by LD HL,nn before JP (HL), and LD rr,nn / PUSH rr
    return addresses. Including a non-instruction address is harmless: its function only runs
    when execution reaches that address, and it implements the bytes there."""
    limit = len(image) - 4 if limit is None else limit
    found: dict[int, int] = {}
    work = [0x0000, 0x0038, 0x0066]
    indirect = []
    while True:
        while work:
            pc = work.pop()
            if pc in found or pc >= limit:
                continue
            length, successors, kind = decode_flow(image, pc)
            found[pc] = length
            if kind == "indirect":
                indirect.append(pc)
            if image[pc] in (0x01, 0x11, 0x21) and image[pc + 3] == {0x01: 0xC5, 0x11: 0xD5, 0x21: 0xE5}[image[pc]]:
                successors = successors + [image[pc + 1] | image[pc + 2] << 8]
            work.extend(successors)
        for jump in indirect:
            target = computed_target(image, block_before(found, jump), jump) if image[jump] == 0xE9 else None
            if target and not target[3]:
                kind, base, stride, _ = target
                if kind == "pointer":
                    work.extend(pointer_table(image, base, stride, found))
                else:
                    work.extend(stub_table(image, base, stride, limit) if stride else [base])
                continue
            for back in range(3, 20):
                at = jump - back
                if at >= 0 and image[at] == 0x21:
                    table = image[at + 1] | image[at + 2] << 8
                    for entry in range(table, min(table + 256, limit), 2):
                        target = image[entry] | image[entry + 1] << 8
                        if target >= limit:
                            break
                        work.append(target)
                    break
        indirect = []
        if not work:
            return set(found)


RESET_BANKS = (0x1E, 0x0E, 0x06, 0x02)   # bank registers 0-3 ($F000, $E000, $C000, $8000) after reset
WINDOWS = ((0x8000, 0x4000, 3), (0xC000, 0x2000, 2), (0xE000, 0x1000, 1), (0xF000, 0x0800, 0))


def physical(a: int, banks: tuple, size: int) -> int | None:
    """M1 offset of logical address a under the bank registers; None for RAM."""
    if a < 0x8000:
        return a % size
    for start, length, register in WINDOWS:
        if start <= a < start + length:
            return (banks[register] * length + (a - start)) % size
    return None


class RamView:
    """Sound RAM as written by one block of constant stores; other bytes are unknown, or those
    of base (Neo Geo CD: the file loaded into the same RAM)."""

    def __init__(self, stores: dict[int, int], base=None):
        self.stores, self.base = stores, base

    def __getitem__(self, a: int) -> int:
        a &= 0xFFFF
        if a in self.stores or self.base is None:
            return self.stores[a]
        return self.base[a]


class FileView:
    """Z80 RAM holding one file loaded at address 0 (Neo Geo CD driver); bytes past its end are
    unknown (RAM the code may fill)."""

    def __init__(self, data: bytes):
        self.data, self.ram_start = data, len(data)
        self.writes_memo: dict[int, frozenset] = {}

    def __getitem__(self, a: int) -> int:
        a &= 0xFFFF
        if a >= len(self.data):
            raise KeyError(a)
        return self.data[a]


class MappedView(dict):
    """The Z80 address space of a cartridge under fixed bank values ($F800-$FFFF reads 0).
    A byte that was asked for once is kept: the analysis asks for the same ones many times."""

    def __init__(self, image: bytes, banks: tuple):
        super().__init__()
        self.image, self.banks = image, banks
        self.writes_memo: dict[int, frozenset] = {}

    def __missing__(self, a: int) -> int:
        offset = physical(a & 0xFFFF, self.banks, len(self.image))
        value = self[a] = 0 if offset is None else self.image[offset]
        return value


def discover_static(image: bytes, cd: bool = False) -> dict[tuple[str, int, int], tuple[int, bytes]]:
    """Recursive descent over the cartridge address space with bank tracking. A work item is
    a logical address with the bank values the code set on the way there: the reset values,
    constant bank selections (LD A,n; IN A,(08h-0Bh)) on straight-line flow, and those found
    before computed jumps. Returns for every instruction (region, logical address, M1 offset or
    RAM group) -> (instruction key, instruction bytes).
    cd: image is a Neo Geo CD Z80 file loaded at address 0 into Z80 RAM, without banks; every
    instruction is reported as ("ram", address, None)."""
    size = len(image)
    ram_start = len(image) if cd else 0xF800

    def make_view(banks):
        return FileView(image) if cd else MappedView(image, banks)
    views: dict[tuple, MappedView] = {}
    found: dict[tuple, dict[int, int]] = {}
    leaders: dict[tuple, set[int]] = {}
    preds: dict[tuple, dict[int, list[int]]] = {}
    work = [(entry, RESET_BANKS) for entry in (0x0000, 0x0038, 0x0066)]
    indirect: list[tuple[int, tuple]] = []
    ram_entries: set[tuple[int, tuple]] = set()
    ram_groups: list[dict[int, int]] = []          # constant RAM contents written by one block
    ram_found: set[tuple[int, int]] = set()        # (RAM address, group)
    evaluated: set[tuple[int, tuple]] = set()
    # Callbacks saved in a RAM word and later pushed as a return address.
    # Connect writers and readers in either discovery order. The bank mapping
    # for the continuation is the reader's, even if the writer ran elsewhere.
    callbacks: dict[int, set[int]] = {}
    readers: dict[int, set[tuple]] = {}
    while True:
        while work:
            pc, banks = work.pop()
            if pc >= ram_start:
                ram_entries.add((pc, banks))
                continue
            if pc in found.setdefault(banks, {}):
                continue
            if banks not in views:
                views[banks] = make_view(banks)
            view = views[banks]
            try:
                length, successors, kind = decode_flow(view, pc)
                for i in range(length):
                    view[pc + i]
            except KeyError:
                continue                                     # runs into bytes not known statically
            found[banks][pc] = length
            following = banks
            if not cd and view[pc] == 0xDB and 0x08 <= view[pc + 1] <= 0x0B and view[pc - 2] == 0x3E:
                changed = list(banks)
                changed[view[pc + 1] - 0x08] = view[pc - 1]
                following = tuple(changed)
            if kind == "indirect":
                indirect.append((pc, banks))
            if kind != "seq":
                leaders.setdefault(banks, set()).update(successors)
            if kind in ("jump", "return", "indirect"):
                leaders.setdefault(banks, set()).add(pc + length)   # nothing falls through
            try:
                if view[pc] == 0x21 and view[pc + 3] == 0x22:  # LD HL,nn / LD (slot),HL
                    slot = view[pc + 4] | view[pc + 5] << 8
                    if cd or slot >= ram_start:
                        address = view[pc + 1] | view[pc + 2] << 8
                        callbacks.setdefault(slot, set()).add(address)
                        work.extend((address, mapping) for mapping in readers.get(slot, ()))
                if view[pc] == 0x2A and view[pc + 3] in (0xE5, 0xE9):  # LD HL,(slot) / PUSH HL or JP (HL)
                    slot = view[pc + 1] | view[pc + 2] << 8
                    readers.setdefault(slot, set()).add(banks)
                    work.extend((address, banks) for address in callbacks.get(slot, ()))
                if view[pc] in (0x01, 0x11, 0x21) and view[pc + 3] == {0x01: 0xC5, 0x11: 0xD5, 0x21: 0xE5}[view[pc]]:
                    successors = successors + [view[pc + 1] | view[pc + 2] << 8]
                if view[pc] in (0xDD, 0xFD) and view[pc + 1] == 0x21 and view[pc + 4] in (0xC3, 0xCD):
                    # LD IX,nn / LD IY,nn right before a jump or call: a continuation address
                    successors = successors + [view[pc + 2] | view[pc + 3] << 8]
            except KeyError:
                pass
            for target in successors:
                if following == banks:
                    preds.setdefault(banks, {}).setdefault(target & 0xFFFF, []).append(pc)
            work.extend((target & 0xFFFF, following) for target in successors)
        for jump, banks in indirect:
            view = views[banks]
            resolved = False
            for path in paths_before(preds.get(banks, {}), jump):
                try:
                    target = computed_target(view, path, jump)
                except KeyError:
                    continue
                if not target:
                    continue
                resolved = True
                kind, base, stride, selected = target
                changed = list(banks)
                for register, value in selected.items():
                    changed[register] = value
                mapped = tuple(changed)
                if mapped not in views:
                    views[mapped] = make_view(mapped)
                view_t = views[mapped]
                if kind == "pointer":
                    entries = pointer_table(view_t, base, stride, found.get(mapped, {}))
                else:
                    entries = stub_table(view_t, base, stride, ram_start) if stride else [base]
                    if mapped == banks:
                        for entry in entries:              # paths may continue into an entry
                            if jump not in preds.setdefault(banks, {}).setdefault(entry, []):
                                preds[banks][entry].append(jump)
                work.extend((entry, mapped) for entry in entries)
            if resolved:
                continue
            for back in range(3, 20):
                at = jump - back
                try:
                    if at >= 0 and view[at] == 0x21:
                        table = view[at + 1] | view[at + 2] << 8
                        for entry in range(table, min(table + 256, ram_start), 2):
                            target_pc = view[entry] | view[entry + 1] << 8
                            if target_pc >= ram_start:
                                break
                            work.append((target_pc, banks))
                        break
                except KeyError:
                    break
        indirect = []
        # Blocks ending in control flow: constant RAM stores, and returns through a stack
        # the block set to constant contents (LD SP,nn ... LD (HL),n ... RET).
        for banks, pcs in list(found.items()):
            view = views[banks]
            for end in list(pcs):
                if (end, banks) in evaluated:
                    continue
                _, _, kind = decode_flow(view, end)
                if kind == "seq":
                    continue
                evaluated.add((end, banks))
                for path in paths_before(preds.get(banks, {}), end):
                    try:
                        _, stores, sp, top = evaluate_block(view, path + [end], end)
                    except KeyError:
                        continue
                    # cartridge: stores into RAM; CD: the whole address space is RAM, stores may
                    # replace bytes of the loaded file
                    ram = {a: v for a, v in stores.items() if cd or a >= ram_start}
                    if ram and ram not in ram_groups:
                        ram_groups.append(ram)
                    if kind == "return" and sp is not None and sp in stores and sp + 1 in stores:
                        work.append((stores[sp] | stores[sp + 1] << 8, banks))
                    elif kind == "return" and top is not None and len(top) == 3 and not top[1]:
                        work.append((top[0] & 0xFFFF, banks))   # PUSH rr ... RET: jumps to rr
        # RAM code: decode each entry over every group of stores that covers it.
        starts: dict[int, set] = {}                  # CD: found instructions a group overwrites
        if cd:
            for banks, pcs in found.items():
                covering: dict[int, set] = {}            # byte -> every instruction start over it
                for pc, length in pcs.items():
                    for i in range(length):
                        covering.setdefault((pc + i) & 0xFFFF, set()).add(pc)
                for index, group in enumerate(ram_groups):
                    starts[index] = {(pc, banks) for a in group for pc in covering.get(a, ())}
        for index, group in enumerate(ram_groups):
            for entry, banks in list(ram_entries) + sorted(starts.get(index, ())):
                ram_work = [entry]
                ram_view = RamView(group, views[banks] if cd else None)
                while ram_work:
                    pc = ram_work.pop() & 0xFFFF
                    if (pc, index) in ram_found:
                        continue
                    try:
                        _, successors, _ = decode_flow(ram_view, pc)
                    except KeyError:
                        continue                             # byte not known statically
                    ram_found.add((pc, index))
                    for target in successors:
                        target &= 0xFFFF
                        if target >= ram_start or cd and any((target + i) & 0xFFFF in group for i in range(4)):
                            ram_work.append(target)
                        else:
                            work.append((target, banks))
        if not work:
            break
    def encoding(view, pc, length):
        try:
            data = bytes(view[pc + i] for i in range(length))
            return instruction_key(data + bytes(4), 0), data
        except KeyError:
            return None

    out = {}
    for pc, index in ram_found:
        ram_view = RamView(ram_groups[index], views[RESET_BANKS] if cd else None)
        found_key = encoding(ram_view, pc, decode_flow(ram_view, pc)[0])
        if found_key:
            out[("ram", pc, index)] = found_key
    for banks, pcs in found.items():
        for pc, length in pcs.items():
            if cd:
                out[("ram", pc, None)] = encoding(views[banks], pc, length)
                continue
            out[("fixed" if pc < 0x8000 else "banked", pc, physical(pc, banks, size))] = \
                encoding(views[banks], pc, length)
    return out


def native_phases(key: int, steps: dict[int, tuple[str, str]], constants: dict[str, int],
                  indirect: list[int]) -> tuple[int, dict[int, str]]:
    """Reference phases of one encoding, from the opcode fetch to the next fetch."""
    c = constants
    family, op = key & 0xF00, key & 0xFF
    first = key if key < 256 else {KEY_ED: 0xED, KEY_DD: 0xDD, KEY_FD: 0xFD, KEY_CB: 0xCB,
                                   KEY_DDCB: 0xDD, KEY_FDCB: 0xFD}[family]
    phases = {
        c["Z80_M1_T2"]: f"cpu->opcode = 0x{first:02x}; cpu->step = Z80_M1_T3; return pins;",
        c["Z80_M1_T3"]: "pins = _z80_refresh(cpu, pins); cpu->step = Z80_M1_T4; return pins;",
        c["Z80_M1_T4"]: f"cpu->addr = cpu->hl; cpu->step = {first}; return pins;",
    }
    if key < 256:
        cycles = instruction_cycles(key, steps)
        if not cycles:
            raise ValueError("unsupported")
        phases.update({step: code for step, _, code in cycles})
    elif family == KEY_ED:
        phases[0xED] = "pins = _z80_fetch_ed(cpu, pins); cpu->step = Z80_ED_M1_T2; return pins;"
        phases[c["Z80_ED_M1_T2"]] = f"cpu->opcode = 0x{op:02x}; cpu->step = Z80_ED_M1_T3; return pins;"
        phases[c["Z80_ED_M1_T3"]] = "pins = _z80_refresh(cpu, pins); cpu->step = Z80_ED_M1_T4; return pins;"
        phases[c["Z80_ED_M1_T4"]] = f"cpu->step = {256 + op}; return pins;"
        phases.update({step: code for step, _, code in
                       lower_cycles(key, steps, allow_pc_change=True, initial_delta=2)})
    else:
        cycles, guards = prefixed_cycles(key, steps, constants, indirect)
        phases[first] = {0xDD: "pins = _z80_fetch_dd(cpu, pins); cpu->step = Z80_DDFD_M1_T2; return pins;",
                         0xFD: "pins = _z80_fetch_fd(cpu, pins); cpu->step = Z80_DDFD_M1_T2; return pins;",
                         0xCB: "pins = _z80_fetch_cb(cpu, pins); cpu->step = Z80_CB_M1_T2; return pins;"}[first]
        for step, code in cycles:
            if step == 0xCB:
                code = "pins = _z80_fetch_cb(cpu, pins); cpu->step = Z80_DDFDCB_STEP; return pins;"
            for guard_step, byte in guards:
                if step == guard_step:
                    if "cpu->opcode = _gd();" in code:
                        code = code.replace("cpu->opcode = _gd();", f"cpu->opcode = 0x{byte:02x};")
                    elif "cpu->opcode=_gd();" in code:
                        code = code.replace("cpu->opcode=_gd();", f"cpu->opcode=0x{byte:02x};")
                    else:
                        raise ValueError("Unexpected guard phase")
            phases[step] = code
    return c["Z80_M1_T2"], phases


def native_function(name: str, start: int, phases: dict[int, str],
                    constants: dict[str, int], chain: str = "") -> tuple[str, int]:
    """Straight-line C++ for the phases; returns the code and the longest tick path."""
    def target(text: str) -> int:
        return int(text) if text.isdigit() else constants[text]
    edges: dict[int, list[int]] = {}
    bodies: dict[int, str] = {}
    pending = [start]
    while pending:
        step = pending.pop()
        if step in bodies:
            continue
        code = phases[step].replace("if (pins & Z80_WAIT) return pins; ", "")
        if "Z80_WAIT" in code or "_wait" in code:
            raise ValueError(f"WAIT handling left in phase {step}")
        code = code.replace("return _z80_fetch(cpu, pins);", "pins = z80n_fetch(cpu, pins); return z80n_last(cpu, pins);")
        code = re.sub(r"_z80_fetch\(cpu,\s*pins\)", "z80n_fetch(cpu, pins)", code)
        successors = []

        def jump(match):
            successors.append(target(match[1]))
            return f"pins = z80n_tick(cpu, pins); goto L{successors[-1]};"
        code = re.sub(r"cpu->step\s*=\s*(\w+);\s*return pins;", jump, code)
        code = re.sub(r"(?<!z80n_last\(cpu, pins\); )\breturn pins;", "return z80n_last(cpu, pins);", code)
        if chain:
            code = code.replace("return z80n_last(cpu, pins);", f"pins = z80n_last(cpu, pins); {chain}")
        if "cpu->step" in code:
            raise ValueError(f"Unconverted phase {step}")
        bodies[step] = code
        edges[step] = successors
        pending.extend(successors)
    longest: dict[int, int] = {}

    def length(step: int) -> int:
        if step not in longest:
            longest[step] = 1 + max((length(s) for s in edges[step]), default=0)
        return longest[step]
    lines = [f"static uint64_t {name}(z80_t *cpu, uint64_t pins)", "{"]
    for step in [start] + sorted(s for s in bodies if s != start):
        label = "" if step == start else f"L{step}: "
        lines.append(f"    {label}pins &= ~(Z80_CTRL_PIN_MASK | Z80_RETI); {bodies[step]}")
    lines.append("}")
    return "\n".join(lines) + "\n", length(start)

def write_rows(output, values, width: int) -> None:
    for start in range(0, len(values), width):
        output.write("    " + ", ".join(values[start:start + width]) + ",\n")


def write_ticks(output, name: str, cycles: list[tuple[int, int, str]]) -> None:
    output.write(f"static constexpr Z80AotTick {name}[] = {{\n")
    for _, _, code in cycles:
        output.write(f"    [](z80_t *cpu, uint64_t pins) -> uint64_t {{ {code.strip()} }},\n")
    output.write("};\n")


def key_length(key: int) -> int:
    family, op = key & 0xF00, key & 0xFF
    if key < 256:
        return unprefixed_length(key)
    if family == KEY_ED:
        return 4 if op in (0x43, 0x4B, 0x53, 0x5B, 0x63, 0x6B, 0x73, 0x7B) else 2
    if family == KEY_CB:
        return 2
    if family in (KEY_DDCB, KEY_FDCB):
        return 4
    return 1 + unprefixed_length(op) + (1 if op in INDIRECT_BYTES else 0)


def ram_code(fixed: bytes, code: set[int]) -> list[tuple[int, int]]:
    # fixed: the logical image $0000-$F7FF under the reset mapping (padded)
    """Statically known RAM instructions: constant bytes stored by straight-line
    fixed code (LD A,n / LD rr,nn followed by LD (HL),n, LD (nn),HL, LD (nn),A
    or LD (HL),A) at addresses that code jumps or calls into. The runtime checks
    the opcode bytes in RAM before it uses such an entry."""
    stores: dict[int, set[int]] = {}
    labels = set()
    for pc in code:
        length, successors, kind = decode_flow(fixed, pc)
        labels.update(target for target in successors if target != pc + length)
    state: dict[str, int] = {}
    previous_end = -1
    for pc in sorted(code):
        length, successors, kind = decode_flow(fixed, pc)
        if pc in labels or pc != previous_end:
            state = {}
        byte, imm8 = fixed[pc], fixed[pc + 1]
        imm16 = fixed[pc + 1] | fixed[pc + 2] << 8
        def store(address: int, value: int) -> None:
            if address >= 0xF800:
                stores.setdefault(address & 0xFFFF, set()).add(value & 0xFF)
        if byte == 0x3E:
            state["a"] = imm8
        elif byte in (0x01, 0x11, 0x21):
            state[{0x01: "bc", 0x11: "de", 0x21: "hl"}[byte]] = imm16
        elif byte == 0x36 and "hl" in state:
            store(state["hl"], imm8)
        elif byte == 0x22 and "hl" in state:
            store(imm16, state["hl"])
            store(imm16 + 1, state["hl"] >> 8)
        elif byte == 0x32 and "a" in state:
            store(imm16, state["a"])
        elif byte == 0x77 and "a" in state and "hl" in state:
            store(state["hl"], state["a"])
        elif byte not in (0x00, 0xD3, 0xF3, 0xFB):
            state = {}
        previous_end = pc + length if kind == "seq" else -1
    entries = set()
    work = [target for pc in code for target in decode_flow(fixed, pc)[1] if 0xF800 <= target < 0x10000]
    seen = set()
    while work:
        address = work.pop()
        if address in seen or address not in stores or address > 0xFFFF:
            continue
        seen.add(address)
        for first in stores[address]:
            if first in (0xCB, 0xDD, 0xED, 0xFD):
                continue  # prefixed RAM code would need its following bytes as well
            entries.add((address, first))
            length = unprefixed_length(first)
            known = [first] + [next(iter(stores[address + k])) if len(stores.get(address + k, ())) == 1 else None
                               for k in range(1, length)]
            if None in known:
                continue  # operand written at run time: successors are not static
            ram = bytearray(0x10008)
            ram[address:address + length] = bytes(known)
            work.extend(target for target in decode_flow(bytes(ram), address)[1] if 0xF800 <= target <= 0xFFFF)
    return sorted(entries)


MACROS = """#define _gd() _z80_get_db(pins)
#define _mread(address) pins = _z80_set_ab_x(pins, address, Z80_MREQ | Z80_RD)
#define _mwrite(address, data) pins = _z80_set_ab_db_x(pins, address, data, Z80_MREQ | Z80_WR)
#define _ioread(address) pins = _z80_set_ab_x(pins, address, Z80_IORQ | Z80_RD)
#define _iowrite(address, data) pins = _z80_set_ab_db_x(pins, address, data, Z80_IORQ | Z80_WR)
#define _cc_nz (!(cpu->f & Z80_ZF))
#define _cc_z (cpu->f & Z80_ZF)
#define _cc_nc (!(cpu->f & Z80_CF))
#define _cc_c (cpu->f & Z80_CF)
#define _cc_po (!(cpu->f & Z80_PF))
#define _cc_pe (cpu->f & Z80_PF)
#define _cc_p (!(cpu->f & Z80_SF))
#define _cc_m (cpu->f & Z80_SF)
"""
UNDEF = "".join(f"#undef {macro}\n" for macro in (
    "_gd", "_mread", "_mwrite", "_ioread", "_iowrite",
    "_cc_nz", "_cc_z", "_cc_nc", "_cc_c", "_cc_po", "_cc_pe", "_cc_p", "_cc_m"))
ALL_KEYS = range(0x700)


def encodings(keys) -> tuple[dict, dict, dict]:
    """Per-tick phases of the given instruction keys: unprefixed and ED keys as consecutive
    phases, prefixed keys as explicit step lists with guards. Chained prefixes are left out."""
    steps = read_reference_steps()
    constants, indirect = read_reference_constants()
    entries, prefixed, deltas = {}, {}, {}
    for opcode in sorted(keys):
        if opcode < 256:
            cycles = instruction_cycles(opcode, steps)
        elif opcode & 0xF00 == KEY_ED:
            cycles = lower_cycles(opcode, steps, allow_pc_change=True, initial_delta=2)
        else:
            try:
                prefixed[opcode] = prefixed_cycles(opcode, steps, constants, indirect)
            except ValueError as error:
                if "chained prefixes" not in str(error):
                    raise
            continue
        if cycles:
            entries[opcode] = cycles
            for step, delta, _ in cycles[1:]:
                # Undocumented ED mirrors share continuation phases; the PC advance must agree.
                if deltas.get(step, delta) != delta:
                    raise ValueError(f"Z80 cycle {step} has conflicting PC advances")
                deltas[step] = delta
    return entries, prefixed, deltas


def generate_generic(destination: Path) -> int:
    """Every Z80 encoding as per-tick phases and as one native function. Independent of any
    game: the launcher decodes the opcode bytes at the current address and dispatches here."""
    steps = read_reference_steps()
    constants, indirect = read_reference_constants()
    entries, prefixed, deltas = encodings(ALL_KEYS)
    with destination.open("w", encoding="ascii", newline="\n") as output:
        output.write("// Generated by tools/recomp_z80.py --generic from third_party/chips/chips/z80.h.\n")
        output.write(MACROS)
        key_native = {}
        for key in sorted(set(entries) | set(prefixed)):
            start, phases = native_phases(key, steps, constants, indirect)
            code_text, ticks = native_function(f"z80k_{key:03x}", start, phases, constants)
            output.write(code_text)
            key_native[key] = ticks

        def instruction(key: int, ticks_name: str, first: int, count: int, steps_name: str = "nullptr",
                        guards=((0, 0), (0, 0))) -> str:
            return (f"{{0x{key:03x}, {first}, {count}, {ticks_name}, {steps_name}, "
                    f"{{{guards[0][0]}, {guards[1][0]}}}, {{{guards[0][1]}, {guards[1][1]}}}, "
                    f"{key_length(key)}, z80k_{key:03x}, {key_native[key]}}}")
        for opcode, cycles in entries.items():
            name = f"z80_op_{opcode:03x}"
            write_ticks(output, f"{name}_ticks", cycles)
            first = cycles[1][0] if len(cycles) > 1 else 0
            output.write(f"static constexpr Z80AotInstruction {name} = "
                         f"{instruction(opcode, name + '_ticks', first, len(cycles))};\n")
        for opcode, (cycles, guards) in prefixed.items():
            name = f"z80_op_{opcode:03x}"
            if len({step for step, _ in cycles}) != len(cycles) or len(cycles) > 255 or len(guards) > 2:
                raise ValueError(f"Unexpected phase list for Z80 key {opcode:03x}")
            write_ticks(output, f"{name}_ticks", [(step, 0, code) for step, code in cycles])
            output.write(f"static constexpr uint16_t {name}_steps[] = {{"
                         + ", ".join(str(step) for step, _ in cycles) + "};\n")
            guards = list(guards) + [(0, 0)] * (2 - len(guards))
            output.write(f"static constexpr Z80AotInstruction {name} = "
                         f"{instruction(opcode, name + '_ticks', 0, len(cycles), name + '_steps', guards)};\n")
        entries.update(prefixed)
        # These are CPU interrupt bus sequences rather than instructions.
        # IM 0 is separate: it executes a bus-supplied opcode.
        interrupt_cycles = []
        for name in ("int_im1", "int_im2", "nmi"):
            first = next(step for step, (_, label) in steps.items() if label == name)
            interrupt_cycles.extend(lower_cycles(first, steps, allow_pc_change=True))
        first = interrupt_cycles[0][0]
        if [step for step, _, _ in interrupt_cycles] != list(range(first, first + len(interrupt_cycles))):
            raise ValueError("Non-consecutive Z80 interrupt phases")
        output.write(f"static constexpr uint16_t z80_aot_first_interrupt = {first};\n")
        write_ticks(output, "z80_aot_interrupt_ticks", interrupt_cycles)
        output.write(UNDEF)
        begin, end = min(deltas, default=0), max(deltas, default=0)
        # Identifies this translation in save states (origin records of interrupted instructions).
        output.write(f"\nstatic constexpr uint32_t z80_aot_crc = 0x{zlib.crc32(CHIPS_Z80.read_bytes()):08x};\n")
        output.write(f"static constexpr uint16_t z80_aot_first_cycle = {begin};\n")
        output.write("static constexpr uint8_t z80_aot_pc_deltas[] = {\n")
        write_rows(output, [str(deltas.get(step, 0)) for step in range(begin, end + 1)], 16)
        output.write("};\n\n/* Instruction by key; nullptr for chained prefixes (reference core). */\n"
                     "static constexpr const Z80AotInstruction *z80_aot_key[0x700] = {\n")
        write_rows(output, [f"&z80_op_{key:03x}" if key in entries else "nullptr" for key in ALL_KEYS], 8)
        output.write("};\n")
    print(f"Generated {len(key_native)} encoding functions")
    return len(key_native)


# DD/FD followed by another prefix: the reference core runs these one prefix at a time; no
# compiled encoding exists (no Neo Geo driver uses them).
CHAINED_KEYS = {KEY_DD | 0xDD, KEY_DD | 0xED, KEY_DD | 0xFD, KEY_FD | 0xDD, KEY_FD | 0xED, KEY_FD | 0xFD}


def generate_game(image: bytes, destination: Path) -> int:
    """image: the whole M1 ROM as loaded. Writes the static translation table of one cartridge:
    every statically discovered instruction (fixed window by address, banked windows by M1
    offset, RAM code by address with its bytes) with its encoding. At run time these name the
    compiled encoding to run, without decoding (src/z80_game.h)."""
    located = discover_static(image)
    fixed_keys, banked, ram = {}, {}, {}
    for (region, address, where), value in located.items():
        if not value or value[0] in CHAINED_KEYS:
            continue
        key, data = value
        if region == "fixed":
            fixed_keys[address] = (key, data)
        elif region == "banked":
            banked.setdefault(where, (key, data))
        else:
            ram.setdefault((address, data), key)

    def entry(key, data):
        padded = (data + bytes(4))[:4]
        return f"{{0x{key:03x}, {len(data)}, {{{', '.join(f'0x{b:02x}' for b in padded)}}}}}"

    with destination.open("w", encoding="ascii", newline="\n") as output:
        output.write("/* Generated from local cartridge data. Keep this file out of version control. */\n")
        output.write('#include "z80_game.h"\n')
        output.write("static const Z80GameCode z80_game_fixed[0x8000] = {\n")
        write_rows(output, [entry(*fixed_keys[pc]) if pc in fixed_keys else "{0}" for pc in range(0x8000)], 4)
        # each list ends with a sentinel (C has no empty arrays); the counts leave it out
        output.write("};\nstatic const Z80GameBanked z80_game_banked[] = {\n")
        write_rows(output, [f"{{0x{where:06x}, {entry(*banked[where])}}}" for where in sorted(banked)]
                   + ["{0xFFFFFFFF, {0}}"], 2)
        assert all(address <= 0xFFFF for address, _ in ram), "RAM entries are 16-bit addresses"
        output.write("};\nstatic const Z80GameRam z80_game_ram[] = {\n")
        write_rows(output, [f"{{0x{address:04x}, {entry(key, data)}}}" for (address, data), key in sorted(ram.items())]
                   + ["{0, {0}}"], 2)
        output.write("};\n")
        output.write(f"const Z80GameTable ngl_z80_game = {{Z80_GAME_FORMAT, 0x{zlib.crc32(image):08x}u, {len(image)}u,\n"
                     f"    z80_game_fixed, z80_game_banked, {len(banked)}, z80_game_ram, {len(ram)}}};\n")
    print(f"Static table: {len(fixed_keys)} fixed, {len(banked)} banked, {len(ram)} RAM instructions")
    return len(fixed_keys) + len(banked) + len(ram)


def generate_cd(files: list[bytes], destination: Path) -> int:
    """files: the Z80 files of one Neo Geo CD (every *.Z80 on the disc). Each is analysed as
    loaded at address 0 of Z80 RAM. Writes every statically discovered instruction by address
    (RAM entries; size 0 marks a CD table). At run time an entry applies when the encoding in RAM
    at that address is the one found (the compiled encodings read their operands from RAM)."""
    ram: dict[tuple[int, bytes], int] = {}
    for data in files:
        if not 0 < len(data) <= 0x10000:
            raise ValueError("a Neo Geo CD Z80 file holds 1 byte to 64 KiB")
        for (_, address, _), value in discover_static(data, cd=True).items():
            if value and value[0] not in CHAINED_KEYS:
                ram.setdefault((address, value[1]), value[0])

    def entry(key, data):
        padded = (data + bytes(4))[:4]
        return f"{{0x{key:03x}, {len(data)}, {{{', '.join(f'0x{b:02x}' for b in padded)}}}}}"

    with destination.open("w", encoding="ascii", newline="\n") as output:
        output.write("/* Generated from local disc data. Keep this file out of version control. */\n")
        output.write('#include "z80_game.h"\n')
        assert all(address <= 0xFFFF for address, _ in ram), "RAM entries are 16-bit addresses"
        output.write("static const Z80GameRam z80_game_ram[] = {\n")
        write_rows(output, [f"{{0x{address:04x}, {entry(key, data)}}}" for (address, data), key in sorted(ram.items())]
                   + ["{0, {0}}"], 2)
        output.write("};\n")
        output.write(f"const Z80GameTable ngl_z80_game = {{Z80_GAME_FORMAT, 0u, 0u,\n"
                     f"    NULL, NULL, 0, z80_game_ram, {len(ram)}}};\n")
    print(f"Static table (CD): {len(ram)} instructions from {len(files)} Z80 file(s)")
    return len(ram)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generic", type=Path, metavar="OUTPUT",
                        help="write every encoding (independent of any game) and exit")
    parser.add_argument("m1_rom", type=Path, nargs="?",
                        help="the cartridge Z80 program (whole M1 ROM, as extracted)")
    parser.add_argument("output", type=Path, nargs="?", help="generated per-game include file")
    parser.add_argument("--cd", type=Path, nargs="+", metavar="Z80_FILE",
                        help="Neo Geo CD: the Z80 files of one disc; the output is the positional argument")
    args = parser.parse_args()
    if args.generic:
        generate_generic(args.generic)
        return
    if args.cd:
        if not args.m1_rom or args.output:
            parser.error("give --cd Z80_FILE... -- OUTPUT")
        generate_cd([path.read_bytes() for path in args.cd], args.m1_rom)
        return
    if not args.m1_rom or not args.output:
        parser.error("give --generic OUTPUT, or an M1 ROM and an output file")
    image = args.m1_rom.read_bytes()
    if not 0 < len(image) <= 0x400000:
        parser.error("input must be an M1 ROM image (1 byte to 4 MiB)")
    generate_game(image, args.output)


if __name__ == "__main__":
    main()
