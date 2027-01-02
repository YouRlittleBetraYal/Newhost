// Tests and measurements of OutputBridge (the FIFO + resampler that feeds a second audio device).
// Two clocks are simulated, so no sound hardware is needed.
//
//   BridgeTest check    drift between two clocks: no underruns/overruns, no glitches, level intact (exit code 1 on failure)
//   BridgeTest jitter   how the safety margin behaves with timing jitter (printout, for tuning marginForMode)
//   BridgeTest bench    CPU time of the consumer callback in ns (printout)
#include <JuceHeader.h>
#include "OutputBridge.h"
#include <cstdio>
#include <cstring>
#include <random>

using namespace juce;

namespace
{
    // The producer (input device) and the consumer (output device) run on clocks that differ by `dstPpm`.
    bool driftCase (const char* name, double srcRate, int srcBlock, double dstNominal, double dstPpm, int dstBlock, double seconds)
    {
        OutputBridge bridge;
        bridge.setSourceFormat (srcRate, srcBlock);
        bridge.setOutputFormat (dstNominal, dstBlock);
        bridge.setActive (true);

        const double dstActual = dstNominal * (1.0 + dstPpm * 1e-6);
        const double freq = 1000.0, amp = 0.5;

        double tProd = 0.0, tCons = 0.0;
        long long srcPos = 0;
        std::vector<float> out;
        std::vector<float> l ((size_t) srcBlock), r ((size_t) srcBlock), ol ((size_t) dstBlock), orr ((size_t) dstBlock);

        while (tProd < seconds || tCons < seconds)
        {
            if (tProd <= tCons)
            {
                for (int i = 0; i < srcBlock; ++i)
                    l[(size_t) i] = r[(size_t) i] = (float) (amp * std::sin (2.0 * MathConstants<double>::pi * freq * (double) (srcPos + i) / srcRate));

                srcPos += srcBlock;
                bridge.push (l.data(), r.data(), srcBlock);
                tProd += srcBlock / srcRate;
            }
            else
            {
                float* chans[2] = { ol.data(), orr.data() };
                bridge.audioDeviceIOCallbackWithContext (nullptr, 0, chans, 2, dstBlock, {});
                out.insert (out.end(), ol.begin(), ol.end());
                tCons += dstBlock / dstActual;
            }
        }

        // Skip the start-up phase, then look for glitches in what remains.
        const auto skip = (size_t) (dstActual * 3.0);
        double maxStep = 0.0, maxAbs = 0.0;

        for (size_t i = skip + 1; i < out.size(); ++i)
        {
            maxStep = jmax (maxStep, (double) std::abs (out[i] - out[i - 1]));
            maxAbs  = jmax (maxAbs, (double) std::abs (out[i]));
        }

        // A clean sine never moves faster than this per sample; a click or dropout would.
        const double idealStep = amp * 2.0 * MathConstants<double>::pi * freq / dstActual;
        const bool ok = bridge.getUnderruns() == 0 && bridge.getOverruns() == 0
                     && maxStep < idealStep * 1.15 && maxAbs > amp * 0.97 && maxAbs < amp * 1.03;

        std::printf ("%-34s underruns=%d overruns=%d  maxStep=%.4f (ideal %.4f)  peak=%.3f  -> %s\n", name,
                     bridge.getUnderruns(), bridge.getOverruns(), maxStep, idealStep, maxAbs, ok ? "OK" : "FAIL");
        return ok;
    }

    // Both callbacks arrive with random timing jitter (a fraction of their own block time).
    void jitterCase (double margin, double jitter, double srcRate, int srcBlock, double dstRate, int dstBlock, double ppm)
    {
        OutputBridge bridge;
        bridge.setSourceFormat (srcRate, srcBlock);
        bridge.setOutputFormat (dstRate, dstBlock);
        bridge.setSafetyMargin (margin);
        bridge.setActive (true);

        std::mt19937 rng (7);
        std::uniform_real_distribution<double> uni (0.0, 1.0);
        const double dstActual = dstRate * (1.0 + ppm * 1e-6);
        const double seconds = 120.0;
        long long kp = 0, kc = 0;
        std::vector<float> l ((size_t) srcBlock, 0.3f), ol ((size_t) dstBlock), orr ((size_t) dstBlock);

        auto nextP = [&] { return (double) kp * srcBlock / srcRate + uni (rng) * jitter * srcBlock / srcRate; };
        auto nextC = [&] { return (double) kc * dstBlock / dstActual + uni (rng) * jitter * dstBlock / dstActual; };
        double tp = nextP(), tc = nextC();

        while (tp < seconds || tc < seconds)
        {
            if (tp <= tc)
            {
                bridge.push (l.data(), l.data(), srcBlock);
                ++kp;
                tp = nextP();
            }
            else
            {
                float* chans[2] = { ol.data(), orr.data() };
                bridge.audioDeviceIOCallbackWithContext (nullptr, 0, chans, 2, dstBlock, {});
                ++kc;
                tc = nextC();
            }
        }

        std::printf ("margin %.2f jitter %2.0f%%  %5.0f/%-4d -> %5.0f/%-4d  buffered %.1f ms  underruns=%d overruns=%d\n",
                     margin, jitter * 100, srcRate, srcBlock, dstRate, dstBlock, bridge.getBufferedMs(),
                     bridge.getUnderruns(), bridge.getOverruns());
    }

