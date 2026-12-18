#include "AudioEngine.h"

using namespace juce;

namespace
{
    constexpr auto chainKey        = "chain";
    constexpr auto pluginListKey   = "pluginList";
    constexpr auto audioDeviceKey  = "audioDeviceState";
    constexpr int ioChannels       = 2;

    void tryStereoLayout (AudioPluginInstance& p)
    {
        auto layout = p.getBusesLayout();

        if (! layout.inputBuses.isEmpty())  layout.inputBuses.getReference (0)  = AudioChannelSet::stereo();
        if (! layout.outputBuses.isEmpty()) layout.outputBuses.getReference (0) = AudioChannelSet::stereo();

        if (layout != p.getBusesLayout() && p.checkBusesLayoutSupported (layout))
            p.setBusesLayout (layout);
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
        const SpinLock::ScopedLockType lock (chainLock);
        audioSlots.clear();
    }
    slots.clear();
}

File AudioEngine::getDeadMansPedalFile() const
{
    return settings.getFile().getSiblingFile ("RecentlyCrashedPluginsList");
}

//==============================================================================
PluginSlot* AudioEngine::getSlot (int index) const
{
    return isPositiveAndBelow (index, (int) slots.size()) ? slots[(size_t) index].get() : nullptr;
}

int AudioEngine::indexOfUid (int uid) const
{
    for (size_t i = 0; i < slots.size(); ++i)
        if (slots[i]->uid == uid)
            return (int) i;

    return -1;
}

void AudioEngine::preparePlugin (AudioPluginInstance& p) const
{
    p.setRateAndBufferSizeDetails (currentSampleRate, currentBlockSize);
    p.prepareToPlay (currentSampleRate, currentBlockSize);
}

std::unique_ptr<AudioPluginInstance> AudioEngine::prepareInstance (std::unique_ptr<AudioPluginInstance> p)
{
    if (p == nullptr)
        return nullptr;

    tryStereoLayout (*p);
    p->enableAllBuses();
    tryStereoLayout (*p);
    p->setNonRealtime (false);
    preparePlugin (*p);
    return p;
}

void AudioEngine::publishChain()
{
    auto copy = slots; // allocate outside the lock

    {
        const SpinLock::ScopedLockType lock (chainLock);
        std::swap (audioSlots, copy);
    }

    // `copy` now holds the previous audio view; any slot that was removed is destroyed here,
    // on the message thread, after the audio thread has stopped referencing it.
    copy.clear();

    if (! isLoadingState)
    {
        saveState();
        sendChangeMessage();
    }
}

void AudioEngine::addPlugin (const PluginDescription& desc, std::function<void (const String&)> onDone)
{
    std::weak_ptr<bool> alive = aliveFlag;

    formatManager.createPluginInstanceAsync (desc, currentSampleRate, currentBlockSize,
        [this, alive, desc, onDone] (std::unique_ptr<AudioPluginInstance> instance, const String& error)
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

            slots.push_back (std::move (slot));
            publishChain();

            if (onDone)
                onDone ({});
        });
}

void AudioEngine::removePlugin (int uid)
{
    const auto index = indexOfUid (uid);
    if (index < 0)
        return;

    if (onSlotWillBeRemoved)
        onSlotWillBeRemoved (uid);

    slots.erase (slots.begin() + index);
    publishChain();
}

void AudioEngine::clearChain()
{
    if (onSlotWillBeRemoved)
        for (auto& s : slots)
            onSlotWillBeRemoved (s->uid);

    slots.clear();
    publishChain();
}

void AudioEngine::movePlugin (int fromIndex, int toIndex)
{
    const auto n = (int) slots.size();
    if (! isPositiveAndBelow (fromIndex, n))
        return;

    toIndex = jlimit (0, n - 1, toIndex);
    if (fromIndex == toIndex)
        return;

    auto slot = slots[(size_t) fromIndex];
    slots.erase (slots.begin() + fromIndex);
    slots.insert (slots.begin() + toIndex, std::move (slot));
    publishChain();
}

