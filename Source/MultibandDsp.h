#pragma once

#include "DynCore.h"
#include "LinearBank.h"
#include <array>
#include <atomic>

/**
    DSP von FH Multiband: bis zu 6 frei gelegte Bänder mit eigener Dynamik. Ohne JUCE-Processor, damit der Test
    es direkt messen kann.

    Dynamische Phase (Latenz 0)
        Jedes Band ist ein Paar Regal-Filter höherer Ordnung (Butterworth-Shelves) an seinen Grenzen:
        Anstieg auf die Bandverstärkung G an der unteren Grenze, zurück auf 1 an der oberen. Jeder Abschnitt rechnet
        y = x + (c² - 1)·HP + k·(c - 1)·BP  (c = G^(1/N)); bei G = 1 ist die Korrektur exakt 0.
        Ohne Regelung ist der Ausgang also bitgenau der Eingang; Phasendrehung gibt es nur, wo geregelt wird.
        Pole und Nullstellen liegen spiegelbildlich um die Grenze (W·√c bzw. W/√c, vorverzerrt), deshalb heben
        sich zwei anliegende Bänder gleicher Flanke und gleicher Verstärkung an ihrer Grenze exakt auf.

    Linearphase (Latenz LinearBank::latency)
        Jedes Band ist ein phasenlineares FIR (siehe LinearBank). Ausgang = verzögertes Original + Σ (G - 1)·Band.
        Ohne Regelung exakt das verzögerte Original.

    Erkennung je Band: Butterworth-Bandpass (Bandgrenzen oder eigener Sidechain-Bereich) auf das Eingangssignal,
    Spitzenwert über ein gleitendes Maximum (eine Periode der unteren Grenze, 1..40 ms), Kopplung der beiden
    Kanäle (L/R oder M/S) per Stereo-Link, Kennlinie, Attack/Release auf die Änderung in dB.

    Lookahead (global an/aus): Audio um 20 ms verzögert, jedes Band sieht sein Signal um seinen Lookahead früher.
*/
namespace mb
{
    constexpr int maxBands = 6;
    constexpr float minHz = 20.0f, maxHz = 20000.0f;
    constexpr double maxLookaheadMs = 20.0;

    enum class Mode { compress = 0, expand };
    enum class Stereo { leftRight = 0, midSide, midOnly, sideOnly };
    enum class Phase { dynamic = 0, linear };

    /** Flanke: 6, 12, 24, 48 dB/Okt -> Ordnung 1, 2, 4, 8. */
    inline int slopeOrder (int index) { static const int o[] = { 1, 2, 4, 8 }; return o[juce::jlimit (0, 3, index)]; }

    struct Band
    {
        bool used = false;
        float loHz = 200.0f, hiHz = 2000.0f;   // <= 20 Hz bzw. >= 20 kHz: offen
        int slope = 2;                         // Index in slopeOrder
        Mode mode = Mode::compress;
        float thresholdDb = -18.0f;
        float rangeDb = -24.0f;                // < 0 abwärts, > 0 aufwärts; |Range| = größte Änderung
        float ratio = 4.0f;
        float kneeDb = 6.0f;
        float attackMs = 10.0f, releaseMs = 150.0f, lookaheadMs = 5.0f;
        float levelDb = 0.0f;
        float pan = 0.0f;                      // -1..1 (L/R bzw. Mitte/Seite)
        bool solo = false, mute = false;
        bool scCustom = false;                 // Sidechain: eigener Bereich statt Bandgrenzen
        float scLoHz = 20.0f, scHiHz = 20000.0f;
        float link = 1.0f;                     // 0..1
        Stereo stereo = Stereo::leftRight;
    };

    inline bool isLoOpen (float hz) noexcept { return hz <= minHz * 1.001f; }
    inline bool isHiOpen (float hz) noexcept { return hz >= maxHz * 0.999f; }

    struct Settings
    {
        std::array<Band, maxBands> bands;
        Phase phase = Phase::dynamic;
        bool lookahead = false;
        float mix = 1.0f, inputDb = 0.0f, outputDb = 0.0f;
    };

    /** Statische Kennlinie: Verstärkungsänderung in dB für einen Pegel (dBFS). */
    float gainDb (float levelDb, const Band&) noexcept;

    /** Betrag (linear) eines Bandes mit Änderung gainDb bei hz - dieselbe Rechnung wie im DSP (für Anzeige/Test). */
    double response (const Band&, double gainDb, double hz, double sampleRate, Phase);

    /** Pegelwerte für die Anzeige (Audio-Thread schreibt, Editor liest). */
    struct Meter
    {
        std::array<std::atomic<float>, maxBands> gainDb {};      // aktuelle Änderung (betragsgrößter Kanal)
        std::array<std::atomic<float>, maxBands> levelDb {};     // erkannter Pegel
    };
}

class MultibandDsp
{
public:
    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();
    void process (juce::AudioBuffer<float>&, const mb::Settings&);

    /** Latenz in Samples für diese Einstellungen. */
    int latencyFor (const mb::Settings&) const noexcept;
    static int latencyFor (const mb::Settings&, double sampleRate) noexcept;

    /** Aktuelle Änderung eines Bandes (dB) je Kanal (0 = L bzw. Mitte) - für Tests. */
    float getBandGainDb (int band, int channel) const noexcept { return bands[(size_t) band].env[(size_t) channel]; }

