#include "AudioEngine.h"

using namespace juce;

namespace
{
    constexpr auto chainKey        = "chain";
    constexpr auto chainBKey       = "chainB";
    constexpr auto pluginListKey   = "pluginList";
    constexpr auto audioDeviceKey  = "audioDeviceState";
    constexpr auto outputDeviceKey = "outputDeviceState";
    constexpr int ioChannels       = 2;

    bool tryLayout (AudioPluginInstance& p, const AudioChannelSet& set)
    {
        auto layout = p.getBusesLayout();

        if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = set;
        if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = set;

        if (layout == p.getBusesLayout())
            return true;

        return p.checkBusesLayoutSupported (layout) && p.setBusesLayout (layout);
    }

    /** Asks for mono (in dual-mono mode) or stereo, falling back to stereo if mono isn't supported. */
    void applyChannelLayout (AudioPluginInstance& p, bool preferMono)
    {
        if (preferMono && tryLayout (p, AudioChannelSet::mono()))
            return;

        tryLayout (p, AudioChannelSet::stereo());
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
    resultBuffer.setSize (2, currentBlockSize);

    auto savedDevice = settings.getXmlValue (audioDeviceKey);
    const auto error = deviceManager.initialise (ioChannels, ioChannels, savedDevice.get(), true);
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
                    break;
                }
            }
        }
    }

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        currentSampleRate = device->getCurrentSampleRate();
        currentBlockSize  = device->getCurrentBufferSizeSamples();
    }

    loadState();

    deviceManager.addAudioCallback (this);
    deviceManager.addChangeListener (this);

    monitorMain = settings.getBoolValue ("monitorMainOutput", false);
    outputManager.addAudioCallback (&bridge);
    outputManager.addChangeListener (this);
    bridge.setSourceFormat (currentSampleRate, currentBlockSize);

    if (settings.getBoolValue ("externalOutput", false))
        setExternalOutputEnabled (true);

    startTimer (60 * 1000); // periodic autosave of plugin parameters
}

AudioEngine::~AudioEngine()
{
    stopTimer();
    saveState();

    outputManager.removeChangeListener (this);
    outputManager.removeAudioCallback (&bridge);
    outputManager.closeAudioDevice();

    deviceManager.removeChangeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();
    knownPlugins.removeChangeListener (this);

    {
        const SpinLock::ScopedLockType lock (chainLock);
        for (auto& c : chains)
            c.audioSlots.clear();
    }

    for (auto& c : chains)
        c.slots.clear();
}

File AudioEngine::getDeadMansPedalFile() const
{
    return settings.getFile().getSiblingFile ("RecentlyCrashedPluginsList");
}

//==============================================================================
int AudioEngine::getNumSlots (int chain) const noexcept
{
    return isPositiveAndBelow (chain, numChains) ? (int) chains[chain].slots.size() : 0;
}

PluginSlot* AudioEngine::getSlot (int index, int chain) const
{
    if (! isPositiveAndBelow (chain, numChains))
        return nullptr;

    auto& list = chains[chain].slots;
    return isPositiveAndBelow (index, (int) list.size()) ? list[(size_t) index].get() : nullptr;
}

