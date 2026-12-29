#pragma once

#include <JuceHeader.h>
#include "OutputBridge.h"

/** Timing statistics written by the audio thread (single writer, relaxed atomics, no locks) and
    read by the message thread. */
struct PerfCounter
{
    std::atomic<uint64_t> sumTicks { 0 }, count { 0 }, maxTicks { 0 };
    uint64_t seenSum = 0, seenCount = 0;          // reader side: totals at the previous reading

    void add (uint64_t ticks) noexcept
    {
        sumTicks.store (sumTicks.load (std::memory_order_relaxed) + ticks, std::memory_order_relaxed);
        count.store (count.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);

        if (ticks > maxTicks.load (std::memory_order_relaxed))
            maxTicks.store (ticks, std::memory_order_relaxed);
    }
};

/** What the diagnostics measured during the last second. All times are per audio callback. */
struct EngineStats
{
    struct Plugin { juce::String name; double avgMs = 0.0; };
    struct Chain  { int index = 0; double avgMs = 0.0; std::vector<Plugin> plugins; };

    double avgMs = 0.0, maxMs = 0.0;       // time spent in the audio callback
    double cpuPercent = 0.0, peakPercent = 0.0;
    int callbacks = 0, overloads = 0;      // overloads: callbacks that used more than 80 % of their time
    int deviceXruns = -1;                  // reported by the driver, -1 if it does not say
    int bridgeUnderruns = 0, bridgeOverruns = 0;
    int lockMisses = 0;                    // blocks that were skipped because the message thread held a lock
    bool detailed = false;
    std::vector<Chain> chains;             // only filled when detailed measurements are on
};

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
    PerfCounter perf;                    // time spent in this plugin (detailed diagnostics only)

    // Channel layout as the audio thread needs it, cached so that processing does not have to ask the
    // plugin (virtual calls that walk the bus list) for it on every block. Written only while the plugin
    // is suspended or not yet published, see AudioEngine::reconfigureAllPlugins().
    std::atomic<int> cachedChannels { 0 };
    std::atomic<bool> cachedMonoOut { false };

    bool isLoaded() const noexcept { return instance != nullptr; }

    void refreshChannelInfo() noexcept
    {
        if (instance == nullptr)
            return;

        cachedChannels = juce::jmax (instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels());
        cachedMonoOut = instance->getMainBusNumOutputChannels() == 1;
    }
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
    std::atomic<float> gain { 1.0f };            // linear output volume
    std::atomic<float> peak { 0.0f };            // level meter, reset on read
    float lastGain = 1.0f;                       // audio thread only: start of the next gain ramp

    // Message thread: the device setup to bring back after the device disappeared.
    juce::AudioDeviceManager::AudioDeviceSetup pendingSetup;
    bool hasPendingSetup = false;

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

    /** Level and mute of an input (one per chain: of a single input, or of a stereo pair). */
    float getInputGainDb (int chain) const noexcept;
    void setInputGainDb (int chain, float db);
    bool isInputMuted (int chain) const noexcept;
    void setInputMuted (int chain, bool shouldBeMuted);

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
    void setRouteGainDb (int routeId, float db);
    static float getRouteGainDb (const OutputRoute&) noexcept;
    static float takeRoutePeak (OutputRoute& r) noexcept            { return r.peak.exchange (0.0f); }
    juce::String getRouteDeviceName (const OutputRoute&) const;

    /** Safety buffer of the virtual-cable outputs: 0 = lowest latency, 1 = balanced, 2 = safe. */
    int getCableLatencyMode() const noexcept                        { return cableLatencyMode; }
    void setCableLatencyMode (int mode);

    /** Estimated delay from the input to this output in milliseconds (0 if not known). */
    double getRouteLatencyMs (const OutputRoute&) const;

    /** Lets the engine ask whether any plugin editor is open (parameters can only change then). */
    std::function<bool()> hasOpenEditors;

    /** Called just before a slot's plugin instance is destroyed, so editors can be closed. */
    std::function<void (int uid)> onSlotWillBeRemoved;

    //==============================================================================
    // Presets: the complete setup (plugin chains with their settings, mode, inputs, outputs)
    juce::File getPresetsFolder() const;
    juce::StringArray getPresetNames() const;
    bool savePreset (const juce::String& name);
    bool loadPreset (const juce::String& name);
    void deletePreset (const juce::String& name);

    //==============================================================================
    // Devices
    /** True while the selected audio device is missing (unplugged) and the engine keeps trying to reopen it. */
    bool isWaitingForDevice() const;

    /** Closes and reopens all audio devices. */
    void restartAudio();

    //==============================================================================
    /** Peak levels since the last call (0..1+), reset on read. */
    float takeInputPeak (int chain) noexcept                        { return inputPeaks[juce::jlimit (0, maxChains - 1, chain)].exchange (0.0f); }
    float takeOutputPeak (int chain) noexcept                       { return outputPeaks[juce::jlimit (0, maxChains - 1, chain)].exchange (0.0f); }

    double getSampleRate() const noexcept                           { return currentSampleRate; }
    int getBlockSize() const noexcept                               { return currentBlockSize; }
    int getChainLatencySamples() const;

    //==============================================================================
    // Diagnostics
    /** Measures every chain and plugin separately. Costs two clock reads per plugin and block. */
    void setDetailedDiagnostics (bool);
    bool isDetailedDiagnostics() const noexcept                     { return detailedDiagnostics.load(); }

    /** Result of the last one-second measurement (updated by a timer). */
    const EngineStats& getLatestStats() const noexcept              { return latestStats; }

    //==============================================================================
    void saveState();
    void saveAudioDeviceState();

