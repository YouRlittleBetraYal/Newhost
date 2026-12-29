#pragma once

#include <JuceHeader.h>
#include "AudioEngine.h"

/** Floating window that hosts a plugin's editor (or a generic one if the plugin has none). */
class PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (PluginSlot& slot, std::function<void()> onClose);
    ~PluginWindow() override;

    void closeButtonPressed() override;
    int getSlotUid() const noexcept { return uid; }

private:
    int uid;
    std::function<void()> onClose;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginWindow)
};

/** Keeps at most one editor window per chain slot. */
class PluginWindowManager
{
public:
    void show (PluginSlot&);
    void close (int uid);
    void closeAll();
    bool hasOpenWindows() const noexcept    { return ! windows.empty(); }

private:
    std::vector<std::unique_ptr<PluginWindow>> windows;
};
