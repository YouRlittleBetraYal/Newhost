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

        for (auto* c : std::initializer_list<Component*> { &inputSelector, &closeToTray, &startMinimised })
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
        g.drawText ("BEHAVIOUR", 24, behaviourHeaderY, 300, 20, Justification::centredLeft);

        g.setColour (C::border);
        g.fillRect (24, behaviourHeaderY - 10, getWidth() - 48, 1);
    }

    void resized() override
    {
        const auto x = 12, w = getWidth() - 24;
        auto y = 16;

        inputHeaderY = y;
        y += 26;
        inputSelector.setBounds (x, y, w, 380);
        y += 380 + 22;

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
    ToggleButton closeToTray { "Keep running in the tray when the window is closed" };
    ToggleButton startMinimised { "Start hidden in the tray" };
    int inputHeaderY = 0, behaviourHeaderY = 0, requiredHeight = 600;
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

//==============================================================================
// One column: the chain of an input (or of a pair of inputs)
//==============================================================================
class ChainColumn : public Component
{
public:
    ChainColumn (MainComponent& o, int chainIndex) : owner (o), chain (chainIndex), list (o, chainIndex)
    {
        inMeter.setLabel ("IN");
        outMeter.setLabel ("OUT");
        addAndMakeVisible (inMeter);
        addAndMakeVisible (outMeter);

        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        addAndMakeVisible (viewport);

        addButton.setButtonText ("Add plugin");
        addButton.setColour (TextButton::buttonColourId, C::accent);
        addButton.setColour (TextButton::textColourOffId, juce::Colours::white);
        addButton.onClick = [this] { owner.showAddPluginMenu (chain, &addButton); };
        addAndMakeVisible (addButton);
    }

    void refresh()
    {
        list.rebuild();
        resized();
        repaint();
    }

    void pushMeters()
    {
        auto& engine = owner.getEngine();
        inMeter.pushPeak (engine.takeInputPeak (chain));
        outMeter.pushPeak (engine.takeOutputPeak (chain));
    }

    void paint (Graphics& g) override
    {
        auto& engine = owner.getEngine();
        const auto inputs = engine.getNumInputChannels();
        String title;

        if (engine.getRoutingMode() == RoutingMode::split)
            title = String::fromUTF8 ("INPUT ") + String (chain + 1) + String::fromUTF8 ("  \xe2\x86\x92  CHAIN");
        else if (2 * chain + 1 < inputs)
            title = "INPUTS " + String (2 * chain + 1) + " + " + String (2 * chain + 2) + "  (STEREO)";
        else
            title = "INPUT " + String (2 * chain + 1) + "  (MONO)";

        auto label = getLocalBounds().removeFromTop (18);
        g.setColour (C::textFaint);
        g.setFont (Theme::font (11.5f, true));
        g.drawText (title, label, Justification::centredLeft);

        const auto n = engine.getNumSlots (chain);
        if (n > 0)
            g.drawText (String (n) + (n == 1 ? " plugin" : " plugins"), label, Justification::centredRight);

        g.setColour (C::surface);
        g.fillRoundedRectangle (meterPanel.toFloat(), Theme::radius);
        g.setColour (C::border);
        g.drawRoundedRectangle (meterPanel.toFloat().reduced (0.5f), Theme::radius, 1.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        area.removeFromTop (18 + 8);

        meterPanel = area.removeFromTop (58);
        auto inner = meterPanel.reduced (14, 10);
        inMeter.setBounds (inner.removeFromTop (19));
        outMeter.setBounds (inner.removeFromBottom (19));
        area.removeFromTop (12);

        addButton.setBounds (area.removeFromBottom (42));
        area.removeFromBottom (12);

        viewport.setBounds (area);
        list.setSize (viewport.getMaximumVisibleWidth(), area.getHeight());
        list.updateSize();
    }

private:
    MainComponent& owner;
    int chain;
    ChainList list;
    Viewport viewport;
    TextButton addButton;
    LevelMeter inMeter, outMeter;
    Rectangle<int> meterPanel;
};

//==============================================================================
class ColumnsHolder : public Component
{
public:
    explicit ColumnsHolder (MainComponent& o)
    {
        for (int c = 0; c < AudioEngine::maxChains; ++c)
        {
            columns[c] = std::make_unique<ChainColumn> (o, c);
            addChildComponent (*columns[c]);
        }
    }

    void refreshAll (int active)
    {
        for (int c = 0; c < AudioEngine::maxChains; ++c)
        {
            columns[c]->setVisible (c < active);

            if (c < active)
                columns[c]->refresh();
        }
    }

    void layoutFor (int active, int columnWidth, int height)
    {
        const auto gap = 16;
        setSize (active * columnWidth + (active - 1) * gap, height);

        for (int c = 0; c < AudioEngine::maxChains; ++c)
            columns[c]->setBounds (c * (columnWidth + gap), 0, columnWidth, height);
    }

    void pushMeters (int active)
    {
        for (int c = 0; c < active; ++c)
            columns[c]->pushMeters();
    }

private:
    std::unique_ptr<ChainColumn> columns[AudioEngine::maxChains];
};

//==============================================================================
// Outputs
//==============================================================================
class OutputRow : public Component
{
public:
    std::function<void()> onHeightChanged;

    OutputRow (MainComponent& o, int id) : owner (o), routeId (id)
    {
        auto* route = owner.getEngine().findRoute (routeId);
        const auto isCard = route != nullptr && route->isCard;
        const auto l = route != nullptr ? route->sourceLeft.load()  : OutputRoute::sourceSilence;
        const auto r = route != nullptr ? route->sourceRight.load() : OutputRoute::sourceSilence;

        expanded = presetFor (l, r) == customId;
        fillPresets (l, r);
        fillSource (leftBox, l);
        fillSource (rightBox, r);

        presetBox.onChange = [this] { presetChosen(); };
        leftBox.onChange   = [this] { sourceChosen (true,  leftBox); };
        rightBox.onChange  = [this] { sourceChosen (false, rightBox); };

        powerButton.setClickingTogglesState (false);
        powerButton.setFilledWhenOn (true);
        powerButton.setToggleState (route != nullptr && route->enabled.load(), dontSendNotification);
        powerButton.setTooltip ("Output on/off");
        powerButton.onClick = [this]
        {
            auto& engine = owner.getEngine();

            if (auto* rt = engine.findRoute (routeId))
            {
                const auto on = ! rt->enabled.load();
                engine.setRouteEnabled (routeId, on);
                powerButton.setToggleState (on, dontSendNotification);
                repaint();
            }
        };

        removeButton.setTooltip ("Remove this output");
        removeButton.setHoverColour (C::danger);
        removeButton.onClick = [safe = SafePointer<MainComponent> (&owner), id = routeId]
        {
            MessageManager::callAsync ([safe, id] { if (safe != nullptr) safe->removeRoute (id); });
        };

        deviceButton.setButtonText ("Choose device");
        deviceButton.setTooltip ("Choose the device (for example a virtual cable)");
        deviceButton.onClick = [this] { owner.showRouteDeviceDialog (routeId); };

        presetBox.setTooltip ("What this output plays");

        for (auto* c : std::initializer_list<Component*> { &presetBox, &leftBox, &rightBox, &powerButton,
                                                           &removeButton, &deviceButton })
            addAndMakeVisible (c);

        deviceButton.setVisible (! isCard);
        leftBox.setVisible (expanded);
        rightBox.setVisible (expanded);
    }

    int getDesiredHeight() const noexcept   { return expanded ? 118 : 82; }

    void paint (Graphics& g) override
    {
        auto& engine = owner.getEngine();
        auto* route = engine.findRoute (routeId);
        auto bounds = getLocalBounds().toFloat().reduced (0.5f);

        g.setColour (C::surface);
        g.fillRoundedRectangle (bounds, Theme::radius);
        g.setColour (C::border);
        g.drawRoundedRectangle (bounds, Theme::radius, 1.0f);

        if (route == nullptr)
            return;

        const auto on = route->enabled.load();
        const auto name = engine.getRouteDeviceName (*route);

        String title;
        auto colour = on ? C::text : C::textDim;

        if (route->isCard)
        {
            title = name.isNotEmpty() ? "Back to sound card  (" + name + ")" : String ("Back to sound card");
        }
        else if (name.isEmpty())
        {
            title = "No device chosen yet";
            colour = C::warning;
        }
        else
        {
            title = name;
        }

        g.setColour (colour);
        g.setFont (Theme::font (14.0f, true));
        g.drawText (title, titleArea, Justification::centredLeft, true);

        g.setColour (C::textDim);
        g.setFont (Theme::font (12.5f));
        g.drawText ("Plays", playsLabel, Justification::centredLeft);

        if (expanded)
        {
            g.setColour (C::textFaint);
            g.setFont (Theme::font (12.0f, true));
            g.drawText ("Left", labelL, Justification::centredLeft);
            g.drawText ("Right", labelR, Justification::centredLeft);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (12, 8);
        auto top = area.removeFromTop (32);

        powerButton.setBounds (top.removeFromLeft (32));
        top.removeFromLeft (8);
        removeButton.setBounds (top.removeFromRight (32));
        top.removeFromRight (6);

        if (deviceButton.isVisible())
        {
            deviceButton.setBounds (top.removeFromRight (112).reduced (0, 2));
            top.removeFromRight (8);
        }

        titleArea = top;

        area.removeFromTop (8);
        auto line = area.removeFromTop (30);
        playsLabel = line.removeFromLeft (44);
        presetBox.setBounds (line);

        if (expanded)
        {
            area.removeFromTop (8);
            auto sides = area.removeFromTop (28);
            const auto half = (sides.getWidth() - 16) / 2;
            auto left = sides.removeFromLeft (half);
            sides.removeFromLeft (16);
            labelL = left.removeFromLeft (40);
            labelR = sides.removeFromLeft (40);
            leftBox.setBounds (left);
            rightBox.setBounds (sides);
        }
    }

private:
    static constexpr int silenceId = 1, mixId = 2, customId = 3, monoBase = 100, pairBase = 200;

    int presetFor (int l, int r) const
    {
        const auto inputs = owner.getEngine().getNumInputChannels();

        if (l == r)
        {
            if (l == OutputRoute::sourceSilence) return silenceId;
            if (l == OutputRoute::sourceMix)     return mixId;
            if (l >= 0 && l < inputs)            return monoBase + l;
        }
        else if (l >= 0 && r == l + 1 && l % 2 == 0 && r < inputs)
        {
            return pairBase + l / 2;
        }

        return customId;
    }

    void fillPresets (int l, int r)
    {
        const auto inputs = owner.getEngine().getNumInputChannels();

        presetBox.clear (dontSendNotification);

        for (int k = 0; k < inputs; ++k)
            presetBox.addItem ("Input " + String (k + 1) + "  (both sides)", monoBase + k);

        for (int k = 0; 2 * k + 1 < inputs; ++k)
            presetBox.addItem ("Stereo: input " + String (2 * k + 1) + " left, input " + String (2 * k + 2) + " right", pairBase + k);

        presetBox.addItem ("Mix of all inputs", mixId);
        presetBox.addItem ("Silence", silenceId);
        presetBox.addSeparator();
        presetBox.addItem ("Custom: left and right separately...", customId);
        presetBox.setSelectedId (presetFor (l, r), dontSendNotification);
    }

    void fillSource (ComboBox& box, int source)
    {
        box.clear (dontSendNotification);
        box.addItem ("Silence", 1);
        box.addItem ("Mix of all inputs", 2);
        box.addSeparator();

        const auto inputs = owner.getEngine().getNumInputChannels();
        const auto count = jmax (inputs, source + 1);

        for (int k = 0; k < count; ++k)
        {
            box.addItem ("Input " + String (k + 1), 10 + k);
            if (k >= inputs)
                box.setItemEnabled (10 + k, false);
        }

        box.setSelectedId (source == OutputRoute::sourceSilence ? 1 : source == OutputRoute::sourceMix ? 2 : 10 + source,
                           dontSendNotification);
    }

    void applyPair (int l, int r)
    {
        auto& engine = owner.getEngine();
        engine.setRouteSource (routeId, true, l);
        engine.setRouteSource (routeId, false, r);
        fillSource (leftBox, l);
        fillSource (rightBox, r);
    }

    void setExpanded (bool shouldExpand)
    {
        if (expanded == shouldExpand)
            return;

        expanded = shouldExpand;
        leftBox.setVisible (expanded);
        rightBox.setVisible (expanded);

        if (onHeightChanged)
            onHeightChanged();
    }

    void presetChosen()
    {
        const auto id = presetBox.getSelectedId();

        if (id == customId)  { setExpanded (true);  return; }

        if      (id == silenceId) applyPair (OutputRoute::sourceSilence, OutputRoute::sourceSilence);
        else if (id == mixId)     applyPair (OutputRoute::sourceMix, OutputRoute::sourceMix);
        else if (id >= pairBase)  applyPair (2 * (id - pairBase), 2 * (id - pairBase) + 1);
        else                      applyPair (id - monoBase, id - monoBase);

        setExpanded (false);
    }

    void sourceChosen (bool left, ComboBox& box)
    {
        const auto id = box.getSelectedId();
        const auto source = id == 1 ? OutputRoute::sourceSilence
                          : id == 2 ? OutputRoute::sourceMix
                                    : id - 10;
        owner.getEngine().setRouteSource (routeId, left, source);
    }

    MainComponent& owner;
    int routeId;
    bool expanded = false;
    ComboBox presetBox, leftBox, rightBox;
    Theme::IconButton powerButton { "enabled", Theme::Icons::power() };
    Theme::IconButton removeButton { "remove", Theme::Icons::cross() };
    TextButton deviceButton;
    Rectangle<int> titleArea, playsLabel, labelL, labelR;
};

class OutputsPanel : public Component
{
public:
    static constexpr int headerHeight = 48;

    explicit OutputsPanel (MainComponent& o) : owner (o)
    {
        addButton.setButtonText ("+ Add output");
        addButton.setColour (TextButton::buttonColourId, C::accent);
        addButton.setColour (TextButton::textColourOffId, juce::Colours::white);
        addButton.setTooltip ("Send the processed audio to a virtual cable, another device or the sound card");
        addButton.onClick = [this] { showAddMenu(); };
        addAndMakeVisible (addButton);

        viewport.setViewedComponent (&rowsHolder, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        addAndMakeVisible (viewport);
    }

    void rebuild()
    {
        rows.clear();
        auto& engine = owner.getEngine();

        for (int i = 0; i < engine.getNumRoutes(); ++i)
            if (auto* r = engine.getRoute (i))
            {
                auto* row = rows.add (new OutputRow (owner, r->id));
                row->onHeightChanged = [this] { layoutRows(); };
                rowsHolder.addAndMakeVisible (row);
            }

        layoutRows();
        repaint();
    }

    void paint (Graphics& g) override
    {
        g.setColour (C::textFaint);
        g.setFont (Theme::font (11.5f, true));
        g.drawText ("OUTPUTS", 0, 0, 200, 22, Justification::centredLeft);
        g.setColour (C::textDim);
        g.setFont (Theme::font (12.0f));
        g.drawText ("Where the processed sound goes: a virtual cable, another device or back to the sound card",
                    0, 22, getWidth() - 130, 18, Justification::centredLeft, true);

        if (rows.isEmpty())
        {
            g.setColour (C::textDim);
            g.setFont (Theme::font (13.0f));
            g.drawFittedText ("No outputs yet. Press \"+ Add output\" to send audio to a virtual cable or the sound card.",
                              getLocalBounds().withTrimmedTop (headerHeight).reduced (16, 0),
                              Justification::centred, 3);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto header = area.removeFromTop (headerHeight).withTrimmedBottom (8);
        addButton.setBounds (header.removeFromRight (120).withHeight (32));
        viewport.setBounds (area);
        layoutRows();
    }

private:
    void layoutRows()
    {
        const auto w = viewport.getMaximumVisibleWidth();
        auto y = 0;

        for (auto* row : rows)
        {
            const auto h = row->getDesiredHeight();
            row->setBounds (0, y, w, h);
            y += h + 8;
        }

        rowsHolder.setSize (w, jmax (viewport.getHeight(), y));
    }

    void showAddMenu()
    {
        auto& engine = owner.getEngine();

        PopupMenu m;
        m.addItem (1, "Virtual cable or other device...");
        m.addItem (2, "Back to the sound card", ! engine.hasCardRoute());

        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&addButton).withMinimumWidth (240)
                                             .withPreferredPopupDirection (PopupMenu::Options::PopupDirection::upwards),
            [safe = SafePointer<OutputsPanel> (this)] (int result)
            {
                if (safe == nullptr || result == 0)
                    return;

                auto& e = safe->owner.getEngine();

                if (result == 1)
                {
                    const auto id = e.addDeviceRoute().id;
                    safe->owner.showRouteDeviceDialog (id);
                }
                else
                {
                    e.addCardRoute();
                }
            });
    }

    MainComponent& owner;
    TextButton addButton;
    Viewport viewport;
    Component rowsHolder;
    OwnedArray<OutputRow> rows;
};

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

    manageButton.setTooltip ("Scan for plugins and manage the plugin library");
    manageButton.onClick = [this] { showPluginManager(); };
    addAndMakeVisible (manageButton);

    engine.onSlotWillBeRemoved = [this] (int uid) { editorWindows.close (uid); };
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

    area.removeFromBottom (16);
    outputsPanel->setBounds (area.removeFromBottom (270));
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
