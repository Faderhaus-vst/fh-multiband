#include "LinearBank.h"

using namespace juce;

void LinearBank::sizesFor (double sr, int& t, int& order, int& h)
{
    // Auflösung in Hz bleibt bei allen Abtastraten gleich (ca. fs / taps)
    const int scale = sr <= 50000.0 ? 1 : (sr <= 100000.0 ? 2 : 4);
    t = 4096 * scale - 1;
    order = 13 + (scale == 1 ? 0 : (scale == 2 ? 1 : 2));
    h = 2048 * scale;
    jassert (h + t - 1 <= (1 << order));
}

int LinearBank::latencyFor (double sr)
{
    int t, o, h;
    sizesFor (sr, t, o, h);
    return h + (t - 1) / 2;
}

double LinearBank::response (const Shape& s, double hz, double sr)
{
    if (! s.active)
        return 0.0;
    const double nyq = 0.5 * sr;
    const double w = std::tan (MathConstants<double>::pi * jmin (hz, nyq * 0.99999) / sr);
    const auto lp = [&] (double fc)
    {
        const double wc = std::tan (MathConstants<double>::pi * jmin ((double) fc, 0.45 * sr) / sr);
        return 1.0 / (1.0 + std::pow (w / wc, 2.0 * s.order));
    };
    const double upper = s.hiOpen ? 1.0 : lp (s.hiHz);
    const double lower = s.loOpen ? 0.0 : lp (s.loHz);
    return jmax (0.0, upper - lower);
}

void LinearBank::prepare (double sr)
{
    sampleRate = sr;
    sizesFor (sr, taps, fftOrder, hop);
    fftSize = 1 << fftOrder;
    fft = std::make_unique<dsp::FFT> (fftOrder);

    window.resize ((size_t) taps);
    for (int m = 0; m < taps; ++m)
    {
        const double a = MathConstants<double>::twoPi * m / (taps - 1);
        window[(size_t) m] = (float) (0.42 - 0.5 * std::cos (a) + 0.08 * std::cos (2.0 * a));   // Blackman
    }

    for (auto& set : kernels)
        for (auto& k : set)
            k.assign ((size_t) fftSize * 2, 0.0f);
    for (auto& h : history)
        h.assign ((size_t) fftSize, 0.0f);
    for (auto& ch : outFifo)
        for (auto& b : ch)
            b.assign ((size_t) hop, 0.0f);
    inSpectrum.assign ((size_t) fftSize * 2, 0.0f);
    work.assign ((size_t) fftSize * 2, 0.0f);
    oldOut.assign ((size_t) hop, 0.0f);
    reset();
}

void LinearBank::reset()
{
    for (auto& h : history)
        std::fill (h.begin(), h.end(), 0.0f);
    for (auto& ch : outFifo)
        for (auto& b : ch)
            std::fill (b.begin(), b.end(), 0.0f);
    fifoPos = 0;
    designedOnce = false;
}

void LinearBank::design (const Shapes& shapes, int set)
{
    const int centre = (taps - 1) / 2;
    const int numBins = fftSize / 2 + 1;

    for (int b = 0; b < maxBands; ++b)
    {
        auto& kernel = kernels[(size_t) set][(size_t) b];
        if (! shapes[(size_t) b].active)
            continue;

        // Wunschbetrag (reell = phasenlos) auf das FFT-Raster, zurück in die Zeit, zentrieren, fenstern
        std::fill (work.begin(), work.end(), 0.0f);
        for (int k = 0; k < numBins; ++k)
            work[(size_t) (2 * k)] = (float) response (shapes[(size_t) b], k * sampleRate / fftSize, sampleRate);
        fft->performRealOnlyInverseTransform (work.data());

        std::fill (kernel.begin(), kernel.end(), 0.0f);
        for (int m = 0; m < taps; ++m)
        {
            const int n = (m - centre + fftSize) % fftSize;
            kernel[(size_t) m] = work[(size_t) n] * window[(size_t) m];
        }
        fft->performRealOnlyForwardTransform (kernel.data(), true);
    }
    designed[(size_t) set] = shapes;
}