private:
    struct Chain
    {
        std::vector<std::shared_ptr<PluginSlot>> slots;        // message-thread view (owns the slots)
        std::vector<std::shared_ptr<PluginSlot>> audioSlots;   // audio-thread view, swapped under the lock
        PerfCounter perf;
    };

    void preferSmallBuffer();
    void loadState();
    void loadChain (const juce::XmlElement&, Chain&);
    std::unique_ptr<juce::XmlElement> createChainXml (const Chain&, const juce::String& tag) const;
    void loadRoutes();
    void addRoutesFromXml (const juce::XmlElement&);
    void recoverDevices();
    void updateStats();
    bool wantsMainDevice() const
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        return setup.inputDeviceName.isNotEmpty() || setup.outputDeviceName.isNotEmpty();
    }
    juce::File getPresetFile (const juce::String& name) const;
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

    /** Runs the work buffer (channels 0 and 1) through one chain. Audio thread only, chainLock held.
        `ch1MirrorsCh0` says that channel 1 is not stored but equals channel 0 (a mono signal); the return
        value says the same about the buffer after the chain. */
    bool runChain (const std::vector<std::shared_ptr<PluginSlot>>&, int numSamples, bool ch1MirrorsCh0) noexcept;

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
    juce::AudioBuffer<float> routeScratch;   // gain-adjusted copy of what goes to a virtual cable
    juce::MidiBuffer midiBuffer;
    static constexpr int maxChannels = 64;

    std::atomic<bool> masterBypass { false };
    std::atomic<int> routingMode { (int) RoutingMode::split };
    std::atomic<int> numInputChannels { 2 };

    struct InputStrip
    {
        std::atomic<float> gain { 1.0f };    // linear, set from the dB value
        std::atomic<bool> muted { false };
        float gainDb = 0.0f;                 // message thread
        float lastGain = 1.0f;               // audio thread: start of the next gain ramp
    };
    InputStrip strips[maxChains];

    struct RecoveryTimer : juce::Timer
    {
        std::function<void()> callback;
        void timerCallback() override { if (callback) callback(); }
    } recoveryTimer;
    std::atomic<float> inputPeaks[maxChains] {}, outputPeaks[maxChains] {};
    double currentSampleRate = 48000.0;
    int currentBlockSize = 512;
    int nextUid = 1;
    int nextRouteId = 1;
    int autosaveTicks = 0;
    int cableLatencyMode = 1;

    PerfCounter callbackPerf;
    std::atomic<uint64_t> overloadCount { 0 }, lockMissCount { 0 };
    uint64_t seenLockMisses = 0;
    std::atomic<bool> detailedDiagnostics { false };
    double ticksPerSample = 0.0;             // audio clock ticks per sample, set when the device starts
    EngineStats latestStats;
    uint64_t seenOverloads = 0;
    bool printStats = false;
    RecoveryTimer statsTimer;
    juce::AudioDeviceManager::AudioDeviceSetup pendingMainSetup;
    bool hasPendingMainSetup = false;
    bool isLoadingState = false;
    std::shared_ptr<bool> aliveFlag = std::make_shared<bool> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
