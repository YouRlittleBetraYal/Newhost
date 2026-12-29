#include "MainComponent.h"

using namespace juce;
namespace C = Theme::Colours;

#include "ChainView.h"
#include "OutputsView.h"
#include "SettingsView.h"

//==============================================================================
// LevelMeter
//==============================================================================
void LevelMeter::pushPeak (float linearPeak)
{
    const auto db = Decibels::gainToDecibels (linearPeak, -100.0f);

    // Fast attack, smooth release (~ 20 dB/s at 30 fps).
    levelDb = db > levelDb ? db : jmax (db, levelDb - 0.7f);

    if (db >= holdDb)
    {
        holdDb = db;
        holdFrames = 45;
    }
    else if (--holdFrames < 0)
    {
        holdDb = jmax (-100.0f, holdDb - 1.0f);
    }

    repaint();
}

void LevelMeter::paint (Graphics& g)
{
    auto area = getLocalBounds().toFloat();

    g.setColour (C::textFaint);
    g.setFont (Theme::font (11.0f, true));
    g.drawText (label, area.removeFromLeft (30.0f), Justification::centredLeft);

    auto valueArea = area.removeFromRight (52.0f);
    g.setColour (holdDb > -0.1f ? C::danger : C::textDim);
    g.setFont (Theme::font (11.5f));
    g.drawText (holdDb <= -99.0f ? String ("-inf") : String (holdDb, 1) + " dB",
                valueArea, Justification::centredRight);

    auto track = area.withSizeKeepingCentre (area.getWidth() - 8.0f, 6.0f);
    g.setColour (C::surfaceHigh);
    g.fillRoundedRectangle (track, 3.0f);

    const auto toProportion = [] (float db) { return jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f); };

    const auto w = track.getWidth() * toProportion (levelDb);
    if (w > 0.5f)
    {
        ColourGradient grad (C::active, track.getX(), 0.0f, C::danger, track.getRight(), 0.0f, false);
        grad.addColour (toProportion (-12.0f), C::active);
        grad.addColour (toProportion (-3.0f), C::warning);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (track.withWidth (w), 3.0f);
    }

    if (holdDb > -60.0f)
    {
        const auto x = track.getX() + track.getWidth() * toProportion (holdDb);
        g.setColour (holdDb > -3.0f ? C::warning : C::text.withAlpha (0.7f));
        g.fillRect (Rectangle<float> (x - 1.0f, track.getY() - 1.0f, 2.0f, track.getHeight() + 2.0f));
    }
}

//==============================================================================
// MainComponent
//==============================================================================
MainComponent::MainComponent (AudioEngine& e) : engine (e)
{
    columnsHolder = std::make_unique<ColumnsHolder> (*this);
    columnsViewport.setViewedComponent (columnsHolder.get(), false);
    columnsViewport.setScrollBarsShown (false, true);
    columnsViewport.setScrollBarThickness (8);
    addAndMakeVisible (columnsViewport);

    outputsPanel = std::make_unique<OutputsPanel> (*this);
    addAndMakeVisible (*outputsPanel);

    masterButton.setFilledWhenOn (true);
    masterButton.setTooltip ("Turn the whole chain on/off");
    masterButton.onClick = [this] { engine.setMasterBypass (! engine.isMasterBypassed()); };
    addAndMakeVisible (masterButton);

    settingsButton.setTooltip ("Audio settings");
    settingsButton.onClick = [this] { showSettings(); };
    addAndMakeVisible (settingsButton);

    stereoModeButton.setRadioGroupId (4711);
    splitModeButton.setRadioGroupId (4711);
    stereoModeButton.setClickingTogglesState (true);
    splitModeButton.setClickingTogglesState (true);
    stereoModeButton.setTooltip ("Inputs are linked in pairs (1+2, 3+4, ...): one stereo chain per pair");
    splitModeButton.setTooltip ("Every input is its own mono signal with its own chain");
    stereoModeButton.onClick = [this] { if (stereoModeButton.getToggleState()) engine.setRoutingMode (RoutingMode::stereo); };
    splitModeButton.onClick  = [this] { if (splitModeButton.getToggleState())  engine.setRoutingMode (RoutingMode::split); };
    addAndMakeVisible (stereoModeButton);
    addAndMakeVisible (splitModeButton);

    presetsButton.setTooltip ("Save and load complete setups: plugins, inputs and outputs");
    presetsButton.onClick = [this] { showPresetsMenu(); };
    addAndMakeVisible (presetsButton);

    manageButton.setTooltip ("Scan for plugins and manage the plugin library");
    manageButton.onClick = [this] { showPluginManager(); };
    addAndMakeVisible (manageButton);

    engine.onSlotWillBeRemoved = [this] (int uid) { editorWindows.close (uid); };
    engine.hasOpenEditors = [this] { return editorWindows.hasOpenWindows(); };
    engine.addChangeListener (this);

    shownMode = engine.getRoutingMode();
    shownChains = engine.getNumActiveChains();
    columnsHolder->refreshAll (shownChains);
    outputsPanel->rebuild();
    updateModeControls();
    refreshStatus();
    setSize (900, 860);
    layoutColumns();
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    engine.removeChangeListener (this);
    engine.onSlotWillBeRemoved = nullptr;
    engine.hasOpenEditors = nullptr;
    editorWindows.closeAll();

    for (auto& d : routeDialogs)
        if (d.window != nullptr)
            delete d.window.getComponent();

    if (pluginManagerWindow != nullptr)
        delete pluginManagerWindow.getComponent();
    if (settingsWindow != nullptr)
        delete settingsWindow.getComponent();
}

