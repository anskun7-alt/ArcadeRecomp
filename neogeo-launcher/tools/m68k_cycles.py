"""Extract the 68000 base timings from m68kmake output without linking any CPU handlers."""
from pathlib import Path
import re
import sys


def base_cycles(source):
    table = source.split('m68k_opcode_handler_table[] =', 1)[1].split('};', 1)[0]
    cycles = bytearray(65536)
    # Later, more specific records override the earlier masks. Variable shift
    # costs are already accounted for by the emitter.
    for row in table.splitlines():
        if not row.lstrip().startswith('{m68k_op_'):
            continue
        fields = re.search(r',\s*(0x\w+),\s*(0x\w+),\s*\{\s*(\d+),', row)
        if not fields:
            raise ValueError(f'Unrecognized timing record: {row}')
        mask, match, cost = (int(s, 0) for s in fields.groups())
        free = 0xffff ^ mask
        bits = free
        while True:
            cycles[match | bits] = cost
            if not bits:
                break
            bits = (bits - 1) & free
    if cycles[0x4e71] != 4 or cycles[0x4e75] != 16:
        raise ValueError('Missing 68000 timings')
    return cycles


if __name__ == '__main__':
    data = base_cycles(Path(sys.argv[1]).read_text(encoding='latin1'))
    Path(sys.argv[2]).write_text(''.join(','.join(map(str, data[i:i+32])) + ',\n'
                                        for i in range(0, len(data), 32)), encoding='ascii')
