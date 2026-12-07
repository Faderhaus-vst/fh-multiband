#include "PbPlugin.h"
#include "MultibandDsp.h"
#include "MultibandParams.h"
#include "ProEditor.h"

using namespace juce;

/** FH Multiband: Multiband-Dynamik mit bis zu 6 frei gelegten Bändern. Dynamische Phase (Latenz 0) oder
    Linearphase; mit Lookahead 20 ms mehr. Die Latenz wird dem Host gemeldet. */
class MultibandProcessor : public pb::Processor
{
public:
    MultibandProcessor() : pb::Processor (createLayout()), values (params) {}

    static pb::Layout createLayout()
    {
        pb::Layout layout;
        mb::addLayout (layout);
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)
    // Profi-Linie: Grundfarbe neutral, Bänder nach Frequenz gefärbt (Source/ProEditor.h)
    Colour getPluginColour() const override { return pb::pro::accentFor ("Multiband").dark; }

    // Werks-Presets: je Kategorie von zurückhaltend bis extrem. Nur Abweichungen vom Standard; ein Band
    // gilt erst mit "angelegt". Band-Standard: 200 Hz-2 kHz, 24 dB/Okt, Kompression, Threshold -18,
    // Range -12 (negativ = abwärts, positiv = aufwärts), Ratio 4, Knee 6, Attack 10, Release 150, Lookahead 5.
    // Stereo: 1 = Mitte/Seite, 3 = nur Seite. Phase 1 = Linear.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        using Values = std::vector<pb::Preset::Value>;
        struct B { Values v; };
        // bands ({ { band1-Werte }, { band2-Werte } ... }, { globale Werte }) - Kürzel wie in den IDs ("lo", "thr" ...)
        const auto bands = [] (std::initializer_list<B> list, Values global = {})
        {
            Values v;
            int b = 0;
            for (auto& band : list)
            {
                v.push_back ({ "used", 1.0f });
                v.back().id = mb::id (b, "used");
                for (auto& x : band.v)
                {
                    v.push_back (x);
                    v.back().id = mb::id (b, x.id.toRawUTF8());
                }
                ++b;
            }
            v.insert (v.end(), global.begin(), global.end());
            return v;
        };
        return {
            { "Grundlagen", "Breitband sanft",      bands ({ { { { "lo", 20 }, { "hi", 20000 }, { "thr", -20 }, { "ratio", 2 }, { "range", -6 }, { "att", 20 }, { "rel", 200 } } } }) },
            { "Grundlagen", "Drei Bänder ausgleichen", bands ({
                  { { { "lo", 20 },   { "hi", 200 },   { "thr", -24 }, { "ratio", 2.5f }, { "range", -6 }, { "att", 20 }, { "rel", 200 } } },
                  { { { "lo", 200 },  { "hi", 3000 },  { "thr", -22 }, { "ratio", 2 },    { "range", -4 }, { "rel", 200 } } },
                  { { { "lo", 3000 }, { "hi", 20000 }, { "thr", -26 }, { "ratio", 2.5f }, { "range", -6 }, { "att", 5 }, { "rel", 150 } } } }) },

            { "Drums", "Kick-Druck",                bands ({ { { { "lo", 40 }, { "hi", 120 }, { "thr", -24 }, { "ratio", 4 }, { "range", -8 }, { "att", 30 }, { "rel", 100 }, { "level", 2 } } } }) },
            { "Drums", "Overheads glätten",         bands ({ { { { "lo", 2500 }, { "hi", 8000 }, { "thr", -30 }, { "ratio", 3 }, { "range", -6 }, { "att", 5 }, { "rel", 120 } } } }) },

            { "Bass", "Bass straffen",              bands ({
                  { { { "lo", 20 },  { "hi", 150 }, { "thr", -26 }, { "ratio", 4 }, { "range", -10 }, { "att", 15 }, { "rel", 120 } } },
                  { { { "lo", 150 }, { "hi", 400 }, { "thr", -24 }, { "ratio", 2 }, { "range", -4 },  { "rel", 150 } } } }) },

            { "Gesang", "Gesang aufräumen",         bands ({
                  { { { "lo", 200 },  { "hi", 500 },  { "thr", -28 }, { "ratio", 3 }, { "range", -6 }, { "rel", 150 } } },
                  { { { "lo", 2500 }, { "hi", 5000 }, { "thr", -30 }, { "ratio", 3 }, { "range", -5 }, { "att", 3 }, { "rel", 80 } } } }) },
            { "Gesang", "Gesang entzischen",        bands ({ { { { "lo", 5500 }, { "hi", 10000 }, { "thr", -34 }, { "ratio", 6 }, { "range", -8 }, { "att", 1 }, { "rel", 60 }, { "la", 3 } } } }) },

            { "Bus", "Mixbus Tiefmitten",           bands ({ { { { "lo", 150 }, { "hi", 400 }, { "thr", -24 }, { "ratio", 2 }, { "range", -3 }, { "att", 20 }, { "rel", 250 } } } }) },
            { "Bus", "Master vier Bänder",          bands ({
                  { { { "lo", 20 },   { "hi", 120 },   { "thr", -20 }, { "ratio", 2 },    { "range", -3 }, { "att", 30 }, { "rel", 300 } } },
                  { { { "lo", 120 },  { "hi", 1000 },  { "thr", -20 }, { "ratio", 1.5f }, { "range", -2 }, { "att", 30 }, { "rel", 300 } } },
                  { { { "lo", 1000 }, { "hi", 6000 },  { "thr", -22 }, { "ratio", 1.5f }, { "range", -2 }, { "att", 15 }, { "rel", 250 } } },
                  { { { "lo", 6000 }, { "hi", 20000 }, { "thr", -24 }, { "ratio", 2 },    { "range", -3 }, { "att", 5 },  { "rel", 200 } } } },
                  { { "phase", 1 } }) },
            { "Bus", "Master Höhen breiter",        bands ({ { { { "lo", 6000 }, { "hi", 20000 }, { "stereo", 3 }, { "mode", 1 }, { "thr", -40 }, { "ratio", 1.5f }, { "range", 3 }, { "rel", 200 } } } }) },

            { "Kreativ", "Aufwärts verdichten",     bands ({ { { { "lo", 20 }, { "hi", 20000 }, { "thr", -40 }, { "ratio", 3 }, { "range", 8 }, { "att", 5 }, { "rel", 200 } } } }, { { "mix", 70 } }) },
            { "Kreativ", "Zerquetschte Mitten",     bands ({ { { { "lo", 300 }, { "hi", 4000 }, { "thr", -32 }, { "ratio", 12 }, { "range", -24 }, { "knee", 0 }, { "att", 1 }, { "rel", 80 }, { "level", 10 } } } }) },
        };
    }

    /** Band-Regler b<n><was> ausgegraut (7e.1): Lookahead nur mit globalem Lookahead, Pan/Link nur bei L/R bzw. M/S,
        SC-Filter nur bei eigenem Band. */
    bool isControlActive (const String& id) const override
    {
        if (id.length() < 3 || id[0] != 'b' || ! CharacterFunctions::isDigit (id[1]))
            return true;
        const auto band = id.substring (0, 2);
        const auto what = id.substring (2);
        const auto value = [this] (const String& pid) { auto* v = params.getRawParameterValue (pid); return v != nullptr ? v->load() : 0.0f; };
        if (what == "la")
            return value ("lookahead") > 0.5f;
        if (what == "pan" || what == "link")
        {
            const int stereo = roundToInt (value (band + "stereo"));   // L/R, M/S, Mitte, Seite
            return stereo == 0 || stereo == 1;
        }
        if (what == "sclo" || what == "schi")
            return roundToInt (value (band + "sc")) == 1;
        return true;
    }

    // Editor der FH Profi-Linie (Source/ProEditor.h). Nur für Vorschaubilder (EditorSnapshot): PB_DEMO=1 legt
    // Beispielbänder an und füllt Analyzer und Anzeigen; PB_DEMO_BAND wählt das gezeigte Band (Standard 2).
    AudioProcessorEditor* createEditor() override
    {
        const bool demo = SystemStats::getEnvironmentVariable ("PB_DEMO", {}) == "1";
        if (demo)
            loadDemo();
        const int band = demo ? SystemStats::getEnvironmentVariable ("PB_DEMO_BAND", "2").getIntValue() - 1 : -1;
        return new mbui::Editor (*this, analyzer, dsp.meter, [this] { return getProcessingSampleRate(); }, band);
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        setDspLatency (dsp.latencyFor (values.settings()));
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        const auto s = values.settings();
        setDspLatency (dsp.latencyFor (s));

        const int mode = roundToInt (values.analyzer->load());
        if (mode == 2)
            analyzer.push (Analyzer::input, buffer);

        dsp.process (buffer, s);

        if (mode >= 1)
            analyzer.push (Analyzer::output, buffer);
    }

