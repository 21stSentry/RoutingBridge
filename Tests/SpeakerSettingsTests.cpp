#include "../Source/SpeakerSettings.h"
#include <juce_data_structures/juce_data_structures.h>
#include <cstdlib>
#include <iostream>

void require (bool condition, const char* message)
{
    if (! condition) { std::cerr << message << '\n'; std::exit (1); }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI initialise;
    const auto directory = juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getNonexistentChildFile ("RoutingBridgeSettingsTest", "", false);
    require (directory.createDirectory().wasOk(), "create test directory");
    const auto file = directory.getChildFile ("test.settings");
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    SpeakerSettings original;
    original.lrSumOutputs = { true, true };
    original.routes[0] = -1;
    original.routes[12] = 0; // An input can feed more than one matrix output.
    original.routes[15] = 0;
    original.speakers.outputs[0] = 13;
    original.speakers.outputs[15] = 16;
    original.speakers.gains[0] = 0.5011872f;
    original.speakers.gains[15] = 0.25f;
    original.speakers.delaysMs[0] = 27;
    original.speakers.delaysMs[15] = 100;
    {
        juce::PropertiesFile settings (file, options);
        const auto xml = original.toXml();
        settings.setValue ("speakerConfiguration", &xml);
        require (settings.saveIfNeeded(), "save to disk");
    }
    {
        juce::PropertiesFile settings (file, options);
        const auto xml = settings.getXmlValue ("speakerConfiguration");
        SpeakerSettings restored;
        restored.restore (xml.get());
        require (restored.lrSumOutputs == original.lrSumOutputs, "output 3/4 sum choices persist");
        require (restored.routes == original.routes, "routes persist including duplicate destinations and None");
        require (restored.speakers.outputs == original.speakers.outputs, "all output selections persist");
        require (restored.speakers.delaysMs == original.speakers.delaysMs, "delay fields persist");
        for (size_t i = 0; i < 16; ++i)
            require (std::abs (restored.speakers.gains[i] - original.speakers.gains[i]) < 0.000001f, "trims persist");
    }
    SpeakerSettings defaults, restored;
    restored.restore (nullptr);
    require (restored.routes == defaults.routes, "missing settings keep default routes");
    require (! restored.lrSumOutputs[0] && ! restored.lrSumOutputs[1], "new sum options default off");
    auto legacy = defaults.toXml();
    legacy.removeAttribute ("lrSumTo3");
    legacy.removeAttribute ("lrSumTo4");
    restored.lrSumOutputs = { true, true };
    restored.restore (&legacy);
    require (! restored.lrSumOutputs[0] && ! restored.lrSumOutputs[1], "old settings default new options off");
    auto independent = defaults.toXml();
    independent.setAttribute ("lrSumTo4", true);
    restored.restore (&independent);
    require (! restored.lrSumOutputs[0] && restored.lrSumOutputs[1], "sum options restore independently");
    auto invalid = juce::parseXML ("<SpeakerConfiguration version='1'><Channel index='0' output='99' route='99' gain='nan' delayMs='-1'/><Channel index='99'/></SpeakerConfiguration>");
    restored.restore (invalid.get());
    require (restored.routes == defaults.routes && restored.speakers.outputs == defaults.speakers.outputs
             && restored.speakers.gains == defaults.speakers.gains && restored.speakers.delaysMs == defaults.speakers.delaysMs,
             "invalid settings keep safe defaults");
    auto future = original.toXml();
    future.setAttribute ("version", 2);
    restored.restore (&future);
    require (restored.routes == defaults.routes, "unknown schema keeps defaults");
    require (directory.deleteRecursively(), "remove test directory");
    std::cout << "Speaker settings checks passed\n";
}
