#pragma once

#include "PbPlugin.h"
#include "MultibandDsp.h"

/** Parameter von FH Multiband: je Band 21 Werte ("b1lo" ...), dazu Phase, Lookahead, Analyzer, Mix, In, Out. */
namespace mb
{
    inline juce::String id (int band, const char* what) { return "b" + juce::String (band + 1) + what; }

    // Auswahl-Einträge sind Wörterbuch-Schlüssel (Source/Strings.cpp); Reihenfolge = gespeicherter Index, nie ändern
    inline juce::StringArray slopeNames()  { return { "choice.slope.6", "choice.slope.12", "choice.slope.24", "choice.slope.48" }; }
    inline juce::StringArray modeNames()   { return { "choice.mode.comp", "choice.mode.exp" }; }
    inline juce::StringArray stereoNames() { return { "choice.stereo.lr", "choice.stereo.ms", "choice.stereo.m", "choice.stereo.s" }; }
    inline juce::StringArray scNames()     { return { "Band", "choice.sc.own" }; }
    inline juce::StringArray phaseNames()  { return { "choice.phase.dynamic", "Linear" }; }

    inline juce::Colour bandColour (int b)
    {
        const juce::uint32 c[] = { 0xff38bdf8, 0xffa3e635, 0xfffbbf24, 0xfff472b6, 0xffa78bfa, 0xff2dd4bf };
        return juce::Colour (c[juce::jlimit (0, maxBands - 1, b)]);
    }

    inline juce::String hzText (float v)
    {
        return v >= 1000.0f ? juce::String (v / 1000.0f, v >= 10000.0f ? 1 : 2).replace (".", pb::tr ("label.decimal")) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz";
    }

    inline void addLayout (pb::Layout& layout)
    {
        for (int b = 0; b < maxBands; ++b)
        {
            // "Band n <Fachbegriff>" ist in beiden Sprachen gleich, die übrigen haben je Band einen Schlüssel ("param.b1used" ...)
            const juce::String n = "Band " + juce::String (b + 1) + " ";
            const auto key = [b] (const char* what) { return "param." + id (b, what); };
            layout.add (pb::boolParam (id (b, "used"), key ("used"), false));
            layout.add (pb::hzParam (id (b, "lo"), key ("lo"), minHz, maxHz, 200.0f));
            layout.add (pb::hzParam (id (b, "hi"), key ("hi"), minHz, maxHz, 2000.0f));
            layout.add (pb::choiceParam (id (b, "slope"), key ("slope"), slopeNames(), 2));
            layout.add (pb::choiceParam (id (b, "mode"), key ("mode"), modeNames(), 0));
            layout.add (pb::dbParam (id (b, "thr"), n + "Threshold", -80.0f, 0.0f, -18.0f));
            layout.add (pb::dbParam (id (b, "range"), n + "Range", -30.0f, 30.0f, -12.0f));
            layout.add (pb::floatParam (id (b, "ratio"), n + "Ratio", 1.0f, 20.0f, 4.0f, ": 1", 4.0f, 1));
            layout.add (pb::dbParam (id (b, "knee"), n + "Knee", 0.0f, 24.0f, 6.0f));
            layout.add (pb::msParam (id (b, "att"), n + "Attack", 0.1f, 300.0f, 10.0f));
            layout.add (pb::msParam (id (b, "rel"), n + "Release", 5.0f, 3000.0f, 150.0f));
            layout.add (pb::floatParam (id (b, "la"), n + "Lookahead", 0.0f, (float) maxLookaheadMs, 5.0f, "ms", 0.0f, 1));
            layout.add (pb::dbParam (id (b, "level"), key ("level"), -30.0f, 30.0f, 0.0f));
            layout.add (pb::floatParam (id (b, "pan"), n + "Pan", -100.0f, 100.0f, 0.0f, "%", 0.0f, 0));
            layout.add (pb::boolParam (id (b, "solo"), n + "Solo", false));
            layout.add (pb::boolParam (id (b, "mute"), n + "Mute", false));
            layout.add (pb::choiceParam (id (b, "sc"), n + "Sidechain", scNames(), 0));
            layout.add (pb::hzParam (id (b, "sclo"), key ("sclo"), minHz, maxHz, 20.0f));
            layout.add (pb::hzParam (id (b, "schi"), key ("schi"), minHz, maxHz, 20000.0f));
            layout.add (pb::percentParam (id (b, "link"), n + "Link", 1.0f));
            layout.add (pb::choiceParam (id (b, "stereo"), n + "Stereo", stereoNames(), 0));
        }

        layout.add (pb::choiceParam ("phase", "param.phase", phaseNames(), 0));
        layout.add (pb::boolParam ("lookahead", "param.lookahead", false));
        layout.add (pb::choiceParam ("analyzer", "param.analyzer", { "choice.analyzer.off", "choice.analyzer.out", "choice.analyzer.inout" }, 2));
        layout.add (pb::percentParam ("mix", "param.mix", 1.0f));
        layout.add (pb::dbParam ("input", "param.input", -24.0f, 24.0f, 0.0f));
        layout.add (pb::dbParam ("output", "param.output", -24.0f, 24.0f, 0.0f));
    }

