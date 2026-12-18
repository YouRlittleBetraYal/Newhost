#include "MainComponent.h"

using namespace juce;
namespace C = Theme::Colours;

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
// SlotCard
//==============================================================================
class SlotCard : public Component
{
public:
    SlotCard (MainComponent& ownerIn, PluginSlot& s, int indexIn, int chainIn)
        : owner (ownerIn), slot (s), index (indexIn), chain (chainIn)
    {
        powerButton.setClickingTogglesState (false);
        powerButton.setToggleState (! slot.bypassed.load(), dontSendNotification);
        powerButton.setTooltip ("Bypass on/off");
        powerButton.setFilledWhenOn (true);
        powerButton.onClick = [this]
        {
            owner.getEngine().setBypassed (slot.uid, ! slot.bypassed.load());
        };

        editButton.setTooltip ("Open plugin editor");
        editButton.setEnabled (slot.isLoaded());
        editButton.onClick = [this] { owner.openEditor (slot.uid); };

        removeButton.setTooltip ("Remove from chain");
        removeButton.setHoverColour (C::danger);
        removeButton.onClick = [this]
        {
            const auto uid = slot.uid;
            auto* o = &owner;
            MessageManager::callAsync ([o, uid] { o->getEngine().removePlugin (uid); });
        };

        addAndMakeVisible (powerButton);
        addAndMakeVisible (editButton);
        addAndMakeVisible (removeButton);
        setMouseCursor (MouseCursor::DraggingHandCursor);
    }

    int getIndex() const noexcept { return index; }
    int getChain() const noexcept { return chain; }

    void paint (Graphics& g) override
    {
        const auto bypassed = slot.bypassed.load();
        auto bounds = getLocalBounds().toFloat().reduced (0.5f);

        g.setColour (isMouseOver (true) ? C::surfaceHover : C::surface);
        g.fillRoundedRectangle (bounds, Theme::radius);
        g.setColour (C::border);
        g.drawRoundedRectangle (bounds, Theme::radius, 1.0f);

        auto area = getLocalBounds().reduced (12, 0);

        // Drag grip
        auto grip = Theme::Icons::grip();
        auto gripArea = area.removeFromLeft (14).toFloat().withSizeKeepingCentre (14.0f, 18.0f);
        g.setColour (C::textFaint);
        g.fillPath (grip, grip.getTransformToScaleToFit (gripArea, true));
        area.removeFromLeft (8);

        // Index badge
        auto badge = area.removeFromLeft (26).toFloat().withSizeKeepingCentre (26.0f, 26.0f);
        const auto accent = ! slot.isLoaded() ? C::warning : (bypassed ? C::textFaint : C::accent);
        g.setColour (accent.withAlpha (0.16f));
        g.fillEllipse (badge);
        g.setColour (accent);
        g.setFont (Theme::font (12.5f, true));
        g.drawText (String (index + 1), badge, Justification::centred);
        area.removeFromLeft (12);

        area.removeFromRight (3 * 34 + 4);

        auto textArea = area.reduced (0, 12);
        auto nameArea = textArea.removeFromTop (textArea.getHeight() / 2 + 1);

        g.setColour (bypassed || ! slot.isLoaded() ? C::textDim : C::text);
        g.setFont (Theme::font (14.5f, true));
        g.drawText (slot.description.name, nameArea, Justification::bottomLeft, true);

        String sub;
        Colour subColour = C::textDim;

        if (! slot.isLoaded())
        {
            sub = "Not available: " + slot.loadError;
            subColour = C::warning;
        }
        else
        {
            sub = slot.description.manufacturerName.isNotEmpty() ? slot.description.manufacturerName
                                                                  : String ("Unknown vendor");
            sub << String::fromUTF8 ("  \xc2\xb7  ") << slot.description.pluginFormatName;

            if (bypassed)
                sub << String::fromUTF8 ("  \xc2\xb7  Bypassed");
        }

        g.setColour (subColour);
        g.setFont (Theme::font (12.5f));
        g.drawText (sub, textArea.withTrimmedTop (3), Justification::topLeft, true);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (10, 0);
        const int size = 34;

        for (auto* b : { static_cast<Component*> (&removeButton), static_cast<Component*> (&editButton),
                         static_cast<Component*> (&powerButton) })
            b->setBounds (area.removeFromRight (size).withSizeKeepingCentre (size, size));
    }

