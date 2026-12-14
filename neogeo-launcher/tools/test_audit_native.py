"""Synthetic tests for the CPU execution inventory. No game media required."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from audit_native import classify, inventory, replay_stats


class AuditTests(unittest.TestCase):
    def test_isolated_dependencies(self):
        for category, code in {
                'interpreter': 'call m68k_execute',
                'callback_bridge': 'ngl_bind_pointer',
                'ram_dispatch': 'ram_stub(pc, mask)',
                'z80_dispatch': 'z80_static_lookup(pc)',
                'pc_dispatch': 'switch (CPU.pc) {'}.items():
            with self.subTest(category=category):
                report = classify({'fixture': inventory(code)}, {})
                self.assertEqual(report['blockers'], [category])

    def test_allowed_dependencies(self):
        for category, code in {
                'guest_state': 'ng_cpu',
                'guest_bus': 'ng_r16(a)',
                'bios_hle': 'hle_aot_instr_hook',
                'guest_timing': 'ng_next_event',
                'video_model': 'video_line_begin',
                'sound_model': 'ymfm::ym2610::generate'}.items():
            with self.subTest(category=category):
                report = classify({'fixture': inventory(code)}, {})
                self.assertEqual(report, {'blockers': [], 'allowed_dependencies': [category]})

    def test_mixed_dependencies(self):
        evidence = {'launcher': inventory('ng_cycles; video_render_line();'),
                    'library': inventory('ng_cycles; ram_stub(pc, mask);')}
        report = classify(evidence, {'callback_cycles': 4})
        self.assertEqual(report['allowed_dependencies'], ['guest_timing', 'video_model'])
        self.assertEqual(report['blockers'], ['callback_bridge', 'ram_dispatch'])

    def test_dispatch_without_interpreter(self):
        for counter in ('ram_cycles', 'ram_instructions', 'fallback_steps', 'fallback_cycles',
                        'z80_attempts', 'z80_calls', 'z80_phases', 'z80_reference_ticks'):
            with self.subTest(counter=counter):
                self.assertEqual(classify({}, {counter: 1})['blockers'], [counter])
        self.assertEqual(classify({}, {'ram_cycles': 0})['blockers'], [])

    def test_trace_consistency(self):
        log = """RAM stub: frame=1 pc=100200 op=4e71 target=00100202 origin=000400 cycles=4
RAM stub: frame=2 pc=100200 op=4e71 target=00100202 origin=000400 cycles=4
68000 cycles: AOT 50, RAM stubs 8, fallback 0; fallback steps 0
2 simple RAM instructions executed directly
Z80 dispatch: 3 instruction attempts, 2 instruction calls, 6 phase calls
6 AOT ticks, 0 reference ticks
Z80 native: 2 instructions (0 chained), 8 ticks
headless: 2 Frames, PC=000000
"""
        counts, sites = replay_stats(log)
        self.assertEqual(counts['aot_cycles'], 50)
        self.assertEqual(len(sites), 1)
        self.assertEqual((sites[0]['calls'], sites[0]['cycles']), (2, 8))
        for bad in (log.split('\n', 1)[1], log.replace('8, fallback', '9, fallback'),
                    log.replace('6 phase', '0 phase'), log.replace('Z80 dispatch:', '')):
            with self.assertRaises(ValueError):
                replay_stats(bad)


if __name__ == '__main__':
    unittest.main()

