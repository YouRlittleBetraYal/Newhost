#pragma once

#include "AudioEngine.h"
#include "LevelMeter.h"

class MainComponent;
class ChainList;

/** One column: the plugin chain of an input (or of a pair of inputs) with its level meters. */
class ChainColumn : public juce::Component
{
public:
    ChainColumn (MainComponent&, int chainIndex);
    ~ChainColumn() override;

    void refresh();
    void pushMeters();

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void updateControls();

    MainComponent& owner;
    int chain;
    std::unique_ptr<ChainList> list;
    juce::Viewport viewport;
    juce::TextButton addButton, muteButton { "M" };
    juce::Slider gainSlider;
    LevelMeter inMeter, outMeter;
    juce::Rectangle<int> meterPanel, gainLabelArea;
};

/** Holds all columns side by side; the owner puts it in a horizontal viewport. */
class ColumnsHolder : public juce::Component
{
public:
    explicit ColumnsHolder (MainComponent&);
    ~ColumnsHolder() override;

    void refreshAll (int activeColumns);
    void layoutFor (int activeColumns, int columnWidth, int height);
    void pushMeters (int activeColumns);

private:
    std::unique_ptr<ChainColumn> columns[AudioEngine::maxChains];
};
