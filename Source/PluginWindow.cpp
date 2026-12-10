#include "PluginWindow.h"
#include "Theme.h"

using namespace juce;

PluginWindow::PluginWindow (PluginSlot& slot, std::function<void()> closeCallback)
    : DocumentWindow (slot.description.name, Theme::Colours::background,
                      DocumentWindow::minimiseButton | DocumentWindow::closeButton),
      uid (slot.uid),
      onClose (std::move (closeCallback))
{
    auto& plugin = *slot.instance;

    AudioProcessorEditor* editor = plugin.hasEditor() ? plugin.createEditorIfNeeded() : nullptr;
    if (editor == nullptr)
    {
        auto* generic = new GenericAudioProcessorEditor (plugin);
        generic->setSize (440, jlimit (200, 640, generic->getHeight()));
        editor = generic;
    }

    // Plugin editors draw their own UI and often expect a native frame.
    setUsingNativeTitleBar (true);
    setContentOwned (editor, true);
    setResizable (editor->isResizable(), false);

    const auto mouse = Desktop::getMousePosition();
    setTopLeftPosition (mouse.x - getWidth() / 2, mouse.y + 30);

    if (auto* display = Desktop::getInstance().getDisplays().getDisplayForPoint (mouse))
        setBounds (getBounds().constrainedWithin (display->userArea));

    setVisible (true);
    toFront (true);
}

PluginWindow::~PluginWindow()
{
    // The editor must be destroyed before the plugin instance.
    clearContentComponent();
}

void PluginWindow::closeButtonPressed()
{
    if (onClose)
        MessageManager::callAsync (onClose);
}

//==============================================================================
void PluginWindowManager::show (PluginSlot& slot)
{
    if (! slot.isLoaded())
        return;

    for (auto& w : windows)
    {
        if (w->getSlotUid() == slot.uid)
        {
            w->setMinimised (false);
            w->toFront (true);
            return;
        }
    }

    const auto uid = slot.uid;
    windows.push_back (std::make_unique<PluginWindow> (slot, [this, uid] { close (uid); }));
}

void PluginWindowManager::close (int uid)
{
    windows.erase (std::remove_if (windows.begin(), windows.end(),
                                   [uid] (auto& w) { return w->getSlotUid() == uid; }),
                   windows.end());
}

void PluginWindowManager::closeAll()
{
    windows.clear();
}
