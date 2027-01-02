// Test plugin: adds a 440 Hz sine (a real, deliberately not free, workload for benchmarks).
#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;
struct Tone : AudioProcessor {
  AudioParameterFloat* level; double phase = 0, sr = 48000;
  Tone() : AudioProcessor (BusesProperties().withInput("In", AudioChannelSet::stereo()).withOutput("Out", AudioChannelSet::stereo())) {
    addParameter (level = new AudioParameterFloat ({"level",1}, "Tone level", 0.0f, 1.0f, 0.25f)); }
  const String getName() const override { return "Test Tone"; }
  void prepareToPlay (double s, int) override { sr = s; }
  void releaseResources() override {}
  void processBlock (AudioBuffer<float>& b, MidiBuffer&) override {
    for (int i = 0; i < b.getNumSamples(); ++i) { auto v = (float) std::sin (phase) * level->get(); phase += MathConstants<double>::twoPi * 440.0 / sr;
      for (int c = 0; c < b.getNumChannels(); ++c) b.addSample (c, i, v); } }
  double getTailLengthSeconds() const override { return 0; }
  bool acceptsMidi() const override { return false; } bool producesMidi() const override { return false; }
  AudioProcessorEditor* createEditor() override { return new GenericAudioProcessorEditor (*this); }
  bool hasEditor() const override { return true; }
  int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; }
  void setCurrentProgram (int) override {} const String getProgramName (int) override { return {}; }
  void changeProgramName (int, const String&) override {}
  void getStateInformation (MemoryBlock& d) override { MemoryOutputStream (d, false).writeFloat (*level); }
  void setStateInformation (const void* d, int n) override { if (n >= 4) *level = MemoryInputStream (d, (size_t) n, false).readFloat(); }
};
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Tone(); }
