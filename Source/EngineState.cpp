#include "AudioEngine.h"

using namespace juce;

namespace
{
    constexpr auto routesKey       = "outputRoutes";

    String chainKeyFor (int index)
    {
        // The first two keys are the ones used by earlier versions.
        return index == 0 ? "chain" : index == 1 ? "chainB" : "chain" + String (index);
    }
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
