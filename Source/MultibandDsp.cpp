#include "MultibandDsp.h"
#include <complex>

using namespace juce;
using mb::maxBands;

namespace
{
    constexpr int controlStep = 16;
    constexpr float ln10over20 = 2.302585093f / 20.0f;

    float curve (float levelDb, mb::Mode mode, float T, float R, float ratio, float knee) noexcept
    {
        if (R == 0.0f)
            return 0.0f;
        float amount;
        if (mode == mb::Mode::compress)
            amount = R < 0.0f ? dyn::compressDb (levelDb, T, ratio, knee) : dyn::compressDb (-levelDb, -T, ratio, knee);
        else
            amount = R < 0.0f ? dyn::expandDb (levelDb, T, ratio, knee) : dyn::expandDb (-levelDb, -T, ratio, knee);
        return R < 0.0f ? -jmin (amount, -R) : jmin (amount, R);
    }

    float warp (double hz, double sr) { return (float) std::tan (MathConstants<double>::pi * jmin (hz, 0.45 * sr) / sr); }

    void shelfK (int order, std::array<float, 4>& k)
    {
        for (int i = 0; i < 4; ++i)
            k[(size_t) i] = order >= 2 && i < order / 2 ? (float) (2.0 * std::sin ((2 * i + 1) * MathConstants<double>::pi / (2.0 * order))) : 0.0f;
    }

    float dbFromLinear (float m) noexcept { return m >= 1.0f ? 0.0f : 20.0f * std::log10 (jmax (m, 1.0e-4f)); }

    LinearBank::Shape shapeOf (const mb::Band& b)
    {
        LinearBank::Shape s;
        s.active = true;
        s.loHz = b.loHz;
        s.hiHz = b.hiHz;
        s.order = mb::slopeOrder (b.slope);
        s.loOpen = mb::isLoOpen (b.loHz);
        s.hiOpen = mb::isHiOpen (b.hiHz);
        return s;
    }
}

//==============================================================================
float mb::gainDb (float levelDb, const Band& b) noexcept
{
    return curve (levelDb, b.mode, b.thresholdDb, b.rangeDb, b.ratio, b.kneeDb);
}

double mb::response (const Band& b, double gDb, double hz, double sr, Phase phase)
{
    const double G = std::pow (10.0, gDb / 20.0);
    if (phase == Phase::linear)
        return std::abs (1.0 + (G - 1.0) * LinearBank::response (shapeOf (b), hz, sr));

    const int N = slopeOrder (b.slope);
    const double c = std::pow (G, 1.0 / N), sq = std::sqrt (c);
    const double w = std::tan (MathConstants<double>::pi * jmin (hz, 0.4999 * sr) / sr);
    std::array<float, 4> k;
    shelfK (N, k);

    const auto shelf = [&] (double W, double cc, double sqc)
    {
        const std::complex<double> s (0.0, w / (W * sqc));   // normiert auf den Pol
        if (N == 1)
            return (cc * s + 1.0) / (s + 1.0);
        std::complex<double> h (1.0, 0.0);
        for (int i = 0; i < N / 2; ++i)
            h *= (cc * cc * s * s + (double) k[(size_t) i] * cc * s + 1.0) / (s * s + (double) k[(size_t) i] * s + 1.0);
        return h;
    };

    const bool loOpen = isLoOpen (b.loHz), hiOpen = isHiOpen (b.hiHz) || b.hiHz >= 0.45 * sr;
    if (loOpen && hiOpen)
        return G;
    std::complex<double> h (1.0, 0.0);
    if (! loOpen)
        h *= shelf (warp (b.loHz, sr), c, sq);
    if (! hiOpen)
        h *= shelf (warp (b.hiHz, sr), 1.0 / c, 1.0 / sq);
    if (loOpen)
        h *= G;
    return std::abs (h);
}

//==============================================================================
void MultibandDsp::Butter::set (double hz, int order, bool high, double sr, bool open)
{
    bypass = open;
    highpass = high;
    order = jlimit (1, 8, order);
    firstOrder = order == 1;
    sections = order / 2;
    g = warp (hz, sr);
    shelfK (order, k);
}

//==============================================================================
int MultibandDsp::latencyFor (const mb::Settings& s, double sr) noexcept
{
    int l = 0;
    if (s.phase == mb::Phase::linear)
        l += LinearBank::latencyFor (sr);
    if (s.lookahead)
        l += (int) std::lround (mb::maxLookaheadMs * 0.001 * sr);
    return l;
}

