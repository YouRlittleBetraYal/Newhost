#pragma once

#include <JuceHeader.h>

class MainComponent;
class OutputRow;

/** The list of outputs at the bottom of the window, with the "+ Add output" button. */
class OutputsPanel : public juce::Component
{
public:
    explicit OutputsPanel (MainComponent&);
    ~OutputsPanel() override;

    void rebuild();
    void pushMeters();

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    static constexpr int headerHeight = 48;

    void layoutRows();
    void showAddMenu();

    MainComponent& owner;
    juce::TextButton addButton;
    juce::Viewport viewport;
    juce::Component rowsHolder;
    juce::OwnedArray<OutputRow> rows;
};
