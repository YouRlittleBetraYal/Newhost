#include "Theme.h"
#include <BinaryData.h>

namespace Theme
{
using namespace juce;

//==============================================================================
static Typeface::Ptr regularTypeface()
{
    static Typeface::Ptr tf = Typeface::createSystemTypefaceFor (BinaryData::InterRegular_ttf,
                                                                 (size_t) BinaryData::InterRegular_ttfSize);
    return tf;
}

static Typeface::Ptr boldTypeface()
{
    static Typeface::Ptr tf = Typeface::createSystemTypefaceFor (BinaryData::InterSemiBold_ttf,
                                                                 (size_t) BinaryData::InterSemiBold_ttfSize);
    return tf;
}

Font font (float height, bool bold)
{
    auto tf = bold ? boldTypeface() : regularTypeface();

    if (tf == nullptr)
        return Font (FontOptions (height, bold ? Font::bold : Font::plain));

    return Font (FontOptions (tf).withHeight (height));
}

//==============================================================================
namespace Icons
{
    static Path stroked (const Path& p, float thickness = 2.0f)
    {
        Path out;
        PathStrokeType (thickness, PathStrokeType::curved, PathStrokeType::rounded).createStrokedPath (out, p);
        // Keep a consistent 24x24 frame so every icon scales identically.
        out.addRectangle (0.0f, 0.0f, 0.001f, 0.001f);
        out.addRectangle (23.999f, 23.999f, 0.001f, 0.001f);
        return out;
    }

    Path power()
    {
        Path p;
        p.addCentredArc (12.0f, 13.0f, 7.5f, 7.5f, 0.0f,
                         MathConstants<float>::pi * 0.22f, MathConstants<float>::pi * 1.78f, true);
        p.startNewSubPath (12.0f, 3.5f);
        p.lineTo (12.0f, 11.5f);
        return stroked (p);
    }

    Path plus()
    {
        Path p;
        p.startNewSubPath (12.0f, 5.0f);  p.lineTo (12.0f, 19.0f);
        p.startNewSubPath (5.0f, 12.0f);  p.lineTo (19.0f, 12.0f);
        return stroked (p);
    }

    Path cross()
    {
        Path p;
        p.startNewSubPath (6.5f, 6.5f);   p.lineTo (17.5f, 17.5f);
        p.startNewSubPath (17.5f, 6.5f);  p.lineTo (6.5f, 17.5f);
        return stroked (p);
    }

    Path gear()
    {
        Path p;
        p.addEllipse (12.0f - 6.0f, 12.0f - 6.0f, 12.0f, 12.0f);
        p.addEllipse (12.0f - 2.4f, 12.0f - 2.4f, 4.8f, 4.8f);

        Path out = stroked (p, 1.9f);

        for (int i = 0; i < 8; ++i)
        {
            const auto angle = MathConstants<float>::twoPi * (float) i / 8.0f;
            Path tooth;
            tooth.addRoundedRectangle (-1.6f, -10.2f, 3.2f, 3.6f, 0.8f);
            tooth.applyTransform (AffineTransform::rotation (angle).translated (12.0f, 12.0f));
            out.addPath (tooth);
        }
        return out;
    }

    Path sliders()
    {
        Path lines;
        for (auto y : { 6.0f, 12.0f, 18.0f })
        {
            lines.startNewSubPath (4.0f, y);
            lines.lineTo (20.0f, y);
        }
        Path out = stroked (lines, 1.8f);
        out.addEllipse (14.5f - 2.6f, 6.0f - 2.6f, 5.2f, 5.2f);
        out.addEllipse (8.0f - 2.6f, 12.0f - 2.6f, 5.2f, 5.2f);
        out.addEllipse (16.0f - 2.6f, 18.0f - 2.6f, 5.2f, 5.2f);
        out.setUsingNonZeroWinding (true);
        return out;
    }

    Path grip()
    {
        Path p;
        for (auto x : { 9.0f, 15.0f })
            for (auto y : { 6.0f, 12.0f, 18.0f })
                p.addEllipse (x - 1.6f, y - 1.6f, 3.2f, 3.2f);
        p.addRectangle (0.0f, 0.0f, 0.001f, 0.001f);
        p.addRectangle (23.999f, 23.999f, 0.001f, 0.001f);
        return p;
    }

