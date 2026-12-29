#include "AudioEngine.h"

using namespace juce;

namespace
{
    constexpr auto pluginListKey   = "pluginList";
    constexpr auto audioDeviceKey  = "audioDeviceState";
    constexpr auto routesKey       = "outputRoutes";
    constexpr int ioChannels       = 2;

    String chainKeyFor (int index)
    {
        // The first two keys are the ones used by earlier versions.
        return index == 0 ? "chain" : index == 1 ? "chainB" : "chain" + String (index);
    }

    bool tryLayout (AudioPluginInstance& p, const AudioChannelSet& set)
    {
        auto layout = p.getBusesLayout();

        if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = set;
        if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = set;

        if (layout == p.getBusesLayout())
            return true;

        return p.checkBusesLayoutSupported (layout) && p.setBusesLayout (layout);
    }

    /** Asks for mono (in split mode) or stereo, falling back to stereo if mono isn't supported. */
    void applyChannelLayout (AudioPluginInstance& p, bool preferMono)
    {
        if (preferMono && tryLayout (p, AudioChannelSet::mono()))
            return;

        tryLayout (p, AudioChannelSet::stereo());
    }

    /** Bridge safety buffer, in output blocks, for each cable latency mode. */
    double marginForMode (int mode) noexcept
    {
        return mode == 0 ? 1.25 : mode == 1 ? 1.5 : 2.5;
    }

    /** dst = src * gain, ramping linearly from `from` to `to` over the block to avoid clicks. */
    void rampGain (float* dst, const float* src, int n, float from, float to) noexcept
    {
        if (from == to)
        {
            if (to == 1.0f)
            {
                if (dst != src)
                    FloatVectorOperations::copy (dst, src, n);
            }
            else
            {
                FloatVectorOperations::copyWithMultiply (dst, src, to, n);
            }

            return;
        }

        const auto step = (to - from) / (float) n;
        auto g = from;

        for (int i = 0; i < n; ++i)
        {
            dst[i] = src[i] * g;
            g += step;
        }
    }

    float peakOfBlock (const float* p, int n) noexcept
    {
        if (p == nullptr)
            return 0.0f;

        const auto range = FloatVectorOperations::findMinAndMax (p, n);
        return jmax (std::abs (range.getStart()), std::abs (range.getEnd()));
    }

    constexpr float minGainDb = -60.0f, maxGainDb = 12.0f;

    float dbToGain (float db) noexcept
    {
        return db <= minGainDb ? 0.0f : Decibels::decibelsToGain (jmin (db, maxGainDb));
    }