private:
    void loadDemo()
    {
        const auto set = [this] (const String& id, float v)
        {
            if (auto* p = params.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (v));
        };
        struct Demo { float lo, hi, thr, range, ratio; int mode, slope, stereo; float level; };
        const Demo demo[] = { { 20.0f, 120.0f, -26.0f, -8.0f, 3.0f, 0, 2, 2, 0.0f },
                              { 220.0f, 900.0f, -30.0f, -6.0f, 2.5f, 0, 2, 0, 0.0f },
                              { 2500.0f, 6000.0f, -34.0f, -9.0f, 6.0f, 0, 3, 0, 0.0f },
                              { 9000.0f, 20000.0f, -50.0f, 5.0f, 2.0f, 1, 1, 1, 0.0f } };
        for (int b = 0; b < (int) std::size (demo); ++b)
        {
            set (mb::id (b, "used"), 1.0f);
            set (mb::id (b, "lo"), demo[b].lo);
            set (mb::id (b, "hi"), demo[b].hi);
            set (mb::id (b, "thr"), demo[b].thr);
            set (mb::id (b, "range"), demo[b].range);
            set (mb::id (b, "ratio"), demo[b].ratio);
            set (mb::id (b, "mode"), (float) demo[b].mode);
            set (mb::id (b, "slope"), (float) demo[b].slope);
            set (mb::id (b, "stereo"), (float) demo[b].stereo);
            set (mb::id (b, "level"), demo[b].level);
            set (mb::id (b, "rel"), 400.0f);
        }

        // rosa-ähnliches Rauschen mit Bass-Schlägen durch den DSP schicken: Analyzer und Regelung zeigen etwas
        const double sr = 48000.0;
        dsp.prepare (sr, 4096, 2);
        Random rng (3);
        float b0 = 0, b1 = 0, b2 = 0;
        AudioBuffer<float> buffer (2, 1024);
        const auto s = values.settings();
        for (int round = 0; round < 90; ++round)
        {
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float white = rng.nextFloat() * 2.0f - 1.0f;   // Pinking-Filter nach P. Kellet (vereinfacht)
                b0 = 0.99765f * b0 + white * 0.0990460f;
                b1 = 0.96300f * b1 + white * 0.2965164f;
                b2 = 0.57000f * b2 + white * 1.0526913f;
                const double t = (round * buffer.getNumSamples() + i) / sr;
                const float kick = (float) (std::sin (MathConstants<double>::twoPi * 55.0 * t) * std::exp (-6.0 * std::fmod (t, 0.5)));
                const float pink = 0.1f * (b0 + b1 + b2 + white * 0.1848f);
                buffer.setSample (0, i, pink + 0.5f * kick);
                buffer.setSample (1, i, 0.85f * pink + 0.5f * kick + 0.02f * white);
            }
            analyzer.push (Analyzer::input, buffer);
            dsp.process (buffer, s);
            analyzer.push (Analyzer::output, buffer);
            if (round % 8 == 7)
                analyzer.update();
        }
        analyzer.update();
    }

    mb::Values values;
    MultibandDsp dsp;
    Analyzer analyzer;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MultibandProcessor(); }