    Path search()
    {
        Path p;
        p.addEllipse (4.5f, 4.5f, 12.0f, 12.0f);
        p.startNewSubPath (15.0f, 15.0f);
        p.lineTo (20.0f, 20.0f);
        return stroked (p);
    }

    Path minimise()
    {
        Path p;
        p.startNewSubPath (6.0f, 12.0f);
        p.lineTo (18.0f, 12.0f);
        return stroked (p, 1.5f);
    }
}

//==============================================================================
void drawLogo (Graphics& g, Rectangle<float> area, Colour background, Colour foreground)
{
    area = area.withSizeKeepingCentre (jmin (area.getWidth(), area.getHeight()),
                                       jmin (area.getWidth(), area.getHeight()));
    const auto size = area.getWidth();

    g.setGradientFill (ColourGradient (background.brighter (0.25f), area.getTopLeft(),
                                       background.darker (0.2f), area.getBottomRight(), false));
    g.fillRoundedRectangle (area, size * 0.26f);

    // Three "level" bars – reads as audio at any size.
    const float heights[] = { 0.38f, 0.66f, 0.48f };
    const auto barW = size * 0.13f;
    const auto gap = size * 0.085f;
    const auto totalW = barW * 3.0f + gap * 2.0f;
    auto x = area.getCentreX() - totalW * 0.5f;

    g.setColour (foreground);
    for (auto h : heights)
    {
        const auto barH = size * h;
        g.fillRoundedRectangle (x, area.getCentreY() - barH * 0.5f, barW, barH, barW * 0.5f);
        x += barW + gap;
    }
}

Image createTrayIcon (int size)
{
    Image img (Image::ARGB, size, size, true);
    Graphics g (img);
    drawLogo (g, img.getBounds().toFloat().reduced ((float) size * 0.04f), Colours::accent, juce::Colours::white);
    return img;
}

//==============================================================================
namespace
{
    class TitleBarButton : public Button
    {
    public:
        explicit TitleBarButton (int buttonType)
            : Button (buttonType == DocumentWindow::closeButton ? "close"
                      : buttonType == DocumentWindow::minimiseButton ? "minimise" : "maximise"),
              type (buttonType)
        {
            setWantsKeyboardFocus (false);
        }

        void paintButton (Graphics& g, bool highlighted, bool down) override
        {
            auto bounds = getLocalBounds().toFloat();

            if (highlighted || down)
            {
                g.setColour (type == DocumentWindow::closeButton ? Colours::danger.withAlpha (down ? 0.75f : 0.9f)
                                                                 : Colours::surfaceHigh);
                g.fillRect (bounds);
            }

            g.setColour (highlighted && type == DocumentWindow::closeButton ? juce::Colours::white : Colours::textDim);
            auto icon = bounds.withSizeKeepingCentre (14.0f, 14.0f);

            if (type == DocumentWindow::closeButton)
            {
                g.drawLine ({ icon.getTopLeft(), icon.getBottomRight() }, 1.3f);
                g.drawLine ({ icon.getTopRight(), icon.getBottomLeft() }, 1.3f);
            }
            else if (type == DocumentWindow::minimiseButton)
            {
                g.drawHorizontalLine ((int) icon.getCentreY(), icon.getX(), icon.getRight());
            }
            else
            {
                g.drawRoundedRectangle (icon.reduced (1.0f), 2.0f, 1.2f);
            }
        }

