#include <JuceHeader.h>
#include "AudioEngine.h"
#include "MainComponent.h"
#include "Theme.h"

using namespace juce;

//==============================================================================
class MainWindow : public DocumentWindow
{
public:
    MainWindow (const String& name, AudioEngine& engine, std::function<void()> onCloseRequest)
        : DocumentWindow (name, Theme::Colours::background, DocumentWindow::minimiseButton | DocumentWindow::closeButton),
          closeRequest (std::move (onCloseRequest))
    {
        setUsingNativeTitleBar (false);
        setTitleBarHeight (38);
        setContentOwned (new MainComponent (engine), true);
        setResizable (true, false);
        setResizeLimits (480, 640, 3000, 2000);

        if (! restoreWindowStateFromString (engine.getSettings().getValue ("mainWindowState")))
            centreWithSize (getWidth(), getHeight());

        // Several columns and the output list need some room.
        if (getWidth() < 560 || getHeight() < 640)
            setSize (jmax (560, getWidth()), jmax (700, getHeight()));
    }

    void closeButtonPressed() override { closeRequest(); }

private:
    std::function<void()> closeRequest;
};

//==============================================================================
class TrayIcon : public SystemTrayIconComponent
{
public:
    std::function<void()> onToggleWindow, onQuit;
    std::function<bool()> isWindowVisible;
    AudioEngine* engine = nullptr;

    TrayIcon()
    {
        const auto icon = Theme::createTrayIcon (64);
        setIconImage (icon, icon);
        setIconTooltip ("Light Host");
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (e.mods.isLeftButtonDown() && ! e.mods.isPopupMenu())
        {
            Process::makeForegroundProcess();
            if (onToggleWindow)
                onToggleWindow();
            return;
        }

        showMenu();
    }

private:
    void showMenu()
    {
        Process::makeForegroundProcess();

        PopupMenu m;
        m.addSectionHeader ("Light Host");
        m.addItem (isWindowVisible && isWindowVisible() ? "Hide window" : "Show window",
                   [this] { if (onToggleWindow) onToggleWindow(); });

        if (engine != nullptr)
        {
            const auto bypassed = engine->isMasterBypassed();
            m.addItem ("Bypass all", true, bypassed, [this, bypassed] { engine->setMasterBypass (! bypassed); });

            const auto split = engine->getRoutingMode() == RoutingMode::split;

            for (int c = 0; c < engine->getNumActiveChains(); ++c)
            {
                if (engine->getNumSlots (c) == 0)
                    continue;

                PopupMenu chain;
                for (int i = 0; i < engine->getNumSlots (c); ++i)
                {
                    auto* slot = engine->getSlot (i, c);
                    const auto uid = slot->uid;
                    const auto on = ! slot->bypassed.load();
                    chain.addItem (String (i + 1) + ".  " + slot->description.name, slot->isLoaded(), on,
                                   [this, uid, on] { engine->setBypassed (uid, on); });
                }

                m.addSubMenu (split ? "Plugins - input " + String (c + 1)
                                    : engine->getNumActiveChains() > 1 ? "Plugins - inputs " + String (2 * c + 1) + "+" + String (2 * c + 2)
                                                                       : String ("Plugins"), chain);
            }
        }

        m.addSeparator();
        if (engine != nullptr)
            m.addItem ("Restart audio", [this] { engine->restartAudio(); });

        m.addItem ("Quit", [this] { if (onQuit) onQuit(); });

        const auto mouse = Desktop::getMousePosition();
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea ({ mouse.x, mouse.y, 1, 1 })
                                             .withMinimumWidth (200));
    }
};

//==============================================================================
class LightHostApplication : public JUCEApplication
{
public:
    const String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }

    // `--multi-instance=<name>` runs a separate instance with its own settings file (as in 1.x).
    bool moreThanOneInstanceAllowed() override    { return instanceName().isNotEmpty(); }

    void initialise (const String&) override
    {
        PropertiesFile::Options options;
        options.applicationName     = "Light Host";
       #if JUCE_LINUX
        options.folderName          = ".config/LightHost";   // ~/.config/LightHost
       #else
        options.folderName          = "LightHost";           // %APPDATA%\\LightHost on Windows
       #endif
        options.filenameSuffix      = instanceName().isNotEmpty() ? instanceName() + ".settings" : "settings";
        options.osxLibrarySubFolder = "Application Support";
        options.storageFormat       = PropertiesFile::storeAsXML;

        appProperties.setStorageParameters (options);
        auto& settings = *appProperties.getUserSettings();

        LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

        // Fewer dropouts at small buffer sizes when other programs keep the CPU busy.
        Process::setPriority (Process::HighPriority);

        engine = std::make_unique<AudioEngine> (settings);

        auto title = getApplicationName();
        if (instanceName().isNotEmpty())
            title << " - " << instanceName();

        mainWindow = std::make_unique<MainWindow> (title, *engine, [this] { windowCloseRequested(); });

        tray = std::make_unique<TrayIcon>();
        tray->engine = engine.get();
        tray->onToggleWindow  = [this] { setWindowVisible (! mainWindow->isVisible()); };
        tray->isWindowVisible = [this] { return mainWindow->isVisible(); };
        tray->onQuit          = [this] { systemRequestedQuit(); };

        const auto startHidden = getCommandLineParameterArray().contains ("--minimized")
                              || settings.getBoolValue ("startMinimised", false);
        setWindowVisible (! startHidden);
    }

    void shutdown() override
    {
        if (mainWindow != nullptr && engine != nullptr)
            engine->getSettings().setValue ("mainWindowState", mainWindow->getWindowStateAsString());

        tray = nullptr;
        mainWindow = nullptr;
        engine = nullptr; // saves the chain
        appProperties.closeFiles();
        LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override
    {
        // Let any pending async work (plugin loads, modal menus) finish first.
        if (ModalComponentManager::getInstance()->cancelAllModalComponents())
        {
            Timer::callAfterDelay (100, [] { if (auto* app = JUCEApplicationBase::getInstance()) app->systemRequestedQuit(); });
            return;
        }

        quit();
    }

    void anotherInstanceStarted (const String&) override
    {
        setWindowVisible (true);
    }

private:
    static String instanceName()
    {
        for (auto& arg : getCommandLineParameterArray())
            if (arg.startsWith ("-multi-instance=") || arg.startsWith ("--multi-instance="))
                return File::createLegalFileName (arg.fromFirstOccurrenceOf ("=", false, false).trim());

        return {};
    }

    void windowCloseRequested()
    {
       #if JUCE_LINUX
        constexpr bool defaultCloseToTray = false; // many Linux desktops have no tray area
       #else
        constexpr bool defaultCloseToTray = true;
       #endif
        const auto closeToTray = engine->getSettings().getBoolValue ("closeToTray", defaultCloseToTray);
        if (closeToTray)
            setWindowVisible (false);
        else
            systemRequestedQuit();
    }

    void setWindowVisible (bool shouldBeVisible)
    {
        if (shouldBeVisible)
        {
            mainWindow->setVisible (true);
            mainWindow->setMinimised (false);
            mainWindow->toFront (true);
        }
        else
        {
            engine->getSettings().setValue ("mainWindowState", mainWindow->getWindowStateAsString());
            mainWindow->setVisible (false);
        }
    }

    Theme::LookAndFeel lookAndFeel;
    ApplicationProperties appProperties;
    std::unique_ptr<AudioEngine> engine;
    std::unique_ptr<MainWindow> mainWindow;
    std::unique_ptr<TrayIcon> tray;
};

START_JUCE_APPLICATION (LightHostApplication)
