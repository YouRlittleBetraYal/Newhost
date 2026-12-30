#pragma once

#include <JuceHeader.h>
#include "OutputBridge.h"

// Number of channels the sound card routes carry (stereo).
constexpr int ioChannels = 2;

// Range of every level control (input strips, output volume), in dB. At the bottom it means "off".
constexpr float minGainDb = -60.0f, maxGainDb = 12.0f;

inline float dbToGain (float db) noexcept
{
    return db <= minGainDb ? 0.0f : juce::Decibels::decibelsToGain (juce::jmin (db, maxGainDb));
}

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