    private:
        int type;
    };
}

//==============================================================================
LookAndFeel::LookAndFeel()
    : LookAndFeel_V4 (LookAndFeel_V4::ColourScheme (Colours::background,   // windowBackground
                                                    Colours::surface,      // widgetBackground
                                                    Colours::surface,      // menuBackground
                                                    Colours::border,       // outline
                                                    Colours::text,         // defaultText
                                                    Colours::surfaceHigh,  // defaultFill
                                                    juce::Colours::white,  // highlightedText
                                                    Colours::accentDim,    // highlightedFill
                                                    Colours::text))        // menuText
{
    setColour (ResizableWindow::backgroundColourId, Colours::background);
    setColour (DocumentWindow::textColourId, Colours::text);

    setColour (TextButton::buttonColourId, Colours::surfaceHigh);
    setColour (TextButton::buttonOnColourId, Colours::accent);
    setColour (TextButton::textColourOffId, Colours::text);
    setColour (TextButton::textColourOnId, juce::Colours::white);

    setColour (ComboBox::backgroundColourId, Colours::surfaceHigh);
    setColour (ComboBox::outlineColourId, Colours::border);
    setColour (ComboBox::textColourId, Colours::text);
    setColour (ComboBox::arrowColourId, Colours::textDim);

    setColour (PopupMenu::backgroundColourId, Colours::surface);
    setColour (PopupMenu::textColourId, Colours::text);
    setColour (PopupMenu::highlightedBackgroundColourId, Colours::accentDim);
    setColour (PopupMenu::highlightedTextColourId, juce::Colours::white);
    setColour (PopupMenu::headerTextColourId, Colours::textDim);

    setColour (Label::textColourId, Colours::text);
    setColour (ToggleButton::textColourId, Colours::text);
    setColour (ToggleButton::tickColourId, juce::Colours::white);

    setColour (ListBox::backgroundColourId, Colours::surface);
    setColour (ListBox::outlineColourId, Colours::border);
    setColour (ListBox::textColourId, Colours::text);

    setColour (TextEditor::backgroundColourId, Colours::surfaceHigh);
    setColour (TextEditor::outlineColourId, Colours::border);
    setColour (TextEditor::focusedOutlineColourId, Colours::accent);
    setColour (TextEditor::textColourId, Colours::text);
    setColour (TextEditor::highlightColourId, Colours::accentDim);
    setColour (CaretComponent::caretColourId, Colours::accent);

    setColour (ScrollBar::thumbColourId, Colours::border);
    setColour (Slider::thumbColourId, Colours::accent);
    setColour (Slider::trackColourId, Colours::accent);
    setColour (Slider::backgroundColourId, Colours::surfaceHigh);

    setColour (TableHeaderComponent::backgroundColourId, Colours::surfaceHigh);
    setColour (TableHeaderComponent::textColourId, Colours::textDim);
    setColour (TableHeaderComponent::outlineColourId, Colours::border);
    setColour (TableHeaderComponent::highlightColourId, Colours::surfaceHover);

    setColour (AlertWindow::backgroundColourId, Colours::surface);
    setColour (AlertWindow::textColourId, Colours::text);
    setColour (AlertWindow::outlineColourId, Colours::border);

    setColour (ProgressBar::backgroundColourId, Colours::surfaceHigh);
    setColour (ProgressBar::foregroundColourId, Colours::accent);

    setColour (TooltipWindow::backgroundColourId, Colours::surfaceHigh);
    setColour (TooltipWindow::textColourId, Colours::text);
    setColour (TooltipWindow::outlineColourId, Colours::border);

    setColour (GroupComponent::outlineColourId, Colours::border);
    setColour (GroupComponent::textColourId, Colours::textDim);

    setColour (DirectoryContentsDisplayComponent::highlightColourId, Colours::accentDim);
    setColour (DirectoryContentsDisplayComponent::textColourId, Colours::text);
    setColour (FileSearchPathListComponent::backgroundColourId, Colours::surface);

    if (auto tf = regularTypeface())
        setDefaultSansSerifTypeface (tf);
}

Font LookAndFeel::getTextButtonFont (TextButton&, int buttonHeight)
{
    return font (jmin (14.5f, (float) buttonHeight * 0.5f), true);
}

Font LookAndFeel::getComboBoxFont (ComboBox& box) { return font (jmin (14.0f, (float) box.getHeight() * 0.55f)); }
Font LookAndFeel::getLabelFont (Label& label)     { return label.getFont(); }
Font LookAndFeel::getPopupMenuFont()              { return font (14.0f); }

void LookAndFeel::drawButtonBackground (Graphics& g, Button& button, const Colour& backgroundColour,
                                        bool highlighted, bool down)
{
    auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    auto colour = button.getToggleState() ? button.findColour (TextButton::buttonOnColourId) : backgroundColour;

    if (! button.isEnabled())
        colour = colour.withMultipliedAlpha (0.4f);
    else if (down)
        colour = colour.darker (0.15f);
    else if (highlighted)
        colour = colour.brighter (0.12f);

    g.setColour (colour);
    g.fillRoundedRectangle (bounds, 8.0f);

    if (colour.getPerceivedBrightness() < 0.3f)
    {
        g.setColour (Colours::border);
        g.drawRoundedRectangle (bounds, 8.0f, 1.0f);
    }
}

void LookAndFeel::drawToggleButton (Graphics& g, ToggleButton& button, bool highlighted, bool down)
{
    const auto h = (float) button.getHeight();
    const auto switchW = 34.0f, switchH = 20.0f;
    auto track = Rectangle<float> (2.0f, (h - switchH) * 0.5f, switchW, switchH);
    const auto on = button.getToggleState();

    g.setColour (on ? Colours::accent : Colours::surfaceHigh);
    g.fillRoundedRectangle (track, switchH * 0.5f);
    if (! on)
    {
        g.setColour (highlighted ? Colours::textFaint : Colours::border);
        g.drawRoundedRectangle (track, switchH * 0.5f, 1.0f);
    }

    const auto knob = switchH - 6.0f;
    const auto knobX = on ? track.getRight() - knob - 3.0f : track.getX() + 3.0f;
    g.setColour (on ? juce::Colours::white : Colours::textDim);
    g.fillEllipse (knobX, track.getY() + 3.0f, knob, knob);
    ignoreUnused (down);

    g.setColour (button.findColour (ToggleButton::textColourId).withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.5f));
    g.setFont (font (14.0f));
    g.drawFittedText (button.getButtonText(),
                      button.getLocalBounds().withTrimmedLeft ((int) switchW + 12),
                      Justification::centredLeft, 2);
}

