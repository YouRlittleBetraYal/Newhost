#include "OutputsView.h"
#include "LevelMeter.h"
#include "MainComponent.h"

using namespace juce;
namespace C = Theme::Colours;

//==============================================================================
// OutputRow: one output (a virtual cable or the sound card) and what it plays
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

        volumeSlider.setSliderStyle (Slider::LinearHorizontal);
        volumeSlider.setTextBoxStyle (Slider::NoTextBox, true, 0, 0);
        volumeSlider.setRange (-60.0, 12.0, 0.1);
        volumeSlider.setDoubleClickReturnValue (true, 0.0);
        volumeSlider.setTooltip ("Output volume (double-click for 0 dB)");
        volumeSlider.setValue (route != nullptr ? AudioEngine::getRouteGainDb (*route) : 0.0, dontSendNotification);
        volumeSlider.onValueChange = [this]
        {
            owner.getEngine().setRouteGainDb (routeId, (float) volumeSlider.getValue());
            repaint (volumeLabel);
        };
        addAndMakeVisible (volumeSlider);

        for (auto* c : std::initializer_list<Component*> { &presetBox, &leftBox, &rightBox, &powerButton,
                                                           &removeButton, &deviceButton })
            addAndMakeVisible (c);

        deviceButton.setVisible (! isCard);
        leftBox.setVisible (expanded);
        rightBox.setVisible (expanded);
    }

    int getDesiredHeight() const noexcept   { return expanded ? 154 : 118; }

    void pushMeter()
    {
        if (auto* route = owner.getEngine().findRoute (routeId))
        {
            const auto db = Decibels::gainToDecibels (AudioEngine::takeRoutePeak (*route), -100.0f);
            level = db > level ? db : jmax (db, level - 0.9f);
            repaint (meterArea);
        }
    }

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

        if (const auto latency = engine.getRouteLatencyMs (*route); latency > 0.0)
            title << String::fromUTF8 ("  \xc2\xb7  ~") << String (latency, latency < 10.0 ? 1 : 0) << " ms";

        g.setColour (colour);
        g.setFont (Theme::font (14.0f, true));
        g.drawText (title, titleArea, Justification::centredLeft, true);

        g.setColour (C::textDim);
        g.setFont (Theme::font (12.5f));
        g.drawText ("Plays", playsLabel, Justification::centredLeft);
        g.drawText ("Volume", volumeText, Justification::centredLeft);

        const auto vol = (float) volumeSlider.getValue();
        g.drawText (formatDb (vol), volumeLabel, Justification::centredRight);

        // Level of what is actually sent out
        auto track = meterArea.toFloat().withSizeKeepingCentre ((float) meterArea.getWidth(), 4.0f);
        g.setColour (C::surfaceHigh);
        g.fillRoundedRectangle (track, 2.0f);
        const auto proportion = jlimit (0.0f, 1.0f, (level + 60.0f) / 66.0f);

        if (on && proportion > 0.0f)
        {
            g.setColour (level > -3.0f ? C::danger : level > -12.0f ? C::warning : C::active);
            g.fillRoundedRectangle (track.withWidth (track.getWidth() * proportion), 2.0f);
        }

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

        area.removeFromTop (8);
        auto vol = area.removeFromTop (24);
        volumeText = vol.removeFromLeft (52);
        volumeLabel = vol.removeFromRight (60);
        volumeSlider.setBounds (vol);

        area.removeFromTop (4);
        meterArea = area.removeFromTop (6);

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
    Slider volumeSlider;
    float level = -100.0f;
    Rectangle<int> titleArea, playsLabel, labelL, labelR, volumeText, volumeLabel, meterArea;
};

//==============================================================================
// OutputsPanel
//==============================================================================
OutputsPanel::OutputsPanel (MainComponent& o) : owner (o)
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

OutputsPanel::~OutputsPanel() = default;

void OutputsPanel::rebuild()
{
    rows.clear();
    auto& engine = owner.getEngine();

    for (int i = 0; i < engine.getNumRoutes(); ++i)
    {
        if (auto* r = engine.getRoute (i))
        {
            auto* row = rows.add (new OutputRow (owner, r->id));
            row->onHeightChanged = [this] { layoutRows(); };
            rowsHolder.addAndMakeVisible (row);
        }
    }

    layoutRows();
    repaint();
}

void OutputsPanel::pushMeters()
{
    for (auto* row : rows)
        row->pushMeter();
}

void OutputsPanel::paint (Graphics& g)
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

void OutputsPanel::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop (headerHeight).withTrimmedBottom (8);
    addButton.setBounds (header.removeFromRight (120).withHeight (32));
    viewport.setBounds (area);
    layoutRows();
}

void OutputsPanel::layoutRows()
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

void OutputsPanel::showAddMenu()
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
