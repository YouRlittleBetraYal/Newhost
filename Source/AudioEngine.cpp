#include "AudioEngine.h"

using namespace juce;

namespace
{
    constexpr auto pluginListKey   = "pluginList";
    constexpr auto audioDeviceKey  = "audioDeviceState";
}

//==============================================================================
AudioEngine::AudioEngine (PropertiesFile& s) : settings (s)
{
    formatManager.addDefaultFormats();

    if (auto xml = settings.getXmlValue (pluginListKey))
        knownPlugins.recreateFromXml (*xml);
    knownPlugins.addChangeListener (this);

    workBuffer.setSize (maxChannels, currentBlockSize);
    resultBuffer.setSize (maxChains, currentBlockSize);
    mixBuffer.setSize (1, currentBlockSize);
    silenceBuffer.setSize (1, currentBlockSize);
    silenceBuffer.clear();
    routeScratch.setSize (2, currentBlockSize);

    auto savedDevice = settings.getXmlValue (audioDeviceKey);
    const auto error = deviceManager.initialise (maxChains, ioChannels, savedDevice.get(), true);
    if (error.isNotEmpty())
        Logger::writeToLog ("Audio device error: " + error);

    // First run: prefer ASIO (lowest latency) when a driver is installed.
    if (savedDevice == nullptr)
    {
        for (auto* type : deviceManager.getAvailableDeviceTypes())
        {
            if (type->getTypeName() == "ASIO")
            {
                type->scanForDevices();

                if (type->getDeviceNames().size() > 0)
                {
                    deviceManager.setCurrentAudioDeviceType ("ASIO", true);
                    preferSmallBuffer();
                    break;
                }
            }
        }
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        currentSampleRate = device->getCurrentSampleRate();
        currentBlockSize  = device->getCurrentBufferSizeSamples();
        numInputChannels  = jmax (1, device->getActiveInputChannels().countNumberOfSetBits());
    }

    cableLatencyMode = jlimit (0, 2, settings.getIntValue ("cableLatency", 1));

    loadState();
    loadRoutes();

    deviceManager.addAudioCallback (this);
    deviceManager.addChangeListener (this);

    startTimer (60 * 1000); // periodic autosave of plugin parameters

    // If the sound card (or the virtual cable) disappears, keep trying to bring it back.
    recoveryTimer.callback = [this] { recoverDevices(); };
    recoveryTimer.startTimer (2000);

    // Diagnostics: measured once a second. LIGHTHOST_STATS=1 (or 2 for per-plugin detail) also prints them.
    const auto statsEnv = SystemStats::getEnvironmentVariable ("LIGHTHOST_STATS", {});
    printStats = statsEnv.isNotEmpty();
    detailedDiagnostics = statsEnv == "2";
    statsTimer.callback = [this] { updateStats(); };
    statsTimer.startTimer (1000);
}

AudioEngine::~AudioEngine()
{
    recoveryTimer.stopTimer();
    statsTimer.stopTimer();
    stopTimer();
    saveState();

    deviceManager.removeChangeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();
    knownPlugins.removeChangeListener (this);

    {
        const SpinLock::ScopedLockType lock (routeLock);
        audioRoutes.clear();
    }

    for (auto& r : routes)
        shutdownRoute (*r);
    routes.clear();

    {
        const SpinLock::ScopedLockType lock (chainLock);
        for (auto& c : chains)
            c.audioSlots.clear();
    }

    for (auto& c : chains)
        c.slots.clear();
}

void AudioEngine::preferSmallBuffer()
{
    // The driver's default is often 512 samples or more. On a first run pick the smallest buffer
    // that is at least 128 samples; the user can change it in the settings at any time.
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr)
        return;

    int best = 0;
    for (const auto size : device->getAvailableBufferSizes())
        if (size >= 128 && (best == 0 || size < best))
            best = size;

    if (best == 0 || best == device->getCurrentBufferSizeSamples())
        return;

    auto setup = deviceManager.getAudioDeviceSetup();
    setup.bufferSize = best;
    deviceManager.setAudioDeviceSetup (setup, true);
}