void LookAndFeel::drawTickBox (Graphics& g, Component&, float x, float y, float w, float h,
                               bool ticked, bool enabled, bool highlighted, bool)
{
    auto box = Rectangle<float> (x, y, w, h).reduced (1.0f);
    g.setColour (ticked ? Colours::accent : Colours::surfaceHigh);
    g.fillRoundedRectangle (box, 4.0f);
    g.setColour (highlighted ? Colours::textFaint : Colours::border);
    if (! ticked)
        g.drawRoundedRectangle (box, 4.0f, 1.0f);

    if (ticked)
    {
        Path tick;
        tick.startNewSubPath (box.getX() + box.getWidth() * 0.25f, box.getCentreY());
        tick.lineTo (box.getX() + box.getWidth() * 0.43f, box.getBottom() - box.getHeight() * 0.28f);
        tick.lineTo (box.getRight() - box.getWidth() * 0.22f, box.getY() + box.getHeight() * 0.28f);
        g.setColour (juce::Colours::white.withAlpha (enabled ? 1.0f : 0.5f));
        g.strokePath (tick, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
    }
}

void LookAndFeel::drawComboBox (Graphics& g, int width, int height, bool, int, int, int, int, ComboBox& box)
{
    auto bounds = Rectangle<float> (0.0f, 0.0f, (float) width, (float) height).reduced (0.5f);
    g.setColour (box.findColour (ComboBox::backgroundColourId).brighter (box.isMouseOver (true) ? 0.08f : 0.0f));
    g.fillRoundedRectangle (bounds, 7.0f);
    g.setColour (box.hasKeyboardFocus (true) ? Colours::accent : Colours::border);
    g.drawRoundedRectangle (bounds, 7.0f, 1.0f);

    Path chevron;
    const auto cx = (float) width - 16.0f, cy = (float) height * 0.5f;
    chevron.startNewSubPath (cx - 4.0f, cy - 2.0f);
    chevron.lineTo (cx, cy + 2.0f);
    chevron.lineTo (cx + 4.0f, cy - 2.0f);
    g.setColour (box.findColour (ComboBox::arrowColourId).withMultipliedAlpha (box.isEnabled() ? 1.0f : 0.4f));
    g.strokePath (chevron, PathStrokeType (1.6f, PathStrokeType::curved, PathStrokeType::rounded));
}

void LookAndFeel::positionComboBoxText (ComboBox& box, Label& label)
{
    label.setBounds (4, 1, box.getWidth() - 30, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

void LookAndFeel::drawPopupMenuBackground (Graphics& g, int width, int height)
{
    auto bounds = Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);
    g.setColour (Colours::surface);
    g.fillRect (bounds);
    g.setColour (Colours::border);
    g.drawRect (bounds, 1.0f);
}

void LookAndFeel::drawPopupMenuItem (Graphics& g, const Rectangle<int>& area, bool isSeparator, bool isActive,
                                     bool isHighlighted, bool isTicked, bool hasSubMenu, const String& text,
                                     const String& shortcutKeyText, const Drawable* icon, const Colour* textColour)
{
    if (isSeparator)
    {
        g.setColour (Colours::border);
        g.fillRect (area.reduced (8, 0).withHeight (1).withY (area.getCentreY()));
        return;
    }

    auto r = area.reduced (4, 1).toFloat();

    if (isHighlighted && isActive)
    {
        g.setColour (Colours::accentDim);
        g.fillRoundedRectangle (r, 6.0f);
    }

    auto colour = textColour != nullptr ? *textColour : Colours::text;
    if (! isActive)
        colour = Colours::textFaint;
    if (isHighlighted && isActive)
        colour = juce::Colours::white;

    auto textArea = r.reduced (10.0f, 0.0f);
    auto iconArea = textArea.removeFromLeft (18.0f);

    if (icon != nullptr)
    {
        icon->drawWithin (g, iconArea.withSizeKeepingCentre (14.0f, 14.0f), RectanglePlacement::centred, 1.0f);
    }
    else if (isTicked)
    {
        g.setColour (isHighlighted ? juce::Colours::white : Colours::active);
        g.fillEllipse (iconArea.withSizeKeepingCentre (7.0f, 7.0f));
    }

    textArea.removeFromLeft (4.0f);

    if (hasSubMenu)
    {
        auto arrowArea = textArea.removeFromRight (12.0f);
        Path chevron;
        chevron.startNewSubPath (arrowArea.getCentreX() - 2.0f, arrowArea.getCentreY() - 4.0f);
        chevron.lineTo (arrowArea.getCentreX() + 2.0f, arrowArea.getCentreY());
        chevron.lineTo (arrowArea.getCentreX() - 2.0f, arrowArea.getCentreY() + 4.0f);
        g.setColour (colour.withAlpha (0.7f));
        g.strokePath (chevron, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
    }

    g.setColour (colour);
    g.setFont (getPopupMenuFont());
    g.drawFittedText (text, textArea.toNearestInt(), Justification::centredLeft, 1);

    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour (colour.withAlpha (0.5f));
        g.setFont (font (12.5f));
        g.drawText (shortcutKeyText, textArea, Justification::centredRight, true);
    }
}

void LookAndFeel::drawPopupMenuSectionHeader (Graphics& g, const Rectangle<int>& area, const String& name)
{
    g.setColour (Colours::textFaint);
    g.setFont (font (11.5f, true));
    g.drawFittedText (name.toUpperCase(), area.reduced (14, 0).withTrimmedTop (4), Justification::centredLeft, 1);
}

void LookAndFeel::drawScrollbar (Graphics& g, ScrollBar&, int x, int y, int width, int height, bool isVertical,
                                 int thumbStart, int thumbSize, bool isMouseOver, bool isMouseDown)
{
    Rectangle<float> thumb = isVertical
        ? Rectangle<float> ((float) x + 2.0f, (float) thumbStart, (float) width - 4.0f, (float) thumbSize)
        : Rectangle<float> ((float) thumbStart, (float) y + 2.0f, (float) thumbSize, (float) height - 4.0f);

    g.setColour ((isMouseOver || isMouseDown) ? Colours::textFaint : Colours::border);
    g.fillRoundedRectangle (thumb.reduced (1.0f), 3.0f);
}

void LookAndFeel::drawDocumentWindowTitleBar (DocumentWindow& window, Graphics& g, int w, int h,
                                              int, int, const Image*, bool)
{
    g.fillAll (Colours::titleBar);
    g.setColour (Colours::border.withAlpha (0.6f));
    g.fillRect (0, h - 1, w, 1);

    auto area = Rectangle<int> (0, 0, w, h).reduced (12, 0);
    drawLogo (g, area.removeFromLeft (18).toFloat().withSizeKeepingCentre (18.0f, 18.0f),
              Colours::accent, juce::Colours::white);
    area.removeFromLeft (10);

    g.setColour (window.isActiveWindow() ? Colours::text : Colours::textDim);
    g.setFont (font (13.5f, true));
    g.drawText (window.getName(), area, Justification::centredLeft, true);
}

void LookAndFeel::drawResizableFrame (Graphics& g, int w, int h, const BorderSize<int>& border)
{
    // Only paint the border strips (this component sits above the window content).
    RectangleList<int> strips (Rectangle<int> (0, 0, w, h));
    strips.subtract (border.subtractedFrom (Rectangle<int> (0, 0, w, h)));

    g.saveState();
    g.reduceClipRegion (strips);
    g.fillAll (Colours::titleBar);
    g.restoreState();

    g.setColour (Colours::border);
    g.drawRect (0, 0, w, h, 1);
}

Button* LookAndFeel::createDocumentWindowButton (int buttonType)
{
    return new TitleBarButton (buttonType);
}

void LookAndFeel::positionDocumentWindowButtons (DocumentWindow&, int titleBarX, int titleBarY, int titleBarW,
                                                 int titleBarH, Button* minimiseButton, Button* maximiseButton,
                                                 Button* closeButton, bool)
{
    const int buttonW = 46;
    auto x = titleBarX + titleBarW;

    for (auto* b : { closeButton, maximiseButton, minimiseButton })
    {
        if (b == nullptr)
            continue;

        x -= buttonW;
        b->setBounds (x, titleBarY, buttonW, titleBarH);
    }
}

void LookAndFeel::drawLinearSlider (Graphics& g, int x, int y, int width, int height, float sliderPos, float,
                                    float, Slider::SliderStyle style, Slider& slider)
{
    if (style != Slider::LinearHorizontal && style != Slider::LinearBar)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, 0, 0, style, slider);
        return;
    }

    auto track = Rectangle<float> ((float) x, (float) y + (float) height * 0.5f - 2.0f, (float) width, 4.0f);
    g.setColour (Colours::surfaceHigh);
    g.fillRoundedRectangle (track, 2.0f);
    g.setColour (Colours::accent);
    g.fillRoundedRectangle (track.withRight (sliderPos), 2.0f);
    g.setColour (juce::Colours::white);
    g.fillEllipse (Rectangle<float> (14.0f, 14.0f).withCentre ({ sliderPos, track.getCentreY() }));
}

