#include "AudioEngine.h"

using namespace juce;

namespace
{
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

    void updatePeak (std::atomic<float>& peak, float value) noexcept
    {
        auto current = peak.load (std::memory_order_relaxed);
        while (value > current && ! peak.compare_exchange_weak (current, value, std::memory_order_relaxed)) {}
    }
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
