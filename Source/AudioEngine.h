#pragma once

#include <JuceHeader.h>

/** One entry of the effect chain.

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

/**
    Serial effect chain: input -> plugin 1 -> plugin 2 -> ... -> output.

    Unlike the old version, which rebuilt an AudioProcessorGraph (and re-created
    every plugin) on every change, bypass and reordering here never touch plugin
    instances: bypass is an atomic flag, and reordering swaps a vector of pointers.

    Threading: all public methods must be called from the message thread.
*/
class AudioEngine : private juce::AudioIODeviceCallback,
                    private juce::ChangeListener,
                    private juce::Timer,
                    public juce::ChangeBroadcaster
{
public:
    explicit AudioEngine (juce::PropertiesFile& settings);
    ~AudioEngine() override;

    juce::AudioDeviceManager& getDeviceManager() noexcept           { return deviceManager; }
    juce::AudioPluginFormatManager& getFormatManager() noexcept     { return formatManager; }
    juce::KnownPluginList& getKnownPlugins() noexcept               { return knownPlugins; }
    juce::PropertiesFile& getSettings() noexcept                    { return settings; }
    juce::File getDeadMansPedalFile() const;

    //==============================================================================
    int getNumSlots() const noexcept                                { return (int) slots.size(); }
    PluginSlot* getSlot (int index) const;
    int indexOfUid (int uid) const;

    /** Loads a plugin and appends it to the chain (asynchronously). */
    void addPlugin (const juce::PluginDescription&, std::function<void (const juce::String& error)> onDone = {});
    void removePlugin (int uid);
    void movePlugin (int fromIndex, int toIndex);
    void setBypassed (int uid, bool shouldBeBypassed);
    void clearChain();

    void setMasterBypass (bool) noexcept;
    bool isMasterBypassed() const noexcept                          { return masterBypass.load(); }

    /** Called just before a slot's plugin instance is destroyed, so editors can be closed. */
    std::function<void (int uid)> onSlotWillBeRemoved;

    //==============================================================================
    /** Peak levels since the last call (0..1+), reset on read. */
    float takeInputPeak() noexcept                                  { return inputPeak.exchange (0.0f); }
    float takeOutputPeak() noexcept                                 { return outputPeak.exchange (0.0f); }

    double getSampleRate() const noexcept                           { return currentSampleRate; }
    int getBlockSize() const noexcept                               { return currentBlockSize; }
    int getChainLatencySamples() const;

    //==============================================================================
    void saveState();
    void saveAudioDeviceState();

private:
    void loadState();
    std::unique_ptr<juce::AudioPluginInstance> prepareInstance (std::unique_ptr<juce::AudioPluginInstance>);
    void publishChain();
    void preparePlugin (juce::AudioPluginInstance&) const;

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void processChunk (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                       int offset, int numSamples) noexcept;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    //==============================================================================
    juce::PropertiesFile& settings;
    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;

    // Message-thread view of the chain (owns the slots).
    std::vector<std::shared_ptr<PluginSlot>> slots;

    // Audio-thread view. Only swapped (never resized) under the lock.
    std::vector<std::shared_ptr<PluginSlot>> audioSlots;
    juce::SpinLock chainLock;

    juce::AudioBuffer<float> workBuffer;
    juce::MidiBuffer midiBuffer;
    static constexpr int maxChannels = 64;

    std::atomic<bool> masterBypass { false };
    std::atomic<float> inputPeak { 0.0f }, outputPeak { 0.0f };
    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    int nextUid = 1;
    bool isLoadingState = false;
    std::shared_ptr<bool> aliveFlag = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
