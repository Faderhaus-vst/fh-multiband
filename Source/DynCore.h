#pragma once

// Bausteine für die Dynamik (übernommen aus PB Compressor/DynCore.h, hier um ein veränderliches Fenster und
// Aufwärts-Kennlinien ergänzt). Kennlinien mit weichem Knie, Zeitkonstanten, gleitendes Maximum.

#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

namespace dyn
{
    /** Einpol-Koeffizient: nach 'ms' sind 63 % des Weges geschafft. */
    inline float coefficient (double ms, double sampleRate) noexcept
    {
        const double samples = juce::jmax (1.0e-3, ms) * 0.001 * sampleRate;
        return (float) std::exp (-1.0 / samples);
    }

    inline float toDb (float gain) noexcept { return gain > 1.0e-9f ? 20.0f * std::log10 (gain) : -180.0f; }
    inline float fromDb (float db) noexcept { return db == 0.0f ? 1.0f : std::pow (10.0f, db * 0.05f); }

    /** Kompressor-Kennlinie: Absenkung in dB (>= 0) oberhalb der Schwelle. Weiches Knie (quadratisch). */
    inline float compressDb (float inputDb, float thresholdDb, float ratio, float kneeDb) noexcept
    {
        const float slope = 1.0f - 1.0f / juce::jmax (1.0f, ratio);
        const float over = inputDb - thresholdDb;
        const float half = 0.5f * juce::jmax (0.0f, kneeDb);

        if (over <= -half)
            return 0.0f;
        if (over < half)
        {
            const float d = over + half;
            return slope * d * d / (4.0f * half);
        }
        return slope * over;
    }

    /** Expander-Kennlinie (abwärts): Absenkung in dB (>= 0) unterhalb der Schwelle. ratio 1 = aus, 2 = 1:2 ... */
    inline float expandDb (float inputDb, float thresholdDb, float ratio, float kneeDb) noexcept
    {
        const float slope = juce::jmax (1.0f, ratio) - 1.0f;
        const float under = thresholdDb - inputDb;
        const float half = 0.5f * juce::jmax (0.0f, kneeDb);

        if (under <= -half)
            return 0.0f;
        if (under < half)
        {
            const float d = under + half;
            return slope * d * d / (4.0f * half);
        }
        return slope * under;
    }

    /** Gleitendes Maximum über ein Fenster (monotone Warteschlange). Das Fenster darf sich ändern, ohne dass der
        Verlauf verloren geht (wird es größer, zählen nur die schon behaltenen Werte). */
    class SlidingMax
    {
    public:
        void prepare (int capacitySamples)
        {
            capacity = juce::jmax (2, capacitySamples);
            value.assign ((size_t) capacity + 1, 0.0f);
            index.assign ((size_t) capacity + 1, 0);
            window = juce::jmin (window, capacity);
            reset();
        }

        void setWindow (int samples) noexcept { window = juce::jlimit (1, capacity, samples); }
        void reset() noexcept { head = size = 0; n = 0; }

        float push (float x) noexcept
        {
            const int cap = (int) value.size();
            while (size > 0 && value[(size_t) ((head + size - 1) % cap)] <= x)
                --size;
            const int pos = (head + size) % cap;
            value[(size_t) pos] = x;
            index[(size_t) pos] = n;
            ++size;
            while (index[(size_t) head] <= n - window)
            {
                head = (head + 1) % cap;
                --size;
            }
            ++n;
            return value[(size_t) head];
        }

    private:
        int capacity = 2, window = 1, head = 0, size = 0;
        juce::int64 n = 0;
        std::vector<float> value;
        std::vector<juce::int64> index;
    };
}