bool AudioEngine::findSlot (int uid, int& chain, int& index) const
{
    for (int c = 0; c < numChains; ++c)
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
    std::vector<std::shared_ptr<PluginSlot>> copies[numChains];

    for (int c = 0; c < numChains; ++c)
        copies[c] = chains[c].slots; // allocate outside the lock

    {
        const SpinLock::ScopedLockType lock (chainLock);

        for (int c = 0; c < numChains; ++c)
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
    chain = jlimit (0, numChains - 1, chain);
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
    if (! isPositiveAndBelow (chain, numChains))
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

    settings.setValue ("routingMode", (int) newMode);
    saveState();
    sendChangeMessage();
}

void AudioEngine::setOutputMode (OutputMode newMode)
{
    if (outputMode.exchange ((int) newMode) == (int) newMode)
        return;

    settings.setValue ("outputMode", (int) newMode);
    settings.saveIfNeeded();
    sendChangeMessage();
}

void AudioEngine::setExternalOutputEnabled (bool shouldBeEnabled)
{
    settings.setValue ("externalOutput", shouldBeEnabled);
    settings.saveIfNeeded();

    if (shouldBeEnabled)
    {
        auto saved = settings.getXmlValue (outputDeviceKey);
        outputManager.initialise (0, 2, saved.get(), false);   // nothing opens until a device was chosen
        bridge.setActive (true);
    }
    else
    {
        bridge.setActive (false);
        outputManager.closeAudioDevice();
    }

    sendChangeMessage();
}

String AudioEngine::getExternalOutputName() const
{
    if (! bridge.isActive())
        return {};

    if (auto* device = outputManager.getCurrentAudioDevice())
        return device->getName();

    return {};
}

void AudioEngine::setMonitorMainOutput (bool shouldMonitor)
{
    monitorMain = shouldMonitor;
    settings.setValue ("monitorMainOutput", shouldMonitor);
    settings.saveIfNeeded();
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
    auto a = createChainXml (chains[0], "LIGHTHOST_CHAIN");
    auto b = createChainXml (chains[1], "LIGHTHOST_CHAIN_B");

    settings.setValue (chainKey, a.get());
    settings.setValue (chainBKey, b.get());
    settings.setValue ("masterBypass", masterBypass.load());
    settings.setValue ("routingMode", routingMode.load());
    settings.setValue ("outputMode", outputMode.load());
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
    routingMode  = jlimit (0, 1, settings.getIntValue ("routingMode", (int) RoutingMode::stereo));
    outputMode   = jlimit (0, 1, settings.getIntValue ("outputMode", (int) OutputMode::separate));

    if (auto xml = settings.getXmlValue (chainKey))
        loadChain (*xml, chains[0]);

    if (auto xml = settings.getXmlValue (chainBKey))
        loadChain (*xml, chains[1]);

    publishChains();
}

//==============================================================================
void AudioEngine::audioDeviceAboutToStart (AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    currentBlockSize  = jmax (1, device->getCurrentBufferSizeSamples());

    const SpinLock::ScopedLockType lock (chainLock);
    workBuffer.setSize (maxChannels, currentBlockSize, false, false, true);
    resultBuffer.setSize (2, currentBlockSize, false, false, true);
    midiBuffer.ensureSize (256);
    bridge.setSourceFormat (currentSampleRate, currentBlockSize);

    for (auto& c : chains)
        for (auto& s : c.audioSlots)
            if (s->isLoaded())
                applyLayoutAndPrepare (*s->instance);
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
    const auto chunk = jmin (workBuffer.getNumSamples(), resultBuffer.getNumSamples());

    for (int offset = 0; offset < numSamples; offset += chunk)
        processChunk (inputs, numInputs, outputs, numOutputs, offset, jmin (chunk, numSamples - offset));
}

void AudioEngine::runChain (const std::vector<std::shared_ptr<PluginSlot>>& slotsToRun, int n) noexcept
{
    const SpinLock::ScopedLockType lock (chainLock);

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
    const auto inputPtr = [&] (int ch) -> const float*
    {
        return numInputs > 0 ? inputs[jmin (ch, numInputs - 1)] : nullptr;
    };

    float* result0 = nullptr;
    float* result1 = nullptr;

    if (getRoutingMode() == RoutingMode::stereo)
    {
        // Input 1 + 2 -> one stereo chain. A mono input is duplicated to both sides.
        for (int ch = 0; ch < ioChannels; ++ch)
        {
            if (auto* src = inputPtr (ch))
                workBuffer.copyFrom (ch, 0, src + offset, n);
            else
                workBuffer.clear (ch, 0, n);
        }

        updatePeak (inputPeaks[0], jmax (workBuffer.getMagnitude (0, 0, n), workBuffer.getMagnitude (1, 0, n)));

        if (! bypassAll)
            runChain (chains[0].audioSlots, n);

        updatePeak (outputPeaks[0], jmax (workBuffer.getMagnitude (0, 0, n), workBuffer.getMagnitude (1, 0, n)));

        result0 = workBuffer.getWritePointer (0);
        result1 = workBuffer.getWritePointer (1);
    }
    else
    {
        // Dual mono: input 1 -> chain A, input 2 -> chain B. Each runs on its own, as a mono signal
        // (a plugin that only does stereo gets the signal on both sides and we fold it back to mono).
        for (int c = 0; c < 2; ++c)
        {
            const auto* src = inputPtr (c);

            for (int ch = 0; ch < ioChannels; ++ch)
            {
                if (src != nullptr)
                    workBuffer.copyFrom (ch, 0, src + offset, n);
                else
                    workBuffer.clear (ch, 0, n);
            }

            updatePeak (inputPeaks[c], workBuffer.getMagnitude (0, 0, n));

            if (! bypassAll)
                runChain (chains[c].audioSlots, n);

            const auto* l = workBuffer.getReadPointer (0);
            const auto* r = workBuffer.getReadPointer (1);
            auto* dest = resultBuffer.getWritePointer (c);

            for (int i = 0; i < n; ++i)
                dest[i] = 0.5f * (l[i] + r[i]);

            updatePeak (outputPeaks[c], resultBuffer.getMagnitude (c, 0, n));   // what this chain produced
        }

        result0 = resultBuffer.getWritePointer (0);
        result1 = resultBuffer.getWritePointer (1);

        if (getOutputMode() == OutputMode::merged)
        {
            for (int i = 0; i < n; ++i)
            {
                const auto mixed = 0.5f * (result0[i] + result1[i]);
                result0[i] = mixed;
                result1[i] = mixed;
            }
        }
    }

    // Results -> second device (virtual cable) and/or the input device's outputs.
    const auto external = bridge.isActive();

    if (external)
        bridge.push (result0, result1, n);

    const auto silenceMain = external && ! monitorMain.load (std::memory_order_relaxed);

    for (int ch = 0; ch < numOutputs; ++ch)
    {
        if (outputs[ch] == nullptr)
            continue;

        if (silenceMain || ch > 1)
            FloatVectorOperations::clear (outputs[ch] + offset, n);
        else
            FloatVectorOperations::copy (outputs[ch] + offset, ch == 0 ? result0 : result1, n);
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
    else if (source == &outputManager)
    {
        if (bridge.isActive())
        {
            if (auto xml = outputManager.createStateXml())
                settings.setValue (outputDeviceKey, xml.get());
            else
                settings.removeValue (outputDeviceKey);

            settings.saveIfNeeded();
        }

        sendChangeMessage();
    }
    else if (source == &deviceManager)
    {
        saveAudioDeviceState();
        sendChangeMessage();
    }
}

void AudioEngine::timerCallback()
{
    saveState();
}