void MainComponent::updateModeControls()
{
    const auto split = engine.getRoutingMode() == RoutingMode::split;
    stereoModeButton.setToggleState (! split, dontSendNotification);
    splitModeButton.setToggleState (split, dontSendNotification);
}

void MainComponent::paint (Graphics& g)
{
    g.fillAll (C::background);

    auto area = getLocalBounds().reduced (20, 0);

    auto header = area.removeFromTop (72).withTrimmedTop (18);
    header.removeFromRight (2 * 38 + 8);
    g.setColour (C::text);
    g.setFont (Theme::font (19.0f, true));
    g.drawText ("Effect chains", header.removeFromTop (26), Justification::centredLeft);

    auto statusArea = header.removeFromTop (20);
    g.setColour (statusIsWarning ? C::warning : (engine.isMasterBypassed() ? C::textFaint : C::active));
    g.fillEllipse (statusArea.removeFromLeft (7).toFloat().withSizeKeepingCentre (7.0f, 7.0f));
    statusArea.removeFromLeft (8);
    g.setColour (statusIsWarning ? C::warning : C::textDim);
    g.setFont (Theme::font (12.5f));
    g.drawText (statusText, statusArea, Justification::centredLeft, true);

    g.setColour (C::border.withAlpha (0.6f));
    g.fillRect (20, outputsPanel->getY() - 8, getWidth() - 40, 1);
}

void MainComponent::resized()
{
    auto area = getLocalBounds().reduced (20, 0);

    auto header = area.removeFromTop (72).withTrimmedTop (18).removeFromTop (38);
    settingsButton.setBounds (header.removeFromRight (38));
    header.removeFromRight (8);
    masterButton.setBounds (header.removeFromRight (38));

    area.removeFromTop (6);
    auto modeRow = area.removeFromTop (34);
    stereoModeButton.setBounds (modeRow.removeFromLeft (84));
    modeRow.removeFromLeft (6);
    splitModeButton.setBounds (modeRow.removeFromLeft (130));
    manageButton.setBounds (modeRow.removeFromRight (96));
    modeRow.removeFromRight (8);
    presetsButton.setBounds (modeRow.removeFromRight (96));

    area.removeFromBottom (16);
    outputsPanel->setBounds (area.removeFromBottom (300));
    area.removeFromBottom (16);
    area.removeFromTop (14);

    columnsViewport.setBounds (area);
    layoutColumns();
}

void MainComponent::layoutColumns()
{
    const auto n = jmax (1, engine.getNumActiveChains());
    const auto width = columnsViewport.getMaximumVisibleWidth();
    const auto height = columnsViewport.getMaximumVisibleHeight();
    const auto gap = 16;
    const auto columnW = n == 1 ? width : jmax (300, (width - gap * (n - 1)) / n);

    columnsHolder->layoutFor (n, columnW, height);
}

