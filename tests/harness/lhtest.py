"""Shared test harness: runs Light Host against a dummy JACK server and measures what comes out.

Every test uses a throw-away profile: HOME points to a temporary folder, so the real settings of
whoever runs the tests are never read or written. Nothing needs sound hardware.

Needs (Linux): jackd, Xvfb (or a DISPLAY), and python3 with numpy and JACK-Client.
Environment:
    LIGHTHOST_BIN        the LightHost executable (default: <build>/LightHost_artefacts/Release/LightHost)
    LIGHTHOST_BUILD_DIR  the CMake build tree configured with -DLIGHTHOST_BUILD_TESTS=ON (default: <repo>/build)
"""

import atexit
import copy
import os
import re
import shutil
import signal
import subprocess
import tempfile
import time
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

import jack
import numpy as np

jack.set_error_function()     # libjack prints to stderr while the test waits for the server to come up
jack.set_info_function()

REPO = Path(__file__).resolve().parents[2]
BUILD = Path(os.environ.get('LIGHTHOST_BUILD_DIR', REPO / 'build'))
CLIENT = 'JUCEJack'            # JACK client name of Light Host's main device
START_TIMEOUT = 60             # seconds for the app to show up in JACK (cold font cache is slow)


# --------------------------------------------------------------------------------------------------
# Processes
# --------------------------------------------------------------------------------------------------
def app_path():
    p = Path(os.environ.get('LIGHTHOST_BIN', BUILD / 'LightHost_artefacts' / 'Release' / 'LightHost'))
    if not p.exists():
        raise unittest.SkipTest(f'LightHost executable not found: {p} (set LIGHTHOST_BIN)')
    return p


def _stop(proc, sig=signal.SIGTERM, wait=15):
    if proc is None or proc.poll() is not None:
        return
    proc.send_signal(sig)
    try:
        proc.wait(wait)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(5)


