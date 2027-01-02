"""The LIGHTHOST_STATS diagnostics output."""
import sys
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent / 'harness'))
from lhtest import App, LHTestCase, Probe, write_settings  # noqa: E402

TONES = [(1000, 0.1), (3000, 0.2)]
CHAINS = {0: ['Null Mono', 'Gain Mono'], 1: ['Null Stereo']}


class DiagnosticsTests(LHTestCase):

    def run_with_stats(self, level, seconds=7):
        write_settings(self.home, mode='split', chains=CHAINS)
        app = App(self.home, stats=level).start()
        self.addCleanup(app.kill)
        app.wait_for_ports()
        probe = Probe(TONES)
        try:
            time.sleep(seconds)
        finally:
            probe.close()
        app.kill()
        return app

    def test_stats_are_printed_and_sane(self):
        app = self.run_with_stats(1)
        stats = app.stats_lines()
        self.assertGreaterEqual(len(stats), 3)

        steady = stats[2:]
        for s in steady:
            self.assertGreater(s['callbacks'], 100)                 # ~187 callbacks a second at 48 kHz / 256
            self.assertLess(s['avg'], 2500.0, 'a callback takes over half of its 5.3 ms')
            self.assertEqual(s['lock_misses'], 0, 'the audio thread had to skip a block')
            self.assertEqual(s['bridge_under'], 0)
            self.assertEqual(s['bridge_over'], 0)

    def test_detailed_stats_list_every_chain(self):
        app = self.run_with_stats(2)
        lines = [l for l in app.stderr().splitlines() if l.startswith('  chain')]
        self.assertTrue(any('chain 0:' in l and '(2 plugins)' in l for l in lines), lines[-4:])
        self.assertTrue(any('chain 1:' in l and '(1 plugins)' in l for l in lines), lines[-4:])

    def test_nothing_is_printed_by_default(self):
        write_settings(self.home, mode='split')
        with App(self.home) as app:
            time.sleep(3)
        self.assertNotIn('STATS', app.stderr())


if __name__ == '__main__':
    unittest.main()
