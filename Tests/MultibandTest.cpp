// Messprogramm für FH Multiband - läuft im Release-CI, Release nur wenn alles grün ist.
#include "MultibandDsp.h"
#include "PbTest.h"
#include <memory>

using namespace pbtest;

namespace
{
    const char* phaseName[] = { "dynamische Phase", "Linearphase" };

    std::unique_ptr<MultibandDsp> make (double sr, int channels = 2)
    {
        auto d = std::make_unique<MultibandDsp>();
        d->prepare (sr, 512, channels);
        return d;
    }

    /** In Blöcken verarbeiten (wie ein Host). */
    void run (MultibandDsp& d, Buffer& x, const mb::Settings& s, int block = 512)
    {
        for (int start = 0; start < x.getNumSamples(); start += block)
        {
            const int len = juce::jmin (block, x.getNumSamples() - start);
            Buffer view (x.getArrayOfWritePointers(), x.getNumChannels(), start, len);
            d.process (view, s);
        }
    }

    /** Band ohne Regelung (Schwelle 0 dBFS, Testsignale bleiben darunter). */
    mb::Band band (float lo, float hi, int slope = 2)
    {
        mb::Band b;
        b.used = true;
        b.loHz = lo;
        b.hiHz = hi;
        b.slope = slope;
        b.thresholdDb = 0.0f;
        b.kneeDb = 0.0f;
        return b;
    }

    /** Feste Änderung über den Pegel-Regler (unabhängig vom Signal) - prüft die Bandform. */
    mb::Band levelBand (float lo, float hi, float db, int slope = 2)
    {
        auto b = band (lo, hi, slope);
        b.levelDb = db;
        return b;
    }

    void addSine (Buffer& x, double hz, double sr, float amp)
    {
        for (int ch = 0; ch < x.getNumChannels(); ++ch)
            for (int i = 0; i < x.getNumSamples(); ++i)
                x.setSample (ch, i, x.getSample (ch, i) + amp * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / sr));
    }

    /** Verstärkung (dB) eines oder mehrerer Sinus durch das Plugin, eingeschwungen; gemessen bei 'hz'. */
    float gainAt (const mb::Settings& s, double sr, std::initializer_list<double> tones, double hz, float amp = 0.25f,
                  double seconds = 1.2, int channel = 0)
    {
        auto d = make (sr);
        auto x = silence (seconds + LinearBank::latencyFor (sr) / sr, sr);
        for (double t : tones)
            addSine (x, t, sr, amp);
        run (*d, x, s);
        const int len = (int) (0.4 * sr);
        return toDb (magnitudeAt (x, hz, sr, channel, x.getNumSamples() - len, len) / amp);
    }

    float sineGainDb (const mb::Settings& s, double hz, double sr, float amp = 0.25f) { return gainAt (s, sr, { hz }, hz, amp); }

    juce::String khz (double hz) { return hz >= 1000.0 ? juce::String (hz / 1000.0, 1) + "k" : juce::String ((int) hz); }

    std::vector<float> gainTrace (MultibandDsp& d, Buffer& x, const mb::Settings& s, int hop)
    {
        std::vector<float> out;
        for (int start = 0; start + hop <= x.getNumSamples(); start += hop)
        {
            Buffer view (x.getArrayOfWritePointers(), 2, start, hop);
            d.process (view, s);
            out.push_back (d.getBandGainDb (0, 0));
        }
        return out;
    }

    int stepsToReach (const std::vector<float>& v, int from, float a, float b, float fraction)
    {
        const float target = a + fraction * (b - a);
        for (int k = from; k < (int) v.size(); ++k)
            if ((b > a && v[(size_t) k] >= target) || (b < a && v[(size_t) k] <= target))
                return k - from;
        return -1;
    }

    float maxDiff (const Buffer& out, const Buffer& in, int delay)
    {
        float m = 0.0f;
        for (int ch = 0; ch < out.getNumChannels(); ++ch)
        {
            for (int i = 0; i < delay; ++i)
                m = juce::jmax (m, std::abs (out.getSample (ch, i)));
            for (int i = delay; i < out.getNumSamples(); ++i)
                m = juce::jmax (m, std::abs (out.getSample (ch, i) - in.getSample (ch, i - delay)));
        }
        return m;
    }
}

