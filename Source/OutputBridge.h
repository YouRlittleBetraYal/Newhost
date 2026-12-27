#pragma once

#include <JuceHeader.h>

/**
    Sends the processed audio to a *second* audio device (e.g. a virtual cable such as VB-Cable),
    independent of the device the audio is captured from.

    The two devices have their own clocks, so they drift apart slowly. To avoid clicks the bridge
    keeps a small FIFO between them and continuously resamples by a tiny amount (well below
    0.5 %) so that the FIFO fill level stays constant.

    Producer: the main audio callback calls push().
    Consumer: this object is registered as the callback of the *output* AudioDeviceManager.
*/
class OutputBridge : public juce::AudioIODeviceCallback
{
public:
    OutputBridge()
    {
        ring.clear();
        tmp.setSize (2, 16384);
        scratch.setSize (1, 16384);
    }

    void setActive (bool shouldBeActive) noexcept
    {
        active = shouldBeActive;
        needsReset = true;
    }

    bool isActive() const noexcept { return active.load(); }

    /** Tells the bridge about the format of the audio that is pushed in. */
    void setSourceFormat (double sampleRate, int blockSize) noexcept
    {
        srcRate = sampleRate;
        srcBlock = blockSize;
        needsReset = true;
    }

    /** How much safety buffer is kept, in output blocks (>= 1). Smaller means lower latency but less
        headroom against timing jitter of the two devices. */
    void setSafetyMargin (double outputBlocks) noexcept
    {
        margin = juce::jmax (1.0, outputBlocks);
    }

    /** Estimated delay added by the bridge, in milliseconds. */
    double getBufferedMs() const noexcept
    {
        const auto inRate = srcRate.load(), outRate = dstRate.load();
        if (inRate <= 0.0 || outRate <= 0.0)
            return 0.0;

        return 1000.0 * (srcBlock.load() + margin.load() * dstBlock.load() * inRate / outRate) / inRate;
    }

    int getUnderruns() const noexcept { return underruns.load(); }
    int getOverruns() const noexcept  { return overruns.load(); }

    //==============================================================================
    /** Audio thread of the input device. */
    void push (const float* left, const float* right, int numSamples) noexcept
    {
        if (! active.load (std::memory_order_relaxed))
            return;

        int start1, size1, start2, size2;
        fifo.prepareToWrite (numSamples, start1, size1, start2, size2);

        if (size1 + size2 < numSamples)
        {
            ++overruns;
            return;
        }

        ring.copyFrom (0, start1, left, size1);
        ring.copyFrom (1, start1, right, size1);

        if (size2 > 0)
        {
            ring.copyFrom (0, start2, left + size1, size2);
            ring.copyFrom (1, start2, right + size1, size2);
        }

        fifo.finishedWrite (size1 + size2);
    }

    //==============================================================================
    /** Format of the device that plays the audio. */
    void setOutputFormat (double sampleRate, int blockSize) noexcept
    {
        dstRate  = sampleRate;
        dstBlock = juce::jmax (1, blockSize);
        needsReset = true;
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* device) override
    {
        setOutputFormat (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
    }

    void audioDeviceStopped() override { needsReset = true; }

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override
    {
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                juce::FloatVectorOperations::clear (outputs[ch], numSamples);

        if (needsReset.exchange (false))
        {
            drain();
            primed = false;
            smoothedRatio = 0.0;
            for (auto& i : interpolators)
                i.reset();
        }

        const auto inRate  = srcRate.load();
        const auto outRate = dstRate.load();

        if (! active.load() || numOutputs <= 0 || inRate <= 0.0 || outRate <= 0.0
             || numSamples > scratch.getNumSamples())
            return;

        const auto nominal = inRate / outRate;   // input frames consumed per output frame
        const auto outBlock = juce::jmax (dstBlock.load(), numSamples);
        const auto target = juce::jmax (64, (int) (srcBlock.load() + margin.load() * outBlock * nominal));
        const auto ready = fifo.getNumReady();

        if (! primed)
        {
            if (ready < target)
                return;

            primed = true;
            smoothedRatio = nominal;
        }

        // Too full -> consume a little faster; too empty -> a little slower.
        const auto error = juce::jlimit (-1.0, 1.0, (double) (ready - target) / (double) target);
        const auto desired = nominal * (1.0 + juce::jlimit (-0.005, 0.005, 0.05 * error));
        smoothedRatio += 0.1 * (desired - smoothedRatio);

        const auto needed = (int) std::ceil ((double) numSamples * smoothedRatio) + 3;

        if (needed > tmp.getNumSamples() || ready < needed)
        {
            ++underruns;
            primed = false;
            return;
        }

        int start1, size1, start2, size2;
        fifo.prepareToRead (needed, start1, size1, start2, size2);

        for (int ch = 0; ch < 2; ++ch)
        {
            tmp.copyFrom (ch, 0, ring, ch, start1, size1);

            if (size2 > 0)
                tmp.copyFrom (ch, size1, ring, ch, start2, size2);
        }

        int used = needed;

        for (int ch = 0; ch < 2; ++ch)
        {
            float* dest = (ch < numOutputs && outputs[ch] != nullptr) ? outputs[ch] : scratch.getWritePointer (0);
            used = interpolators[ch].process (smoothedRatio, tmp.getReadPointer (ch), dest, numSamples, needed, 0);
        }

        fifo.finishedRead (juce::jmin (used, size1 + size2));
    }

private:
    void drain() noexcept { fifo.finishedRead (fifo.getNumReady()); }

    static constexpr int capacity = 1 << 16;

    juce::AbstractFifo fifo { capacity };
    juce::AudioBuffer<float> ring { 2, capacity };
    juce::AudioBuffer<float> tmp, scratch;
    juce::LagrangeInterpolator interpolators[2];

    std::atomic<bool> active { false }, needsReset { true };
    std::atomic<double> srcRate { 48000.0 }, dstRate { 48000.0 };
    std::atomic<int> srcBlock { 256 }, dstBlock { 256 };
    std::atomic<double> margin { 1.5 };
    std::atomic<int> underruns { 0 }, overruns { 0 };

    // consumer-thread state
    bool primed = false;
    double smoothedRatio = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OutputBridge)
};
