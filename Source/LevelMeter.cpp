#include "LevelMeter.h"
#include "Theme.h"

using namespace juce;
namespace C = Theme::Colours;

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
    g.drawText (formatDb (holdDb, -99.0f),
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
