// Scans a folder for plugins and writes the result as a KnownPluginList XML file, which the Python
// tests copy into the settings of a throw-away Light Host profile.
//
//   LHScan <folder to search> <output.xml>
#include <juce_audio_utils/juce_audio_utils.h>
#include <iostream>

using namespace juce;

int main (int argc, char** argv)
{
    if (argc != 3)
    {
        std::cerr << "usage: LHScan <folder> <output.xml>\n";
        return 2;
    }

    ScopedJuceInitialiser_GUI init;

    AudioPluginFormatManager formats;
    formats.addDefaultFormats();

    KnownPluginList list;

    for (auto* format : formats.getFormats())
    {
        PluginDirectoryScanner scanner (list, *format, FileSearchPath (File (argv[1]).getFullPathName()),
                                        true, File());
        String name;

        while (scanner.scanNextFile (true, name))
        {
        }
    }

    if (list.getNumTypes() == 0)
    {
        std::cerr << "no plugins found in " << argv[1] << "\n";
        return 1;
    }

    const auto xml = list.createXml();
    if (xml == nullptr || ! xml->writeTo (File (argv[2]).getFullPathName()))
        return 1;

    for (auto& d : list.getTypes())
        std::cout << d.pluginFormatName << " " << d.name << " (" << d.numInputChannels << " in)\n";

    return 0;
}