    /** Schneller Zugriff auf die Rohwerte (Audio-Thread und Anzeige). */
    struct Values
    {
        static constexpr int perBand = 21;
        static constexpr const char* names[perBand] = { "used", "lo", "hi", "slope", "mode", "thr", "range", "ratio", "knee", "att", "rel", "la",
                                                        "level", "pan", "solo", "mute", "sc", "sclo", "schi", "link", "stereo" };

        explicit Values (juce::AudioProcessorValueTreeState& state)
        {
            for (int b = 0; b < maxBands; ++b)
                for (int k = 0; k < perBand; ++k)
                    raw[(size_t) b][(size_t) k] = state.getRawParameterValue (id (b, names[k]));
            phase = state.getRawParameterValue ("phase");
            lookahead = state.getRawParameterValue ("lookahead");
            analyzer = state.getRawParameterValue ("analyzer");
            mix = state.getRawParameterValue ("mix");
            input = state.getRawParameterValue ("input");
            output = state.getRawParameterValue ("output");
        }

        Band band (int b) const
        {
            const auto v = [&] (int k) { return raw[(size_t) b][(size_t) k]->load(); };
            Band s;
            s.used = v (0) > 0.5f;
            s.loHz = v (1);
            s.hiHz = juce::jmax (v (2), s.loHz * 1.01f);
            s.slope = juce::roundToInt (v (3));
            s.mode = (Mode) juce::roundToInt (v (4));
            s.thresholdDb = v (5);
            s.rangeDb = v (6);
            s.ratio = v (7);
            s.kneeDb = v (8);
            s.attackMs = v (9);
            s.releaseMs = v (10);
            s.lookaheadMs = v (11);
            s.levelDb = v (12);
            s.pan = v (13) * 0.01f;
            s.solo = v (14) > 0.5f;
            s.mute = v (15) > 0.5f;
            s.scCustom = juce::roundToInt (v (16)) == 1;
            s.scLoHz = v (17);
            s.scHiHz = juce::jmax (v (18), s.scLoHz * 1.01f);
            s.link = v (19);
            s.stereo = (Stereo) juce::roundToInt (v (20));
            return s;
        }

        Settings settings() const
        {
            Settings s;
            for (int b = 0; b < maxBands; ++b)
                s.bands[(size_t) b] = band (b);
            s.phase = (Phase) juce::roundToInt (phase->load());
            s.lookahead = lookahead->load() > 0.5f;
            s.mix = mix->load();
            s.inputDb = input->load();
            s.outputDb = output->load();
            return s;
        }

        std::array<std::array<std::atomic<float>*, perBand>, maxBands> raw {};
        std::atomic<float>* phase = nullptr, *lookahead = nullptr, *analyzer = nullptr, *mix = nullptr, *input = nullptr, *output = nullptr;
    };
}