int MultibandDsp::latencyFor (const mb::Settings& s) const noexcept { return latencyFor (s, sampleRate); }

void MultibandDsp::prepare (double sr, int, int)
{
    sampleRate = sr;
    lookaheadSamples = (int) std::lround (mb::maxLookaheadMs * 0.001 * sr);
    linear.prepare (sr);
    detCapacity = LinearBank::latencyFor (sr) + lookaheadSamples + 1;
    dryCapacity = detCapacity;

    for (auto& b : bands)
    {
        for (auto& p : b.peak)
            p.prepare ((int) std::ceil (0.040 * sr) + 1);
        for (auto& d : b.detDelay)
            d.assign ((size_t) detCapacity, 0.0f);
        b.lo.reset (sr / controlStep, 0.05);
        b.hi.reset (sr / controlStep, 0.05);
        for (auto* v : { &b.level, &b.panA, &b.panB, &b.mute, &b.active, &b.soloSel, &b.threshold, &b.range, &b.ratio, &b.knee })
            v->reset (sr, 0.03);
    }
    for (auto& d : audioDelay) d.assign ((size_t) lookaheadSamples + 1, 0.0f);
    for (auto& d : dryDelay) d.assign ((size_t) dryCapacity, 0.0f);
    for (auto& band : linDelay)
        for (auto& d : band) d.assign ((size_t) lookaheadSamples + 1, 0.0f);

    for (auto* v : { &mix, &inGain, &outGain, &soloMix })
        v->reset (sr, 0.03);
    reset();
}

void MultibandDsp::reset()
{
    for (auto& b : bands)
    {
        for (auto* f : { &b.detHp, &b.detLp, &b.soloHp, &b.soloLp })
            for (auto& x : *f) x.reset();
        for (auto& s : b.loShelf) s.reset();
        for (auto& s : b.hiShelf) s.reset();
        for (auto& s : b.stop) s.reset();
        b.stopRunning = false;
        for (auto& p : b.peak) p.reset();
        for (auto& d : b.detDelay) std::fill (d.begin(), d.end(), 0.0f);
        b.env = { 0.0f, 0.0f };
        b.running = false;
    }
    for (auto& d : audioDelay) std::fill (d.begin(), d.end(), 0.0f);
    for (auto& d : dryDelay) std::fill (d.begin(), d.end(), 0.0f);
    for (auto& band : linDelay)
        for (auto& d : band) std::fill (d.begin(), d.end(), 0.0f);
    linear.reset();
    audioPos = dryPos = detPos = 0;
    controlCounter = 0;
    first = true;
}

void MultibandDsp::startBand (int index, const mb::Band& s)
{
    auto& b = bands[(size_t) index];
    for (auto* f : { &b.detHp, &b.detLp, &b.soloHp, &b.soloLp })
        for (auto& x : *f) x.reset();
    for (auto& sh : b.loShelf) sh.reset();
    for (auto& sh : b.hiShelf) sh.reset();
    for (auto& sh : b.stop) sh.reset();
    b.stopRunning = false;
    b.stopKey = -1.0f;
    for (auto& p : b.peak) p.reset();
    for (auto& d : b.detDelay) std::fill (d.begin(), d.end(), 0.0f);
    b.env = { 0.0f, 0.0f };
    b.lo.setCurrentAndTargetValue (jmax (1.0f, s.loHz));
    b.hi.setCurrentAndTargetValue (jmax (1.0f, s.hiHz));
    b.threshold.setCurrentAndTargetValue (s.thresholdDb);
    b.range.setCurrentAndTargetValue (s.rangeDb);
    b.ratio.setCurrentAndTargetValue (jmax (1.0f, s.ratio));
    b.knee.setCurrentAndTargetValue (jmax (0.0f, s.kneeDb));
    b.level.setCurrentAndTargetValue (s.levelDb);
    b.active.setCurrentAndTargetValue (first ? 1.0f : 0.0f);
    b.detKey = b.soloKey = -1.0f;
    b.running = true;
    updateEdges (index, s);
}