    void mouseEnter (const MouseEvent&) override { repaint(); }
    void mouseExit (const MouseEvent&) override  { repaint(); }

    void mouseDoubleClick (const MouseEvent&) override { owner.openEditor (slot.uid); }

    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            showContextMenu();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || e.getDistanceFromDragStart() < 5)
            return;

        if (auto* container = DragAndDropContainer::findParentDragContainerFor (this))
        {
            if (! container->isDragAndDropActive())
            {
                auto snapshot = createComponentSnapshot (getLocalBounds(), true, 2.0f);
                container->startDragging (var (index), this, ScaledImage (snapshot, 2.0), false);
            }
        }
    }

private:
    void showContextMenu()
    {
        PopupMenu m;
        const auto count = owner.getEngine().getNumSlots (chain);
        m.addItem ("Open editor", slot.isLoaded(), false, [this] { owner.openEditor (slot.uid); });
        m.addItem ("Bypass", true, slot.bypassed.load(),
                   [this] { owner.getEngine().setBypassed (slot.uid, ! slot.bypassed.load()); });
        m.addSeparator();
        m.addItem ("Move up", index > 0, false, [o = &owner, c = chain, i = index] { o->getEngine().movePlugin (c, i, i - 1); });
        m.addItem ("Move down", index < count - 1, false, [o = &owner, c = chain, i = index] { o->getEngine().movePlugin (c, i, i + 1); });
        m.addSeparator();
        m.addItem ("Remove", [o = &owner, uid = slot.uid] { o->getEngine().removePlugin (uid); });
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this).withMinimumWidth (180));
    }

    MainComponent& owner;
    PluginSlot& slot;
    int index;
    int chain;

    Theme::IconButton powerButton { "bypass", Theme::Icons::power() };
    Theme::IconButton editButton { "edit", Theme::Icons::sliders() };
    Theme::IconButton removeButton { "remove", Theme::Icons::cross() };
};

//==============================================================================
// ChainList
//==============================================================================
class ChainList : public Component, public DragAndDropTarget
{
public:
    static constexpr int cardHeight = 64;
    static constexpr int gap = 8;

    ChainList (MainComponent& o, int chainIndex) : owner (o), chain (chainIndex) {}

    void rebuild()
    {
        cards.clear();
        auto& engine = owner.getEngine();

        for (int i = 0; i < engine.getNumSlots (chain); ++i)
            addAndMakeVisible (cards.add (new SlotCard (owner, *engine.getSlot (i, chain), i, chain)));

        updateSize();
        repaint();
    }

    void updateSize()
    {
        const auto n = cards.size();
        const auto contentHeight = n == 0 ? 0 : n * cardHeight + (n - 1) * gap;
        setSize (getWidth(), jmax (contentHeight, getParentHeight()));
        resized();
    }

    void resized() override
    {
        int y = 0;
        for (auto* c : cards)
        {
            c->setBounds (0, y, getWidth(), cardHeight);
            y += cardHeight + gap;
        }
    }

    void paint (Graphics& g) override
    {
        if (cards.isEmpty())
            paintEmptyState (g);
    }

    void paintOverChildren (Graphics& g) override
    {
        if (dropIndex < 0)
            return;

        const auto y = dropIndex * (cardHeight + gap) - gap / 2;
        g.setColour (C::accent);
        g.fillRoundedRectangle (Rectangle<float> (4.0f, (float) y - 1.5f, (float) getWidth() - 8.0f, 3.0f), 1.5f);
    }

    // DragAndDropTarget
    bool isInterestedInDragSource (const SourceDetails& d) override
    {
        // Plugins can be reordered inside their own chain only.
        auto* card = dynamic_cast<SlotCard*> (d.sourceComponent.get());
        return card != nullptr && card->getChain() == chain;
    }