void LinearBank::runHop (bool crossfade)
{
    const int centre = (taps - 1) / 2;
    const int numBins = fftSize / 2 + 1;

    for (int ch = 0; ch < 2; ++ch)
    {
        auto& hist = history[(size_t) ch];
        std::fill (inSpectrum.begin(), inSpectrum.end(), 0.0f);
        std::copy (hist.begin(), hist.end(), inSpectrum.begin());
        fft->performRealOnlyForwardTransform (inSpectrum.data(), true);

        const auto filter = [&] (const std::vector<float>& kernel, float* out)
        {
            for (int k = 0; k < numBins; ++k)
            {
                const float ar = inSpectrum[(size_t) (2 * k)], ai = inSpectrum[(size_t) (2 * k + 1)];
                const float br = kernel[(size_t) (2 * k)], bi = kernel[(size_t) (2 * k + 1)];
                work[(size_t) (2 * k)] = ar * br - ai * bi;
                work[(size_t) (2 * k + 1)] = ar * bi + ai * br;
            }
            std::fill (work.begin() + 2 * numBins, work.end(), 0.0f);
            fft->performRealOnlyInverseTransform (work.data());
            std::copy (work.begin() + (fftSize - hop), work.begin() + fftSize, out);   // gültiger Teil
        };

        auto& out = outFifo[(size_t) ch];
        for (int b = 0; b < maxBands; ++b)
        {
            const bool nowActive = designed[(size_t) activeSet][(size_t) b].active;
            const bool wasActive = crossfade && designed[(size_t) (1 - activeSet)][(size_t) b].active;
            auto* dest = out[(size_t) b].data();

            if (nowActive)
                filter (kernels[(size_t) activeSet][(size_t) b], dest);
            else
                std::fill (dest, dest + hop, 0.0f);

            if (crossfade && (nowActive || wasActive))
            {
                if (wasActive)
                    filter (kernels[(size_t) (1 - activeSet)][(size_t) b], oldOut.data());
                else
                    std::fill (oldOut.begin(), oldOut.end(), 0.0f);
                for (int i = 0; i < hop; ++i)
                {
                    const float a = ((float) i + 0.5f) / (float) hop;
                    dest[i] = oldOut[(size_t) i] + a * (dest[i] - oldOut[(size_t) i]);
                }
            }
        }

        auto* delayed = out[(size_t) maxBands].data();
        for (int i = 0; i < hop; ++i)
            delayed[i] = hist[(size_t) (fftSize - hop + i - centre)];

        std::memmove (hist.data(), hist.data() + hop, sizeof (float) * (size_t) (fftSize - hop));
    }
}

void LinearBank::processSample (float l, float r, std::array<std::array<float, 2>, maxBands>& bands, std::array<float, 2>& delayed) noexcept
{
    const float in[2] = { l, r };
    for (int ch = 0; ch < 2; ++ch)
    {
        history[(size_t) ch][(size_t) (fftSize - hop + fifoPos)] = in[ch];
        for (int b = 0; b < maxBands; ++b)
            bands[(size_t) b][(size_t) ch] = outFifo[(size_t) ch][(size_t) b][(size_t) fifoPos];
        delayed[(size_t) ch] = outFifo[(size_t) ch][(size_t) maxBands][(size_t) fifoPos];
    }

    if (++fifoPos == hop)
    {
        fifoPos = 0;
        bool crossfade = false;
        if (! designedOnce)
        {
            design (wanted, activeSet);
            designedOnce = true;
        }
        else if (! (wanted == designed[(size_t) activeSet]))
        {
            activeSet = 1 - activeSet;
            design (wanted, activeSet);
            crossfade = true;
        }
        runHop (crossfade);
    }
}
