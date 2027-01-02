#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;
// Does (almost) nothing, so the time spent per plugin is the host's own overhead.
// Test plugins for the host tests. NULLFX_MODE 0: stereo only, pass-through.  1: mono or stereo, pass-through.
// 2: mono or stereo, multiplies the signal by 0.5 (-6.02 dB), so a test can see that it ran.
struct NullFx : AudioProcessor {
  NullFx() : AudioProcessor (BusesProperties().withInput("In", AudioChannelSet::stereo()).withOutput("Out", AudioChannelSet::stereo())) {}
  const String getName() const override { return NULLFX_NAME; }
  void prepareToPlay (double, int) override {}
  void releaseResources() override {}
  bool isBusesLayoutSupported (const BusesLayout& l) const override {
    if (l.getMainInputChannelSet() != l.getMainOutputChannelSet()) return false;
    auto s = l.getMainOutputChannelSet();
    return s == AudioChannelSet::stereo() || (NULLFX_MODE >= 1 && s == AudioChannelSet::mono()); }
  void processBlock (AudioBuffer<float>& b, MidiBuffer&) override {
#if NULLFX_MODE == 2
    b.applyGain (0.5f);
#else
    ignoreUnused (b);
#endif
  }
  double getTailLengthSeconds() const override { return 0; }
  bool acceptsMidi() const override { return false; } bool producesMidi() const override { return false; }
  AudioProcessorEditor* createEditor() override { return nullptr; }
  bool hasEditor() const override { return false; }
  int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; }
  void setCurrentProgram (int) override {} const String getProgramName (int) override { return {}; }
  void changeProgramName (int, const String&) override {}
  void getStateInformation (MemoryBlock&) override {}
  void setStateInformation (const void*, int) override {}
};
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new NullFx(); }