void LookAndFeel::drawTableHeaderBackground (Graphics& g, TableHeaderComponent& header)
{
    g.fillAll (Colours::surfaceHigh);
    g.setColour (Colours::border);
    g.fillRect (header.getLocalBounds().removeFromBottom (1));
}

void LookAndFeel::drawTableHeaderColumn (Graphics& g, TableHeaderComponent&, const String& columnName, int,
                                         int width, int height, bool isMouseOver, bool, int columnFlags)
{
    if (isMouseOver)
        g.fillAll (Colours::surfaceHover);

    auto area = Rectangle<int> (width, height).reduced (8, 0);

    if ((columnFlags & (TableHeaderComponent::sortedForwards | TableHeaderComponent::sortedBackwards)) != 0)
    {
        Path chevron;
        auto arrowArea = area.removeFromRight (12).toFloat();
        const bool forwards = (columnFlags & TableHeaderComponent::sortedForwards) != 0;
        const auto cy = arrowArea.getCentreY();
        chevron.startNewSubPath (arrowArea.getCentreX() - 3.5f, forwards ? cy - 1.5f : cy + 1.5f);
        chevron.lineTo (arrowArea.getCentreX(), forwards ? cy + 2.0f : cy - 2.0f);
        chevron.lineTo (arrowArea.getCentreX() + 3.5f, forwards ? cy - 1.5f : cy + 1.5f);
        g.setColour (Colours::textDim);
        g.strokePath (chevron, PathStrokeType (1.4f, PathStrokeType::curved, PathStrokeType::rounded));
    }

    g.setColour (Colours::textDim);
    g.setFont (font (12.5f, true));
    g.drawFittedText (columnName, area, Justification::centredLeft, 1);

    g.setColour (Colours::border);
    g.fillRect (width - 1, 6, 1, height - 12);
}

