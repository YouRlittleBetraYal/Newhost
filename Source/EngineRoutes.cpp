#include "AudioEngine.h"

using namespace juce;

namespace
{
    /** Bridge safety buffer, in output blocks, for each cable latency mode. */
    double marginForMode (int mode) noexcept
    {
        return mode == 0 ? 1.25 : mode == 1 ? 1.5 : 2.5;
    }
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
