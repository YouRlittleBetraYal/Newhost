"""Routing, level and plugin-chain behaviour of the audio engine, measured at the JACK ports.

Input 1 carries 1000 Hz at 0.1, input 2 carries 3000 Hz at 0.2. The sound-card output 1 is the left and
output 2 the right side of the route. The expected amplitudes follow from the design, not from a
reference run: e.g. "Mix" is the average of all inputs, "Gain Mono" multiplies by 0.5.
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent / 'harness'))
from lhtest import LHTestCase  # noqa: E402

TONES = [(1000, 0.1), (3000, 0.2)]
MIX, SILENCE = -2, -1


class RoutingTests(LHTestCase):
    """No plugins: what the engine itself does with the signal."""

    def test_split_each_input_to_its_own_side(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=0, src_r=1)])
        self.assertLevels(cap, {0: {1000: 0.1}, 1: {3000: 0.2}})

    def test_split_mix_and_silence(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=MIX, src_r=SILENCE)])
        self.assertLevels(cap, {0: {1000: 0.05, 3000: 0.1}, 1: {}})

    def test_split_same_input_on_both_sides(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=1, src_r=1)])
        self.assertLevels(cap, {0: {3000: 0.2}, 1: {3000: 0.2}})

    def test_stereo_pair_passes_through(self):
        cap = self.play(TONES, mode='stereo', routes=[dict(src_l=0, src_r=1)])
        self.assertLevels(cap, {0: {1000: 0.1}, 1: {3000: 0.2}})

    def test_disabled_route_is_silent(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=0, src_r=1, enabled=False)])
        self.assertLevels(cap, {0: {}, 1: {}})

    def test_output_volume(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=0, src_r=1, gain_db=-6.0206)])
        self.assertLevels(cap, {0: {1000: 0.05}, 1: {3000: 0.1}})


class StripTests(LHTestCase):
    """Input level and mute."""

    def test_input_gain_mute_and_output_volume_together(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=0, src_r=1, gain_db=-6.0206)],
                        strips={0: (-6.0206, False), 1: (0.0, True)})
        self.assertLevels(cap, {0: {1000: 0.025}, 1: {}})

    def test_muted_input_is_not_in_the_mix(self):
        cap = self.play(TONES, mode='split', routes=[dict(src_l=MIX, src_r=MIX)],
                        strips={1: (0.0, True)})
        # the mix is still divided by the number of inputs (2), so the remaining input counts half
        self.assertLevels(cap, {0: {1000: 0.05}, 1: {1000: 0.05}})


class PluginChainTests(LHTestCase):
    """Plugins in the chains. "Gain Mono" multiplies by 0.5; "Null Mono"/"Null Stereo" change nothing.

    These cover the mono/stereo handling of the engine: a mono plugin in a mono chain, a stereo-only plugin
    that has to see a duplicated mono signal, and a chain that alternates between the two.
    """

    def check(self, expected, **settings):
        cap = self.play(TONES, **settings)
        self.assertLevels(cap, expected)

    def test_split_mono_chain_and_stereo_chain(self):
        self.check({0: {1000: 0.05}, 1: {3000: 0.2}}, mode='split',
                   chains={0: ['Gain Mono', 'Null Mono'], 1: ['Null Stereo']})

    def test_split_mono_stereo_mono_sequence(self):
        self.check({0: {1000: 0.1}, 1: {3000: 0.1}}, mode='split',
                   chains={0: ['Null Stereo', 'Null Mono', 'Null Stereo'], 1: ['Gain Mono']})

    def test_split_mix_of_processed_inputs(self):
        # input 1 -> x0.5, input 2 unchanged; mix = (0.05 @1 kHz + 0.2 @3 kHz) / 2; right side = input 1
        self.check({0: {1000: 0.025, 3000: 0.1}, 1: {1000: 0.05}}, mode='split',
                   routes=[dict(src_l=MIX, src_r=0)],
                   chains={0: ['Gain Mono'], 1: ['Null Mono']})

    def test_stereo_pair_with_mono_and_stereo_plugins(self):
        self.check({0: {1000: 0.1}, 1: {3000: 0.2}}, mode='stereo',
                   chains={0: ['Null Mono', 'Null Stereo']})

    def test_stereo_pair_gain_applies_to_both_channels(self):
        self.check({0: {1000: 0.05}, 1: {3000: 0.1}}, mode='stereo', chains={0: ['Gain Mono']})

    def test_bypassed_plugin_changes_nothing(self):
        self.check({0: {1000: 0.1}, 1: {3000: 0.2}}, mode='split',
                   chains={0: [('Gain Mono', True)], 1: [('Gain Mono', True)]})

    def test_master_bypass_skips_every_chain(self):
        self.check({0: {1000: 0.1}, 1: {3000: 0.2}}, mode='split', master_bypass=True,
                   chains={0: ['Gain Mono'], 1: ['Gain Mono']})


if __name__ == '__main__':
    unittest.main()
