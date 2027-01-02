"""The audio device disappears and comes back (for example a USB interface is unplugged)."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent / 'harness'))
from lhtest import App, LHTestCase, Probe, write_settings  # noqa: E402

TONES = [(1000, 0.1), (3000, 0.2)]


class RecoveryTests(LHTestCase):

    def test_device_comes_back_after_the_audio_server_restarts(self):
        write_settings(self.home, mode='split', routes=[dict(src_l=0, src_r=1)])

        with App(self.home) as app:
            probe = Probe(TONES)
            try:
                self.assertLevels(probe.capture(1.5), {0: {1000: 0.1}, 1: {3000: 0.2}})
            finally:
                probe.close()

            self.server.stop()                       # the device disappears
            self.assertIsNone(app.proc.poll(), 'the app must survive a lost device')

            self.server.start()                      # ... and is plugged in again
            app.wait_for_ports(timeout=60)           # the app reopens it on its own (every 2 s)

            probe = Probe(TONES)
            try:
                self.assertLevels(probe.capture(1.5), {0: {1000: 0.1}, 1: {3000: 0.2}})
            finally:
                probe.close()


if __name__ == '__main__':
    unittest.main()