    void itemDragMove (const SourceDetails& d) override
    {
        const auto idx = jlimit (0, cards.size(), (d.localPosition.y + cardHeight / 2) / (cardHeight + gap));
        if (idx != dropIndex)
        {
            dropIndex = idx;
            repaint();
        }
    }

    void itemDragExit (const SourceDetails&) override
    {
        dropIndex = -1;
        repaint();
    }

    void itemDropped (const SourceDetails& d) override
    {
        const auto from = (int) d.description;
        auto to = dropIndex;
        dropIndex = -1;
        repaint();

        if (to > from)
            --to;

        if (to >= 0 && to != from)
        {
            auto* o = &owner;
            MessageManager::callAsync ([o, c = chain, from, to] { o->getEngine().movePlugin (c, from, to); });
        }
    }

private:
    void paintEmptyState (Graphics& g)
    {
        auto area = getLocalBounds().toFloat().reduced (2.0f, 0.0f).withTrimmedBottom (8.0f);

        Path dashed, outline;
        outline.addRoundedRectangle (area.reduced (1.0f), Theme::radius + 2.0f);
        const float dashes[] = { 6.0f, 5.0f };
        PathStrokeType (1.2f).createDashedStroke (dashed, outline, dashes, 2);
        g.setColour (C::border);
        g.fillPath (dashed);

        auto content = area.withSizeKeepingCentre (area.getWidth() - 40.0f, 150.0f);
        Theme::drawLogo (g, content.removeFromTop (52.0f).withSizeKeepingCentre (48.0f, 48.0f),
                         C::surfaceHigh, C::textDim);
        content.removeFromTop (16.0f);

        g.setColour (C::text);
        g.setFont (Theme::font (15.5f, true));
        g.drawText ("Your chain is empty", content.removeFromTop (22.0f), Justification::centred);

        g.setColour (C::textDim);
        g.setFont (Theme::font (13.0f));
        g.drawFittedText ("Audio passes through untouched.\nAdd a plugin below to start processing.",
                          content.toNearestInt(), Justification::centredTop, 3);
    }

    MainComponent& owner;
    int chain;
    OwnedArray<SlotCard> cards;
    int dropIndex = -1;
};

//==============================================================================
// Settings
//==============================================================================
class SettingsContent : public Component
{
public:
    std::function<void()> onHeightChanged;

    explicit SettingsContent (AudioEngine& e)
        : engine (e),
          inputSelector (e.getDeviceManager(), 0, 2, 0, 2, false, false, true, false),
          outputSelector (e.getOutputDeviceManager(), 0, 0, 0, 2, false, false, true, false)
    {
        auto& settings = engine.getSettings();

        auto saveToggle = [this] (const char* key, ToggleButton& button)
        {
            engine.getSettings().setValue (key, button.getToggleState());
            engine.getSettings().saveIfNeeded();
        };

        closeToTray.setToggleState (settings.getBoolValue ("closeToTray", defaultCloseToTray()), dontSendNotification);
        startMinimised.setToggleState (settings.getBoolValue ("startMinimised", false), dontSendNotification);
        externalOutput.setToggleState (engine.isExternalOutputEnabled(), dontSendNotification);
        monitorMain.setToggleState (engine.isMonitoringMainOutput(), dontSendNotification);

        closeToTray.onClick    = [=] { saveToggle ("closeToTray", closeToTray); };
        startMinimised.onClick = [=] { saveToggle ("startMinimised", startMinimised); };

        externalOutput.onClick = [this]
        {
            engine.setExternalOutputEnabled (externalOutput.getToggleState());
            resized();
            if (onHeightChanged) onHeightChanged();
        };

        monitorMain.onClick = [this] { engine.setMonitorMainOutput (monitorMain.getToggleState()); };

        externalOutput.setTooltip ("Sends the processed audio to another device, for example VB-Cable, "
                                   "instead of back to the outputs of the sound card you record from");

        for (auto* c : std::initializer_list<Component*> { &inputSelector, &outputSelector, &closeToTray,
                                                           &startMinimised, &externalOutput, &monitorMain })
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
        g.drawText ("INPUT AUDIO DEVICE", 24, inputHeaderY, 300, 20, Justification::centredLeft);
        g.drawText ("OUTPUT", 24, outputHeaderY, 300, 20, Justification::centredLeft);
        g.drawText ("BEHAVIOUR", 24, behaviourHeaderY, 300, 20, Justification::centredLeft);

        g.setColour (C::border);
        g.fillRect (24, outputHeaderY - 10, getWidth() - 48, 1);
        g.fillRect (24, behaviourHeaderY - 10, getWidth() - 48, 1);

        if (externalOutput.getToggleState())
        {
            g.setColour (C::textDim);
            g.setFont (Theme::font (12.5f));
            g.drawFittedText ("Choose the device the processed audio is sent to (for example \"CABLE Input\" of VB-Cable). "
                              "Use a different driver type than ASIO here, such as Windows Audio.",
                              captionBounds, Justification::topLeft, 3);
        }
    }

