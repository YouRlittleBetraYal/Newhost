#pragma once

#include <JuceHeader.h>

class AudioEngine;

/** The audio settings dialog content. The caller owns the returned component. */
juce::Component* createSettingsComponent (AudioEngine&);

/** The plugin library window. It deletes itself when closed. */
juce::DocumentWindow* createPluginManagerWindow (AudioEngine&);