void MainComponent::changeListenerCallback (ChangeBroadcaster*)
{
    shownMode = engine.getRoutingMode();
    shownChains = engine.getNumActiveChains();

    updateModeControls();
    columnsHolder->refreshAll (shownChains);
    layoutColumns();
    outputsPanel->rebuild();
    refreshStatus();
    repaint();
}

void MainComponent::timerCallback()
{
    columnsHolder->pushMeters (engine.getNumActiveChains());
    outputsPanel->pushMeters();
}

void MainComponent::refreshStatus()
{
    masterButton.setToggleState (! engine.isMasterBypassed(), dontSendNotification);

    auto* device = engine.getDeviceManager().getCurrentAudioDevice();

    if (device == nullptr || ! device->isOpen())
    {
        statusText = engine.isWaitingForDevice() ? "Audio device not found - reconnecting..."
                                                 : "No audio device - open settings";
        statusIsWarning = true;
        return;
    }

    statusIsWarning = false;
    const auto sr = device->getCurrentSampleRate();
    const auto bs = device->getCurrentBufferSizeSamples();
    const auto ms = [sr] (int samples) { return String ((double) samples * 1000.0 / sr, 1) + " ms"; };
    const auto inputs = engine.getNumInputChannels();

    statusText = engine.isMasterBypassed() ? String::fromUTF8 ("Bypassed  \xc2\xb7  ") : String();
    statusText << inputs << (inputs == 1 ? " input" : " inputs") << String::fromUTF8 ("  \xc2\xb7  ")
               << String (sr / 1000.0, std::fmod (sr, 1000.0) < 0.5 ? 0 : 1) << String::fromUTF8 (" kHz  \xc2\xb7  ")
               << bs << " smp (" << ms (bs) << ")";

    if (const auto lat = engine.getChainLatencySamples(); lat > 0)
        statusText << String::fromUTF8 ("  \xc2\xb7  +") << ms (lat) << " plugins";

    repaint();
}

//==============================================================================
void MainComponent::openEditor (int uid)
{
    int chain = 0, index = 0;
    if (engine.findSlot (uid, chain, index))
        if (auto* slot = engine.getSlot (index, chain))
            editorWindows.show (*slot);
}

void MainComponent::showAddPluginMenu (int chain, Component* target)
{
    auto all = engine.getKnownPlugins().getTypes();
    Array<PluginDescription> effects;
    for (auto& d : all)
        if (! d.isInstrument) // VST3 scans often report 0 channels, so don't filter on that
            effects.add (d);

    PopupMenu menu;

    if (effects.isEmpty())
    {
        menu.addSectionHeader ("No plugins in the library yet");
        menu.addItem (1, "Scan for plugins...");
    }
    else
    {
        KnownPluginList::addToMenu (menu, effects, KnownPluginList::sortByManufacturer);
        menu.addSeparator();
        menu.addItem (1, "Scan for more plugins...");
    }

    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (target)
                                            .withMinimumWidth (target->getWidth())
                                            .withMaximumNumColumns (1)
                                            .withPreferredPopupDirection (PopupMenu::Options::PopupDirection::upwards),
        [safe = SafePointer<MainComponent> (this), effects, chain] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            if (result == 1)
            {
                safe->showPluginManager();
                return;
            }

            const auto index = KnownPluginList::getIndexChosenByMenu (effects, result);
            if (! isPositiveAndBelow (index, effects.size()))
                return;

            safe->engine.addPlugin (effects.getReference (index), chain, [] (const String& error)
            {
                if (error.isNotEmpty())
                    AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
                                                      "Could not load plugin", error);
            });
        });
}

void MainComponent::showPluginManager()
{
    if (pluginManagerWindow == nullptr)
        pluginManagerWindow = createPluginManagerWindow (engine);

    pluginManagerWindow->toFront (true);
}

