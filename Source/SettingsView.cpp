#include "SettingsView.h"
#include "AudioEngine.h"
#include "Theme.h"

using namespace juce;
namespace C = Theme::Colours;

//==============================================================================
// Settings
//==============================================================================
class SettingsContent : public Component
{
public:
    explicit SettingsContent (AudioEngine& e)
        : engine (e),
          inputSelector (e.getDeviceManager(), 0, AudioEngine::maxChains, 0, 2, false, false, false, false)
    {
        auto& settings = engine.getSettings();

        auto saveToggle = [this] (const char* key, ToggleButton& button)
        {
            engine.getSettings().setValue (key, button.getToggleState());
            engine.getSettings().saveIfNeeded();
        };

        closeToTray.setToggleState (settings.getBoolValue ("closeToTray", defaultCloseToTray()), dontSendNotification);
        startMinimised.setToggleState (settings.getBoolValue ("startMinimised", false), dontSendNotification);

        closeToTray.onClick    = [=] { saveToggle ("closeToTray", closeToTray); };
        startMinimised.onClick = [=] { saveToggle ("startMinimised", startMinimised); };

        cableLatency.addItem ("Lowest latency (may crackle on a busy PC)", 1);
        cableLatency.addItem ("Balanced", 2);
        cableLatency.addItem ("Safe (most stable)", 3);
        cableLatency.setSelectedId (engine.getCableLatencyMode() + 1, dontSendNotification);
        cableLatency.onChange = [this] { engine.setCableLatencyMode (cableLatency.getSelectedId() - 1); };
        cableLatency.setTooltip ("Safety buffer between the sound card and a virtual cable. "
                                 "Lower values reduce the delay of virtual cable outputs.");

        restartButton.setButtonText ("Restart audio");
        restartButton.setTooltip ("Close and reopen all audio devices");
        restartButton.onClick = [this] { engine.restartAudio(); };

        for (auto* c : std::initializer_list<Component*> { &inputSelector, &restartButton, &cableLatency, &closeToTray, &startMinimised })
            addAndMakeVisible (c);

        resized();
    }

    static bool defaultCloseToTray()
    {
       #if JUCE_LINUX
        return false; // many Linux desktops have no tray area by default
       #else
        return true;
       #endif
    }

    int getRequiredHeight() const noexcept { return requiredHeight; }

    void paint (Graphics& g) override
    {
        g.setColour (C::textFaint);
        g.setFont (Theme::font (11.5f, true));
        g.drawText ("INPUT AUDIO DEVICE  (every enabled input becomes its own channel)", 24, inputHeaderY, getWidth() - 48, 20,
                    Justification::centredLeft);
        g.drawText ("VIRTUAL CABLE LATENCY", 24, latencyHeaderY, 300, 20, Justification::centredLeft);
        g.drawText ("BEHAVIOUR", 24, behaviourHeaderY, 300, 20, Justification::centredLeft);

        g.setColour (C::border);
        g.fillRect (24, latencyHeaderY - 10, getWidth() - 48, 1);
        g.fillRect (24, behaviourHeaderY - 10, getWidth() - 48, 1);
    }

    void resized() override
    {
        const auto x = 12, w = getWidth() - 24;
        auto y = 16;

        inputHeaderY = y;
        y += 26;
        inputSelector.setBounds (x, y, w, 380);
        y += 380 + 8;
        restartButton.setBounds (x + 12, y, 140, 30);
        y += 30 + 22;

        latencyHeaderY = y;
        y += 28;
        cableLatency.setBounds (x + 12, y, jmin (w - 12, 380), 30);
        y += 30 + 22;

        behaviourHeaderY = y;
        y += 30;
        closeToTray.setBounds (x + 12, y, w - 12, 30);
        y += 32;
        startMinimised.setBounds (x + 12, y, w - 12, 30);
        y += 40;

        requiredHeight = y;
        repaint();
    }

private:
    AudioEngine& engine;
    AudioDeviceSelectorComponent inputSelector;
    ComboBox cableLatency;
    TextButton restartButton;
    ToggleButton closeToTray { "Keep running in the tray when the window is closed" };
    ToggleButton startMinimised { "Start hidden in the tray" };
    int inputHeaderY = 0, latencyHeaderY = 0, behaviourHeaderY = 0, requiredHeight = 600;
};

class SettingsComponent : public Component
{
public:
    explicit SettingsComponent (AudioEngine& e) : content (e)
    {
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        addAndMakeVisible (viewport);
        setSize (560, 640);
    }

    void paint (Graphics& g) override { g.fillAll (C::background); }

    void resized() override
    {
        viewport.setBounds (getLocalBounds());
        const auto width = viewport.getMaximumVisibleWidth();
        content.setSize (width, 10);        // lets resized() lay out for this width
        content.setSize (width, content.getRequiredHeight());
    }

private:
    SettingsContent content;
    Viewport viewport;
};

//==============================================================================
class PluginManagerWindow : public DocumentWindow
{
public:
    explicit PluginManagerWindow (AudioEngine& engine)
        : DocumentWindow ("Plugin library", C::background, DocumentWindow::closeButton)
    {
        auto* list = new PluginListComponent (engine.getFormatManager(), engine.getKnownPlugins(),
                                              engine.getDeadMansPedalFile(), &engine.getSettings(), true);
        list->setSize (780, 520);
        setContentOwned (list, true);
        setResizable (true, false);
        setResizeLimits (520, 320, 1800, 1400);
        setUsingNativeTitleBar (false);
        setTitleBarHeight (36);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    void closeButtonPressed() override { delete this; }
};

juce::Component* createSettingsComponent (AudioEngine& engine)         { return new SettingsComponent (engine); }
juce::DocumentWindow* createPluginManagerWindow (AudioEngine& engine)  { return new PluginManagerWindow (engine); }