void MultibandDsp::updateEdges (int index, const mb::Band& s)
{
    auto& b = bands[(size_t) index];
    const float lo = b.lo.getCurrentValue(), hi = b.hi.getCurrentValue();
    b.order = mb::slopeOrder (s.slope);
    shelfK (b.order, b.k);
    b.loOpen = mb::isLoOpen (lo);
    b.hiOpen = mb::isHiOpen (hi) || hi >= 0.45 * sampleRate;
    b.Wlo = warp (lo, sampleRate);
    b.Whi = warp (hi, sampleRate);

    const int detOrder = jmax (2, b.order);
    const float dLo = s.scCustom ? s.scLoHz : lo, dHi = s.scCustom ? s.scHiHz : hi;
    const float detKey = dLo * 1.0e-3f + dHi * 7.0e-7f + (float) detOrder * 13.0f + (s.scCustom ? 1000.0f : 0.0f);
    if (detKey != b.detKey)
    {
        b.detKey = detKey;
        for (auto& f : b.detHp) f.set (dLo, detOrder, true, sampleRate, mb::isLoOpen (dLo));
        for (auto& f : b.detLp) f.set (dHi, detOrder, false, sampleRate, mb::isHiOpen (dHi) || dHi >= 0.45 * sampleRate);
        // Fenster des Spitzenwerts: eine Periode der unteren Erkennungsgrenze (mind. 25 Hz), 1..40 ms
        const int window = (int) std::lround (sampleRate / jmax (25.0f, mb::isLoOpen (dLo) ? 25.0f : dLo));
        for (auto& p : b.peak) p.setWindow (jlimit ((int) (0.001 * sampleRate), (int) (0.040 * sampleRate), window));
    }
    const float stopKey = lo * 1.0e-3f + hi * 7.0e-7f + (float) b.order * 13.0f;
    if (stopKey != b.stopKey)
    {
        b.stopKey = stopKey;
        b.hpSign = (b.order % 2) != 0 ? -1.0f : 1.0f;   // LR aus ungerader Ordnung: LP - HP ist der Allpass
        for (auto& st : b.stop)
        {
            st.loLp.set (lo, b.order, false, sampleRate);
            st.loHp.set (lo, b.order, true, sampleRate);
            st.hiHp.set (hi, b.order, true, sampleRate);
            st.apLp.set (hi, b.order, false, sampleRate);
            st.apHp.set (hi, b.order, true, sampleRate);
        }
    }

    const float soloKey = lo * 1.0e-3f + hi * 7.0e-7f + (float) detOrder * 13.0f;
    if (soloKey != b.soloKey)
    {
        b.soloKey = soloKey;
        for (auto& f : b.soloHp) f.set (lo, detOrder, true, sampleRate, b.loOpen);
        for (auto& f : b.soloLp) f.set (hi, detOrder, false, sampleRate, b.hiOpen);
    }
}

LinearBank::Shapes MultibandDsp::linearShapes (const mb::Settings& s) const
{
    LinearBank::Shapes shapes;
    for (int b = 0; b < maxBands; ++b)
        if (bands[(size_t) b].running)
            shapes[(size_t) b] = shapeOf (s.bands[(size_t) b]);
    return shapes;
}

