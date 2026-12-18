#pragma once

#include <JuceHeader.h>
#include "OutputBridge.h"

/** One entry of an effect chain.

    If the plugin could not be loaded (e.g. it was uninstalled), `instance` is null,
    but the description and the last saved state are kept so nothing is lost.
*/
struct PluginSlot
{
    int uid = 0;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    juce::MemoryBlock pendingState;      // state of a plugin that failed to load
    std::atomic<bool> bypassed { false };
    juce::String loadError;

    bool isLoaded() const noexcept { return instance != nullptr; }
};

/** How the two inputs of the audio interface are used. */
enum class RoutingMode
{
    stereo   = 0,   // inputs 1+2 are one stereo signal through one chain
    dualMono = 1    // input 1 and input 2 are independent mono signals, each with its own chain
};

/** What happens to the two chains' results in dual-mono mode. */
enum class OutputMode
{
    separate = 0,   // chain A -> output 1, chain B -> output 2
    merged   = 1    // (A + B) / 2 -> both outputs
};

/**
    Effect chains: input -> plugin 1 -> plugin 2 -> ... -> output.

    * Stereo mode: one chain (index 0) processes the stereo input.
    * Dual-mono mode: chain 0 processes input 1 and chain 1 processes input 2, completely
      independently. Plugins are switched to mono layouts when they support it.

    Bypass and reordering never touch plugin instances: bypass is an atomic flag and reordering
    swaps a vector of pointers.

    Threading: all public methods must be called from the message thread.
*/
class AudioEngine : private juce::AudioIODeviceCallback,
                    private juce::ChangeListener,
                    private juce::Timer,
                    public juce::ChangeBroadcaster
{
public:
    static constexpr int numChains = 2;

    explicit AudioEngine (juce::PropertiesFile& settings);
    ~AudioEngine() override;

    juce::AudioDeviceManager& getDeviceManager() noexcept           { return deviceManager; }
    juce::AudioPluginFormatManager& getFormatManager() noexcept     { return formatManager; }
    juce::KnownPluginList& getKnownPlugins() noexcept               { return knownPlugins; }
    juce::PropertiesFile& getSettings() noexcept                    { return settings; }
    juce::File getDeadMansPedalFile() const;

    //==============================================================================
    int getNumSlots (int chain = 0) const noexcept;
    PluginSlot* getSlot (int index, int chain = 0) const;

    /** Finds a slot by uid. Returns false if there is no such slot. */
    bool findSlot (int uid, int& chain, int& index) const;

    /** Loads a plugin and appends it to the given chain (asynchronously). */
    void addPlugin (const juce::PluginDescription&, int chain,
                    std::function<void (const juce::String& error)> onDone = {});
    void removePlugin (int uid);
    void movePlugin (int chain, int fromIndex, int toIndex);
    void setBypassed (int uid, bool shouldBeBypassed);

    void setMasterBypass (bool) noexcept;
    bool isMasterBypassed() const noexcept                          { return masterBypass.load(); }

    RoutingMode getRoutingMode() const noexcept                     { return (RoutingMode) routingMode.load(); }
    void setRoutingMode (RoutingMode);

    OutputMode getOutputMode() const noexcept                       { return (OutputMode) outputMode.load(); }
    void setOutputMode (OutputMode);

    /** Number of chains that are currently in use (1 in stereo mode, 2 in dual-mono mode). */
    int getNumActiveChains() const noexcept                         { return getRoutingMode() == RoutingMode::dualMono ? 2 : 1; }

    //==============================================================================
    /** Optional second output device (e.g. a virtual cable). While enabled, the processed audio goes
        there instead of the outputs of the input device. */
    juce::AudioDeviceManager& getOutputDeviceManager() noexcept     { return outputManager; }
    void setExternalOutputEnabled (bool);
    bool isExternalOutputEnabled() const noexcept                   { return bridge.isActive(); }
    juce::String getExternalOutputName() const;

    /** When the external output is on, also play the result on the input device's outputs. */
    void setMonitorMainOutput (bool);
    bool isMonitoringMainOutput() const noexcept                    { return monitorMain.load(); }

    /** Called just before a slot's plugin instance is destroyed, so editors can be closed. */
    std::function<void (int uid)> onSlotWillBeRemoved;

    //==============================================================================
    /** Peak levels since the last call (0..1+), reset on read. */
    float takeInputPeak (int chain = 0) noexcept                    { return inputPeaks[juce::jlimit (0, numChains - 1, chain)].exchange (0.0f); }
    float takeOutputPeak (int chain = 0) noexcept                   { return outputPeaks[juce::jlimit (0, numChains - 1, chain)].exchange (0.0f); }

    double getSampleRate() const noexcept                           { return currentSampleRate; }
    int getBlockSize() const noexcept                               { return currentBlockSize; }
    int getChainLatencySamples() const;

    //==============================================================================
    void saveState();
    void saveAudioDeviceState();

private:
    struct Chain
    {
        std::vector<std::shared_ptr<PluginSlot>> slots;        // message-thread view (owns the slots)
        std::vector<std::shared_ptr<PluginSlot>> audioSlots;   // audio-thread view, swapped under the lock
    };

    void loadState();
    void loadChain (const juce::XmlElement&, Chain&);
    std::unique_ptr<juce::XmlElement> createChainXml (const Chain&, const juce::String& tag) const;
    std::unique_ptr<juce::AudioPluginInstance> prepareInstance (std::unique_ptr<juce::AudioPluginInstance>);
    void applyLayoutAndPrepare (juce::AudioPluginInstance&) const;
    void reconfigureAllPlugins();
    void publishChains();
    bool wantsMonoPlugins() const noexcept                          { return getRoutingMode() == RoutingMode::dualMono; }

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void processChunk (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                       int offset, int numSamples) noexcept;

    /** Runs the work buffer (channels 0 and 1) through one chain. Audio thread only. */
    void runChain (const std::vector<std::shared_ptr<PluginSlot>>&, int numSamples) noexcept;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    //==============================================================================
    juce::PropertiesFile& settings;
    juce::AudioDeviceManager deviceManager;
    OutputBridge bridge;                      // must outlive outputManager
    juce::AudioDeviceManager outputManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;

    Chain chains[numChains];
    juce::SpinLock chainLock;

    juce::AudioBuffer<float> workBuffer;     // scratch used while a chain is processed
    juce::AudioBuffer<float> resultBuffer;   // finished mono result of each chain (dual-mono mode)
    juce::MidiBuffer midiBuffer;
    static constexpr int maxChannels = 64;

    std::atomic<bool> masterBypass { false };
    std::atomic<int> routingMode { (int) RoutingMode::stereo };
    std::atomic<int> outputMode { (int) OutputMode::separate };
    std::atomic<bool> monitorMain { false };
    std::atomic<float> inputPeaks[numChains] {}, outputPeaks[numChains] {};
    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    int nextUid = 1;
    bool isLoadingState = false;
    std::shared_ptr<bool> aliveFlag = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
