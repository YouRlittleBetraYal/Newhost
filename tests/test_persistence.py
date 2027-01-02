"""What the app writes to its settings file on exit, and what it keeps of plugins it cannot load."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent / 'harness'))
from lhtest import App, LHTestCase, read_settings, setting, write_settings  # noqa: E402


def slots(root, key):
    v = setting(root, key)
    chain = v.find('LIGHTHOST_CHAIN') if v is not None else None
    return [] if chain is None else chain.findall('SLOT')


class PersistenceTests(LHTestCase):

    def run_and_quit(self):
        app = App(self.home).start()
        self.addCleanup(app.kill)
        app.wait_for_ports()
        return app.quit()

    def test_state_survives_a_session(self):
        write_settings(self.home, mode='split', master_bypass=True,
                       chains={0: ['Gain Mono', ('Null Mono', True)], 1: ['Null Stereo']},
                       routes=[dict(src_l=-2, src_r=-1, gain_db=-3.0, enabled=False)],
                       strips={0: (-4.5, False), 1: (0.0, True)})
        self.run_and_quit()
        root = read_settings(self.home)

        # The app wrote the file itself: it saves all 8 strips, the seed only had two.
        self.assertIsNotNone(setting(root, 'inGainDb7'), 'settings were not saved on exit')

        self.assertEqual(setting(root, 'routingMode').get('val'), '1')
        self.assertEqual(setting(root, 'masterBypass').get('val'), '1')
        self.assertAlmostEqual(float(setting(root, 'inGainDb0').get('val')), -4.5, places=3)
        self.assertEqual(setting(root, 'inMuted0').get('val'), '0')
        self.assertEqual(setting(root, 'inMuted1').get('val'), '1')

        first = slots(root, 'chain')
        self.assertEqual([s.find('PLUGIN').get('name') for s in first], ['Gain Mono', 'Null Mono'])
        self.assertEqual([s.get('bypassed') for s in first], ['0', '1'])
        self.assertEqual([s.find('PLUGIN').get('name') for s in slots(root, 'chainB')], ['Null Stereo'])

        routes = setting(root, 'outputRoutes').find('ROUTES').findall('ROUTE')
        self.assertEqual(len(routes), 1)
        r = routes[0]
        self.assertEqual((r.get('card'), r.get('enabled'), r.get('srcL'), r.get('srcR')), ('1', '0', '-2', '-1'))
        self.assertAlmostEqual(float(r.get('gainDb')), -3.0, places=3)

        self.assertEqual(len(setting(root, 'pluginList').find('KNOWNPLUGINS').findall('PLUGIN')), 4)

    def test_plugin_state_is_kept_when_the_plugin_is_missing(self):
        # Session 1: a plugin with a real state ("Test Tone" stores its level) is saved.
        write_settings(self.home, chains={0: ['Test Tone']})
        self.run_and_quit()
        saved = slots(read_settings(self.home), 'chain')[0].find('STATE').text
        self.assertTrue(saved and saved.strip(), 'the plugin state was not saved')

        # The plugin disappears (its file is moved away).
        root = read_settings(self.home)
        slots(root, 'chain')[0].find('PLUGIN').set('file', '/nonexistent/Test Tone.vst3')
        import xml.etree.ElementTree as ET
        ET.ElementTree(root).write(Path(self.home) / '.config' / 'LightHost' / 'Light Host.settings')

        # Session 2: the slot must stay in the chain, with its saved state, even though it cannot be loaded.
        self.run_and_quit()
        after = slots(read_settings(self.home), 'chain')
        self.assertEqual(len(after), 1, 'the slot of the missing plugin was dropped')
        self.assertEqual(after[0].find('PLUGIN').get('name'), 'Test Tone')
        self.assertEqual(after[0].find('STATE').text, saved)


if __name__ == '__main__':
    unittest.main()