//==============================================================================
void MultibandDsp::process (AudioBuffer<float>& buffer, const mb::Settings& s)
{
    const int numChannels = jmin (2, buffer.getNumChannels());
    const int n = buffer.getNumSamples();
    if (numChannels <= 0 || n <= 0)
        return;

    // Phase oder Lookahead umgeschaltet: neu anfangen (die Latenz ändert sich ohnehin)
    if (! first && (s.phase != lastPhase || s.lookahead != lastLookahead))
        reset();
    const bool isLinear = s.phase == mb::Phase::linear;
    lastPhase = s.phase;
    lastLookahead = s.lookahead;

    const int totalLatency = latencyFor (s);
    const int la = s.lookahead ? lookaheadSamples : 0;

    bool anySolo = false;
    for (int b = 0; b < maxBands; ++b)
    {
        const auto& set = s.bands[(size_t) b];
        auto& st = bands[(size_t) b];
        if (set.used && ! st.running)
            startBand (b, set);
        if (! st.running)
            continue;

        anySolo = anySolo || (set.used && set.solo);
        st.active.setTargetValue (set.used ? 1.0f : 0.0f);
        st.lo.setTargetValue (jmax (1.0f, set.loHz));
        st.hi.setTargetValue (jmax (1.0f, set.hiHz));
        st.threshold.setTargetValue (set.thresholdDb);
        st.range.setTargetValue (set.rangeDb);
        st.ratio.setTargetValue (jmax (1.0f, set.ratio));
        st.knee.setTargetValue (jmax (0.0f, set.kneeDb));
        st.level.setTargetValue (set.levelDb);
        const bool pannable = set.stereo == mb::Stereo::leftRight || set.stereo == mb::Stereo::midSide;
        const float p = pannable ? jlimit (-1.0f, 1.0f, set.pan) : 0.0f;
        st.panA.setTargetValue (p > 0.0f ? 1.0f - p : 1.0f);
        st.panB.setTargetValue (p < 0.0f ? 1.0f + p : 1.0f);
        st.mute.setTargetValue (set.mute ? 0.0f : 1.0f);
        st.soloSel.setTargetValue (set.solo && set.used ? 1.0f : 0.0f);
        if (first)
            for (auto* v : { &st.panA, &st.panB, &st.mute, &st.soloSel })
                v->setCurrentAndTargetValue (v->getTargetValue());
    }

    soloMix.setTargetValue (anySolo ? 1.0f : 0.0f);
    mix.setTargetValue (jlimit (0.0f, 1.0f, s.mix));
    inGain.setTargetValue (dyn::fromDb (s.inputDb));
    outGain.setTargetValue (dyn::fromDb (s.outputDb));
    if (first)
        for (auto* v : { &soloMix, &mix, &inGain, &outGain })
            v->setCurrentAndTargetValue (v->getTargetValue());

    if (isLinear)
        linear.setShapes (linearShapes (s));

    // Zeiten und Erkennungs-Verzögerung je Band
    std::array<float, maxBands> att {}, rel {};
    std::array<int, maxBands> detDelaySamples {};
    for (int b = 0; b < maxBands; ++b)
    {
        att[(size_t) b] = dyn::coefficient (s.bands[(size_t) b].attackMs, sampleRate);
        rel[(size_t) b] = dyn::coefficient (s.bands[(size_t) b].releaseMs, sampleRate);
        const int ahead = s.lookahead ? jlimit (0, la, (int) std::lround (s.bands[(size_t) b].lookaheadMs * 0.001 * sampleRate)) : 0;
        detDelaySamples[(size_t) b] = jlimit (0, detCapacity - 1, totalLatency - ahead);
    }
    first = false;

    auto* L = buffer.getWritePointer (0);
    auto* R = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;
    std::array<float, maxBands> meterGain {}, meterLevel {};
    meterLevel.fill (-180.0f);

    std::array<std::array<float, 2>, maxBands> gainDb {}, linBands {};
    std::array<float, 2> linDelayed {};

    for (int i = 0; i < n; ++i)
    {
        // Grenzen alle 16 Samples nachführen
        if (controlCounter-- <= 0)
        {
            controlCounter = controlStep - 1;
            for (int b = 0; b < maxBands; ++b)
            {
                auto& st = bands[(size_t) b];
                if (! st.running)
                    continue;
                st.lo.getNextValue();
                st.hi.getNextValue();
                updateEdges (b, s.bands[(size_t) b]);
            }
        }

        const float ig = inGain.getNextValue();
        const float xl = L[i] * ig;
        const float xr = (R != nullptr ? R[i] : L[i]) * ig;

        // trockenes Signal, um die Gesamtlatenz verzögert
        float dryL = xl, dryR = xr;
        if (totalLatency > 0)
        {
            dryDelay[0][(size_t) dryPos] = xl;
            dryDelay[1][(size_t) dryPos] = xr;
            const int rp = (dryPos - totalLatency + dryCapacity) % dryCapacity;
            dryL = dryDelay[0][(size_t) rp];
            dryR = dryDelay[1][(size_t) rp];
            dryPos = (dryPos + 1) % dryCapacity;
        }

        //--- Erkennung ------------------------------------------------------------------
        for (int b = 0; b < maxBands; ++b)
        {
            auto& st = bands[(size_t) b];
            if (! st.running)
                continue;
            const auto& set = s.bands[(size_t) b];
            const bool ms = set.stereo != mb::Stereo::leftRight;
            const float in[2] = { ms ? 0.5f * (xl + xr) : xl, ms ? 0.5f * (xl - xr) : xr };

            float level[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                const float v = std::abs (st.detLp[(size_t) ch].process (st.detHp[(size_t) ch].process (in[ch])));
                auto& d = st.detDelay[(size_t) ch];
                d[(size_t) detPos] = v;
                const int delay = detDelaySamples[(size_t) b];
                const float delayed = delay == 0 ? v : d[(size_t) ((detPos - delay + detCapacity) % detCapacity)];
                level[ch] = st.peak[(size_t) ch].push (delayed);
            }

            const bool onlyA = set.stereo == mb::Stereo::midOnly, onlyB = set.stereo == mb::Stereo::sideOnly;
            const float link = (onlyA || onlyB) ? 0.0f : jlimit (0.0f, 1.0f, set.link);
            const float top = jmax (level[0], level[1]);
            const float T = st.threshold.getNextValue(), Rg = st.range.getNextValue(), ra = st.ratio.getNextValue(), kn = st.knee.getNextValue();
            const float lv = st.level.getNextValue();
            const float pa = st.panA.getNextValue(), pb = st.panB.getNextValue(), mu = st.mute.getNextValue(), act = st.active.getNextValue();
            st.soloSel.getNextValue();
            // Mute: Linearphase über die Verstärkung, dynamische Phase als Bandsperre (siehe Ausgang)
            const float common = lv + (isLinear ? dbFromLinear (mu) : 0.0f);
            const float panDb[2] = { dbFromLinear (pa), dbFromLinear (pb) };

            for (int ch = 0; ch < 2; ++ch)
            {
                if ((onlyA && ch == 1) || (onlyB && ch == 0))
                {
                    st.env[(size_t) ch] = 0.0f;
                    gainDb[(size_t) b][(size_t) ch] = 0.0f;
                    continue;
                }
                const float l = level[ch] + link * (top - level[ch]);
                const float levelDb = dyn::toDb (l);
                meterLevel[(size_t) b] = jmax (meterLevel[(size_t) b], levelDb);
                const float target = curve (levelDb, set.mode, T, Rg, ra, kn);
                float& env = st.env[(size_t) ch];
                env = target + (std::abs (target) > std::abs (env) ? att[(size_t) b] : rel[(size_t) b]) * (env - target);
                if (target == 0.0f && std::abs (env) < 1.0e-5f)
                    env = 0.0f;
                if (std::abs (env) > std::abs (meterGain[(size_t) b]))
                    meterGain[(size_t) b] = env;
                gainDb[(size_t) b][(size_t) ch] = jlimit (-80.0f, 40.0f, (env + common + panDb[ch]) * act);
            }

            if (! set.used && ! st.active.isSmoothing() && act <= 0.0f)
                st.running = false;   // ausgeblendet: nicht mehr rechnen
        }
        detPos = (detPos + 1) % detCapacity;

        //--- Ausgang --------------------------------------------------------------------
        float yl, yr, sl = 0.0f, sr = 0.0f;
        const float soloAmount = soloMix.getNextValue();
        const bool soloing = soloAmount > 0.0f;

        if (isLinear)
        {
            linear.processSample (xl, xr, linBands, linDelayed);
            if (la > 0)
            {
                const int rp = (audioPos + 1) % (la + 1);   // älteste Stelle = la Samples zurück
                for (int ch = 0; ch < 2; ++ch)
                {
                    audioDelay[(size_t) ch][(size_t) audioPos] = linDelayed[(size_t) ch];
                    linDelayed[(size_t) ch] = audioDelay[(size_t) ch][(size_t) rp];
                    for (int b = 0; b < maxBands; ++b)
                    {
                        auto& d = linDelay[(size_t) b][(size_t) ch];
                        d[(size_t) audioPos] = linBands[(size_t) b][(size_t) ch];
                        linBands[(size_t) b][(size_t) ch] = d[(size_t) rp];
                    }
                }
                audioPos = (audioPos + 1) % (la + 1);
            }

            yl = linDelayed[0];
            yr = linDelayed[1];
            for (int b = 0; b < maxBands; ++b)
            {
                auto& st = bands[(size_t) b];
                if (! st.running)
                    continue;
                const bool ms = s.bands[(size_t) b].stereo != mb::Stereo::leftRight;
                const float bl = linBands[(size_t) b][0], br = linBands[(size_t) b][1];
                const float a = ms ? 0.5f * (bl + br) : bl, c = ms ? 0.5f * (bl - br) : br;
                const float ga = dyn::fromDb (gainDb[(size_t) b][0]), gc = dyn::fromDb (gainDb[(size_t) b][1]);
                const float da = (ga - 1.0f) * a, dc = (gc - 1.0f) * c;
                yl += ms ? da + dc : da;
                yr += ms ? da - dc : dc;
                if (soloing)
                {
                    const float sel = st.soloSel.getCurrentValue();
                    const float oa = ga * a * sel, oc = gc * c * sel;
                    sl += ms ? oa + oc : oa;
                    sr += ms ? oa - oc : oc;
                }
            }
        }
        else
        {
            float al = xl, ar = xr;
            if (la > 0)
            {
                const int rp = (audioPos + 1) % (la + 1);
                audioDelay[0][(size_t) audioPos] = xl;
                audioDelay[1][(size_t) audioPos] = xr;
                al = audioDelay[0][(size_t) rp];
                ar = audioDelay[1][(size_t) rp];
                audioPos = (audioPos + 1) % (la + 1);
            }

            yl = al;
            yr = ar;
            for (int b = 0; b < maxBands; ++b)
            {
                auto& st = bands[(size_t) b];
                if (! st.running)
                    continue;
                const bool ms = s.bands[(size_t) b].stereo != mb::Stereo::leftRight;
                const float in[2] = { ms ? 0.5f * (yl + yr) : yl, ms ? 0.5f * (yl - yr) : yr };
                float delta[2];
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float gdb = gainDb[(size_t) b][(size_t) ch];
                    const float t = gdb * ln10over20 / (float) st.order;
                    const float cc = std::exp (t), sq = std::exp (0.5f * t);
                    float v = in[ch];
                    if (! st.loOpen)
                        v = st.loShelf[(size_t) ch].process (v, st.order, st.k.data(), st.Wlo, cc, sq);
                    if (! st.hiOpen)
                        v = st.hiShelf[(size_t) ch].process (v, st.order, st.k.data(), st.Whi, 1.0f / cc, 1.0f / sq);
                    if (st.loOpen && gdb != 0.0f)
                        v *= dyn::fromDb (gdb);
                    delta[ch] = v - in[ch];
                }
                const float preL = yl, preR = yr;
                yl += ms ? delta[0] + delta[1] : delta[0];
                yr += ms ? delta[0] - delta[1] : delta[1];

                // Mute: zur Bandsperre überblenden (Eingang dieses Bandes ohne das Band)
                const float muted = 1.0f - st.mute.getCurrentValue();
                if (muted > 0.0f)
                {
                    if (! st.stopRunning)
                    {
                        for (auto& f : st.stop) f.reset();
                        st.stopRunning = true;
                    }
                    const float pre[2] = { preL, preR };
                    float stop[2];
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        auto& f = st.stop[(size_t) ch];
                        const float x = pre[ch];
                        if (st.loOpen && st.hiOpen) { stop[ch] = 0.0f; continue; }
                        const float lowPart = st.loOpen ? 0.0f : f.loLp.process (x);
                        const float highPart = st.loOpen ? x : st.hpSign * f.loHp.process (x);
                        if (st.hiOpen) { stop[ch] = lowPart; continue; }
                        const float lowComp = st.loOpen ? 0.0f : f.apLp.process (lowPart) + st.hpSign * f.apHp.process (lowPart);
                        stop[ch] = lowComp + st.hpSign * f.hiHp.process (highPart);
                    }
                    yl += muted * (stop[0] - yl);
                    yr += muted * (stop[1] - yr);
                }
                else
                {
                    st.stopRunning = false;
                }

                if (soloing)
                {
                    // Abhören: Band als Bandpass aus dem (verzögerten) Eingang, mit seiner Verstärkung
                    const float sa = ms ? 0.5f * (al + ar) : al, sc = ms ? 0.5f * (al - ar) : ar;
                    const float pa = st.soloLp[0].process (st.soloHp[0].process (sa)) * dyn::fromDb (gainDb[(size_t) b][0]);
                    const float pc = st.soloLp[1].process (st.soloHp[1].process (sc)) * dyn::fromDb (gainDb[(size_t) b][1]);
                    const float sel = st.soloSel.getCurrentValue();
                    sl += (ms ? pa + pc : pa) * sel;
                    sr += (ms ? pa - pc : pc) * sel;
                }
            }
        }

        if (soloing)
        {
            yl += soloAmount * (sl - yl);
            yr += soloAmount * (sr - yr);
        }

        const float m = mix.getNextValue();
        if (m < 1.0f)
        {
            yl = dryL + m * (yl - dryL);
            yr = dryR + m * (yr - dryR);
        }

        const float og = outGain.getNextValue();
        L[i] = yl * og;
        if (R != nullptr)
            R[i] = yr * og;
    }

    for (int b = 0; b < maxBands; ++b)
    {
        meter.gainDb[(size_t) b].store (bands[(size_t) b].running ? meterGain[(size_t) b] : 0.0f);
        meter.levelDb[(size_t) b].store (meterLevel[(size_t) b]);
    }
}