    void resized() override
    {
        const auto x = 12, w = getWidth() - 24;
        auto y = 16;

        inputHeaderY = y;
        y += 26;
        inputSelector.setBounds (x, y, w, 300);
        y += 300 + 22;

        outputHeaderY = y;
        y += 30;
        externalOutput.setBounds (x + 12, y, w - 12, 30);
        y += 34;

        const auto on = externalOutput.getToggleState();
        outputSelector.setVisible (on);
        monitorMain.setVisible (on);

        if (on)
        {
            captionBounds = { x + 12, y, w - 12, 50 };
            y += 54;
            outputSelector.setBounds (x, y, w, 230);
            y += 230 + 4;
            monitorMain.setBounds (x + 12, y, w - 12, 30);
            y += 34;
        }
        else
        {
            captionBounds = {};
        }

        y += 14;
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
    AudioDeviceSelectorComponent inputSelector, outputSelector;
    ToggleButton externalOutput { "Send audio to a separate output device (e.g. a virtual cable)" };
    ToggleButton monitorMain { "Also play on the outputs of the input sound card" };
    ToggleButton closeToTray { "Keep running in the tray when the window is closed" };
    ToggleButton startMinimised { "Start hidden in the tray" };
    Rectangle<int> captionBounds;
    int inputHeaderY = 0, outputHeaderY = 0, behaviourHeaderY = 0, requiredHeight = 600;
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

        content.onHeightChanged = [this] { layoutContent(); };
        setSize (560, 640);
    }

    void paint (Graphics& g) override { g.fillAll (C::background); }

