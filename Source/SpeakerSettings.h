#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cmath>

struct SpeakerConfigState
{
    std::array<int, 16> outputs {};
    std::array<float, 16> gains = [] { std::array<float, 16> values; values.fill (1.0f); return values; }();
    // Retained for editing; delay processing is not implemented yet.
    std::array<int, 16> delaysMs {};
};

struct SpeakerSettings
{
    SpeakerConfigState speakers;
    std::array<bool, 2> lrSumOutputs { false, false };
    std::array<int, 16> routes = []
    {
        std::array<int, 16> values;
        for (int ch = 0; ch < 16; ++ch)
            values[(size_t) ch] = ch < 12 ? ch : -1;
        return values;
    }();

    SpeakerSettings()
    {
        for (int ch = 0; ch < 12; ++ch)
            speakers.outputs[(size_t) ch] = ch + 1;
    }

    juce::XmlElement toXml() const
    {
        juce::XmlElement xml ("SpeakerConfiguration");
        xml.setAttribute ("version", 1);
        xml.setAttribute ("lrSumTo3", lrSumOutputs[0]);
        xml.setAttribute ("lrSumTo4", lrSumOutputs[1]);
        for (int ch = 0; ch < 16; ++ch)
        {
            auto* row = xml.createNewChildElement ("Channel");
            row->setAttribute ("index", ch);
            row->setAttribute ("output", speakers.outputs[(size_t) ch]);
            row->setAttribute ("gain", (double) speakers.gains[(size_t) ch]);
            row->setAttribute ("delayMs", speakers.delaysMs[(size_t) ch]);
            row->setAttribute ("route", routes[(size_t) ch]);
        }
        return xml;
    }

    void restore (const juce::XmlElement* xml)
    {
        if (xml == nullptr || ! xml->hasTagName ("SpeakerConfiguration") || xml->getIntAttribute ("version") != 1)
            return;
        lrSumOutputs[0] = xml->getBoolAttribute ("lrSumTo3", false);
        lrSumOutputs[1] = xml->getBoolAttribute ("lrSumTo4", false);
        for (auto* row : xml->getChildIterator())
        {
            const int ch = row->getIntAttribute ("index", -1);
            if (! row->hasTagName ("Channel") || ch < 0 || ch >= 16)
                continue;
            const auto i = (size_t) ch;
            const int output = row->getIntAttribute ("output", speakers.outputs[i]);
            const double gain = row->getDoubleAttribute ("gain", speakers.gains[i]);
            const int delay = row->getIntAttribute ("delayMs", speakers.delaysMs[i]);
            const int route = row->getIntAttribute ("route", routes[i]);
            if (output >= 0 && output <= 16) speakers.outputs[i] = output;
            if (std::isfinite (gain) && gain >= 0.001 && gain <= 10.0) speakers.gains[i] = (float) gain;
            if (delay >= 0 && delay <= 999999) speakers.delaysMs[i] = delay;
            if (route >= -1 && route < 12) routes[i] = route;
        }
    }
};
