#include "ChainView.h"

using namespace juce;
namespace C = Theme::Colours;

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
// ChainColumn
//==============================================================================
ChainColumn::ChainColumn (MainComponent& o, int chainIndex)
    : owner (o), chain (chainIndex), list (std::make_unique<ChainList> (o, chainIndex))
{
    inMeter.setLabel ("IN");
    outMeter.setLabel ("OUT");
    addAndMakeVisible (inMeter);
    addAndMakeVisible (outMeter);

    viewport.setViewedComponent (list.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    muteButton.setClickingTogglesState (true);
    muteButton.setColour (TextButton::buttonOnColourId, C::danger);
    muteButton.setColour (TextButton::textColourOnId, juce::Colours::white);
    muteButton.setTooltip ("Mute this input");
    muteButton.onClick = [this] { owner.getEngine().setInputMuted (chain, muteButton.getToggleState()); };
    addAndMakeVisible (muteButton);

    gainSlider.setSliderStyle (Slider::LinearHorizontal);
    gainSlider.setTextBoxStyle (Slider::NoTextBox, true, 0, 0);
    gainSlider.setRange (-60.0, 12.0, 0.1);
    gainSlider.setDoubleClickReturnValue (true, 0.0);
    gainSlider.setTooltip ("Input level before the plugins (double-click for 0 dB)");
    gainSlider.onValueChange = [this]
    {
        owner.getEngine().setInputGainDb (chain, (float) gainSlider.getValue());
        repaint (gainLabelArea);
    };
    addAndMakeVisible (gainSlider);

    addButton.setButtonText ("Add plugin");
    addButton.setColour (TextButton::buttonColourId, C::accent);
    addButton.setColour (TextButton::textColourOffId, juce::Colours::white);
    addButton.onClick = [this] { owner.showAddPluginMenu (chain, &addButton); };
    addAndMakeVisible (addButton);
}

ChainColumn::~ChainColumn() = default;

void ChainColumn::updateControls()
{
    auto& engine = owner.getEngine();
    muteButton.setToggleState (engine.isInputMuted (chain), dontSendNotification);
    gainSlider.setValue (engine.getInputGainDb (chain), dontSendNotification);
}

void ChainColumn::refresh()
{
    updateControls();
    list->rebuild();
    resized();
    repaint();
}

void ChainColumn::pushMeters()
{
    auto& engine = owner.getEngine();
    inMeter.pushPeak (engine.takeInputPeak (chain));
    outMeter.pushPeak (engine.takeOutputPeak (chain));
}

void ChainColumn::paint (Graphics& g)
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

    const auto db = (float) gainSlider.getValue();
    g.setColour (C::textDim);
    g.setFont (Theme::font (11.5f));
    g.drawText (db <= -60.0f ? String ("-inf") : String (db, 1) + " dB", gainLabelArea, Justification::centredRight);
    g.setColour (C::border);
    g.drawRoundedRectangle (meterPanel.toFloat().reduced (0.5f), Theme::radius, 1.0f);
}

void ChainColumn::resized()
{
    auto area = getLocalBounds();
    area.removeFromTop (18 + 8);

    meterPanel = area.removeFromTop (92);
    auto inner = meterPanel.reduced (14, 10);
    inMeter.setBounds (inner.removeFromTop (19));
    outMeter.setBounds (inner.removeFromTop (19));
    inner.removeFromTop (6);
    muteButton.setBounds (inner.removeFromLeft (28));
    inner.removeFromLeft (8);
    gainLabelArea = inner.removeFromRight (56);
    gainSlider.setBounds (inner);
    area.removeFromTop (12);

    addButton.setBounds (area.removeFromBottom (42));
    area.removeFromBottom (12);

    viewport.setBounds (area);
    list->setSize (viewport.getMaximumVisibleWidth(), area.getHeight());
    list->updateSize();
}

//==============================================================================
// ColumnsHolder
//==============================================================================
ColumnsHolder::ColumnsHolder (MainComponent& o)
{
    for (int c = 0; c < AudioEngine::maxChains; ++c)
    {
        columns[c] = std::make_unique<ChainColumn> (o, c);
        addChildComponent (*columns[c]);
    }
}

ColumnsHolder::~ColumnsHolder() = default;

void ColumnsHolder::refreshAll (int active)
{
    for (int c = 0; c < AudioEngine::maxChains; ++c)
    {
        columns[c]->setVisible (c < active);

        if (c < active)
            columns[c]->refresh();
    }
}

void ColumnsHolder::layoutFor (int active, int columnWidth, int height)
{
    const auto gap = 16;
    setSize (active * columnWidth + (active - 1) * gap, height);

    for (int c = 0; c < AudioEngine::maxChains; ++c)
        columns[c]->setBounds (c * (columnWidth + gap), 0, columnWidth, height);
}

void ColumnsHolder::pushMeters (int active)
{
    for (int c = 0; c < active; ++c)
        columns[c]->pushMeters();
}