int main()
{
    Report r ("FH Multiband");

    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        const juce::String at = " @ " + juce::String (sr / 1000.0, 1) + " kHz";

        //--- Summe ohne Regelung = Original ---------------------------------------------
        for (int ph = 0; ph < 2; ++ph)
            for (bool lookahead : { false, true })
            {
                mb::Settings s;
                s.phase = (mb::Phase) ph;
                s.lookahead = lookahead;
                const float edges[] = { 20.0f, 90.0f, 300.0f, 1200.0f, 4000.0f, 9000.0f, 20000.0f };
                for (int b = 0; b < mb::maxBands; ++b)
                {
                    s.bands[(size_t) b] = band (edges[b], edges[b + 1], b % 4);
                    s.bands[(size_t) b].stereo = (mb::Stereo) (b % 4);
                    s.bands[(size_t) b].link = 0.5f;
                }
                auto d = make (sr);
                auto x = noise (1.0, sr, 0.03f);   // -30 dBFS: nie über der Schwelle
                Buffer original (x);
                run (*d, x, s, 333);
                const int lat = d->latencyFor (s);
                const float diff = maxDiff (x, original, lat);
                r.check (diff == 0.0f, juce::String ("Summe ohne Regelung bitgenau = Original (6 Bänder, ") + phaseName[ph]
                                           + (lookahead ? ", Lookahead" : "") + ", Latenz " + juce::String (lat) + ")" + at
                                           + (diff == 0.0f ? juce::String() : "  Abw. " + juce::String (diff, 9)));
            }

        //--- anliegende Bänder gleich geregelt -> flach (Grenzen heben sich auf) ----------
        for (int ph = 0; ph < 2; ++ph)
        {
            mb::Settings s;
            s.phase = (mb::Phase) ph;
            s.bands[0] = levelBand (20.0f, 250.0f, -6.0f);
            s.bands[1] = levelBand (250.0f, 2500.0f, -6.0f);
            s.bands[2] = levelBand (2500.0f, 20000.0f, -6.0f);
            float worst = 0.0f;
            juce::String detail;
            for (double hz : { 60.0, 250.0, 700.0, 2500.0, 6000.0, 15000.0 })
            {
                const float g = sineGainDb (s, hz, sr);
                worst = juce::jmax (worst, std::abs (g + 6.0f));
                detail << khz (hz) << ":" << fmt (g, 2) << " ";
            }
            r.check (worst < 0.1f, juce::String ("3 anliegende Bänder je -6 dB: überall -6 dB (") + phaseName[ph] + ") " + detail + at);
        }

        //--- ein Band regelt nur seinen Bereich -----------------------------------------
        for (int ph = 0; ph < 2; ++ph)
            for (int slope : { 1, 2, 3 })
            {
                const int slopeDb[] = { 6, 12, 24, 48 };
                mb::Settings s;
                s.phase = (mb::Phase) ph;

                // a) Form: feste -12 dB, gemessener Frequenzgang = Formel der Anzeige (auch an den Grenzen)
                s.bands[0] = levelBand (1000.0f, 4000.0f, -12.0f, slope);
                float worstFormula = 0.0f;
                juce::String shape;
                for (double hz : { 100.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 })
                {
                    const float g = sineGainDb (s, hz, sr);
                    const float f = (float) (20.0 * std::log10 (mb::response (s.bands[0], -12.0, hz, sr, s.phase)));
                    worstFormula = juce::jmax (worstFormula, std::abs (g - f));
                    shape << khz (hz) << ":" << fmt (g, 1) << " ";
                }
                r.check (worstFormula < 0.2f, "Bandform 1-4 kHz -12 dB, " + juce::String (slopeDb[slope]) + " dB/Okt (" + phaseName[ph]
                                                   + "): Messung = Formel ±" + fmt (worstFormula, 2) + " dB  " + shape + at);

                // b) Dynamik: drei Töne gleichzeitig, nur der im Band wird geregelt
                auto b = band (1000.0f, 4000.0f, slope);
                b.thresholdDb = -40.0f;
                b.ratio = 100.0f;
                b.rangeDb = -12.0f;
                b.attackMs = 1.0f;
                s.bands[0] = b;
                const float inBand = gainAt (s, sr, { 150.0, 2000.0, 15000.0 }, 2000.0, 0.2f, 1.5);
                const float below = gainAt (s, sr, { 150.0, 2000.0, 15000.0 }, 150.0, 0.2f, 1.5);
                const float above = gainAt (s, sr, { 150.0, 2000.0, 15000.0 }, 15000.0, 0.2f, 1.5);
                const float tolOut = slope == 1 ? 0.6f : 0.15f;
                // bei flacher Flanke erreicht ein 2-Oktaven-Band in der Mitte nicht ganz -12 dB: Erwartung aus der Bandform
                const float centre = (float) (20.0 * std::log10 (mb::response (b, -12.0, 2000.0, sr, s.phase)));
                r.check (std::abs (inBand - centre) < 0.3f && centre < -9.0f && std::abs (below) < tolOut && std::abs (above) < tolOut,
                         "Band 1-4 kHz komprimiert (" + juce::String (slopeDb[slope]) + " dB/Okt, " + phaseName[ph] + "): 2k " + fmt (inBand, 2)
                             + " dB, 150 Hz " + fmt (below, 2) + " dB, 15k " + fmt (above, 2) + " dB" + at);
            }

        //--- Kennlinien (Breitband-Band, 1 kHz Sinus) ------------------------------------
        {
            struct Case { const char* name; mb::Mode mode; float T, range, ratio, knee; };
            const Case cases[] = { { "Kompression abwärts", mb::Mode::compress, -24.0f, -60.0f, 4.0f, 6.0f },
                                   { "Kompression aufwärts", mb::Mode::compress, -20.0f, 12.0f, 3.0f, 0.0f },
                                   { "Expansion abwärts", mb::Mode::expand, -30.0f, -20.0f, 2.0f, 6.0f },
                                   { "Expansion aufwärts", mb::Mode::expand, -20.0f, 6.0f, 2.0f, 0.0f },
                                   { "Range begrenzt", mb::Mode::compress, -40.0f, -6.0f, 10.0f, 0.0f } };
            for (const auto& c : cases)
            {
                mb::Settings s;
                auto b = band (20.0f, 20000.0f);
                b.mode = c.mode;
                b.thresholdDb = c.T;
                b.rangeDb = c.range;
                b.ratio = c.ratio;
                b.kneeDb = c.knee;
                s.bands[0] = b;
                float worst = 0.0f;
                juce::String detail;
                for (float inDb : { -45.0f, -32.0f, -26.0f, -24.0f, -20.0f, -12.0f, -3.0f })
                {
                    const float amp = juce::Decibels::decibelsToGain (inDb);
                    const float got = inDb + gainAt (s, sr, { 1000.0 }, 1000.0, amp, 1.5);
                    const float expected = inDb + mb::gainDb (inDb, b);
                    worst = juce::jmax (worst, std::abs (got - expected));
                    detail << fmt (inDb, 0) << "->" << fmt (got, 1) << " ";
                }
                r.check (worst < 0.15f, juce::String ("Kennlinie ") + c.name + ": " + detail + at);
            }
        }

        //--- Zeiten ----------------------------------------------------------------------
        for (float attackMs : { 3.0f, 20.0f })
            for (float releaseMs : { 60.0f, 300.0f })
            {
                mb::Settings s;
                auto b = band (20.0f, 20000.0f);
                b.thresholdDb = -30.0f;
                b.ratio = 4.0f;
                b.rangeDb = -60.0f;
                b.attackMs = attackMs;
                b.releaseMs = releaseMs;
                s.bands[0] = b;

                auto d = make (sr);
                const double t1 = 0.5, t2 = 1.5, total = 3.5;
                auto x = sine (1000.0, total, sr, 1.0f);
                for (int i = 0; i < x.getNumSamples(); ++i)
                {
                    const double t = i / sr;
                    const float g = juce::Decibels::decibelsToGain (t >= t1 && t < t2 ? -10.0f : -40.0f);
                    for (int ch = 0; ch < 2; ++ch)
                        x.setSample (ch, i, x.getSample (ch, i) * g);
                }
                const int hop = 16;
                auto trace = gainTrace (*d, x, s, hop);
                const int k1 = (int) (t1 * sr / hop), k2 = (int) (t2 * sr / hop);
                const float full = -15.0f;   // 20 dB über der Schwelle, 4:1
                const double attack = stepsToReach (trace, k1, 0.0f, full, 0.632f) * hop * 1000.0 / sr;
                // Release beginnt erst, wenn das Spitzenwert-Fenster (40 ms bei offenem Band) den lauten Teil verlässt
                const double release = stepsToReach (trace, k2, full, 0.0f, 0.632f) * hop * 1000.0 / sr - 40.0;
                const bool ok = std::abs (attack - attackMs) <= 0.12 * attackMs + 0.5 && std::abs (release - releaseMs) <= 0.12 * releaseMs + 1.0
                                && std::abs (trace[(size_t) k2 - 2] - full) < 0.2f;
                r.check (ok, "Attack " + fmt (attackMs, 0) + " ms -> " + fmt ((float) attack, 1) + " ms, Release " + fmt (releaseMs, 0) + " ms -> "
                                 + fmt ((float) release, 1) + " ms, Endwert " + fmt (trace[(size_t) k2 - 2], 2) + " dB" + at);
            }

        //--- Latenz ----------------------------------------------------------------------
        for (int ph = 0; ph < 2; ++ph)
            for (bool lookahead : { false, true })
            {
                mb::Settings s;
                s.phase = (mb::Phase) ph;
                s.lookahead = lookahead;
                s.bands[0] = band (300.0f, 3000.0f);
                const int expected = (ph == 1 ? LinearBank::latencyFor (sr) : 0) + (lookahead ? (int) std::lround (0.02 * sr) : 0);
                auto d = make (sr);
                auto x = impulse (expected + 8192, 100);
                run (*d, x, s);
                const int measured = indexOfPeak (x) - 100;
                r.check (d->latencyFor (s) == expected && measured == expected && near (x.getSample (0, 100 + expected), 1.0f, 1.0e-4f),
                         juce::String ("Latenz ") + phaseName[ph] + (lookahead ? " + Lookahead" : "") + ": gemeldet " + juce::String (d->latencyFor (s))
                             + ", gemessen " + juce::String (measured) + " Samples" + at);
            }
    }

    constexpr double sr = 48000.0;

    //--- Lookahead fängt den Einsatz ab --------------------------------------------------
    {
        float over[2] {};
        for (int la = 0; la < 2; ++la)
        {
            mb::Settings s;
            s.lookahead = la == 1;
            auto b = band (20.0f, 20000.0f);
            b.thresholdDb = -20.0f;
            b.ratio = 20.0f;
            b.rangeDb = -60.0f;
            b.attackMs = 1.0f;
            b.lookaheadMs = 5.0f;
            s.bands[0] = b;
            auto d = make (sr);
            auto x = silence (0.6, sr);
            const int onset = (int) (0.3 * sr);
            for (int i = onset; i < x.getNumSamples(); ++i)
                for (int ch = 0; ch < 2; ++ch)
                    x.setSample (ch, i, (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * (i - onset) / sr));
            run (*d, x, s);
            const int lat = d->latencyFor (s);
            over[la] = peakDb (x, onset + lat, (int) (0.05 * sr));
        }
        r.check (over[1] < over[0] - 6.0f && over[1] < -15.0f,
                 "Lookahead 5 ms: Spitze beim Einsatz " + fmt (over[0], 1) + " dB ohne, " + fmt (over[1], 1) + " dB mit Lookahead");
    }

    //--- Stereo-Link und Mitte/Seite -----------------------------------------------------
    {
        const auto loudLeft = [&]
        {
            auto x = sine (1000.0, 1.0, sr, 0.5f);
            auto quiet = sine (300.0, 1.0, sr, 0.01f);
            x.copyFrom (1, 0, quiet, 0, 0, x.getNumSamples());
            return x;
        };
        mb::Settings s;
        auto b = band (20.0f, 20000.0f);
        b.thresholdDb = -20.0f;
        b.ratio = 4.0f;
        b.rangeDb = -60.0f;
        b.link = 0.0f;
        s.bands[0] = b;
        const int st = (int) (0.6 * sr), len = (int) (0.3 * sr);

        auto d = make (sr);
        auto x = loudLeft();
        run (*d, x, s);
        const float lDb = toDb (magnitudeAt (x, 1000.0, sr, 0, st, len) / 0.5f), rDb = toDb (magnitudeAt (x, 300.0, sr, 1, st, len) / 0.01f);
        r.check (lDb < -6.0f && std::abs (rDb) < 0.05f, "Link 0 %: links geregelt " + fmt (lDb, 1) + " dB, rechts " + fmt (rDb, 2) + " dB");

        s.bands[0].link = 1.0f;
        auto d2 = make (sr);
        auto y = loudLeft();
        run (*d2, y, s);
        const float rLinked = toDb (magnitudeAt (y, 300.0, sr, 1, st, len) / 0.01f);
        r.check (std::abs (rLinked - lDb) < 0.2f, "Link 100 %: rechts gleich mitgeregelt " + fmt (rLinked, 1) + " dB");

        // nur Seite: Mitte (L = R) bleibt, Seite (L = -R) wird um 12 dB gesenkt
        for (int ph = 0; ph < 2; ++ph)
        {
            mb::Settings m;
            m.phase = (mb::Phase) ph;
            m.bands[0] = levelBand (200.0f, 8000.0f, -12.0f);
            m.bands[0].stereo = mb::Stereo::sideOnly;
            auto dm = make (sr);
            const double secs = 1.5 + LinearBank::latencyFor (sr) / sr;
            auto z = sine (1000.0, secs, sr, 0.2f);
            auto side = sine (2000.0, secs, sr, 0.2f);
            for (int i = 0; i < z.getNumSamples(); ++i)
            {
                z.setSample (0, i, z.getSample (0, i) + side.getSample (0, i));
                z.setSample (1, i, z.getSample (1, i) - side.getSample (1, i));
            }
            run (*dm, z, m);
            const int n = z.getNumSamples(), s0 = n - (int) (0.4 * sr);
            Buffer mid (1, n), sideOut (1, n);
            for (int i = 0; i < n; ++i)
            {
                mid.setSample (0, i, 0.5f * (z.getSample (0, i) + z.getSample (1, i)));
                sideOut.setSample (0, i, 0.5f * (z.getSample (0, i) - z.getSample (1, i)));
            }
            const float mDb = toDb (magnitudeAt (mid, 1000.0, sr, 0, s0, n - s0) / 0.2f);
            const float sDb = toDb (magnitudeAt (sideOut, 2000.0, sr, 0, s0, n - s0) / 0.2f);
            r.check (std::abs (mDb) < 0.05f && std::abs (sDb + 12.0f) < 0.3f,
                     juce::String ("nur Seite (") + phaseName[ph] + "): Mitte " + fmt (mDb, 2) + " dB, Seite " + fmt (sDb, 2) + " dB");
        }
    }

    //--- Solo, Mute, Pegel, Pan ----------------------------------------------------------
    for (int ph = 0; ph < 2; ++ph)
    {
        mb::Settings s;
        s.phase = (mb::Phase) ph;
        s.bands[0] = band (1000.0f, 4000.0f);
        const auto measure = [&] (double hz, int channel = 0) { return gainAt (s, sr, { 2000.0, 16000.0 }, hz, 0.2f, 1.5, channel); };

        s.bands[0].solo = true;
        const float soloIn = measure (2000.0), soloOut = measure (16000.0);
        r.check (std::abs (soloIn) < 0.3f && soloOut < -40.0f, juce::String ("Solo (") + phaseName[ph] + "): Band " + fmt (soloIn, 2) + " dB, außerhalb " + fmt (soloOut, 1) + " dB");

        s.bands[0].solo = false;
        s.bands[0].mute = true;
        const float muteIn = measure (2000.0), muteOut = measure (16000.0);
        // Bandsperre über 2 Oktaven: bei 24 dB/Okt (dyn. Phase, LR) gut 20 dB, phasenlinear über 40 dB
        r.check (muteIn < (ph == 0 ? -18.0f : -35.0f) && std::abs (muteOut) < 0.1f,
                 juce::String ("Mute (") + phaseName[ph] + "): Band " + fmt (muteIn, 1) + " dB, außerhalb " + fmt (muteOut, 2) + " dB");

        s.bands[0].mute = false;
        s.bands[0].levelDb = 6.0f;
        const float lvl = measure (2000.0);
        r.check (std::abs (lvl - 6.0f) < 0.3f, juce::String ("Pegel +6 dB (") + phaseName[ph] + "): " + fmt (lvl, 2) + " dB");

        s.bands[0].levelDb = 0.0f;
        s.bands[0].pan = 0.5f;   // nach rechts: links -6 dB
        const float panL = measure (2000.0, 0), panR = measure (2000.0, 1);
        r.check (std::abs (panL + 6.02f) < 0.3f && std::abs (panR) < 0.1f, juce::String ("Pan 50 % rechts (") + phaseName[ph] + "): L " + fmt (panL, 2) + " dB, R " + fmt (panR, 2) + " dB");
    }

    //--- Mix, Input, Output --------------------------------------------------------------
    for (int ph = 0; ph < 2; ++ph)
    {
        mb::Settings s;
        s.phase = (mb::Phase) ph;
        s.bands[0] = levelBand (20.0f, 20000.0f, -12.0f);
        s.mix = 0.0f;
        const float dry = sineGainDb (s, 1000.0, sr);
        s.mix = 0.5f;
        const float half = sineGainDb (s, 1000.0, sr);
        s.mix = 1.0f;
        s.inputDb = 6.0f;
        s.outputDb = -3.0f;
        const float io = sineGainDb (s, 1000.0, sr);
        const float halfExpected = toDb (0.5f + 0.5f * juce::Decibels::decibelsToGain (-12.0f));
        r.check (std::abs (dry) < 0.01f && std::abs (half - halfExpected) < 0.05f && std::abs (io - (-12.0f + 6.0f - 3.0f)) < 0.1f,
                 juce::String ("Mix (") + phaseName[ph] + "): 0 % " + fmt (dry, 2) + " dB, 50 % " + fmt (half, 2) + " dB; In +6 / Out -3 bei -12 dB: " + fmt (io, 2) + " dB");
    }

    //--- Ziehen der Grenzen: keine Knackser, keine NaN -------------------------------------
    for (int ph = 0; ph < 2; ++ph)
    {
        mb::Settings s;
        s.phase = (mb::Phase) ph;
        s.bands[0] = levelBand (300.0f, 3000.0f, -12.0f);
        auto d = make (sr);
        auto x = sine (1000.0, 3.0, sr, 0.3f);
        const int block = 256;
        for (int start = 0, k = 0; start + block <= x.getNumSamples(); start += block, ++k)
        {
            s.bands[0].loHz = 300.0f * std::pow (4.0f, 0.5f + 0.5f * std::sin ((float) k * 0.05f));
            s.bands[0].hiHz = s.bands[0].loHz * 5.0f;
            Buffer view (x.getArrayOfWritePointers(), 2, start, block);
            d->process (view, s);
        }
        const int skip = (ph == 1 ? LinearBank::latencyFor (sr) : 0) + 4096;
        Buffer tail (x.getArrayOfWritePointers(), 2, skip, x.getNumSamples() - skip - 1024);
        const float worstStep = maxStep (tail) / (0.3f * (float) (juce::MathConstants<double>::twoPi * 1000.0 / sr));
        r.check (allFinite (x) && worstStep < 1.3f, juce::String ("Grenzen ziehen (") + phaseName[ph] + "): größter Sprung " + fmt (worstStep, 2) + " x Sinus-Schritt");
    }

    //--- Stille, NaN, Mono ---------------------------------------------------------------
    {
        mb::Settings s;
        for (int b = 0; b < mb::maxBands; ++b)
        {
            auto& band = s.bands[(size_t) b];
            band.used = true;
            band.loHz = 20.0f * std::pow (1000.0f, b / 6.0f);
            band.hiHz = 20.0f * std::pow (1000.0f, (b + 1) / 6.0f);
            band.slope = b % 4;
            band.mode = (mb::Mode) (b % 2);
            band.thresholdDb = -40.0f;
            band.rangeDb = b % 2 ? 30.0f : -30.0f;
            band.ratio = 100.0f;
            band.attackMs = 0.1f;
            band.releaseMs = 10.0f;
            band.levelDb = b % 3 == 0 ? 12.0f : -12.0f;
            band.stereo = (mb::Stereo) (b % 4);
            band.mute = b == 4;
            band.solo = b == 2;
        }
        for (int ph = 0; ph < 2; ++ph)
        {
            s.phase = (mb::Phase) ph;
            s.lookahead = true;
            auto d = make (sr);
            auto z = silence (1.0, sr);
            run (*d, z, s);
            r.check (peak (z) == 0.0f, juce::String ("Stille bleibt still, auch mit +30 dB Aufwärts-Bändern (") + phaseName[ph] + ")");
            auto n = noise (2.0, sr, 1.0f);
            n.applyGain (8.0f);   // +18 dBFS
            run (*d, n, s, 97);
            r.check (allFinite (n) && peak (n) < 1000.0f, juce::String ("Rauschen +18 dBFS, 6 Bänder extrem: keine NaN/Inf (") + phaseName[ph] + "), Spitze " + fmt (peakDb (n), 1) + " dBFS");
        }

        mb::Settings m;
        m.bands[0] = levelBand (500.0f, 5000.0f, -6.0f);
        auto d = make (sr, 1);
        auto x = sine (1500.0, 1.0, sr, 0.25f, 1);
        run (*d, x, m);
        const float g = toDb (magnitudeAt (x, 1500.0, sr, 0, (int) (0.5 * sr), (int) (0.4 * sr)) / 0.25f);
        r.check (std::abs (g + 6.0f) < 0.2f && allFinite (x), "Mono-Bus: Band -6 dB -> " + fmt (g, 2) + " dB");
    }

    //--- Rechenlast ----------------------------------------------------------------------
    for (int ph = 0; ph < 2; ++ph)
    {
        mb::Settings s;
        s.phase = (mb::Phase) ph;
        const float edges[] = { 20.0f, 90.0f, 300.0f, 1200.0f, 4000.0f, 9000.0f, 20000.0f };
        for (int b = 0; b < mb::maxBands; ++b)
        {
            s.bands[(size_t) b] = band (edges[b], edges[b + 1], 3);
            s.bands[(size_t) b].thresholdDb = -30.0f;
            s.bands[(size_t) b].stereo = mb::Stereo::midSide;
        }
        auto d = make (sr);
        auto x = noise (10.0, sr, 0.5f);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        run (*d, x, s);
        const double load = (juce::Time::getMillisecondCounterHiRes() - t0) / 10000.0 * 100.0;
        r.check (load < 25.0, juce::String ("Rechenlast 6 Bänder, 48 dB/Okt, M/S (") + phaseName[ph] + "): " + fmt ((float) load, 1) + " % eines Kerns");
    }

    return r.finish();
}
