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
}

AudioEngine::~AudioEngine()
{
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

        if (r->manager != nullptr)
            if (auto state = r->manager->createStateXml())
                e->addChildElement (state.release());
    }

    return xml;
}

void AudioEngine::loadRoutes()
{
    if (auto xml = settings.getXmlValue (routesKey))
    {
        for (auto* e : xml->getChildWithTagNameIterator ("ROUTE"))
        {
            auto route = createRoute (e->getBoolAttribute ("card"), e->getChildByName ("DEVICESETUP"));
            route->enabled = e->getBoolAttribute ("enabled", true);
            route->sourceLeft = e->getIntAttribute ("srcL", 0);
            route->sourceRight = e->getIntAttribute ("srcR", 1);

            if (! route->isCard)
                route->bridge.setActive (route->enabled.load());

            routes.push_back (std::move (route));
        }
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

    const auto activeInputs = jmax (1, device->getActiveInputChannels().countNumberOfSetBits());
    const auto inputsChanged = numInputChannels.exchange (activeInputs) != activeInputs;

    {
        const SpinLock::ScopedLockType lock (chainLock);
        workBuffer.setSize (maxChannels, currentBlockSize, false, false, true);
        resultBuffer.setSize (maxChains, currentBlockSize, false, false, true);
        mixBuffer.setSize (1, currentBlockSize, false, false, true);
        silenceBuffer.setSize (1, currentBlockSize, false, false, true);
        silenceBuffer.clear();
        midiBuffer.ensureSize (256);

        for (auto& c : chains)
            for (auto& s : c.audioSlots)
                if (s->isLoaded())
                    applyLayoutAndPrepare (*s->instance);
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
    const ScopedNoDenormals noDenormals;
    const auto chunk = jmin (workBuffer.getNumSamples(), resultBuffer.getNumSamples(),
                             mixBuffer.getNumSamples(), silenceBuffer.getNumSamples());

    for (int offset = 0; offset < numSamples; offset += chunk)
        processChunk (inputs, numInputs, outputs, numOutputs, offset, jmin (chunk, numSamples - offset));
}

bool AudioEngine::chainHasWork (const std::vector<std::shared_ptr<PluginSlot>>& slotsToCheck) noexcept
{
    for (auto& slot : slotsToCheck)
        if (slot->isLoaded() && ! slot->bypassed.load (std::memory_order_relaxed))
            return true;

    return false;
}

void AudioEngine::runChain (const std::vector<std::shared_ptr<PluginSlot>>& slotsToRun, int n) noexcept
{
    for (auto& slot : slotsToRun)
    {
        if (! slot->isLoaded() || slot->bypassed.load (std::memory_order_relaxed))
            continue;

        auto& plugin = *slot->instance;
        const auto pluginChannels = jmax (plugin.getTotalNumInputChannels(), plugin.getTotalNumOutputChannels());

        if (pluginChannels == 0 || pluginChannels > maxChannels)
            continue;

        // Side-chain / extra channels get silence.
        for (int ch = ioChannels; ch < pluginChannels; ++ch)
            workBuffer.clear (ch, 0, n);

        AudioBuffer<float> view (workBuffer.getArrayOfWritePointers(), pluginChannels, n);
        midiBuffer.clear();

        {
            const ScopedLock pluginLock (plugin.getCallbackLock());

            if (plugin.isSuspended())
                continue;

            plugin.processBlock (view, midiBuffer);
        }

        // Mono plugin: mirror its output so channel 1 stays valid for what comes next.
        if (plugin.getMainBusNumOutputChannels() == 1)
            workBuffer.copyFrom (1, 0, workBuffer, 0, 0, n);
    }
}

void AudioEngine::processChunk (const float* const* inputs, int numInputs, float* const* outputs,
                                int numOutputs, int offset, int n) noexcept
{
    const auto bypassAll = masterBypass.load (std::memory_order_relaxed);
    const auto numChannels = jlimit (1, maxChains, getNumInputChannels());
    const auto split = getRoutingMode() == RoutingMode::split;

    // Lock order is always routes -> chains. Both locks are held for the whole chunk, so the audio
    // thread takes each of them once per block instead of once per chain.
    const SpinLock::ScopedLockType routesGuard (routeLock);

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

    const auto peakOf = [n] (const float* p) noexcept
    {
        if (p == nullptr)
            return 0.0f;

        const auto range = FloatVectorOperations::findMinAndMax (p, n);
        return jmax (std::abs (range.getStart()), std::abs (range.getEnd()));
    };

    const auto loadWork = [&] (int dest, const float* src)
    {
        if (src != nullptr)
            workBuffer.copyFrom (dest, 0, src, n);
        else
            workBuffer.clear (dest, 0, n);
    };

    const auto copyResult = [&] (int dest, const float* src)
    {
        if (src != nullptr)
            resultBuffer.copyFrom (dest, 0, src, n);
        else
            resultBuffer.clear (dest, 0, n);
    };

    const auto foldToResult = [&] (int dest)
    {
        const auto* l = workBuffer.getReadPointer (0);
        const auto* r = workBuffer.getReadPointer (1);
        auto* out = resultBuffer.getWritePointer (dest);

        for (int i = 0; i < n; ++i)
            out[i] = 0.5f * (l[i] + r[i]);
    };

    // 1. Every input (or stereo pair) through its own chain -> resultBuffer, one channel per input.
    {
        const SpinLock::ScopedLockType chainsGuard (chainLock);

        if (split)
        {
            for (int c = 0; c < numChannels; ++c)
            {
                const auto* src = input (c);
                const auto inPeak = peakOf (src);
                updatePeak (inputPeaks[c], inPeak);

                if (((usedMask >> c) & 1u) == 0)
                {
                    updatePeak (outputPeaks[c], inPeak);
                    continue;
                }

                if (bypassAll || ! chainHasWork (chains[c].audioSlots))
                {
                    copyResult (c, src);                 // nothing to run: the input goes straight through
                    updatePeak (outputPeaks[c], inPeak);
                    continue;
                }

                loadWork (0, src);
                loadWork (1, src);
                runChain (chains[c].audioSlots, n);
                foldToResult (c);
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
                const auto inPeak = jmax (peakOf (srcA), paired ? peakOf (srcB) : 0.0f);
                updatePeak (inputPeaks[k], inPeak);

                const auto pairUsed = (usedMask >> a) & (paired ? 3u : 1u);

                if (pairUsed == 0)
                {
                    updatePeak (outputPeaks[k], inPeak);
                    continue;
                }

                if (bypassAll || ! chainHasWork (chains[k].audioSlots))
                {
                    copyResult (a, srcA);
                    if (paired)
                        copyResult (b, srcB);

                    updatePeak (outputPeaks[k], inPeak);
                    continue;
                }

                loadWork (0, srcA);
                loadWork (1, srcB);
                runChain (chains[k].audioSlots, n);

                if (paired)
                {
                    resultBuffer.copyFrom (a, 0, workBuffer, 0, 0, n);
                    resultBuffer.copyFrom (b, 0, workBuffer, 1, 0, n);
                    updatePeak (outputPeaks[k], jmax (resultBuffer.getMagnitude (a, 0, n), resultBuffer.getMagnitude (b, 0, n)));
                }
                else
                {
                    foldToResult (a);
                    updatePeak (outputPeaks[k], resultBuffer.getMagnitude (a, 0, n));
                }
            }
        }
    }

    // 2. Results -> every output route.
    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            FloatVectorOperations::clear (outputs[ch] + offset, n);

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

        if (route->isCard)
        {
            if (numOutputs > 0 && outputs[0] != nullptr)
                FloatVectorOperations::copy (outputs[0] + offset, left, n);

            if (numOutputs > 1 && outputs[1] != nullptr)
                FloatVectorOperations::copy (outputs[1] + offset, right, n);
        }
        else
        {
            route->bridge.push (left, right, n);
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
    saveState();
}