void LookAndFeel::drawProgressBar (Graphics& g, ProgressBar&, int width, int height, double progress,
                                   const String& textToShow)
{
    auto bounds = Rectangle<float> ((float) width, (float) height);
    g.setColour (Colours::surfaceHigh);
    g.fillRoundedRectangle (bounds, bounds.getHeight() * 0.5f);

    if (progress >= 0.0 && progress <= 1.0)
    {
        g.setColour (Colours::accent);
        g.fillRoundedRectangle (bounds.withWidth (bounds.getWidth() * (float) progress), bounds.getHeight() * 0.5f);
    }

    if (textToShow.isNotEmpty())
    {
        g.setColour (Colours::text);
        g.setFont (font ((float) height * 0.6f));
        g.drawText (textToShow, bounds, Justification::centred, false);
    }
}

void LookAndFeel::drawAlertBox (Graphics& g, AlertWindow& alert, const Rectangle<int>& textArea, TextLayout& textLayout)
{
    auto bounds = alert.getLocalBounds().toFloat();
    g.setColour (Colours::surface);
    g.fillRoundedRectangle (bounds, 12.0f);
    g.setColour (Colours::border);
    g.drawRoundedRectangle (bounds.reduced (0.5f), 12.0f, 1.0f);

    textLayout.draw (g, textArea.toFloat().withTrimmedTop (4.0f));
}