void AudioEngine::setBypassed (int uid, bool shouldBeBypassed)
{
    const auto index = indexOfUid (uid);
    if (index < 0)
        return;

    auto& slot = *slots[(size_t) index];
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

int AudioEngine::getChainLatencySamples() const
{
    int total = 0;
    for (auto& s : slots)
        if (s->isLoaded() && ! s->bypassed.load())
            total += s->instance->getLatencySamples();
    return total;
}

//==============================================================================
void AudioEngine::saveState()
{
    XmlElement chain ("LIGHTHOST_CHAIN");
    chain.setAttribute ("version", 2);

    for (auto& s : slots)
    {
        auto* e = chain.createNewChildElement ("SLOT");
        e->setAttribute ("bypassed", s->bypassed.load());
        e->addChildElement (s->description.createXml().release());

        MemoryBlock state;
        if (s->isLoaded())
            s->instance->getStateInformation (state);
        else
            state = s->pendingState;

        e->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
    }

    settings.setValue (chainKey, &chain);
    settings.setValue ("masterBypass", masterBypass.load());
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

void AudioEngine::loadState()
{
    const ScopedValueSetter<bool> loading (isLoadingState, true);

    masterBypass = settings.getBoolValue ("masterBypass", false);

    auto chain = settings.getXmlValue (chainKey);
    if (chain == nullptr)
        return;

    for (auto* e : chain->getChildWithTagNameIterator ("SLOT"))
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

        slots.push_back (std::move (slot));
    }

    publishChain();
}

//==============================================================================
void AudioEngine::audioDeviceAboutToStart (AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    currentBlockSize  = jmax (1, device->getCurrentBufferSizeSamples());

    const SpinLock::ScopedLockType lock (chainLock);
    workBuffer.setSize (maxChannels, currentBlockSize, false, false, true);
    midiBuffer.ensureSize (256);

    for (auto& s : audioSlots)
        if (s->isLoaded())
            preparePlugin (*s->instance);
}

void AudioEngine::audioDeviceStopped()
{
    const SpinLock::ScopedLockType lock (chainLock);

    for (auto& s : audioSlots)
        if (s->isLoaded())
            s->instance->releaseResources();
}

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                                    float* const* outputs, int numOutputs, int numSamples,
                                                    const AudioIODeviceCallbackContext&)
{
    const ScopedNoDenormals noDenormals;
    const auto chunk = workBuffer.getNumSamples();

    for (int offset = 0; offset < numSamples; offset += chunk)
        processChunk (inputs, numInputs, outputs, numOutputs, offset, jmin (chunk, numSamples - offset));
}

void AudioEngine::processChunk (const float* const* inputs, int numInputs, float* const* outputs,
                                int numOutputs, int offset, int n) noexcept
{
    // 1. Input -> work buffer (mono inputs are duplicated to both sides).
    for (int ch = 0; ch < ioChannels; ++ch)
    {
        const float* src = numInputs > 0 ? inputs[jmin (ch, numInputs - 1)] : nullptr;

        if (src != nullptr)
            workBuffer.copyFrom (ch, 0, src + offset, n);
        else
            workBuffer.clear (ch, 0, n);
    }

    updatePeak (inputPeak, jmax (workBuffer.getMagnitude (0, 0, n), workBuffer.getMagnitude (1, 0, n)));

    // 2. The chain.
    if (! masterBypass.load (std::memory_order_relaxed))
    {
        const SpinLock::ScopedLockType lock (chainLock);

        for (auto& slot : audioSlots)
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

            // Mono plugin in a stereo chain: mirror its output.
            if (plugin.getMainBusNumOutputChannels() == 1)
                workBuffer.copyFrom (1, 0, workBuffer, 0, 0, n);
        }
    }

    updatePeak (outputPeak, jmax (workBuffer.getMagnitude (0, 0, n), workBuffer.getMagnitude (1, 0, n)));

    // 3. Work buffer -> outputs.
    for (int ch = 0; ch < numOutputs; ++ch)
    {
        if (outputs[ch] == nullptr)
            continue;

        if (ch < ioChannels)
            FloatVectorOperations::copy (outputs[ch] + offset, workBuffer.getReadPointer (ch), n);
        else
            FloatVectorOperations::clear (outputs[ch] + offset, n);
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
}

void AudioEngine::timerCallback()
{
    saveState();
}
