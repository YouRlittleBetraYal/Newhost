#pragma once

#include <JuceHeader.h>

/** "-inf" at or below `offBelow`, otherwise the level with one decimal, e.g. "-6.0 dB". */
inline juce::String formatDb (float db, float offBelow = -60.0f)
{
    return db <= offBelow ? juce::String ("-inf") : juce::String (db, 1) + " dB";
}

class LevelMeter : public juce::Component
{
public:
    LevelMeter() = default;
    explicit LevelMeter (juce::String labelText) : label (std::move (labelText)) {}
    void setLabel (juce::String newLabel) { label = std::move (newLabel); repaint(); }

    void pushPeak (float linearPeak);
    void paint (juce::Graphics&) override;

private:
    juce::String label;
    float levelDb = -100.0f, holdDb = -100.0f;
    int holdFrames = 0;
};
