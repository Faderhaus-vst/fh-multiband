#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

/** Phasenlineare Bandaufteilung von FH Multiband (Overlap-Save mit FFT, nach dem Vorbild von PB Split).

    Jedes aktive Band bekommt ein symmetrisches FIR mit dem Betrag
        D(f) = LP(f; oben) - LP(f; unten),   LP(f; fc) = 1 / (1 + (w/wc)^2N),  w = tan(pi f / fs)
    (offene Grenze: LP = 1 bzw. 0). Bänder mit gemeinsamer Grenze und gleicher Flanke ergänzen sich exakt zu 1.
    Daneben kommt das um dieselbe Zeit verzögerte Original heraus. Latenz = hop + (taps - 1) / 2.

    Ändern sich die Bänder, wird der neue Kernsatz in den zweiten Speicher entworfen und über einen Hop
    übergeblendet (keine Knackser beim Ziehen). */
class LinearBank
{
public:
    static constexpr int maxBands = 6;

    struct Shape
    {
        bool active = false;
        float loHz = 20.0f, hiHz = 20000.0f;
        int order = 4;
        bool loOpen = true, hiOpen = true;
        bool operator== (const Shape& o) const noexcept
        {
            return active == o.active && (! active || (loHz == o.loHz && hiHz == o.hiHz && order == o.order && loOpen == o.loOpen && hiOpen == o.hiOpen));
        }
    };
    using Shapes = std::array<Shape, maxBands>;

    /** Betrag des Bandes (0..1) bei hz - dieselbe Formel, die der Entwurf benutzt. */
    static double response (const Shape&, double hz, double sampleRate);

    void prepare (double sampleRate);
    void reset();
    int latency() const noexcept { return hop + (taps - 1) / 2; }
    static int latencyFor (double sampleRate);

    /** Gewünschte Bänder; wirkt am nächsten Hop. */
    void setShapes (const Shapes& s) noexcept { wanted = s; }

    /** Ein Stereo-Sample hinein; bands[b][ch] und delayed[ch] kommen heraus (um latency() verzögert). */
    void processSample (float l, float r, std::array<std::array<float, 2>, maxBands>& bands, std::array<float, 2>& delayed) noexcept;

private:
    static void sizesFor (double sampleRate, int& taps, int& fftOrder, int& hop);
    void design (const Shapes&, int set);
    void runHop (bool crossfade);

    double sampleRate = 48000.0;
    int taps = 4095, fftOrder = 13, fftSize = 8192, hop = 2048;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;
    std::array<std::array<std::vector<float>, maxBands>, 2> kernels;   // [Satz][Band] Spektren (2*fftSize)
    std::array<Shapes, 2> designed;
    int activeSet = 0;
    bool designedOnce = false;
    Shapes wanted;

    std::array<std::vector<float>, 2> history;                          // je Kanal die letzten fftSize Eingangssamples
    std::array<std::array<std::vector<float>, maxBands + 1>, 2> outFifo;   // [Kanal][Band, zuletzt das Original]
    std::vector<float> inSpectrum, work, oldOut;
    int fifoPos = 0;
};
