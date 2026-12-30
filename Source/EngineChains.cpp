#include "AudioEngine.h"

using namespace juce;

namespace
{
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