    mb::Meter meter;

private:
    //--- Filter-Grundbausteine -------------------------------------------------------------
    struct Svf   // Zustandsvariablen-Filter (TPT, Simper): Tief-, Band-, Hochpass
    {
        float s1 = 0.0f, s2 = 0.0f;
        void reset() noexcept { s1 = s2 = 0.0f; }
        inline void tick (float v0, float g, float k, float& lp, float& bp, float& hp) noexcept
        {
            const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            const float v3 = v0 - s2;
            const float v1 = a1 * s1 + a2 * v3;
            const float v2 = s2 + a2 * s1 + a3 * v3;
            s1 = 2.0f * v1 - s1;
            s2 = 2.0f * v2 - s2;
            lp = v2; bp = v1; hp = v0 - k * v1 - v2;
        }
    };

    struct OnePole   // TPT-Einpol: liefert den Hochpass
    {
        float s = 0.0f;
        void reset() noexcept { s = 0.0f; }
        inline float highpass (float x, float g) noexcept
        {
            const float v = (x - s) * g / (1.0f + g);
            const float lp = v + s;
            s = lp + v;
            return x - lp;
        }
    };

    /** Butterworth-Hoch- oder Tiefpass (Ordnung 1/2/4/8) aus SVF-Abschnitten bzw. einem Einpol. */
    struct Butter
    {
        std::array<Svf, 4> s;
        OnePole one;
        std::array<float, 4> k {};
        int sections = 0;
        float g = 0.0f;
        bool highpass = false, bypass = true, firstOrder = false;
        void set (double hz, int order, bool high, double sampleRate, bool open);
        inline float process (float x) noexcept
        {
            if (bypass) return x;
            if (firstOrder)
            {
                const float hp = one.highpass (x, g);
                return highpass ? hp : x - hp;
            }
            for (int i = 0; i < sections; ++i)
            {
                float lp, bp, hp;
                s[(size_t) i].tick (x, g, k[(size_t) i], lp, bp, hp);
                x = highpass ? hp : lp;
            }
            return x;
        }
        void reset() noexcept { for (auto& f : s) f.reset(); one.reset(); }
    };

    /** Linkwitz-Riley-Weiche (Butterworth der Ordnung N zweimal): LP + sign·HP = Allpass. Für Mute bei
        dynamischer Phase: das Band wird als echte Bandsperre entfernt (Grenzen bei -6 dB). */
    struct LrPart
    {
        Butter a, b;
        void set (double hz, int order, bool high, double sr) { a.set (hz, order, high, sr, false); b.set (hz, order, high, sr, false); }
        void reset() noexcept { a.reset(); b.reset(); }
        inline float process (float x) noexcept { return b.process (a.process (x)); }
    };

    struct MuteStop   // Bandsperre (Baum mit Allpass-Ausgleich): LP_lo -> AP_hi, plus HP_hi(HP_lo)
    {
        LrPart loLp, loHp, hiHp, apLp, apHp;
        void reset() noexcept { for (auto* p : { &loLp, &loHp, &hiHp, &apLp, &apHp }) p->reset(); }
    };

    /** Dynamisches Hochregal der Ordnung N: Tiefen 1, Höhen c^N. */
    struct Shelf
    {
        std::array<Svf, 4> s;
        OnePole first;
        void reset() noexcept { for (auto& f : s) f.reset(); first.reset(); }
        inline float process (float x, int order, const float* k, float W, float c, float sq) noexcept
        {
            if (order == 1)
                return x + (c - 1.0f) * first.highpass (x, W * sq);
            const float g = W * sq;
            for (int i = 0; i < order / 2; ++i)
            {
                float lp, bp, hp;
                s[(size_t) i].tick (x, g, k[i], lp, bp, hp);
                x = x + (c * c - 1.0f) * hp + k[i] * (c - 1.0f) * bp;
            }
            return x;
        }
    };

    struct BandState
    {
        std::array<Butter, 2> detHp, detLp, soloHp, soloLp;   // [Kanal]
        std::array<dyn::SlidingMax, 2> peak;
        std::array<std::vector<float>, 2> detDelay;
        std::array<float, 2> env { 0.0f, 0.0f };     // Änderung in dB (ohne Pegel/Pan)
        std::array<Shelf, 2> loShelf, hiShelf;
        std::array<MuteStop, 2> stop;                // [L, R]
        float stopKey = -1.0f, hpSign = 1.0f;
        bool stopRunning = false;

        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> lo, hi;
        juce::SmoothedValue<float> level, panA, panB, mute, active, soloSel, threshold, range, ratio, knee;
        float Wlo = 0.0f, Whi = 0.0f;
        int order = 4;
        std::array<float, 4> k {};
        bool loOpen = true, hiOpen = true, running = false;
        float detKey = 0.0f, soloKey = 0.0f;
    };

    void startBand (int b, const mb::Band&);
    void updateEdges (int b, const mb::Band&);
    LinearBank::Shapes linearShapes (const mb::Settings&) const;

    std::array<BandState, mb::maxBands> bands;

    double sampleRate = 48000.0;
    int lookaheadSamples = 0;               // 20 ms bei dieser Abtastrate
    int detCapacity = 1, detPos = 0;
    bool first = true;
    mb::Phase lastPhase = mb::Phase::dynamic;
    bool lastLookahead = false;

    std::array<std::vector<float>, 2> audioDelay, dryDelay;
    int audioPos = 0, dryCapacity = 1, dryPos = 0;
    std::array<std::array<std::vector<float>, 2>, mb::maxBands> linDelay;   // Linearphase: Bänder um den Lookahead verzögert
    LinearBank linear;

    juce::SmoothedValue<float> mix, inGain, outGain, soloMix;
    int controlCounter = 0;
};