void MainComponent::showSettings()
{
    if (settingsWindow != nullptr)
    {
        settingsWindow->toFront (true);
        return;
    }

    DialogWindow::LaunchOptions o;
    o.content.setOwned (createSettingsComponent (engine));
    o.dialogTitle = "Settings";
    o.componentToCentreAround = this;
    o.dialogBackgroundColour = C::background;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    settingsWindow = o.launchAsync();

    if (settingsWindow != nullptr)
    {
        settingsWindow->setTitleBarHeight (36);
        settingsWindow->setResizeLimits (480, 360, 1200, 1400);
    }
}

void MainComponent::showRouteDeviceDialog (int routeId)
{
    routeDialogs.erase (std::remove_if (routeDialogs.begin(), routeDialogs.end(),
                                        [] (const RouteDialog& d) { return d.window == nullptr; }),
                        routeDialogs.end());

    for (auto& d : routeDialogs)
    {
        if (d.routeId == routeId)
        {
            d.window->toFront (true);
            return;
        }
    }

    auto* route = engine.findRoute (routeId);
    if (route == nullptr || route->manager == nullptr)
        return;

    auto* selector = new AudioDeviceSelectorComponent (*route->manager, 0, 0, 0, 2, false, false, true, false);
    selector->setSize (520, 420);

    DialogWindow::LaunchOptions o;
    o.content.setOwned (selector);
    o.dialogTitle = "Output device (for example CABLE Input)";
    o.componentToCentreAround = this;
    o.dialogBackgroundColour = C::background;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = false;

    if (auto* window = o.launchAsync())
    {
        window->setTitleBarHeight (36);
        routeDialogs.push_back ({ routeId, window });
    }
}

void MainComponent::closeRouteDialog (int routeId)
{
    for (auto& d : routeDialogs)
        if (d.routeId == routeId && d.window != nullptr)
            delete d.window.getComponent();

    routeDialogs.erase (std::remove_if (routeDialogs.begin(), routeDialogs.end(),
                                        [routeId] (const RouteDialog& d) { return d.routeId == routeId; }),
                        routeDialogs.end());
}

void MainComponent::removeRoute (int routeId)
{
    closeRouteDialog (routeId);    // its selector refers to the route's device manager
    engine.removeRoute (routeId);
}

//==============================================================================
void MainComponent::showPresetsMenu()
{
    const auto names = engine.getPresetNames();

    PopupMenu menu;
    menu.addItem (1, "Save current setup as...");
    menu.addSeparator();

    if (names.isEmpty())
        menu.addItem (2, "No saved presets yet", false, false);

    for (int i = 0; i < names.size(); ++i)
        menu.addItem (100 + i, names[i]);

    if (! names.isEmpty())
    {
        PopupMenu deleteMenu;
        for (int i = 0; i < names.size(); ++i)
            deleteMenu.addItem (1000 + i, names[i]);

        menu.addSeparator();
        menu.addSubMenu ("Delete preset", deleteMenu);
    }

    menu.addItem (3, "Open presets folder");

    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&presetsButton).withMinimumWidth (220),
        [safe = SafePointer<MainComponent> (this), names] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            auto& e = safe->engine;

            if (result == 1)
            {
                safe->askPresetName();
            }
            else if (result == 3)
            {
                e.getPresetsFolder().createDirectory();
                e.getPresetsFolder().revealToUser();
            }
            else if (result >= 1000 && result - 1000 < names.size())
            {
                e.deletePreset (names[result - 1000]);
            }
            else if (result >= 100 && result - 100 < names.size())
            {
                const auto name = names[result - 100];

                MessageManager::callAsync ([safe, name]
                {
                    if (safe != nullptr && ! safe->engine.loadPreset (name))
                        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Could not load preset", name);
                });
            }
        });
}

void MainComponent::askPresetName()
{
    auto* window = new AlertWindow ("Save preset", "Name of the preset:", MessageBoxIconType::NoIcon, this);
    window->addTextEditor ("name", "", {});
    window->addButton ("Save", 1, KeyPress (KeyPress::returnKey));
    window->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));

    window->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this), window] (int result)
    {
        if (result != 1 || safe == nullptr)
            return;

        const auto name = window->getTextEditorContents ("name").trim();

        if (name.isNotEmpty() && ! safe->engine.savePreset (name))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Could not save preset", name);
    }), true);
}
