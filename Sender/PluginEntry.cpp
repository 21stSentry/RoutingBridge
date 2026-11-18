#include "SenderProcessor.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SenderProcessor(); }