    void resized() override
    {
        viewport.setBounds (getLocalBounds());
        layoutContent();
    }

private:
    void layoutContent()
    {
        const auto width = viewport.getMaximumVisibleWidth();
        content.setSize (width, 10);        // lets resized() lay out for this width
        content.setSize (width, content.getRequiredHeight());
    }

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

//==============================================================================
// MainComponent
//==============================================================================
MainComponent::MainComponent (AudioEngine& e) : engine (e)
{
    for (int c = 0; c < AudioEngine::numChains; ++c)
    {
        chainLists[c] = std::make_unique<ChainList> (*this, c);
        chainViewports[c].setViewedComponent (chainLists[c].get(), false);
        chainViewports[c].setScrollBarsShown (true, false);
        chainViewports[c].setScrollBarThickness (8);
        addAndMakeVisible (chainViewports[c]);

        addButtons[c].setColour (TextButton::buttonColourId, C::accent);
        addButtons[c].setColour (TextButton::textColourOffId, juce::Colours::white);
        addButtons[c].onClick = [this, c] { showAddPluginMenu (c); };
        addAndMakeVisible (addButtons[c]);

        columnInMeters[c].setLabel ("IN");
        columnOutMeters[c].setLabel ("OUT");
        addAndMakeVisible (columnInMeters[c]);
        addAndMakeVisible (columnOutMeters[c]);
    }

    masterButton.setFilledWhenOn (true);
    masterButton.setTooltip ("Turn the whole chain on/off");
    masterButton.onClick = [this] { engine.setMasterBypass (! engine.isMasterBypassed()); };
    addAndMakeVisible (masterButton);

    settingsButton.setTooltip ("Audio settings");
    settingsButton.onClick = [this] { showSettings(); };
    addAndMakeVisible (settingsButton);

    addAndMakeVisible (inputMeter);
    addAndMakeVisible (outputMeter);

    stereoModeButton.setRadioGroupId (4711);
    dualModeButton.setRadioGroupId (4711);
    stereoModeButton.setClickingTogglesState (true);
    dualModeButton.setClickingTogglesState (true);
    stereoModeButton.setTooltip ("Inputs 1+2 are one stereo signal with one chain");
    dualModeButton.setTooltip ("Input 1 and input 2 are separate mono signals, each with its own chain");
    stereoModeButton.onClick = [this] { if (stereoModeButton.getToggleState()) engine.setRoutingMode (RoutingMode::stereo); };
    dualModeButton.onClick   = [this] { if (dualModeButton.getToggleState())   engine.setRoutingMode (RoutingMode::dualMono); };
    addAndMakeVisible (stereoModeButton);
    addAndMakeVisible (dualModeButton);

    outputModeBox.addItem ("Separate outputs", 1);
    outputModeBox.addItem ("Merge A + B", 2);
    outputModeBox.setTooltip ("Separate: A goes to output 1, B to output 2.  Merge: A and B are mixed and sent to both outputs");
    outputModeBox.onChange = [this]
    {
        engine.setOutputMode (outputModeBox.getSelectedId() == 2 ? OutputMode::merged : OutputMode::separate);
    };
    addAndMakeVisible (outputModeBox);

    manageButton.setTooltip ("Scan for plugins and manage the plugin library");
    manageButton.onClick = [this] { showPluginManager(); };
    addAndMakeVisible (manageButton);

    engine.onSlotWillBeRemoved = [this] (int uid) { editorWindows.close (uid); };
    engine.addChangeListener (this);

    for (auto& list : chainLists)
        list->rebuild();

    shownMode = engine.getRoutingMode();
    updateModeControls();
    refreshStatus();
    setSize (shownMode == RoutingMode::dualMono ? 820 : 460, 640);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    engine.removeChangeListener (this);
    engine.onSlotWillBeRemoved = nullptr;
    editorWindows.closeAll();

    if (pluginManagerWindow != nullptr)
        delete pluginManagerWindow.getComponent();
    if (settingsWindow != nullptr)
        delete settingsWindow.getComponent();
}

void MainComponent::updateModeControls()
{
    const auto dual = engine.getRoutingMode() == RoutingMode::dualMono;

    stereoModeButton.setToggleState (! dual, dontSendNotification);
    dualModeButton.setToggleState (dual, dontSendNotification);
    outputModeBox.setSelectedId (engine.getOutputMode() == OutputMode::merged ? 2 : 1, dontSendNotification);
    outputModeBox.setVisible (dual);
    inputMeter.setVisible (! dual);
    outputMeter.setVisible (! dual);

    for (int c = 0; c < AudioEngine::numChains; ++c)
    {
        const auto active = c < engine.getNumActiveChains();
        chainViewports[c].setVisible (active);
        addButtons[c].setVisible (active);
        columnInMeters[c].setVisible (dual && active);
        columnOutMeters[c].setVisible (dual && active);
        addButtons[c].setButtonText (dual ? (c == 0 ? "Add plugin to A" : "Add plugin to B") : "Add plugin");
    }
}

void MainComponent::paint (Graphics& g)
{
    g.fillAll (C::background);

    auto area = getLocalBounds().reduced (20, 0);

    // Header
    auto header = area.removeFromTop (72).withTrimmedTop (18);
    header.removeFromRight (2 * 38 + 8);
    g.setColour (C::text);
    g.setFont (Theme::font (19.0f, true));
    g.drawText (engine.getRoutingMode() == RoutingMode::dualMono ? "Dual mono chains" : "Effect chain",
                header.removeFromTop (26), Justification::centredLeft);

    auto statusArea = header.removeFromTop (20);
    g.setColour (statusIsWarning ? C::warning : (engine.isMasterBypassed() ? C::textFaint : C::active));
    g.fillEllipse (statusArea.removeFromLeft (7).toFloat().withSizeKeepingCentre (7.0f, 7.0f));
    statusArea.removeFromLeft (8);
    g.setColour (statusIsWarning ? C::warning : C::textDim);
    g.setFont (Theme::font (12.5f));
    g.drawText (statusText, statusArea, Justification::centredLeft, true);

    // Meter panels: one for the stereo signal, or one per channel in dual-mono mode
    const auto drawPanel = [&g] (Rectangle<float> panel)
    {
        g.setColour (C::surface);
        g.fillRoundedRectangle (panel, Theme::radius);
        g.setColour (C::border);
        g.drawRoundedRectangle (panel.reduced (0.5f), Theme::radius, 1.0f);
    };

    if (engine.getRoutingMode() == RoutingMode::dualMono)
    {
        for (int c = 0; c < engine.getNumActiveChains(); ++c)
            drawPanel (columnMeterBounds[c].toFloat());
    }
    else
    {
        drawPanel (inputMeter.getBounds().getUnion (outputMeter.getBounds()).expanded (14, 10).toFloat());
    }

    // Column labels
    g.setFont (Theme::font (11.5f, true));

    for (int c = 0; c < engine.getNumActiveChains(); ++c)
    {
        auto label = columnLabelBounds[c];
        const auto n = engine.getNumSlots (c);

        g.setColour (C::textFaint);
        g.drawText (engine.getRoutingMode() == RoutingMode::dualMono
                        ? String::fromUTF8 (c == 0 ? "INPUT 1  \xe2\x86\x92  CHAIN A" : "INPUT 2  \xe2\x86\x92  CHAIN B")
                        : String ("SIGNAL CHAIN"),
                    label, Justification::centredLeft);

        if (n > 0)
            g.drawText (String (n) + (n == 1 ? " plugin" : " plugins"), label, Justification::centredRight);
    }

    // Footer separator
    g.setColour (C::border.withAlpha (0.6f));
    g.fillRect (0, getHeight() - 76, getWidth(), 1);
}

void MainComponent::resized()
{
    auto area = getLocalBounds().reduced (20, 0);
    const auto dual = engine.getRoutingMode() == RoutingMode::dualMono;

    auto header = area.removeFromTop (72).withTrimmedTop (18).removeFromTop (38);
    settingsButton.setBounds (header.removeFromRight (38));
    header.removeFromRight (8);
    masterButton.setBounds (header.removeFromRight (38));

    if (! dual)
    {
        area.removeFromTop (14);
        auto meters = area.removeFromTop (58).reduced (14, 10);
        inputMeter.setBounds (meters.removeFromTop (19));
        outputMeter.setBounds (meters.removeFromBottom (19));
    }

    // Mode row
    area.removeFromTop (12);
    auto modeRow = area.removeFromTop (34);
    stereoModeButton.setBounds (modeRow.removeFromLeft (84));
    modeRow.removeFromLeft (6);
    dualModeButton.setBounds (modeRow.removeFromLeft (100));
    manageButton.setBounds (modeRow.removeFromRight (96));
    modeRow.removeFromRight (10);
    if (dual)
        outputModeBox.setBounds (modeRow.removeFromRight (jmin (260, modeRow.getWidth() - 10)));

    // Columns
    area.removeFromTop (14);
    auto labelRow = area.removeFromTop (18);
    area.removeFromTop (10);

    auto footer = area.removeFromBottom (76).withSizeKeepingCentre (area.getWidth(), 42);
    area.removeFromBottom (12);

    const auto columns = engine.getNumActiveChains();
    const auto columnGap = 16;
    const auto columnW = (area.getWidth() - columnGap * (columns - 1)) / columns;

    for (int c = 0; c < AudioEngine::numChains; ++c)
    {
        if (c >= columns)
        {
            columnLabelBounds[c] = {};
            continue;
        }

        const auto x = area.getX() + c * (columnW + columnGap);
        columnLabelBounds[c] = labelRow.withX (x).withWidth (columnW);
        addButtons[c].setBounds (footer.withX (x).withWidth (columnW));

        auto column = area.withX (x).withWidth (columnW);

        if (dual)
        {
            auto panel = column.removeFromTop (58);
            columnMeterBounds[c] = panel;
            auto inner = panel.reduced (14, 10);
            columnInMeters[c].setBounds (inner.removeFromTop (19));
            columnOutMeters[c].setBounds (inner.removeFromBottom (19));
            column.removeFromTop (12);
        }
        chainViewports[c].setBounds (column.withTrimmedRight (-10)); // room for the scrollbar
        chainLists[c]->setSize (column.getWidth() - (chainViewports[c].canScrollVertically() ? 2 : 0), column.getHeight());
        chainLists[c]->updateSize();
    }
}

void MainComponent::changeListenerCallback (ChangeBroadcaster*)
{
    const auto mode = engine.getRoutingMode();

    if (mode != shownMode)
    {
        shownMode = mode;

        // Two columns need more room.
        if (mode == RoutingMode::dualMono)
            if (auto* top = getTopLevelComponent())
                if (top->getWidth() < 820)
                    top->setSize (820, top->getHeight());
    }

    updateModeControls();

    for (auto& list : chainLists)
        list->rebuild();

    refreshStatus();
    resized();
    repaint();
}

void MainComponent::timerCallback()
{
    if (engine.getRoutingMode() == RoutingMode::dualMono)
    {
        for (int c = 0; c < AudioEngine::numChains; ++c)
        {
            columnInMeters[c].pushPeak (engine.takeInputPeak (c));
            columnOutMeters[c].pushPeak (engine.takeOutputPeak (c));
        }
    }
    else
    {
        inputMeter.pushPeak (engine.takeInputPeak (0));
        outputMeter.pushPeak (engine.takeOutputPeak (0));
    }
}

void MainComponent::refreshStatus()
{
    masterButton.setToggleState (! engine.isMasterBypassed(), dontSendNotification);

    auto* device = engine.getDeviceManager().getCurrentAudioDevice();

    if (device == nullptr)
    {
        statusText = "No audio device - open settings";
        statusIsWarning = true;
        return;
    }

    statusIsWarning = false;
    const auto sr = device->getCurrentSampleRate();
    const auto bs = device->getCurrentBufferSizeSamples();
    const auto ms = [sr] (int samples) { return String ((double) samples * 1000.0 / sr, 1) + " ms"; };

    statusText = engine.isMasterBypassed() ? String::fromUTF8 ("Bypassed  \xc2\xb7  ") : String();
    statusText << String (sr / 1000.0, std::fmod (sr, 1000.0) < 0.5 ? 0 : 1) << String::fromUTF8 (" kHz  \xc2\xb7  ")
               << bs << " smp (" << ms (bs) << ")";

    if (engine.isExternalOutputEnabled())
    {
        const auto name = engine.getExternalOutputName();

        if (name.isEmpty())
        {
            statusText = "Pick the output device (virtual cable) in settings";
            statusIsWarning = true;
            return;
        }

        statusText << String::fromUTF8 ("  \xc2\xb7  out: ") << name;
    }

    if (const auto lat = engine.getChainLatencySamples(); lat > 0)
        statusText << String::fromUTF8 ("  \xc2\xb7  +") << ms (lat) << " plugins";
}

//==============================================================================
void MainComponent::openEditor (int uid)
{
    int chain = 0, index = 0;
    if (engine.findSlot (uid, chain, index))
        if (auto* slot = engine.getSlot (index, chain))
            editorWindows.show (*slot);
}

void MainComponent::showAddPluginMenu (int chain)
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

    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&addButtons[chain])
                                            .withMinimumWidth (addButtons[chain].getWidth())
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
        pluginManagerWindow = new PluginManagerWindow (engine);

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
    o.content.setOwned (new SettingsComponent (engine));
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
