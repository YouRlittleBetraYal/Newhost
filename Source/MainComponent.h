#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"
#include "PluginWindow.h"
#include "Theme.h"

class ChainList;

//==============================================================================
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

//==============================================================================
class MainComponent : public juce::Component,
                      public juce::DragAndDropContainer,
                      private juce::ChangeListener,
                      private juce::Timer
{
public:
    explicit MainComponent (AudioEngine&);
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showAddPluginMenu (int chain);
    void showPluginManager();
    void showSettings();
    void openEditor (int uid);

    AudioEngine& getEngine() noexcept { return engine; }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refreshStatus();
    void updateModeControls();

    AudioEngine& engine;
    PluginWindowManager editorWindows;

    juce::String statusText;
    bool statusIsWarning = false;

    Theme::IconButton masterButton { "Process audio", Theme::Icons::power() };
    Theme::IconButton settingsButton { "Settings", Theme::Icons::gear() };
    LevelMeter inputMeter { "IN" }, outputMeter { "OUT" };

    std::unique_ptr<ChainList> chainLists[AudioEngine::numChains];
    juce::Viewport chainViewports[AudioEngine::numChains];
    juce::TextButton addButtons[AudioEngine::numChains];

    juce::TextButton stereoModeButton { "Stereo" };
    juce::TextButton dualModeButton { "Dual mono" };
    juce::ComboBox outputModeBox;
    juce::TextButton manageButton { "Plugins" };

    RoutingMode shownMode = RoutingMode::stereo;
    juce::Rectangle<int> columnLabelBounds[AudioEngine::numChains];
    juce::Rectangle<int> columnMeterBounds[AudioEngine::numChains];
    LevelMeter columnInMeters[AudioEngine::numChains], columnOutMeters[AudioEngine::numChains];

    juce::Component::SafePointer<juce::DocumentWindow> pluginManagerWindow;
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;
    juce::TooltipWindow tooltips { this, 600 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