class Display:
    """A DISPLAY for the app: the one that is set, otherwise a private Xvfb."""
    _xvfb = None
    name = None

    @classmethod
    def ensure(cls):
        if cls.name:
            return cls.name
        if os.environ.get('DISPLAY'):
            cls.name = os.environ['DISPLAY']
            return cls.name
        if not shutil.which('Xvfb'):
            raise unittest.SkipTest('no DISPLAY and Xvfb is not installed')
        num = 90
        while Path(f'/tmp/.X11-unix/X{num}').exists():
            num += 1
        cls._xvfb = subprocess.Popen(['Xvfb', f':{num}', '-screen', '0', '1280x800x24', '-nolisten', 'tcp'],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        atexit.register(lambda: _stop(cls._xvfb))
        for _ in range(100):
            if Path(f'/tmp/.X11-unix/X{num}').exists():
                break
            time.sleep(0.1)
        cls.name = f':{num}'
        return cls.name


class JackServer:
    """jackd with the dummy driver: `inputs` capture ports and `outputs` playback ports."""

    def __init__(self, inputs=2, outputs=2, rate=48000, period=256):
        if not shutil.which('jackd'):
            raise unittest.SkipTest('jackd is not installed')
        self.args = ['jackd', '-r', '-d', 'dummy', '-C', str(inputs), '-P', str(outputs),
                     '-r', str(rate), '-p', str(period)]
        self.proc = None

    def start(self):
        subprocess.run(['pkill', '-x', 'jackd'], check=False)
        time.sleep(0.5)
        self.proc = subprocess.Popen(self.args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 20
        while time.time() < deadline:
            try:
                jack.Client('lhprobe', no_start_server=True).close()
                return self
            except jack.JackError:
                time.sleep(0.3)
        raise RuntimeError('jackd did not start')

    def stop(self):
        _stop(self.proc)
        self.proc = None


# --------------------------------------------------------------------------------------------------
# Plugins and settings
# --------------------------------------------------------------------------------------------------
_plugin_list = None


def plugin_list():
    """KNOWNPLUGINS element of the test plugins, found by scanning the build tree with LHScan (once)."""
    global _plugin_list
    if _plugin_list is not None:
        return _plugin_list
    scan = next(iter(BUILD.glob('tests/LHScan_artefacts/**/LHScan')), None)
    if scan is None or not any((BUILD / 'tests').glob('**/*.vst3')):
        raise unittest.SkipTest(f'test plugins are not built in {BUILD} (build target LHTests)')
    out = Path(tempfile.mkdtemp(prefix='lhscan')) / 'plugins.xml'
    subprocess.run([str(scan), str(BUILD / 'tests'), str(out)], check=True, stdout=subprocess.DEVNULL,
                   env=dict(os.environ, DISPLAY=Display.ensure()), timeout=300)
    _plugin_list = ET.parse(out).getroot()
    return _plugin_list


def plugin(name):
    for p in plugin_list().iter('PLUGIN'):
        if p.get('name') == name and p.get('format') == 'VST3':
            return p
    raise KeyError(f'test plugin "{name}" not found')


def chain_key(index):
    """Settings key of a chain (the first two are kept from older versions)."""
    return 'chain' if index == 0 else 'chainB' if index == 1 else f'chain{index}'


def write_settings(home, *, mode='split', chains=None, routes=None, strips=None, master_bypass=False,
                   extra=None):
    """Writes the settings file of a Light Host profile.

    mode:    'split' (every input has its own chain) or 'stereo' (inputs are paired)
    chains:  {index: [plugin name or (plugin name, bypassed), ...]}
    routes:  [dict(src_l=0, src_r=1, gain_db=0.0, enabled=True)]; default: sound card, input 1 -> L, input 2 -> R
             (sources: input index, -2 = mix of all inputs, -1 = silence)
    strips:  {index: (gain_db, muted)}
    """
    root = ET.Element('PROPERTIES')

    def value(name, val):
        ET.SubElement(root, 'VALUE', name=name, val=str(val))

    lst = ET.SubElement(ET.SubElement(root, 'VALUE', name='pluginList'), 'KNOWNPLUGINS')
    lst.extend(copy.deepcopy(list(plugin_list())))

    # Pin the device so the result does not depend on which audio back-ends the machine has.
    dev = ET.SubElement(root, 'VALUE', name='audioDeviceState')
    ET.SubElement(dev, 'DEVICESETUP', deviceType='JACK', audioOutputDeviceName=CLIENT,
                  audioInputDeviceName=CLIENT)

    value('routingMode', 1 if mode == 'split' else 0)
    value('masterBypass', int(master_bypass))

    for index, items in (chains or {}).items():
        chain = ET.SubElement(ET.SubElement(root, 'VALUE', name=chain_key(index)), 'LIGHTHOST_CHAIN', version='2')
        for item in items:
            name, bypassed = item if isinstance(item, tuple) else (item, False)
            slot = ET.SubElement(chain, 'SLOT', bypassed=str(int(bypassed)))
            slot.append(copy.deepcopy(plugin(name)))
            ET.SubElement(slot, 'STATE')

    routes_xml = ET.SubElement(ET.SubElement(root, 'VALUE', name='outputRoutes'), 'ROUTES')
    for r in (routes if routes is not None else [dict()]):
        ET.SubElement(routes_xml, 'ROUTE', card='1', enabled=str(int(r.get('enabled', True))),
                      srcL=str(r.get('src_l', 0)), srcR=str(r.get('src_r', 1)),
                      gainDb=str(r.get('gain_db', 0.0)))

    for index, (gain_db, muted) in (strips or {}).items():
        value(f'inGainDb{index}', gain_db)
        value(f'inMuted{index}', int(muted))

    for k, v in (extra or {}).items():
        value(k, v)

    folder = Path(home) / '.config' / 'LightHost'
    folder.mkdir(parents=True, exist_ok=True)
    ET.ElementTree(root).write(folder / 'Light Host.settings', encoding='utf-8', xml_declaration=True)
    return folder / 'Light Host.settings'


def read_settings(home):
    return ET.parse(Path(home) / '.config' / 'LightHost' / 'Light Host.settings').getroot()


def setting(root, name):
    for v in root.findall('VALUE'):
        if v.get('name') == name:
            return v
    return None


# --------------------------------------------------------------------------------------------------
# The application
# --------------------------------------------------------------------------------------------------
class App:
    """Light Host started with its own HOME. Use as a context manager."""

    def __init__(self, home, stats=None, binary=None):
        self.home = str(home)
        self.stats = stats
        self.binary = Path(binary) if binary else app_path()
        self.proc = None
        self.log = Path(self.home) / 'stderr.log'

    def start(self):
        env = dict(os.environ, HOME=self.home, DISPLAY=Display.ensure())
        if self.stats:
            env['LIGHTHOST_STATS'] = str(self.stats)
        else:
            env.pop('LIGHTHOST_STATS', None)
        with open(self.log, 'w') as err:
            self.proc = subprocess.Popen([str(self.binary)], env=env, stdout=subprocess.DEVNULL, stderr=err)
        return self

    def wait_for_ports(self, timeout=START_TIMEOUT):
        """Waits until the app's JACK device is open."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError(f'LightHost exited early (code {self.proc.returncode})')
            try:
                c = jack.Client('lhwait', no_start_server=True)
                found = c.get_ports(f'{CLIENT}:in_1')
                c.close()
                if found:
                    return
            except jack.JackError:
                pass
            time.sleep(0.3)
        raise RuntimeError(f'{CLIENT} ports did not appear within {timeout} s')

    def quit(self, wait=20):
        """Quits the app the way Ctrl+C does (JUCE turns SIGINT into a normal quit, so the state is saved;
        SIGTERM would just kill it). Returns the exit code."""
        _stop(self.proc, signal.SIGINT, wait)
        return self.proc.returncode if self.proc else None

    def kill(self):
        _stop(self.proc, signal.SIGKILL, 5)

    def stderr(self):
        return self.log.read_text(errors='replace') if self.log.exists() else ''

    def stats_lines(self):
        """Parsed `STATS ...` lines (LIGHTHOST_STATS=1|2)."""
        out = []
        for line in self.stderr().splitlines():
            if line.startswith('STATS'):
                d = {k: float(v) for k, v in re.findall(r'(\w+)=([-\d.]+)', line)}
                out.append(d)
        return out

    def __enter__(self):
        self.start()
        self.wait_for_ports()
        return self

    def __exit__(self, *exc):
        self.kill()


# --------------------------------------------------------------------------------------------------
# Test signal and measurement
# --------------------------------------------------------------------------------------------------
def tone_amplitude(x, freq, rate):
    """Amplitude of the `freq` component of x (single-bin DFT)."""
    n = np.arange(len(x))
    return float(2 * abs(np.mean(x * np.exp(-2j * np.pi * freq * n / rate))))


class Capture:
    def __init__(self, rate, channels):
        self.rate = rate
        self.channels = channels          # list of numpy arrays, one per output

    def amp(self, output, freq):
        return tone_amplitude(self.channels[output], freq, self.rate)


class Probe:
    """A JACK client that plays a sine on every input of the app and records its outputs.

    tones: one (frequency, amplitude) per app input, e.g. [(1000, 0.1), (3000, 0.2)].
    """

    def __init__(self, tones, outputs=2, name='lhprobe'):
        self.client = jack.Client(name, no_start_server=True)
        self.rate = self.client.samplerate
        self.tones = tones
        self.tx = [self.client.outports.register(f'tx{i}') for i in range(len(tones))]
        self.rx = [self.client.inports.register(f'rx{i}') for i in range(outputs)]
        self.pos = 0
        self.recording = False
        self.rec = [[] for _ in range(outputs)]

        @self.client.set_process_callback
        def process(frames):
            t = np.arange(frames) + self.pos
            self.pos += frames
            for port, (f, a) in zip(self.tx, self.tones):
                port.get_array()[:] = a * np.sin(2 * np.pi * f * t / self.rate)
            if self.recording:
                for i, port in enumerate(self.rx):
                    self.rec[i].append(port.get_array().copy())

        self.client.activate()
        for i, port in enumerate(self.tx):
            self.client.connect(port, f'{CLIENT}:in_{i + 1}')
        for i, port in enumerate(self.rx):
            self.client.connect(f'{CLIENT}:out_{i + 1}', port)

    def capture(self, seconds=2.0, settle=2.0):
        time.sleep(settle)
        for r in self.rec:
            r.clear()
        self.recording = True
        time.sleep(seconds)
        self.recording = False
        return Capture(self.rate, [np.concatenate(r) if r else np.zeros(1) for r in self.rec])

    def close(self):
        try:
            self.client.deactivate()
            self.client.close()
        except jack.JackError:
            pass


class LHTestCase(unittest.TestCase):
    """Base class: a JACK server per test class, a fresh profile and app per test."""

    jack_inputs = 2
    jack_period = 256
    jack_rate = 48000
    TONE_FREQS = (440, 1000, 3000)

    @classmethod
    def setUpClass(cls):
        Display.ensure()
        app_path()
        plugin_list()
        cls.server = JackServer(cls.jack_inputs, 2, cls.jack_rate, cls.jack_period).start()

    @classmethod
    def tearDownClass(cls):
        cls.server.stop()

    def setUp(self):
        self.home = tempfile.mkdtemp(prefix='lhhome')
        self.addCleanup(shutil.rmtree, self.home, True)

    def play(self, tones, seconds=2.0, **settings):
        """Starts the app with the given profile, plays `tones` into it and returns what comes out."""
        write_settings(self.home, **settings)
        with App(self.home):
            probe = Probe(tones)
            try:
                return probe.capture(seconds)
            finally:
                probe.close()

    def assertLevels(self, cap, expected, tol=0.004):
        """expected: {output index: {frequency: amplitude}}. Frequencies of TONE_FREQS that are not
        listed for an output must be silent there."""
        for out, wanted in expected.items():
            for f in self.TONE_FREQS:
                self.assertAlmostEqual(cap.amp(out, f), wanted.get(f, 0.0), delta=tol,
                                       msg=f'output {out + 1}, {f} Hz')
