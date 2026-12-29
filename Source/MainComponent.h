#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"
#include "PluginWindow.h"
#include "Theme.h"

class ChainList;
class ChainColumn;
class ColumnsHolder;
class OutputsPanel;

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

    void showAddPluginMenu (int chain, juce::Component* target);
    void showPluginManager();
    void showSettings();
    void openEditor (int uid);

    /** Opens the device chooser of an output (a virtual cable, for example). */
    void showRouteDeviceDialog (int routeId);
    void removeRoute (int routeId);

    AudioEngine& getEngine() noexcept { return engine; }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refreshStatus();
    void updateModeControls();
    void layoutColumns();
    void closeRouteDialog (int routeId);
    void showPresetsMenu();
    void askPresetName();

    AudioEngine& engine;
    PluginWindowManager editorWindows;

    juce::String statusText;
    bool statusIsWarning = false;

    Theme::IconButton masterButton { "Process audio", Theme::Icons::power() };
    Theme::IconButton settingsButton { "Settings", Theme::Icons::gear() };

    juce::TextButton stereoModeButton { "Stereo" };
    juce::TextButton splitModeButton { "Separate inputs" };
    juce::TextButton manageButton { "Plugins" };
    juce::TextButton presetsButton { "Presets" };

    std::unique_ptr<ColumnsHolder> columnsHolder;
    juce::Viewport columnsViewport;
    std::unique_ptr<OutputsPanel> outputsPanel;

    struct RouteDialog { int routeId; juce::Component::SafePointer<juce::DialogWindow> window; };
    std::vector<RouteDialog> routeDialogs;

    RoutingMode shownMode = RoutingMode::split;
    int shownChains = 0;

    juce::Component::SafePointer<juce::DocumentWindow> pluginManagerWindow;
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;
    juce::TooltipWindow tooltips { this, 600 };

    friend class ColumnsHolder;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