File AudioEngine::getDeadMansPedalFile() const
{
    return settings.getFile().getSiblingFile ("RecentlyCrashedPluginsList");
}

//==============================================================================
// Diagnostics
//==============================================================================
namespace
{
    /** Average time per reading since the previous call, and resets the maximum. */
    double takeAverageMs (PerfCounter& c, double ticksPerMs, double* maxMs = nullptr, uint64_t* callsOut = nullptr)
    {
        const auto sum = c.sumTicks.load (std::memory_order_relaxed);
        const auto count = c.count.load (std::memory_order_relaxed);
        const auto dSum = sum - c.seenSum, dCount = count - c.seenCount;
        c.seenSum = sum;
        c.seenCount = count;

        const auto maxTicks = c.maxTicks.exchange (0, std::memory_order_relaxed);

        if (maxMs != nullptr)  *maxMs = (double) maxTicks / ticksPerMs;
        if (callsOut != nullptr) *callsOut = dCount;

        return dCount > 0 ? (double) dSum / (double) dCount / ticksPerMs : 0.0;
    }
}

void AudioEngine::setDetailedDiagnostics (bool shouldMeasure)
{
    detailedDiagnostics = shouldMeasure;
}

void AudioEngine::updateStats()
{
    const auto ticksPerMs = (double) Time::getHighResolutionTicksPerSecond() / 1000.0;

    EngineStats st;
    st.detailed = detailedDiagnostics.load();

    uint64_t calls = 0;
    st.avgMs = takeAverageMs (callbackPerf, ticksPerMs, &st.maxMs, &calls);
    st.callbacks = (int) calls;

    const auto overloads = overloadCount.load (std::memory_order_relaxed);
    st.overloads = (int) (overloads - seenOverloads);
    seenOverloads = overloads;

    const auto misses = lockMissCount.load (std::memory_order_relaxed);
    st.lockMisses = (int) (misses - seenLockMisses);
    seenLockMisses = misses;

    if (currentSampleRate > 0.0 && currentBlockSize > 0)
    {
        const auto periodMs = 1000.0 * currentBlockSize / currentSampleRate;
        st.cpuPercent = 100.0 * st.avgMs / periodMs;
        st.peakPercent = 100.0 * st.maxMs / periodMs;
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
        st.deviceXruns = device->getXRunCount();

    for (auto& r : routes)
    {
        st.bridgeUnderruns += r->bridge.getUnderruns();
        st.bridgeOverruns  += r->bridge.getOverruns();
    }

    if (st.detailed)
    {
        for (int c = 0; c < getNumActiveChains(); ++c)
        {
            EngineStats::Chain chain;
            chain.index = c;
            chain.avgMs = takeAverageMs (chains[c].perf, ticksPerMs);

            for (auto& slot : chains[c].slots)
                chain.plugins.push_back ({ slot->description.name, takeAverageMs (slot->perf, ticksPerMs) });

            st.chains.push_back (std::move (chain));
        }
    }

    latestStats = std::move (st);

    if (printStats)
    {
        const auto& s = latestStats;
        std::fprintf (stderr, "STATS callbacks=%d avg=%.1fus max=%.1fus cpu=%.2f%% peak=%.2f%% overloads=%d xruns=%d bridge_under=%d bridge_over=%d lock_misses=%d\n",
                      s.callbacks, s.avgMs * 1000.0, s.maxMs * 1000.0, s.cpuPercent, s.peakPercent, s.overloads,
                      s.deviceXruns, s.bridgeUnderruns, s.bridgeOverruns, s.lockMisses);

        for (auto& c : s.chains)
        {
            double pluginSum = 0.0;
            for (auto& p : c.plugins)
                pluginSum += p.avgMs;

            std::fprintf (stderr, "  chain %d: total=%.1fus plugins=%.1fus (%d plugins)\n", c.index,
                          c.avgMs * 1000.0, pluginSum * 1000.0, (int) c.plugins.size());
        }

        std::fflush (stderr);
    }
}

//==============================================================================
// Devices that come and go
//==============================================================================
namespace
{
    bool deviceIsOpen (AudioDeviceManager& manager)
    {
        auto* device = manager.getCurrentAudioDevice();
        return device != nullptr && device->isOpen();
    }

    /** Remembers the wanted setup while the device is gone. Returns true if it has to be brought back. */
    bool needsRecovery (AudioDeviceManager& manager, AudioDeviceManager::AudioDeviceSetup& pending, bool& hasPending)
    {
        if (deviceIsOpen (manager))
        {
            hasPending = false;
            return false;
        }

        const auto setup = manager.getAudioDeviceSetup();

        // A failed attempt may clear the names in the manager, so the setup is kept separately.
        if (! hasPending && (setup.inputDeviceName.isNotEmpty() || setup.outputDeviceName.isNotEmpty()))
        {
            pending = setup;
            hasPending = true;
        }

        return hasPending;
    }

    void reopen (AudioDeviceManager& manager, const AudioDeviceManager::AudioDeviceSetup& setup)
    {
        manager.closeAudioDevice();

        // A replugged card or a restarted sound server only shows up after the driver list is refreshed.
        if (auto* type = manager.getCurrentDeviceTypeObject())
            type->scanForDevices();

        manager.setAudioDeviceSetup (setup, true);
    }
}

bool AudioEngine::isWaitingForDevice() const
{
    return ! deviceIsOpen (const_cast<AudioDeviceManager&> (deviceManager))
            && (hasPendingMainSetup || wantsMainDevice());
}

void AudioEngine::recoverDevices()
{
    if (needsRecovery (deviceManager, pendingMainSetup, hasPendingMainSetup))
        reopen (deviceManager, pendingMainSetup);

    for (auto& r : routes)
        if (! r->isCard && r->manager != nullptr
             && needsRecovery (*r->manager, r->pendingSetup, r->hasPendingSetup))
            reopen (*r->manager, r->pendingSetup);
}

void AudioEngine::restartAudio()
{
    auto setup = deviceManager.getAudioDeviceSetup();
    deviceManager.closeAudioDevice();
    deviceManager.setAudioDeviceSetup (setup, true);

    for (auto& r : routes)
    {
        if (r->isCard || r->manager == nullptr)
            continue;

        auto routeSetup = r->manager->getAudioDeviceSetup();
        r->manager->closeAudioDevice();
        r->manager->setAudioDeviceSetup (routeSetup, true);
    }

    sendChangeMessage();
}

void AudioEngine::saveAudioDeviceState()
{
    if (auto xml = deviceManager.createStateXml())
        settings.setValue (audioDeviceKey, xml.get());
    else
        settings.removeValue (audioDeviceKey);

    settings.saveIfNeeded();
}

//==============================================================================
void AudioEngine::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == &knownPlugins)
    {
        if (auto xml = knownPlugins.createXml())
        {
            settings.setValue (pluginListKey, xml.get());
            settings.saveIfNeeded();
        }
    }
    else if (source == &deviceManager)
    {
        saveAudioDeviceState();
        sendChangeMessage();
    }
    else
    {
        // One of the output devices changed: remember its setup.
        saveState();
        sendChangeMessage();
    }
}

void AudioEngine::timerCallback()
{
    // Collecting the state of every plugin can briefly hold up a plugin's own audio processing.
    // Plugin settings only change while an editor is open, so save every minute in that case and
    // otherwise rarely (the state is also saved on every structural change and on exit).
    ++autosaveTicks;

    if ((hasOpenEditors && hasOpenEditors()) || autosaveTicks >= 10)
    {
        autosaveTicks = 0;
        saveState();
    }
}
