"""Media-free checks for an unstripped static build. Run with the CMake build directory."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


BIN = Path(sys.argv.pop(1) if len(sys.argv) > 1 else 'build/cmake').resolve()
sys.path.insert(0, str(Path(__file__).resolve().parent))
from recomp_ngcd import copied_code
from recomp_z80 import discover_static


class StaticDiscovery(unittest.TestCase):
    def test_return_through_saved_word(self):
        # Two independent roots, so either the reader or writer can be found first.
        writer = bytes.fromhex('21 8000 22 02fa c9')
        reader = bytes.fromhex('2a 02fa e5 c9')
        for first, second in ((writer, reader), (reader, writer)):
            image = bytearray([0xc9] * 0x8000)
            image[:len(first)] = first
            image[0x38:0x38 + len(second)] = second
            image[0x80:0x84] = bytes.fromhex('fd 71 09 c9')
            entry = ('fixed', 0x80, 0x80)
            self.assertEqual(discover_static(bytes(image))[entry][1], image[0x80:0x83])
            # An unrelated RAM read must not turn a stored data pointer into code.
            image[image.index(reader) + 1] = 4
            self.assertNotIn(entry, discover_static(bytes(image)))

    def test_code_stored_after_counted_fill(self):
        # Clear $F800-$FF7F with an inner DEC C and an outer DEC B; JR NZ loop, then
        # store OUT (0Ch),A; JR $ at the final HL and enter it with PUSH HL; RETN.
        image = bytearray([0xc9] * 0x8000)
        code = bytes.fromhex('2100f8 018008 af 77 23 0d 20fb 05 20f8 f9 e5 36d3 23 360c 23 3618 23 36fe ed45')
        image[0x100:0x100 + len(code)] = code
        image[:3] = bytes.fromhex('c30001')
        found = discover_static(bytes(image))
        self.assertTrue(any(key[0] == 'ram' and key[1] == 0xff80 for key in found))
        self.assertTrue(any(key[0] == 'ram' and key[1] == 0xff82 for key in found))

    def test_terminated_copy(self):
        # LEA $60(absolute),A0 followed by a call to a shared copy loop.
        for body, keep in [('0c50 ffff 6608 0c68 ffff 0002 6704 32d8 60ee', 0),
                           ('32d8 0c68 ffff fffe 66f6 0c50 ffff 66f0', 2)]:
            with self.subTest(body=body):
                caller = bytes.fromhex('41f9 0000 0060').ljust(40, b'\x00') + bytes.fromhex('4eb9 0000 0040')
                code = bytes.fromhex('43f9 0010 0200 ' + body + ' 4e75')
                program = caller.ljust(64, b'\x00') + code
                data = bytes.fromhex('4e71 ffff 4e75 ffff ffff')
                image = program.ljust(96, b'\x00') + data
                self.assertEqual(copied_code(image), [(96, 0x100200, data[:6 + keep])])
                self.assertEqual(copied_code(image[:-2]), [])


    def test_code_built_through_pointer(self):
        # The level 1 vector uses $100200. LEA $100200,A0 / MOVE.L #$33FC0002,(A0)+ /
        # MOVE.L #$003C000C,(A0)+ / MOVE.W #$4E73,(A0)+ / RTS stores MOVE.W #2,$3C000C / RTE.
        image = bytearray(0x200)
        image[0x64:0x68] = bytes.fromhex('0010 0200')
        image[0x100:0x116] = bytes.fromhex('41f9 0010 0200 20fc 33fc 0002 20fc 003c 000c 30fc 4e73 4e75')
        self.assertIn((0x100, 0x100200, bytes.fromhex('33fc 0002 003c 000c 4e73')), copied_code(bytes(image)))
        image[0x64:0x68] = bytes(4)   # no vector or call uses the destination
        self.assertEqual(copied_code(bytes(image)), [])

    def test_indexed_copy_table(self):
        # LEA $100200,A0 / MOVE.W 6(SP),D1 / ADD.W D1,D1 / MOVE.W (counts,PC,D1.W),D0 / ADD.W D1,D1 /
        # MOVEA.L (sources,PC,D1.W),A1 / MOVE.W (A1)+,(A0)+ / DBRA D0 / RTS; two variants of 4 and 2 words.
        image = bytearray(0x200)
        image[0x64:0x68] = bytes.fromhex('0010 0200')
        image[0x100:0x128] = bytes.fromhex('41f9 0010 0200 322f 0006 d241 303b 1010 d241 227b 100e 30d9 51c8 fffc 4e75'
                                           ' 0003 0001 0000 0140 0000 0148')
        image[0x140:0x14c] = bytes.fromhex('4e71 4e71 4e71 4e73 4e71 4e73')
        found = copied_code(bytes(image))
        self.assertIn((0x140, 0x100200, bytes.fromhex('4e71 4e71 4e71 4e73')), found)
        self.assertIn((0x148, 0x100200, bytes.fromhex('4e71 4e73')), found)
        image[0x11a] = 0x4e   # DBRA replaced: not a copy loop
        self.assertEqual(copied_code(bytes(image)), [])


class StaticBuild(unittest.TestCase):
    def test_reference_cores_absent(self):
        for exe in ('neogeo-launcher', 'm68krecomp'):
            with self.subTest(exe=exe):
                symbols = subprocess.check_output(['nm', '-C', BIN / exe], text=True)
                self.assertTrue(symbols.strip(), 'use an unstripped build')
                for symbol in ('m68k_execute', 'm68ki_instruction_jump_table', 'z80_tick', 'z80_decode_key'):
                    self.assertIsNone(re.search(r'\b' + symbol + r'\b', symbols), symbol)

    def test_reference_flags_rejected_before_loading_media(self):
        for flag in ('--interpreter', '--verify', '--learn'):
            args = [BIN / 'neogeo-launcher', 'unused.zip', '--headless', '1', flag]
            with self.subTest(flag=flag):
                result = subprocess.run(args + (['.'] if flag == '--learn' else []), capture_output=True)
                self.assertEqual(result.returncode, 2)
                self.assertIn(b'NGL_REFERENCE_CPUS', result.stderr)

    def translate(self, data, callee):
        # JSR $240.W, inline data, RTS. No extra entry points or sweep.
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / 'sample.bin'
            caller = bytes.fromhex('4eb8 0240 ' + data + ' 4e75')
            image.write_bytes(caller.ljust(64, b'\xff') + bytes.fromhex(callee))
            subprocess.run([BIN / 'm68krecomp', '--raw', image, '--base', '0x200', '--entry', '0x200',
                            '--out', tmp, '--exact', '--ram'], check=True, capture_output=True)
            table = next(Path(tmp).glob('*recomp_table.c')).read_text()
            return {int(a, 16) for a in re.findall(r'\{0x([0-9A-F]{6})u,', table)}

    def test_terminated_records(self):
        # A0 reads a word key and one word per record. Negative key ends the list.
        code = '2057 3018 6b04 3218 60f8 2e88 4e75'
        for count in (0, 1, 5):
            with self.subTest(count=count):
                starts = self.translate('0002 abcd ' * count + '8000', code)
                self.assertIn(0x206 + count * 4, starts)
                self.assertNotIn(0x204, starts)

    def test_argument_slot_is_not_return_address(self):
        # MOVEM saves eight registers, so the return address is at $20(A7). Reading the
        # argument at $24(A7) and advancing the one at $28(A7) does not move the return.
        starts = self.translate('4fef 0018', '48e7 3f30 226f 0024 54af 0028 4cdf 0cfc 4e75')
        self.assertIn(0x204, starts)
        self.assertNotIn(0x206, starts)

    def test_return_slot_after_push(self):
        # One register pushed: the return address is at 4(A7) and moves by two bytes.
        starts = self.translate('ffff', '2f08 206f 0004 54af 0004 205f 4e75')
        self.assertIn(0x206, starts)
        self.assertNotIn(0x204, starts)

    def test_cursor_across_call(self):
        # Pop A0, call a helper, advance A0 by six bytes and jump through it.
        starts = self.translate('ffff ffff ffff', '205f 6106 41e8 0006 4ed0 4e75')
        self.assertIn(0x20a, starts)

    def test_string_after_inline_argument(self):
        # A word argument precedes a zero-terminated string, scanned after a call.
        code = '205f 3218 6106 3018 66fc 4ed0 4e75'
        for count in (0, 3, 10):
            with self.subTest(count=count):
                starts = self.translate('0000 ' + 'ffff ' * count + '0000', code)
                self.assertIn(0x208 + count * 2, starts)


class StaticTables(unittest.TestCase):
    def translate(self, parts, ram=False, patched=None, base=0x200):
        # parts: {offset from base: hex}; one entry at $200, no sweep.
        image = bytearray(b'\xff' * (0x400 - base))
        for offset, text in parts.items():
            code = bytes.fromhex(text)
            image[offset:offset + len(code)] = code
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'sample.bin'
            path.write_bytes(bytes(image))
            args = [BIN / 'm68krecomp', '--raw', path, '--base', hex(base), '--entry', '0x200', '--out', tmp, '--exact']
            if ram:
                args.append('--ram')
            if patched:
                (Path(tmp) / 'patched.txt').write_text(patched)
                args += ['--patched-list', Path(tmp) / 'patched.txt']
            subprocess.run(args, check=True, capture_output=True)
            table = next(Path(tmp).glob('*recomp_table.c')).read_text()
            source = ''.join(f.read_text() for f in Path(tmp).glob('*recomp_0*.c'))
            self.generated_table = table
            return {int(a, 16) for a in re.findall(r'\{0x([0-9A-F]{6})u,', table)}, source

    def test_callback_layout(self):
        # Synthetic A2-relative object at a negative displacement. The same test
        # also checks that the default translator never emits the pilot ABI.
        code = ('357c 4eb9 ffc0 257c 00000400 ffc2 '
                '357c 4e71 ffc6 357c 4e71 ffc8 357c 4e71 ffca '
                '357c 4eb9 ffc6 257c 00000500 ffc8 '
                '357c 4ef9 ffcc 257c 00000600 ffce 4e75')
        _, source = self.translate({0: code}, ram=True)
        cache = BIN / 'CMakeCache.txt'
        if cache.exists() and 'NGL_STATIC_CALLBACKS:BOOL=ON' in cache.read_text():
            for kind in ('pointer', 'skip', 'branch'):
                self.assertEqual(source.count('ngl_bind_' + kind + '('), 3)
        else:
            self.assertNotIn('ngl_bind_', source)
        for broken in (code.replace('4ef9', '4e75'), code.replace('357c 4ef9', '377c 4ef9'),
                       code.replace('ffca', 'ffb0')):
            with self.subTest(broken=broken):
                _, source = self.translate({0: broken}, ram=True)
                self.assertNotIn('ngl_bind_', source)
        _, source = self.translate({0: code}, ram=True, patched='000202 2\n')
        self.assertNotIn('ngl_bind_', source)

    def test_callback_sources(self):
        # A2-relative object, literal first slot and a sparse table around A1.
        # The table includes a negative displacement and an odd destination.
        head = ('357c 4eb9 ffc0 257c 00000200 ffc2 '
                '357c 4e71 ffc6 357c 4e71 ffc8 357c 4e71 ffca '
                '357c 4eb9 ffc6 257c 00000200 ffc8 357c 4ef9 ffcc ')
        tail = '43f9 00000300 d2c0 2551 ffce 4e75'
        def edges(body):
            self.translate({0: head + body, 0xfc: '00000200 00000201 00000200'}, ram=True)
            return self.generated_table.partition('callback_edges[]')[2].partition('};')[0]
        result = edges(tail)
        cache = BIN / 'CMakeCache.txt'
        if cache.exists() and 'NGL_STATIC_CALLBACKS:BOOL=ON' in cache.read_text():
            self.assertIn('2, 0xFFFFFFFFu, 0x000200u', result)
            self.assertIn('14, 0x000002FCu, 0x000200u', result)
            self.assertIn('14, 0x00000304u, 0x000200u', result)
            self.assertNotIn('14, 0x00000300u', result)
            self.assertNotIn('14, ', edges(tail.replace('d2c0', 'd0c0')))
        else:
            self.assertFalse(result)

    def test_stored_offset_table(self):
        # T at $240, separate base $248. An unused slot precedes the RTS.
        code = '43f9 00000240 3231 0000 43f9 00000248 43f1 1000 2b49 0010 4e75'
        def entries(body):
            return self.translate({0: body, 0x40: '0001 0010 0010 0010',
                                   0x48: '0020', 0x58: '4e75', 0x68: '4e75'}, ram=True)[0]
        self.assertIn(0x258, entries(code))
        self.assertNotIn(0x268, entries(code))
        for broken in (code.replace('43f1 1000', '43f1 2000'), code.replace('2b49', '2b48')):
            self.assertNotIn(0x258, entries(broken))

    def test_text_continuation(self):
        parts = {0: '4e75', 0x30: '4142 43ff 4e75 7000 4e75',
                 0x50: '4142 4300 4e75', 0x60: '0102 03ff 4e75'}
        starts, _ = self.translate(parts)
        self.assertIn(0x234, starts)
        for address in (0x236, 0x254, 0x264):
            self.assertNotIn(address, starts)
        self.assertNotIn(0x234, self.translate(parts, ram=True)[0])

    def test_record_size_from_multiply(self):
        # Records of ten bytes, offset word first: index * 10 selects the record.
        starts, _ = self.translate({0: '43fa 001e 3200 c2fc 000a d2f1 1000 4ed1 4e75',
                                    0x20: '0020 ffff ffff ffff ffff 0030 ffff ffff ffff ffff',
                                    0x40: '7001 4e75', 0x50: '7002 4e75'})
        self.assertIn(0x240, starts)
        self.assertIn(0x250, starts)

    def test_pointer_table_through_helper(self):
        # A0 = pointer from a table, then a helper adds a word from (A0) to A0.
        starts, _ = self.translate({0: '41fa 001e 2070 0000 6100 0026 4e90 4e75',
                                    0x20: '0000 0240 ffff ffff',
                                    0x30: '302e 0002 d040 3030 0000 48c0 d1c0 4e75',
                                    0x40: '0010 0020 ffff', 0x50: '7001 4e75', 0x60: '7002 4e75'})
        self.assertIn(0x250, starts)
        self.assertIn(0x260, starts)

    def test_first_record_of_code_word_list(self):
        # Records of tag, key, compare word and low code word, called with high word 0.
        starts, _ = self.translate({0: '7000 4840 3029 0004 2440 4e92 4e75',
                                    0x20: '0850 8100 0260 0870 101d 0270 09ff',
                                    0x5e: '4e75 7001 4e75', 0x6e: '4e75 7002 4e75'})
        self.assertIn(0x260, starts)
        self.assertIn(0x270, starts)

    def test_first_record_after_jump(self):
        # A list behind jmp abs.l; the first target follows no routine end.
        parts = {0: '7000 4840 3029 0004 2440 4e92 4e75',
                 0x1a: '4ef9 0000 0200 0850 8101 0260 0870 101d 0270 0870 101e 0280 096a',
                 0x5e: '1234 7001 4e75', 0x6e: '4e75 7002 4e75', 0x7e: '4e75 7003 4e75'}
        starts, _ = self.translate(parts)
        self.assertIn(0x260, starts)
        # The same words without the jump in front are not taken.
        parts[0x1a] = '1234 5678 9abc' + parts[0x1a][14:]
        starts, _ = self.translate(parts)
        self.assertNotIn(0x260, starts)

    def test_long_offset_table(self):
        # move.l T(pc,d0.w),d0; jsr T(pc,d0.l): 32-bit offsets from the table start.
        starts, _ = self.translate({0: 'd040 d040 203b 000a 4ebb 0806 4e75',
                                    0x10: '0000 0030 0000 0040 ffff ffff',
                                    0x40: '7001 4e75', 0x50: '7002 4e75'})
        self.assertIn(0x240, starts)
        self.assertIn(0x250, starts)

    def test_word_table_through_address_register(self):
        # add.l d4,d4; movea.w T(pc,d4.l),a0; jmp T(pc,a0.w): offsets from the table start (Xeno Crisis CD).
        parts = {0: 'd884 307b 480c 4efb 8008 4e75', 0x10: '0010 0020 ffff',
                 0x20: '7001 4e75', 0x30: '7002 4e75'}
        starts, _ = self.translate(parts)
        self.assertIn(0x220, starts)
        self.assertIn(0x230, starts)
        parts[0] = parts[0].replace('307b', '207b')      # movea.l: not a word offset
        starts, _ = self.translate(parts)
        self.assertNotIn(0x230, starts)

    def test_threaded_handler_through_shared_tail(self):
        # Handler $240 ends in the dispatch, handler $270 only reaches the tail $260 it shares.
        starts, _ = self.translate({0: '43fa 001e 3418 4ef1 2000',
                                    0x40: '4a40 6600 001c 3418 4ef1 2000',
                                    0x60: '2888 4e75',
                                    0x70: '4a41 6700 ffec 6000 ffe8',
                                    0x100: '0020 0050'})
        self.assertIn(0x240, starts)
        self.assertIn(0x270, starts)

    def test_pc_relative_pointer_after_header(self):
        # pea $188(pc) passes a callback below $200; an immediate $188 stays excluded.
        starts, _ = self.translate({0x200: '487a ff86 4e75', 0x188: '4e75'}, base=0)
        self.assertIn(0x188, starts)
        starts, _ = self.translate({0x200: '203c 0000 0188 4e75', 0x188: '4e75'}, base=0)
        self.assertNotIn(0x188, starts)

    def test_rewritten_jump_target(self):
        # The program stores a new target into the operand of JMP abs.l at $210.
        parts = {0: '23fc 0000 0230 0000 0212 4e71 4e71 4e71 4ef9 0000 0220', 0x20: '4e75', 0x30: '4e75'}
        _, source = self.translate(parts, ram=True, patched='000212 4\n')
        self.assertIn('ngl_mirror(0x000212u)', source)
        _, source = self.translate(parts, ram=True)
        self.assertNotIn('ngl_mirror(0x000212u)', source)


if __name__ == '__main__':
    unittest.main()
