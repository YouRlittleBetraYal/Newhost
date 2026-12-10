#pragma once

#include <JuceHeader.h>

namespace Theme
{
    namespace Colours
    {
        const juce::Colour background   { 0xff101217 };
        const juce::Colour titleBar     { 0xff0c0e12 };
        const juce::Colour surface      { 0xff181b22 };
        const juce::Colour surfaceHover { 0xff1e222b };
        const juce::Colour surfaceHigh  { 0xff252a35 };
        const juce::Colour border       { 0xff2a2f3b };
        const juce::Colour text         { 0xffe9ebf1 };
        const juce::Colour textDim      { 0xff8a90a0 };
        const juce::Colour textFaint    { 0xff5a6070 };
        const juce::Colour accent       { 0xff7c8cff };
        const juce::Colour accentDim    { 0xff4a55a8 };
        const juce::Colour active       { 0xff3ddc97 };
        const juce::Colour warning      { 0xffffb547 };
        const juce::Colour danger       { 0xffff5c7a };
    }

    constexpr float radius = 10.0f;

    juce::Font font (float height, bool bold = false);

    namespace Icons
    {
        juce::Path power();
        juce::Path plus();
        juce::Path cross();
        juce::Path gear();
        juce::Path sliders();
        juce::Path grip();
        juce::Path search();
        juce::Path minimise();
    }

    /** Draws the app's logo mark (used for the tray icon, title bar and empty state). */
    void drawLogo (juce::Graphics&, juce::Rectangle<float> area, juce::Colour background, juce::Colour foreground);
    juce::Image createTrayIcon (int size);

    class LookAndFeel : public juce::LookAndFeel_V4
    {
    public:
        LookAndFeel();

        juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
        juce::Font getComboBoxFont (juce::ComboBox&) override;
        juce::Font getLabelFont (juce::Label&) override;
        juce::Font getPopupMenuFont() override;

        void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
        void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
        void drawTickBox (juce::Graphics&, juce::Component&, float x, float y, float w, float h,
                          bool ticked, bool enabled, bool highlighted, bool down) override;
        void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                           int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox&) override;
        void positionComboBoxText (juce::ComboBox&, juce::Label&) override;

        void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
        void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                                bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                                const juce::String& shortcutKeyText, const juce::Drawable* icon,
                                const juce::Colour* textColour) override;
        void drawPopupMenuSectionHeader (juce::Graphics&, const juce::Rectangle<int>&, const juce::String&) override;
        int getPopupMenuBorderSize() override { return 6; }

        void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height, bool isVertical,
                            int thumbStart, int thumbSize, bool isMouseOver, bool isMouseDown) override;
        int getDefaultScrollbarWidth() override { return 10; }

        void drawDocumentWindowTitleBar (juce::DocumentWindow&, juce::Graphics&, int w, int h,
                                         int titleSpaceX, int titleSpaceW, const juce::Image* icon,
                                         bool drawTitleTextOnLeft) override;
        juce::Button* createDocumentWindowButton (int buttonType) override;
        void positionDocumentWindowButtons (juce::DocumentWindow&, int titleBarX, int titleBarY, int titleBarW, int titleBarH,
                                            juce::Button* minimiseButton, juce::Button* maximiseButton,
                                            juce::Button* closeButton, bool positionTitleBarButtonsOnLeft) override;
        void drawResizableFrame (juce::Graphics&, int w, int h, const juce::BorderSize<int>&) override;

        void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos, float minSliderPos,
                               float maxSliderPos, juce::Slider::SliderStyle, juce::Slider&) override;

        void drawTableHeaderBackground (juce::Graphics&, juce::TableHeaderComponent&) override;
        void drawTableHeaderColumn (juce::Graphics&, juce::TableHeaderComponent&, const juce::String& columnName,
                                    int columnId, int width, int height, bool isMouseOver, bool isMouseDown,
                                    int columnFlags) override;

        void drawProgressBar (juce::Graphics&, juce::ProgressBar&, int width, int height, double progress,
                              const juce::String& textToShow) override;

        void drawAlertBox (juce::Graphics&, juce::AlertWindow&, const juce::Rectangle<int>& textArea, juce::TextLayout&) override;
        juce::Font getAlertWindowTitleFont() override  { return font (17.0f, true); }
        juce::Font getAlertWindowMessageFont() override { return font (14.0f); }
        juce::Font getAlertWindowFont() override        { return font (14.0f); }

        void fillTextEditorBackground (juce::Graphics&, int width, int height, juce::TextEditor&) override;
        void drawTextEditorOutline (juce::Graphics&, int width, int height, juce::TextEditor&) override;
    };

    /** A flat icon-only button with a hover state, optionally toggleable. */
    class IconButton : public juce::Button
    {
    public:
        IconButton (const juce::String& name, juce::Path iconPath);

        void setIcon (juce::Path newIcon)            { icon = std::move (newIcon); repaint(); }
        void setOnColour (juce::Colour c)            { onColour = c; repaint(); }
        void setIconColour (juce::Colour c)          { iconColour = c; repaint(); }
        void setHoverColour (juce::Colour c)         { hoverColour = c; repaint(); }
        void setFilledWhenOn (bool shouldFill)       { filledWhenOn = shouldFill; repaint(); }

        void paintButton (juce::Graphics&, bool highlighted, bool down) override;

    private:
        juce::Path icon;
        juce::Colour iconColour { Colours::textDim };
        juce::Colour onColour   { Colours::active };
        juce::Colour hoverColour { Colours::text };
        bool filledWhenOn = false;
    };
}
