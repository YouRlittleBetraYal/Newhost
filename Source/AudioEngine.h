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

/** How the inputs of the audio interface are turned into chains. */
enum class RoutingMode
{
    stereo = 0,   // inputs are linked in pairs (1+2, 3+4, ...): one stereo chain per pair
    split  = 1    // every input is an independent mono signal with its own chain
};

/**
    One destination of the processed audio: either the outputs of the sound card the audio comes
    from, or a second device (typically a virtual cable). The left and right channel of every
    destination pick their source independently.
*/
struct OutputRoute
{
    static constexpr int sourceSilence = -1;
    static constexpr int sourceMix     = -2;     // average of all inputs; otherwise a 0-based input index

    int id = 0;
    bool isCard = false;                         // true: outputs of the input device itself
    std::atomic<bool> enabled { true };
    std::atomic<int> sourceLeft { 0 }, sourceRight { 1 };

    OutputBridge bridge;                         // used by device routes only
    std::unique_ptr<juce::AudioDeviceManager> manager;   // device routes only (declared after bridge)
};

/**
    The engine: input device -> one chain of plugins per input (or per stereo pair) -> any number of
    output routes.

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
    static constexpr int maxChains = 8;          // also the maximum number of inputs

    explicit AudioEngine (juce::PropertiesFile& settings);
    ~AudioEngine() override;

    juce::AudioDeviceManager& getDeviceManager() noexcept           { return deviceManager; }
    juce::AudioPluginFormatManager& getFormatManager() noexcept     { return formatManager; }
    juce::KnownPluginList& getKnownPlugins() noexcept               { return knownPlugins; }
    juce::PropertiesFile& getSettings() noexcept                    { return settings; }
    juce::File getDeadMansPedalFile() const;

    //==============================================================================
    // Inputs and chains
    int getNumInputChannels() const noexcept                        { return juce::jlimit (1, maxChains, numInputChannels.load()); }
    RoutingMode getRoutingMode() const noexcept                     { return (RoutingMode) routingMode.load(); }
    void setRoutingMode (RoutingMode);

    /** Number of chains in use: one per input, or one per pair of inputs in stereo mode. */
    int getNumActiveChains() const noexcept
    {
        const auto n = getNumInputChannels();
        return getRoutingMode() == RoutingMode::split ? n : (n + 1) / 2;
    }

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

    //==============================================================================
    // Outputs
    int getNumRoutes() const noexcept                               { return (int) routes.size(); }
    OutputRoute* getRoute (int index) const;
    OutputRoute* findRoute (int routeId) const;
    bool hasCardRoute() const;

    /** Adds an output that plays on a second device. No device is opened until one is chosen. */
    OutputRoute& addDeviceRoute();
    void addCardRoute();
    void removeRoute (int routeId);
    void setRouteSource (int routeId, bool leftChannel, int source);
    void setRouteEnabled (int routeId, bool shouldBeEnabled);
    juce::String getRouteDeviceName (const OutputRoute&) const;

    /** Safety buffer of the virtual-cable outputs: 0 = lowest latency, 1 = balanced, 2 = safe. */
    int getCableLatencyMode() const noexcept                        { return cableLatencyMode; }
    void setCableLatencyMode (int mode);

    /** Estimated delay from the input to this output in milliseconds (0 if not known). */
    double getRouteLatencyMs (const OutputRoute&) const;

    /** Called just before a slot's plugin instance is destroyed, so editors can be closed. */
    std::function<void (int uid)> onSlotWillBeRemoved;

    //==============================================================================
    /** Peak levels since the last call (0..1+), reset on read. */
    float takeInputPeak (int chain) noexcept                        { return inputPeaks[juce::jlimit (0, maxChains - 1, chain)].exchange (0.0f); }
    float takeOutputPeak (int chain) noexcept                       { return outputPeaks[juce::jlimit (0, maxChains - 1, chain)].exchange (0.0f); }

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

    void preferSmallBuffer();
    void loadState();
    void loadChain (const juce::XmlElement&, Chain&);
    std::unique_ptr<juce::XmlElement> createChainXml (const Chain&, const juce::String& tag) const;
    void loadRoutes();
    std::unique_ptr<juce::XmlElement> createRoutesXml() const;
    std::shared_ptr<OutputRoute> createRoute (bool isCard, const juce::XmlElement* deviceState);
    void shutdownRoute (OutputRoute&);

    std::unique_ptr<juce::AudioPluginInstance> prepareInstance (std::unique_ptr<juce::AudioPluginInstance>);
    void applyLayoutAndPrepare (juce::AudioPluginInstance&) const;
    void reconfigureAllPlugins();
    void publishChains();
    void publishRoutes();
    bool wantsMonoPlugins() const noexcept                          { return getRoutingMode() == RoutingMode::split; }

    // AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void processChunk (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                       int offset, int numSamples) noexcept;

    /** True if the chain contains at least one loaded plugin that is not bypassed. Audio thread only. */
    static bool chainHasWork (const std::vector<std::shared_ptr<PluginSlot>>&) noexcept;

    /** Runs the work buffer (channels 0 and 1) through one chain. Audio thread only, chainLock held. */
    void runChain (const std::vector<std::shared_ptr<PluginSlot>>&, int numSamples) noexcept;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    //==============================================================================
    juce::PropertiesFile& settings;
    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;

    Chain chains[maxChains];
    juce::SpinLock chainLock;

    std::vector<std::shared_ptr<OutputRoute>> routes;        // message-thread view
    std::vector<std::shared_ptr<OutputRoute>> audioRoutes;   // audio-thread view
    juce::SpinLock routeLock;

    juce::AudioBuffer<float> workBuffer;     // scratch used while a chain is processed
    juce::AudioBuffer<float> resultBuffer;   // finished mono result of every input
    juce::AudioBuffer<float> mixBuffer;      // average of all results
    juce::AudioBuffer<float> silenceBuffer;
    juce::MidiBuffer midiBuffer;
    static constexpr int maxChannels = 64;

    std::atomic<bool> masterBypass { false };
    std::atomic<int> routingMode { (int) RoutingMode::split };
    std::atomic<int> numInputChannels { 2 };
    std::atomic<float> inputPeaks[maxChains] {}, outputPeaks[maxChains] {};
    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    int nextUid = 1;
    int nextRouteId = 1;
    int cableLatencyMode = 1;
    bool isLoadingState = false;
    std::shared_ptr<bool> aliveFlag = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