    void benchCase (double srcRate, int srcBlock, double dstRate, int dstBlock, double ppm)
    {
        OutputBridge bridge;
        bridge.setSourceFormat (srcRate, srcBlock);
        bridge.setOutputFormat (dstRate, dstBlock);
        bridge.setActive (true);
        std::vector<float> l ((size_t) srcBlock, 0.3f), ol ((size_t) dstBlock), orr ((size_t) dstBlock);
        const double dstActual = dstRate * (1.0 + ppm * 1e-6);
        const double seconds = 60.0, ticksPerSec = (double) Time::getHighResolutionTicksPerSecond();
        double tp = 0, tc = 0;
        uint64_t consumerTicks = 0;
        long long calls = 0;

        while (tp < seconds || tc < seconds)
        {
            if (tp <= tc)
            {
                bridge.push (l.data(), l.data(), srcBlock);
                tp += srcBlock / srcRate;
            }
            else
            {
                float* chans[2] = { ol.data(), orr.data() };
                const auto t0 = Time::getHighResolutionTicks();
                bridge.audioDeviceIOCallbackWithContext (nullptr, 0, chans, 2, dstBlock, {});
                consumerTicks += (uint64_t) (Time::getHighResolutionTicks() - t0);
                ++calls;
                tc += dstBlock / dstActual;
            }
        }

        std::printf ("consumer %5.0f/%-4d -> %5.0f/%-4d : %6.0f ns per callback (%lld calls, underruns=%d)\n",
                     srcRate, srcBlock, dstRate, dstBlock, (double) consumerTicks / ticksPerSec / (double) calls * 1e9,
                     calls, bridge.getUnderruns());
    }
}

int main (int argc, char** argv)
{
    const auto mode = argc > 1 ? String (argv[1]) : String ("check");

    if (mode == "check")
    {
        bool ok = true;
        ok &= driftCase ("48k/64  -> 48k/480  (+100 ppm)",  48000.0, 64,  48000.0, +100.0, 480, 120.0);
        ok &= driftCase ("48k/64  -> 48k/480  (-100 ppm)",  48000.0, 64,  48000.0, -100.0, 480, 120.0);
        ok &= driftCase ("48k/128 -> 48k/960  (+300 ppm)",  48000.0, 128, 48000.0, +300.0, 960, 120.0);
        ok &= driftCase ("48k/64  -> 44.1k/441 (+50 ppm)",  48000.0, 64,  44100.0,  +50.0, 441, 120.0);
        ok &= driftCase ("96k/256 -> 48k/480  (-80 ppm)",   96000.0, 256, 48000.0,  -80.0, 480, 120.0);
        ok &= driftCase ("44.1k/32 -> 48k/256 (+20 ppm)",   44100.0, 32,  48000.0,  +20.0, 256, 120.0);
        std::puts (ok ? "ALL OK" : "SOME FAILED");
        return ok ? 0 : 1;
    }

    if (mode == "jitter")
    {
        for (double jitter : { 0.0, 0.25, 0.5 })
            for (double m : { 1.15, 1.25, 1.5, 2.5 })
                jitterCase (m, jitter, 48000.0, 128, 48000.0, 480, 80.0);

        std::puts ("-- small output buffers");

        for (double jitter : { 0.0, 0.25, 0.5 })
            for (double m : { 1.15, 1.25, 1.5, 2.5 })
                jitterCase (m, jitter, 48000.0, 128, 48000.0, 128, -60.0);

        return 0;
    }

    if (mode == "bench")
    {
        for (int rep = 0; rep < 2; ++rep)
        {
            benchCase (48000, 128, 48000, 128, 30);
            benchCase (48000, 64, 48000, 480, 30);
            benchCase (48000, 256, 44100, 441, 30);
            benchCase (96000, 256, 48000, 480, -50);
            benchCase (192000, 64, 48000, 480, 20);
        }

        return 0;
    }

    std::fprintf (stderr, "usage: BridgeTest [check|jitter|bench]\n");
    return 2;
}