    void updatePeak (std::atomic<float>& peak, float value) noexcept
    {
        auto current = peak.load (std::memory_order_relaxed);
        while (value > current && ! peak.compare_exchange_weak (current, value, std::memory_order_relaxed)) {}
    }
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
int AudioEngine::getNumSlots (int chain) const noexcept
{
    return isPositiveAndBelow (chain, maxChains) ? (int) chains[chain].slots.size() : 0;
}

PluginSlot* AudioEngine::getSlot (int index, int chain) const
{
    if (! isPositiveAndBelow (chain, maxChains))
        return nullptr;

    auto& list = chains[chain].slots;
    return isPositiveAndBelow (index, (int) list.size()) ? list[(size_t) index].get() : nullptr;
}

bool AudioEngine::findSlot (int uid, int& chain, int& index) const
{
    for (int c = 0; c < maxChains; ++c)
    {
        for (size_t i = 0; i < chains[c].slots.size(); ++i)
        {
            if (chains[c].slots[i]->uid == uid)
            {
                chain = c;
                index = (int) i;
                return true;
            }
        }
    }

    return false;
}

void AudioEngine::applyLayoutAndPrepare (AudioPluginInstance& p) const
{
    applyChannelLayout (p, wantsMonoPlugins());
    p.setRateAndBufferSizeDetails (currentSampleRate, currentBlockSize);
    p.prepareToPlay (currentSampleRate, currentBlockSize);
}

std::unique_ptr<AudioPluginInstance> AudioEngine::prepareInstance (std::unique_ptr<AudioPluginInstance> p)
{
    if (p == nullptr)
        return nullptr;

    applyChannelLayout (*p, wantsMonoPlugins());
    p->enableAllBuses();
    applyChannelLayout (*p, wantsMonoPlugins());
    p->setNonRealtime (false);
    applyLayoutAndPrepare (*p);
    return p;
}

void AudioEngine::reconfigureAllPlugins()
{
    for (auto& c : chains)
    {
        for (auto& s : c.slots)
        {
            if (! s->isLoaded())
                continue;

            auto& p = *s->instance;

            // suspendProcessing() takes the plugin's callback lock, so once it returns the audio
            // thread is no longer inside processBlock() and will skip this plugin until we resume.
            p.suspendProcessing (true);
            p.releaseResources();
            applyLayoutAndPrepare (p);
            s->refreshChannelInfo();
            p.suspendProcessing (false);
        }
    }
}

void AudioEngine::publishChains()
{
    std::vector<std::shared_ptr<PluginSlot>> copies[maxChains];

    for (int c = 0; c < maxChains; ++c)
        copies[c] = chains[c].slots; // allocate outside the lock

    {
        const SpinLock::ScopedLockType lock (chainLock);

        for (int c = 0; c < maxChains; ++c)
            std::swap (chains[c].audioSlots, copies[c]);
    }

    // `copies` now hold the previous audio views; any slot that was removed is destroyed here,
    // on the message thread, after the audio thread has stopped referencing it.
    for (auto& c : copies)
        c.clear();

    if (! isLoadingState)
    {
        saveState();
        sendChangeMessage();
    }
}

void AudioEngine::addPlugin (const PluginDescription& desc, int chain, std::function<void (const String&)> onDone)
{
    chain = jlimit (0, maxChains - 1, chain);
    std::weak_ptr<bool> alive = aliveFlag;

    formatManager.createPluginInstanceAsync (desc, currentSampleRate, currentBlockSize,
        [this, alive, desc, chain, onDone] (std::unique_ptr<AudioPluginInstance> instance, const String& error)
        {
            if (alive.expired())
                return;

            if (instance == nullptr)
            {
                if (onDone)
                    onDone (error.isNotEmpty() ? error : String ("Could not load ") + desc.name);
                return;
            }

            auto slot = std::make_shared<PluginSlot>();
            slot->uid = nextUid++;
            slot->description = desc;
            slot->instance = prepareInstance (std::move (instance));
            slot->refreshChannelInfo();

            chains[chain].slots.push_back (std::move (slot));
            publishChains();

            if (onDone)
                onDone ({});
        });
}

void AudioEngine::removePlugin (int uid)
{
    int chain = 0, index = 0;
    if (! findSlot (uid, chain, index))
        return;

    if (onSlotWillBeRemoved)
        onSlotWillBeRemoved (uid);

    auto& list = chains[chain].slots;
    list.erase (list.begin() + index);
    publishChains();
}

void AudioEngine::movePlugin (int chain, int fromIndex, int toIndex)
{
    if (! isPositiveAndBelow (chain, maxChains))
        return;

    auto& list = chains[chain].slots;
    const auto n = (int) list.size();
    if (! isPositiveAndBelow (fromIndex, n))
        return;

    toIndex = jlimit (0, n - 1, toIndex);
    if (fromIndex == toIndex)
        return;

    auto slot = list[(size_t) fromIndex];
    list.erase (list.begin() + fromIndex);
    list.insert (list.begin() + toIndex, std::move (slot));
    publishChains();
}

void AudioEngine::setBypassed (int uid, bool shouldBeBypassed)
{
    int chain = 0, index = 0;
    if (! findSlot (uid, chain, index))
        return;

    auto& slot = *chains[chain].slots[(size_t) index];
    if (slot.bypassed.exchange (shouldBeBypassed) == shouldBeBypassed)
        return;

    saveState();
    sendChangeMessage();
}

void AudioEngine::setMasterBypass (bool shouldBypass) noexcept
{
    if (masterBypass.exchange (shouldBypass) != shouldBypass)
    {
        settings.setValue ("masterBypass", shouldBypass);
        sendChangeMessage();
    }
}

void AudioEngine::setRoutingMode (RoutingMode newMode)
{
    if (routingMode.exchange ((int) newMode) == (int) newMode)
        return;

    // The audio thread copes with any plugin layout, so it can switch immediately;
    // the plugins are then moved to mono/stereo layouts in the background.
    reconfigureAllPlugins();

    saveState();
    sendChangeMessage();
}

int AudioEngine::getChainLatencySamples() const
{
    int worst = 0;

    for (int c = 0; c < getNumActiveChains(); ++c)
    {
        int total = 0;

        for (auto& s : chains[c].slots)
            if (s->isLoaded() && ! s->bypassed.load())
                total += s->instance->getLatencySamples();

        worst = jmax (worst, total);
    }

    return worst;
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
// Input level and mute
//==============================================================================
float AudioEngine::getInputGainDb (int chain) const noexcept
{
    return isPositiveAndBelow (chain, maxChains) ? strips[chain].gainDb : 0.0f;
}

void AudioEngine::setInputGainDb (int chain, float db)
{
    if (! isPositiveAndBelow (chain, maxChains))
        return;

    db = jlimit (minGainDb, maxGainDb, db);
    strips[chain].gainDb = db;
    strips[chain].gain = dbToGain (db);
    saveState();
}

bool AudioEngine::isInputMuted (int chain) const noexcept
{
    return isPositiveAndBelow (chain, maxChains) && strips[chain].muted.load();
}

void AudioEngine::setInputMuted (int chain, bool shouldBeMuted)
{
    if (isPositiveAndBelow (chain, maxChains))
    {
        strips[chain].muted = shouldBeMuted;
        saveState();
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

//==============================================================================
// Presets
//==============================================================================
File AudioEngine::getPresetsFolder() const
{
    return settings.getFile().getSiblingFile ("Presets");
}

File AudioEngine::getPresetFile (const String& name) const
{
    return getPresetsFolder().getChildFile (File::createLegalFileName (name.trim()) + ".lhpreset");
}

StringArray AudioEngine::getPresetNames() const
{
    StringArray names;

    for (auto& f : getPresetsFolder().findChildFiles (File::findFiles, false, "*.lhpreset"))
        names.add (f.getFileNameWithoutExtension());

    names.sortNatural();
    return names;
}

bool AudioEngine::savePreset (const String& name)
{
    if (File::createLegalFileName (name.trim()).isEmpty())
        return false;

    XmlElement preset ("LIGHTHOST_PRESET");
    preset.setAttribute ("version", 1);
    preset.setAttribute ("routingMode", routingMode.load());
    preset.setAttribute ("masterBypass", masterBypass.load());

    for (int c = 0; c < maxChains; ++c)
    {
        if (chains[c].slots.empty())
            continue;

        auto chain = createChainXml (chains[c], "CHAIN");
        chain->setAttribute ("index", c);
        preset.addChildElement (chain.release());
    }

    auto* inputs = preset.createNewChildElement ("INPUTS");

    for (int c = 0; c < maxChains; ++c)
    {
        auto* e = inputs->createNewChildElement ("IN");
        e->setAttribute ("gainDb", (double) strips[c].gainDb);
        e->setAttribute ("muted", strips[c].muted.load());
    }

    preset.addChildElement (createRoutesXml().release());

    const auto file = getPresetFile (name);
    file.getParentDirectory().createDirectory();
    return preset.writeTo (file);
}

bool AudioEngine::loadPreset (const String& name)
{
    auto xml = parseXML (getPresetFile (name));

    if (xml == nullptr || ! xml->hasTagName ("LIGHTHOST_PRESET"))
        return false;

    {
        const ScopedValueSetter<bool> loading (isLoadingState, true);

        // Out with the old chains (their editor windows are closed first)...
        for (auto& c : chains)
        {
            for (auto& s : c.slots)
                if (onSlotWillBeRemoved)
                    onSlotWillBeRemoved (s->uid);

            c.slots.clear();
        }

        publishChains();

        routingMode = jlimit (0, 1, xml->getIntAttribute ("routingMode", routingMode.load()));
        masterBypass = xml->getBoolAttribute ("masterBypass", false);

        // ...in with the new ones.
        for (auto* e : xml->getChildWithTagNameIterator ("CHAIN"))
        {
            const auto index = e->getIntAttribute ("index", -1);

            if (isPositiveAndBelow (index, maxChains))
                loadChain (*e, chains[index]);
        }

        publishChains();

        for (auto& st : strips)
        {
            st.gainDb = 0.0f;
            st.gain = 1.0f;
            st.muted = false;
        }

        if (auto* inputs = xml->getChildByName ("INPUTS"))
        {
            int c = 0;

            for (auto* e : inputs->getChildWithTagNameIterator ("IN"))
            {
                if (c >= maxChains)
                    break;

                strips[c].gainDb = jlimit (minGainDb, maxGainDb, (float) e->getDoubleAttribute ("gainDb", 0.0));
                strips[c].gain = dbToGain (strips[c].gainDb);
                strips[c].muted = e->getBoolAttribute ("muted", false);
                ++c;
            }
        }

        // Outputs: stop the old ones, start the ones from the preset.
        auto old = routes;
        routes.clear();
        publishRoutes();

        for (auto& r : old)
            shutdownRoute (*r);

        old.clear();

        if (auto* routesXml = xml->getChildByName ("ROUTES"))
            addRoutesFromXml (*routesXml);

        publishRoutes();
    }

    saveState();
    sendChangeMessage();
    return true;
}

void AudioEngine::deletePreset (const String& name)
{
    getPresetFile (name).deleteFile();
}

//==============================================================================
// Output routes
//==============================================================================
std::shared_ptr<OutputRoute> AudioEngine::createRoute (bool isCard, const XmlElement* deviceState)
{
    auto route = std::make_shared<OutputRoute>();
    route->id = nextRouteId++;
    route->isCard = isCard;

    if (! isCard)
    {
        route->manager = std::make_unique<AudioDeviceManager>();
        route->manager->addAudioCallback (&route->bridge);
        route->manager->addChangeListener (this);
        route->manager->initialise (0, ioChannels, deviceState, false);   // nothing opens until a device is chosen
        route->bridge.setSourceFormat (currentSampleRate, currentBlockSize);
        route->bridge.setSafetyMargin (marginForMode (cableLatencyMode));
        route->bridge.setActive (true);
    }

    return route;
}

void AudioEngine::setCableLatencyMode (int mode)
{
    mode = jlimit (0, 2, mode);

    if (mode == cableLatencyMode)
        return;

    cableLatencyMode = mode;
    settings.setValue ("cableLatency", mode);
    settings.saveIfNeeded();

    for (auto& r : routes)
        if (! r->isCard)
            r->bridge.setSafetyMargin (marginForMode (mode));

    sendChangeMessage();
}

double AudioEngine::getRouteLatencyMs (const OutputRoute& route) const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr)
        return 0.0;

    const auto sr = device->getCurrentSampleRate();
    if (sr <= 0.0)
        return 0.0;

    const auto inputAndPlugins = (device->getInputLatencyInSamples() + getChainLatencySamples()) * 1000.0 / sr;

    if (route.isCard)
        return inputAndPlugins + device->getOutputLatencyInSamples() * 1000.0 / sr;

    if (route.manager == nullptr)
        return 0.0;

    auto* out = route.manager->getCurrentAudioDevice();
    if (out == nullptr || out->getCurrentSampleRate() <= 0.0)
        return 0.0;

    return inputAndPlugins + route.bridge.getBufferedMs()
             + out->getOutputLatencyInSamples() * 1000.0 / out->getCurrentSampleRate();
}

void AudioEngine::shutdownRoute (OutputRoute& route)
{
    route.bridge.setActive (false);

    if (route.manager != nullptr)
    {
        route.manager->removeChangeListener (this);
        route.manager->removeAudioCallback (&route.bridge);
        route.manager->closeAudioDevice();
    }
}

void AudioEngine::publishRoutes()
{
    auto copy = routes; // allocate outside the lock

    {
        const SpinLock::ScopedLockType lock (routeLock);
        std::swap (audioRoutes, copy);
    }

    copy.clear();   // the old audio view is released here, on the message thread
}

OutputRoute* AudioEngine::getRoute (int index) const
{
    return isPositiveAndBelow (index, (int) routes.size()) ? routes[(size_t) index].get() : nullptr;
}

OutputRoute* AudioEngine::findRoute (int routeId) const
{
    for (auto& r : routes)
        if (r->id == routeId)
            return r.get();

    return nullptr;
}

bool AudioEngine::hasCardRoute() const
{
    for (auto& r : routes)
        if (r->isCard)
            return true;

    return false;
}

OutputRoute& AudioEngine::addDeviceRoute()
{
    int deviceRoutes = 0;
    for (auto& r : routes)
        deviceRoutes += r->isCard ? 0 : 1;

    auto route = createRoute (false, nullptr);

    // A sensible start: each new output takes the next input, as mono.
    const auto source = deviceRoutes % getNumInputChannels();
    route->sourceLeft = source;
    route->sourceRight = source;

    routes.push_back (route);
    publishRoutes();
    saveState();
    sendChangeMessage();
    return *route;
}

void AudioEngine::addCardRoute()
{
    if (hasCardRoute())
        return;

    auto route = createRoute (true, nullptr);
    route->sourceLeft = 0;
    route->sourceRight = jmin (1, getNumInputChannels() - 1);

    routes.insert (routes.begin(), route);
    publishRoutes();
    saveState();
    sendChangeMessage();
}

void AudioEngine::removeRoute (int routeId)
{
    for (size_t i = 0; i < routes.size(); ++i)
    {
        if (routes[i]->id != routeId)
            continue;

        auto doomed = routes[i];
        routes.erase (routes.begin() + (int) i);
        publishRoutes();            // after this the audio thread no longer touches the route
        shutdownRoute (*doomed);
        doomed.reset();

        saveState();
        sendChangeMessage();
        return;
    }
}

void AudioEngine::setRouteSource (int routeId, bool leftChannel, int source)
{
    if (auto* r = findRoute (routeId))
    {
        (leftChannel ? r->sourceLeft : r->sourceRight) = source;
        saveState();
    }
}

void AudioEngine::setRouteEnabled (int routeId, bool shouldBeEnabled)
{
    if (auto* r = findRoute (routeId))
    {
        r->enabled = shouldBeEnabled;

        if (! r->isCard)
            r->bridge.setActive (shouldBeEnabled);

        saveState();
    }
}

void AudioEngine::setRouteGainDb (int routeId, float db)
{
    if (auto* r = findRoute (routeId))
    {
        r->gain = dbToGain (jlimit (minGainDb, maxGainDb, db));
        saveState();
    }
}

float AudioEngine::getRouteGainDb (const OutputRoute& r) noexcept
{
    const auto g = r.gain.load();
    return g <= 0.0f ? minGainDb : jlimit (minGainDb, maxGainDb, Decibels::gainToDecibels (g));
}

String AudioEngine::getRouteDeviceName (const OutputRoute& route) const
{
    if (route.isCard)
    {
        if (auto* device = deviceManager.getCurrentAudioDevice())
            return device->getName();

        return {};
    }

    if (route.manager != nullptr)
        if (auto* device = route.manager->getCurrentAudioDevice())
            return device->getName();

    return {};
}

std::unique_ptr<XmlElement> AudioEngine::createRoutesXml() const
{
    auto xml = std::make_unique<XmlElement> ("ROUTES");

    for (auto& r : routes)
    {
        auto* e = xml->createNewChildElement ("ROUTE");
        e->setAttribute ("card", r->isCard);
        e->setAttribute ("enabled", r->enabled.load());
        e->setAttribute ("srcL", r->sourceLeft.load());
        e->setAttribute ("srcR", r->sourceRight.load());
        e->setAttribute ("gainDb", (double) getRouteGainDb (*r));

        if (r->manager != nullptr)
            if (auto state = r->manager->createStateXml())
                e->addChildElement (state.release());
    }

    return xml;
}

void AudioEngine::addRoutesFromXml (const XmlElement& xml)
{
    for (auto* e : xml.getChildWithTagNameIterator ("ROUTE"))
    {
        auto route = createRoute (e->getBoolAttribute ("card"), e->getChildByName ("DEVICESETUP"));
        route->enabled = e->getBoolAttribute ("enabled", true);
        route->sourceLeft = e->getIntAttribute ("srcL", 0);
        route->sourceRight = e->getIntAttribute ("srcR", 1);
        route->gain = dbToGain ((float) e->getDoubleAttribute ("gainDb", 0.0));

        if (! route->isCard)
            route->bridge.setActive (route->enabled.load());

        routes.push_back (std::move (route));
    }
}

void AudioEngine::loadRoutes()
{
    if (auto xml = settings.getXmlValue (routesKey))
    {
        addRoutesFromXml (*xml);
    }
    else
    {
        // First start of this version. Carry over what earlier versions had configured:
        // the sound card outputs, optionally plus one separate output device.
        const auto external = settings.getBoolValue ("externalOutput", false);
        const auto monitor  = settings.getBoolValue ("monitorMainOutput", false);
        const auto merged   = settings.getIntValue ("outputMode", 0) == 1;
        const auto left     = merged ? OutputRoute::sourceMix : 0;
        const auto right    = merged ? OutputRoute::sourceMix : 1;

        auto card = createRoute (true, nullptr);
        card->enabled = ! external || monitor;
        card->sourceLeft = left;
        card->sourceRight = right;
        routes.push_back (std::move (card));

        if (external)
        {
            auto oldState = settings.getXmlValue ("outputDeviceState");
            auto device = createRoute (false, oldState.get());
            device->sourceLeft = left;
            device->sourceRight = right;
            routes.push_back (std::move (device));
        }
    }

    publishRoutes();
}

//==============================================================================
std::unique_ptr<XmlElement> AudioEngine::createChainXml (const Chain& chain, const String& tag) const
{
    auto xml = std::make_unique<XmlElement> (tag);
    xml->setAttribute ("version", 2);

    for (auto& s : chain.slots)
    {
        auto* e = xml->createNewChildElement ("SLOT");
        e->setAttribute ("bypassed", s->bypassed.load());
        e->addChildElement (s->description.createXml().release());

        MemoryBlock state;
        if (s->isLoaded())
            s->instance->getStateInformation (state);
        else
            state = s->pendingState;

        e->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
    }

    return xml;
}

void AudioEngine::saveState()
{
    for (int c = 0; c < maxChains; ++c)
    {
        // Chains that were never used are not written at all.
        if (chains[c].slots.empty() && settings.getXmlValue (chainKeyFor (c)) == nullptr)
            continue;

        auto xml = createChainXml (chains[c], "LIGHTHOST_CHAIN");
        settings.setValue (chainKeyFor (c), xml.get());
    }

    auto routesXml = createRoutesXml();
    settings.setValue (routesKey, routesXml.get());

    for (int c = 0; c < maxChains; ++c)
    {
        settings.setValue ("inGainDb" + String (c), (double) strips[c].gainDb);
        settings.setValue ("inMuted" + String (c), strips[c].muted.load());
    }

    settings.setValue ("masterBypass", masterBypass.load());
    settings.setValue ("routingMode", routingMode.load());
    settings.saveIfNeeded();
}

void AudioEngine::saveAudioDeviceState()
{
    if (auto xml = deviceManager.createStateXml())
        settings.setValue (audioDeviceKey, xml.get());
    else
        settings.removeValue (audioDeviceKey);

    settings.saveIfNeeded();
}

void AudioEngine::loadChain (const XmlElement& xml, Chain& chain)
{
    for (auto* e : xml.getChildWithTagNameIterator ("SLOT"))
    {
        auto slot = std::make_shared<PluginSlot>();
        slot->uid = nextUid++;
        slot->bypassed = e->getBoolAttribute ("bypassed", false);

        if (auto* descXml = e->getChildByName ("PLUGIN"))
            slot->description.loadFromXml (*descXml);

        MemoryBlock state;
        if (auto* stateXml = e->getChildByName ("STATE"))
            state.fromBase64Encoding (stateXml->getAllSubText());

        String error;
        auto instance = formatManager.createPluginInstance (slot->description, currentSampleRate,
                                                            currentBlockSize, error);
        if (instance != nullptr)
        {
            if (state.getSize() > 0)
                instance->setStateInformation (state.getData(), (int) state.getSize());

            slot->instance = prepareInstance (std::move (instance));
            slot->refreshChannelInfo();
        }
        else
        {
            slot->pendingState = std::move (state);
            slot->loadError = error.isNotEmpty() ? error : String ("Plugin not found");
        }

        chain.slots.push_back (std::move (slot));
    }
}

void AudioEngine::loadState()
{
    const ScopedValueSetter<bool> loading (isLoadingState, true);

    for (int c = 0; c < maxChains; ++c)
    {
        strips[c].gainDb = jlimit (minGainDb, maxGainDb, (float) settings.getDoubleValue ("inGainDb" + String (c), 0.0));
        strips[c].gain = dbToGain (strips[c].gainDb);
        strips[c].muted = settings.getBoolValue ("inMuted" + String (c), false);
    }

    masterBypass = settings.getBoolValue ("masterBypass", false);
    routingMode  = jlimit (0, 1, settings.getIntValue ("routingMode", (int) RoutingMode::split));

    for (int c = 0; c < maxChains; ++c)
        if (auto xml = settings.getXmlValue (chainKeyFor (c)))
            loadChain (*xml, chains[c]);

    publishChains();
}

//==============================================================================
void AudioEngine::audioDeviceAboutToStart (AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    currentBlockSize  = jmax (1, device->getCurrentBufferSizeSamples());
    ticksPerSample = (double) Time::getHighResolutionTicksPerSecond() / jmax (1.0, currentSampleRate);

    const auto activeInputs = jmax (1, device->getActiveInputChannels().countNumberOfSetBits());
    const auto inputsChanged = numInputChannels.exchange (activeInputs) != activeInputs;

    {
        const SpinLock::ScopedLockType lock (chainLock);
        workBuffer.setSize (maxChannels, currentBlockSize, false, false, true);
        resultBuffer.setSize (maxChains, currentBlockSize, false, false, true);
        mixBuffer.setSize (1, currentBlockSize, false, false, true);
        silenceBuffer.setSize (1, currentBlockSize, false, false, true);
        silenceBuffer.clear();
        routeScratch.setSize (2, currentBlockSize, false, false, true);
        midiBuffer.ensureSize (256);

        for (auto& c : chains)
            for (auto& s : c.audioSlots)
                if (s->isLoaded())
                {
                    applyLayoutAndPrepare (*s->instance);
                    s->refreshChannelInfo();
                }
    }

    {
        const SpinLock::ScopedLockType lock (routeLock);

        for (auto& r : audioRoutes)
            if (! r->isCard)
                r->bridge.setSourceFormat (currentSampleRate, currentBlockSize);
    }

    if (inputsChanged)
        MessageManager::callAsync ([alive = std::weak_ptr<bool> (aliveFlag), this]
                                   { if (! alive.expired()) sendChangeMessage(); });
}

void AudioEngine::audioDeviceStopped()
{
    const SpinLock::ScopedLockType lock (chainLock);

    for (auto& c : chains)
        for (auto& s : c.audioSlots)
            if (s->isLoaded())
                s->instance->releaseResources();
}

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                                    float* const* outputs, int numOutputs, int numSamples,
                                                    const AudioIODeviceCallbackContext&)
{
    const auto startTicks = Time::getHighResolutionTicks();
    const ScopedNoDenormals noDenormals;
    const auto chunk = jmin (jmin (workBuffer.getNumSamples(), resultBuffer.getNumSamples()),
                             jmin (mixBuffer.getNumSamples(), silenceBuffer.getNumSamples()),
                             routeScratch.getNumSamples());

    for (int offset = 0; offset < numSamples; offset += chunk)
        processChunk (inputs, numInputs, outputs, numOutputs, offset, jmin (chunk, numSamples - offset));

    const auto elapsed = (uint64_t) (Time::getHighResolutionTicks() - startTicks);
    callbackPerf.add (elapsed);

    if ((double) elapsed > 0.8 * ticksPerSample * numSamples)
        overloadCount.store (overloadCount.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

bool AudioEngine::chainHasWork (const std::vector<std::shared_ptr<PluginSlot>>& slotsToCheck) noexcept
{
    for (auto& slot : slotsToCheck)
        if (slot->isLoaded() && ! slot->bypassed.load (std::memory_order_relaxed))
            return true;

    return false;
}

bool AudioEngine::runChain (const std::vector<std::shared_ptr<PluginSlot>>& slotsToRun, int n, bool mirrored) noexcept
{
    const auto detailed = detailedDiagnostics.load (std::memory_order_relaxed);

    for (auto& slot : slotsToRun)
    {
        if (! slot->isLoaded() || slot->bypassed.load (std::memory_order_relaxed))
            continue;

        const auto pluginChannels = slot->cachedChannels.load (std::memory_order_relaxed);

        if (pluginChannels == 0 || pluginChannels > maxChannels)
            continue;

        auto& plugin = *slot->instance;

        // A mono signal only lives in channel 0; channel 1 is filled in when a plugin needs to see it.
        if (mirrored && pluginChannels > 1)
        {
            workBuffer.copyFrom (1, 0, workBuffer, 0, 0, n);
            mirrored = false;
        }

        // Side-chain / extra channels get silence.
        for (int ch = ioChannels; ch < pluginChannels; ++ch)
            workBuffer.clear (ch, 0, n);

        AudioBuffer<float> view (workBuffer.getArrayOfWritePointers(), pluginChannels, n);
        midiBuffer.clear();

        const auto pluginStart = detailed ? Time::getHighResolutionTicks() : 0;

        {
            const ScopedLock pluginLock (plugin.getCallbackLock());

            if (plugin.isSuspended())
                continue;

            plugin.processBlock (view, midiBuffer);
        }

        if (detailed)
            slot->perf.add ((uint64_t) (Time::getHighResolutionTicks() - pluginStart));

        // A mono plugin leaves a mono signal: channel 1 now equals channel 0.
        if (slot->cachedMonoOut.load (std::memory_order_relaxed))
            mirrored = true;
    }

    return mirrored;
}

void AudioEngine::processChunk (const float* const* inputs, int numInputs, float* const* outputs,
                                int numOutputs, int offset, int n) noexcept
{
    const auto bypassAll = masterBypass.load (std::memory_order_relaxed);
    const auto numChannels = jlimit (1, maxChains, getNumInputChannels());
    const auto split = getRoutingMode() == RoutingMode::split;

    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            FloatVectorOperations::clear (outputs[ch] + offset, n);

    // Lock order is always routes -> chains. Both locks are held for the whole chunk, so the audio
    // thread takes each of them once per block instead of once per chain. The message thread only
    // holds them for a pointer swap, but if it is descheduled right then, waiting here could stall the
    // audio thread for a long time (priority inversion). So the audio thread never waits: in that very
    // rare case the block is skipped (silence) and counted in the diagnostics.
    const SpinLock::ScopedTryLockType routesGuard (routeLock);

    if (! routesGuard.isLocked())
    {
        lockMissCount.store (lockMissCount.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        return;
    }

    // Which inputs does anything listen to? Chains nobody listens to are not processed at all.
    uint32_t usedMask = 0;

    for (auto& route : audioRoutes)
    {
        if (! route->enabled.load (std::memory_order_relaxed))
            continue;

        for (const auto source : { route->sourceLeft.load (std::memory_order_relaxed),
                                   route->sourceRight.load (std::memory_order_relaxed) })
        {
            if (source >= 0 && source < numChannels)
                usedMask |= (1u << source);
            else if (source == OutputRoute::sourceMix)
                usedMask = ~0u;
        }
    }

    const auto input = [&] (int ch) -> const float*
    {
        return ch < numInputs && inputs[ch] != nullptr ? inputs[ch] + offset : nullptr;
    };

    // Input level / mute of a chain, as a gain ramp over this block.
    const auto targetGain = [this] (int chain) noexcept
    {
        return strips[chain].muted.load (std::memory_order_relaxed) ? 0.0f
                                                                    : strips[chain].gain.load (std::memory_order_relaxed);
    };

    const auto loadWork = [&] (int dest, const float* src, float from, float to)
    {
        if (src != nullptr)
            rampGain (workBuffer.getWritePointer (dest), src, n, from, to);
        else
            workBuffer.clear (dest, 0, n);
    };

    const auto copyResult = [&] (int dest, const float* src, float from, float to)
    {
        if (src != nullptr)
            rampGain (resultBuffer.getWritePointer (dest), src, n, from, to);
        else
            resultBuffer.clear (dest, 0, n);
    };

    const auto detailed = detailedDiagnostics.load (std::memory_order_relaxed);

    const auto runTimed = [&] (int chainIndex, bool mirrored) -> bool
    {
        if (! detailed)
            return runChain (chains[chainIndex].audioSlots, n, mirrored);

        const auto t0 = Time::getHighResolutionTicks();
        const auto result = runChain (chains[chainIndex].audioSlots, n, mirrored);
        chains[chainIndex].perf.add ((uint64_t) (Time::getHighResolutionTicks() - t0));
        return result;
    };

    // Mono result of a chain: (left + right) / 2, which is just channel 0 while the signal is still mono.
    const auto foldToResult = [&] (int dest, bool mirrored)
    {
        const auto* l = workBuffer.getReadPointer (0);
        auto* out = resultBuffer.getWritePointer (dest);

        if (mirrored)
        {
            FloatVectorOperations::copy (out, l, n);
            return;
        }

        const auto* r = workBuffer.getReadPointer (1);

        for (int i = 0; i < n; ++i)
            out[i] = 0.5f * (l[i] + r[i]);
    };

    // 1. Every input (or stereo pair) through its own chain -> resultBuffer, one channel per input.
    {
        const SpinLock::ScopedTryLockType chainsGuard (chainLock);

        if (! chainsGuard.isLocked())
        {
            lockMissCount.store (lockMissCount.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            return;
        }

        if (split)
        {
            for (int c = 0; c < numChannels; ++c)
            {
                const auto* src = input (c);
                const auto from = strips[c].lastGain, to = targetGain (c);
                strips[c].lastGain = to;

                const auto inPeak = peakOfBlock (src, n) * jmax (from, to);
                updatePeak (inputPeaks[c], inPeak);

                if (((usedMask >> c) & 1u) == 0)
                {
                    updatePeak (outputPeaks[c], inPeak);
                    continue;
                }

                if (bypassAll || ! chainHasWork (chains[c].audioSlots))
                {
                    copyResult (c, src, from, to);       // nothing to run: the input goes straight through
                    updatePeak (outputPeaks[c], inPeak);
                    continue;
                }

                loadWork (0, src, from, to);                              // channel 1 is a copy of it, made lazily
                const auto mirrored = runTimed (c, true);
                foldToResult (c, mirrored);
                updatePeak (outputPeaks[c], resultBuffer.getMagnitude (c, 0, n));
            }
        }
        else
        {
            for (int k = 0; 2 * k < numChannels; ++k)
            {
                const auto a = 2 * k, b = 2 * k + 1;
                const auto paired = b < numChannels;
                const auto* srcA = input (a);
                const auto* srcB = paired ? input (b) : srcA;
                const auto from = strips[k].lastGain, to = targetGain (k);
                strips[k].lastGain = to;

                const auto inPeak = jmax (peakOfBlock (srcA, n), paired ? peakOfBlock (srcB, n) : 0.0f) * jmax (from, to);
                updatePeak (inputPeaks[k], inPeak);

                const auto pairUsed = (usedMask >> a) & (paired ? 3u : 1u);

                if (pairUsed == 0)
                {
                    updatePeak (outputPeaks[k], inPeak);
                    continue;
                }

                if (bypassAll || ! chainHasWork (chains[k].audioSlots))
                {
                    copyResult (a, srcA, from, to);
                    if (paired)
                        copyResult (b, srcB, from, to);

                    updatePeak (outputPeaks[k], inPeak);
                    continue;
                }

                loadWork (0, srcA, from, to);
                loadWork (1, srcB, from, to);
                const auto mirrored = runTimed (k, false);

                if (paired)
                {
                    resultBuffer.copyFrom (a, 0, workBuffer, 0, 0, n);
                    resultBuffer.copyFrom (b, 0, workBuffer, mirrored ? 0 : 1, 0, n);
                    updatePeak (outputPeaks[k], jmax (resultBuffer.getMagnitude (a, 0, n), resultBuffer.getMagnitude (b, 0, n)));
                }
                else
                {
                    foldToResult (a, mirrored);
                    updatePeak (outputPeaks[k], resultBuffer.getMagnitude (a, 0, n));
                }
            }
        }
    }

    // 2. Results -> every output route.
    bool mixReady = false;

    const auto sourcePointer = [&] (int source) -> const float*
    {
        if (source >= 0 && source < numChannels)
            return resultBuffer.getReadPointer (source);

        if (source == OutputRoute::sourceMix)
        {
            if (! mixReady)
            {
                auto* mix = mixBuffer.getWritePointer (0);
                FloatVectorOperations::clear (mix, n);

                for (int c = 0; c < numChannels; ++c)
                    FloatVectorOperations::add (mix, resultBuffer.getReadPointer (c), n);

                FloatVectorOperations::multiply (mix, 1.0f / (float) numChannels, n);
                mixReady = true;
            }

            return mixBuffer.getReadPointer (0);
        }

        return silenceBuffer.getReadPointer (0);
    };

    for (auto& route : audioRoutes)
    {
        if (! route->enabled.load (std::memory_order_relaxed))
            continue;

        const auto* left  = sourcePointer (route->sourceLeft.load (std::memory_order_relaxed));
        const auto* right = sourcePointer (route->sourceRight.load (std::memory_order_relaxed));
        const auto from = route->lastGain, to = route->gain.load (std::memory_order_relaxed);
        route->lastGain = to;

        if (route->isCard)
        {
            float peak = 0.0f;

            for (int side = 0; side < 2; ++side)
            {
                if (side < numOutputs && outputs[side] != nullptr)
                {
                    auto* dest = outputs[side] + offset;
                    rampGain (dest, side == 0 ? left : right, n, from, to);
                    peak = jmax (peak, peakOfBlock (dest, n));
                }
            }

            updatePeak (route->peak, peak);
        }
        else if (from == 1.0f && to == 1.0f)
        {
            updatePeak (route->peak, jmax (peakOfBlock (left, n), peakOfBlock (right, n)));
            route->bridge.push (left, right, n);
        }
        else
        {
            auto* l = routeScratch.getWritePointer (0);
            auto* r = routeScratch.getWritePointer (1);
            rampGain (l, left, n, from, to);
            rampGain (r, right, n, from, to);
            updatePeak (route->peak, jmax (peakOfBlock (l, n), peakOfBlock (r, n)));
            route->bridge.push (l, r, n);
        }
    }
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