void LookAndFeel::fillTextEditorBackground (Graphics& g, int width, int height, TextEditor& editor)
{
    g.setColour (editor.findColour (TextEditor::backgroundColourId));
    g.fillRoundedRectangle (Rectangle<float> ((float) width, (float) height).reduced (0.5f), 7.0f);
}

void LookAndFeel::drawTextEditorOutline (Graphics& g, int width, int height, TextEditor& editor)
{
    if (! editor.isEnabled())
        return;

    g.setColour (editor.hasKeyboardFocus (true) && ! editor.isReadOnly() ? Colours::accent : Colours::border);
    g.drawRoundedRectangle (Rectangle<float> ((float) width, (float) height).reduced (0.5f), 7.0f, 1.0f);
}

//==============================================================================
IconButton::IconButton (const String& name, Path iconPath)
    : Button (name), icon (std::move (iconPath))
{
    setMouseCursor (MouseCursor::PointingHandCursor);
}

void IconButton::paintButton (Graphics& g, bool highlighted, bool down)
{
    auto bounds = getLocalBounds().toFloat();
    const auto on = getToggleState();

    if (on && filledWhenOn)
    {
        g.setColour (onColour.withAlpha (0.16f));
        g.fillRoundedRectangle (bounds, 8.0f);
    }
    else if (highlighted || down)
    {
        g.setColour (Colours::surfaceHigh.brighter (down ? 0.1f : 0.0f));
        g.fillRoundedRectangle (bounds, 8.0f);
    }

    auto colour = on ? onColour : (highlighted ? hoverColour : iconColour);
    if (! isEnabled())
        colour = colour.withMultipliedAlpha (0.35f);

    const auto iconSize = jmin (bounds.getWidth(), bounds.getHeight()) * 0.58f;
    auto iconArea = bounds.withSizeKeepingCentre (iconSize, iconSize);

    g.setColour (colour);
    g.fillPath (icon, icon.getTransformToScaleToFit (iconArea, true));
}
}
