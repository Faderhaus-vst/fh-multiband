#pragma once

// FH Multiband im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Multiband",
// mockups/quelle/Multiband.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   Anzeige     Analyzer (Eingang als Fläche, Ausgang als Linie, Spitzen blass), je Band der mögliche Bereich (Range,
//               gestrichelt) und die aktuelle Regelung als Fläche in Bandfarbe, Gesamtkurve, Chips "n −5.4" je Band,
//               Grenzen des gewählten Bandes als Chips (waagerecht ziehen), FREEZE und Skala (±6/12/24/36 dB).
//               Doppelklick in eine Lücke legt ein Band an, Band ziehen = verschieben und Range, Mausrad = Threshold,
//               Rechtsklick = Menü, Entf = löschen.
//   Konsole     übernimmt die Farbe des gewählten Bandes: Band-Pillen, Compression/Expansion, Threshold als Ring, Ratio,
//               Range, Attack, Release, Level, Pan, Knee/Lookahead/Link/SC Low/SC High als Bogenschieber, SOLO, MUTE,
//               DELETE, Slope, Stereo, Sidechain.
//   Fuß         Phase, Analyzer, Lookahead, Input, Mix, Output.
//
// Grundfarbe neutral, Bänder nach Frequenz gefärbt (bcol im Mockup): tief warm, Mitte grün, hoch blau/violett.

#include "FhPro.h"
#include "Analyzer.h"
#include "FhSmooth.h"
#include "MultibandParams.h"
#include <functional>
#include <vector>

namespace mbui
{
    namespace pro = pb::pro;

    inline float hzOf (float x)   { return 20.0f * std::pow (1000.0f, (x - 14.0f) / 912.0f); }
    inline float xOf (double hz)  { return 14.0f + (float) (std::log (juce::jlimit (20.0, 20000.0, hz) / 20.0) / std::log (1000.0)) * 912.0f; }

    /** HSL nach RGB wie hx() im Mockup (h in Grad, s und l in Prozent). */
    inline juce::Colour hsl (float h, float s, float l)
    {
        s /= 100.0f;
        l /= 100.0f;
        const float a = s * juce::jmin (l, 1.0f - l);
        const auto f = [&] (float n)
        {
            const float k = std::fmod (n + h / 30.0f, 12.0f);
            return l - a * juce::jmax (-1.0f, juce::jmin (juce::jmin (k - 3.0f, 9.0f - k), 1.0f));
        };
        const auto c = [] (float v) { return (juce::uint8) juce::roundToInt (juce::jlimit (0.0f, 1.0f, v) * 255.0f); };
        return juce::Colour (c (f (0.0f)), c (f (8.0f)), c (f (4.0f)));
    }

    /** Bandfarbe nach Lage (bcol im Mockup): Mitte des Bandes auf der Frequenzachse -> Farbton 350..275 Grad. */
    inline juce::Colour bandColour (const mb::Band& b, bool dark)
    {
        const float pos = juce::jlimit (0.0f, 1.0f, (float) (std::log (std::sqrt ((double) b.loHz * b.hiHz) / 20.0) / std::log (1000.0)));
        const float h = std::fmod (350.0f + pos * 285.0f, 360.0f);
        const float gS = (h > 80.0f && h < 170.0f) ? 0.78f : 1.0f;
        return dark ? hsl (h, 76.0f * gS, 62.0f) : hsl (h, 62.0f * gS, (h > 40.0f && h < 190.0f) ? 32.0f : 40.0f);
    }

    inline void setParam (juce::AudioProcessorValueTreeState& p, const juce::String& id, float v)
    {
        if (auto* prm = p.getParameter (id))
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost (prm->convertTo0to1 (v));
            prm->endChangeGesture();
        }
    }

    inline void showChoices (juce::Component& target, pro::ParamRef& param)
    {
        const auto items = param.choices();
        const int current = juce::roundToInt (param.plain());
        juce::PopupMenu menu;
        for (int i = 0; i < items.size(); ++i)
            menu.addItem (i + 1, items[i], true, i == current);
        auto* lnf = dynamic_cast<pro::LookAndFeel*> (&target.getLookAndFeel());
        if (lnf != nullptr)
            menu.setLookAndFeel (lnf);
        auto options = lnf != nullptr ? lnf->menuOptions (target) : juce::PopupMenu::Options().withTargetComponent (&target);
        auto* state = param.get();
        menu.showMenuAsync (options, [state] (int result)
        {
            if (result <= 0 || state == nullptr)
                return;
            state->beginChangeGesture();
            state->setValueNotifyingHost (state->convertTo0to1 ((float) (result - 1)));
            state->endChangeGesture();
        });
    }

    //==============================================================================
    /** Kleines Schild 20 hoch mit Rand (SOLO, MUTE, DELETE): an einen Bool-Parameter oder als Aktion. */
    class SmallTag : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        SmallTag (juce::AudioProcessorValueTreeState& p, const juce::String& id, const juce::String& key) : textKey (key)
        {
            if (id.isNotEmpty())
                param = std::make_unique<pro::ParamRef> (p, id);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        std::function<void()> onClick;

        int preferredWidth() const
        {
            return (int) std::ceil (9.0f + 6.0f + 6.0f + pro::textWidth (textFont(), pro::upper (pb::tr (textKey))) + 9.0f + 2.0f);
        }

        void setTopCentre (int x, int top)   { const int w = preferredWidth(); setBounds (x - w / 2, top, w, 20); }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const bool on = param != nullptr && param->value01() > 0.5f;
            const auto b = getLocalBounds().toFloat().reduced (0.5f);
            if (on)
            {
                g.setColour (look.A (look.dark ? 0.16f : 0.12f));
                g.fillRoundedRectangle (b, 10.0f);
            }
            else if (isMouseOver())
            {
                g.setColour (T.ctrl);
                g.fillRoundedRectangle (b, 10.0f);
            }
            g.setColour (on ? acc : T.line2);
            g.drawRoundedRectangle (b, 10.0f, 1.0f);
            const auto dot = juce::Rectangle<float> (9.5f, b.getCentreY() - 3.0f, 6.0f, 6.0f);
            if (on)
            {
                g.setColour (acc.withAlpha (0.45f));
                g.fillEllipse (dot.expanded (2.0f));
                g.setColour (acc);
                g.fillEllipse (dot);
            }
            else
            {
                g.setColour (T.faint);
                g.drawEllipse (dot.reduced (0.75f), 1.5f);
            }
            pro::drawText (g, pro::upper (pb::tr (textKey)), b.withTrimmedLeft (21.0f).withTrimmedRight (8.0f), textFont(),
                           on ? (look.dark ? acc : pro::mix (acc, juce::Colours::black, 0.75f)) : T.muted, juce::Justification::centredLeft);
        }

        void mouseEnter (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            if (param != nullptr)
                param->setOnce01 (param->value01() > 0.5f ? 0.0f : 1.0f);
            if (onClick)
                onClick();
            repaint();
        }

    private:
        static juce::Font textFont()   { return pro::font (10.0f, pro::Weight::bold, 0.14f); }
        std::unique_ptr<pro::ParamRef> param;
        juce::String textKey;
    };

    //==============================================================================
    /** Auswahlfeld mit Beschriftung darüber und ‹ Wert › (Slope, Stereo, Sidechain). Klick auf den Wert: Liste. */
    class StepField : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        StepField (juce::AudioProcessorValueTreeState& p, const juce::String& id, const juce::String& key, int minW)
            : param (p, id), captionKey (key), minWidth (minW) {}

        static constexpr int width = 132, height = 14 + 3 + 22;
        void setTopCentre (int x, int top)   { setBounds (x - width / 2, top, width, height); }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            pro::drawText (g, pro::upper (pb::tr (captionKey)), { 0.0f, 0.0f, (float) width, 14.0f },
                           pro::font (9.5f, pro::Weight::bold, 0.14f), T.muted);
            const auto v = valueBox();
            g.setColour (isMouseOver() ? T.ctrlHi : T.ctrl);
            g.fillRoundedRectangle (v, 11.0f);
            g.setColour (T.line2);
            g.drawRoundedRectangle (v.reduced (0.5f), 10.5f, 1.0f);
            pro::drawText (g, param.text(), v, valueFont(), T.text);
            const auto af = pro::font (14.0f, pro::Weight::regular);
            pro::drawText (g, juce::String::charToString ((juce::juce_wchar) 0x2039), arrow (false), af, T.muted);
            pro::drawText (g, juce::String::charToString ((juce::juce_wchar) 0x203a), arrow (true), af, T.muted);
        }

        void mouseEnter (const juce::MouseEvent&) override  { repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { repaint(); }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            const int n = param.numChoices();
            const int cur = juce::roundToInt (param.plain());
            if (arrow (false).contains (e.position))      param.setOncePlain ((float) ((cur + n - 1) % n));
            else if (arrow (true).contains (e.position))  param.setOncePlain ((float) ((cur + 1) % n));
            else if (valueBox().contains (e.position))    showChoices (*this, param);
            repaint();
        }

    private:
        static juce::Font valueFont()   { return pro::font (11.5f, pro::Weight::bold); }

        juce::Rectangle<float> valueBox() const
        {
            const float w = juce::jmax ((float) minWidth, std::ceil (pro::textWidth (valueFont(), param.text())) + 16.0f + 2.0f);
            return { (float) width * 0.5f - w * 0.5f, 17.0f, w, 22.0f };
        }

        juce::Rectangle<float> arrow (bool right) const
        {
            const auto v = valueBox();
            return right ? juce::Rectangle<float> (v.getRight() + 1.0f, 17.0f, 14.0f, 22.0f)
                         : juce::Rectangle<float> (v.getX() - 15.0f, 17.0f, 14.0f, 22.0f);
        }

        pro::ParamRef param;
        juce::String captionKey;
        int minWidth;
    };

    //==============================================================================
    /** Konsole eines Bandes: alle Bedienelemente an die Parameter "b<n>…", eigener Akzent = Bandfarbe. */
    class BandConsole : public juce::Component, public pro::LookHolder
    {
    public:
        BandConsole (juce::AudioProcessorValueTreeState& p, int b)
            : band (b),
              mode (p, mb::id (b, "mode"), 22, 9, 11.0f),
              threshold (p, mb::id (b, "thr")),
              ratio (p, mb::id (b, "ratio"), 60), range (p, mb::id (b, "range"), 60), attack (p, mb::id (b, "att"), 60),
              release (p, mb::id (b, "rel"), 60), level (p, mb::id (b, "level"), 56), pan (p, mb::id (b, "pan"), 48),
              knee (p, mb::id (b, "knee"), 78), lookahead (p, mb::id (b, "la"), 78), link (p, mb::id (b, "link"), 78),
              scLo (p, mb::id (b, "sclo"), 78), scHi (p, mb::id (b, "schi"), 78),
              solo (p, mb::id (b, "solo"), "label.solo"), mute (p, mb::id (b, "mute"), "label.mute"), del (p, {}, "label.delete"),
              slope (p, mb::id (b, "slope"), "label.slope", 74), stereo (p, mb::id (b, "stereo"), "label.stereo", 74),
              sidechain (p, mb::id (b, "sc"), "label.sidechain", 62)
        {
            setInterceptsMouseClicks (false, true);
            for (juce::Component* c : std::initializer_list<juce::Component*> {
                     &mode, &threshold, &ratio, &range, &attack, &release, &level, &pan, &knee, &lookahead, &link, &scLo, &scHi,
                     &solo, &mute, &del, &slope, &stereo, &sidechain })
                addAndMakeVisible (c);

            const std::pair<pro::Control*, const char*> captions[] = {
                { &threshold, "label.threshold" }, { &ratio, "label.ratio" }, { &range, "label.range" }, { &attack, "label.attack" },
                { &release, "label.release" }, { &level, "label.level" }, { &pan, "label.pan" }, { &knee, "label.knee" },
                { &lookahead, "label.lookahead" }, { &link, "label.link" }, { &scLo, "label.scLo" }, { &scHi, "label.scHi" } };
            for (auto& [c, key] : captions)
                c->setCaptionKey (key);
            ratio.setFormatter ([] (float v) { return pro::fmt::ratio (v); });
            pan.setFormatter ([] (float v)
            {
                if (std::abs (v) < 0.5f)
                    return juce::String ("C");
                return juce::String (v < 0.0f ? "L " : "R ") + juce::String (juce::roundToInt (std::abs (v)));
            });
            solo.setTooltip (pb::tr ("tip.solo"));
            mute.setTooltip (pb::tr ("tip.mute"));
            del.setTooltip (pb::tr ("tip.delete"));
        }

        const int band;
        SmallTag& deleteTag()   { return del; }

        void layout (int top)
        {
            setBounds (0, top, 960, 212);
            mode.setBounds (18, 6 + 22 + 8, mode.preferredSize().x, 22);
            threshold.setTopCentre (290, 4);
            const auto kn = [] (pro::Knob& k, int x, int sz) { k.setTopCentre (x, 60 - (sz + 12) / 2); };
            kn (ratio, 410, 60);
            kn (range, 512, 60);
            kn (attack, 614, 60);
            kn (release, 716, 60);
            kn (level, 820, 56);
            kn (pan, 910, 48);
            knee.setTopCentre (410, 128);
            lookahead.setTopCentre (512, 128);
            link.setTopCentre (614, 128);
            scLo.setTopCentre (716, 128);
            scHi.setTopCentre (820, 128);
            solo.setTopCentre (46, 104);
            mute.setTopCentre (112, 104);
            del.setTopCentre (180, 104);
            // ohne Überlappung: Schilder dicht an dicht wie im Mockup, bei langen Texten (Deutsch) nach rechts schieben
            const int x1 = juce::jmax (mute.getX(), solo.getRight() + 2);
            mute.setTopLeftPosition (x1, mute.getY());
            del.setTopLeftPosition (juce::jmax (del.getX(), mute.getRight() + 2), del.getY());
            slope.setTopCentre (64, 134);
            stereo.setTopCentre (170, 134);
            sidechain.setTopCentre (910, 128);
        }

        /** Akzent, Aktivität (Lookahead nur mit globalem Lookahead, Pan/Link bei L/R und M/S, SC-Filter bei eigenem Bereich). */
        void update (const pro::Look& base, const mb::Band& b, bool globalLookahead, float activityDb)
        {
            const auto next = pro::Look::make (base.dark, { bandColour (b, true), bandColour (b, false), bandColour (b, false) }, base.bypassed);
            if (next.dark != look.dark || next.bypassed != look.bypassed || next.accent.dark != look.accent.dark
                || next.accent.light != look.accent.light)
            {
                look = next;
                repaint();
            }
            lookahead.setActive (globalLookahead);
            const bool lrOrMs = b.stereo == mb::Stereo::leftRight || b.stereo == mb::Stereo::midSide;
            pan.setActive (lrOrMs);
            link.setActive (lrOrMs);
            scLo.setActive (b.scCustom);
            scHi.setActive (b.scCustom);
            pan.setCaptionKey (b.stereo == mb::Stereo::midSide ? "label.midSide" : "label.pan");
            threshold.setActivityDb (activityDb);
        }

    private:
        pro::Pills mode;
        pro::RingKnob threshold;
        pro::Knob ratio, range, attack, release, level, pan;
        pro::ArcSlider knee, lookahead, link, scLo, scHi;
        SmallTag solo, mute, del;
        StepField slope, stereo, sidechain;
    };

    //==============================================================================
    /** Band-Pillen "BAND 1 2 3 +" links oben in der Konsole (nur angelegte Bänder, + legt eins an). */
    class BandTabs : public juce::Component, public pro::LookHolder
    {
    public:
        explicit BandTabs (mb::Values& v) : values (v) {}

        std::function<void (int)> onSelect;
        std::function<void()> onAdd;
        int selected = -1;

        void paint (juce::Graphics& g) override
        {
            const auto& lk = look;
            const auto& T = lk.tokens();
            const auto cap = pro::upper (pb::tr ("label.band"));
            const auto cf = pro::font (10.5f, pro::Weight::bold, 0.13f);
            const float cw = std::ceil (pro::textWidth (cf, cap)) + 1.0f;
            pro::drawText (g, cap, { 0.0f, 0.0f, cw, 22.0f }, cf, T.muted, juce::Justification::centredLeft);
            items.clear();
            juce::StringArray texts;
            int sel = -1;
            for (int b = 0; b < mb::maxBands; ++b)
                if (values.band (b).used)
                {
                    if (b == selected)
                        sel = texts.size();
                    texts.add (juce::String (b + 1));
                    items.push_back (b);
                }
            if ((int) items.size() < mb::maxBands)
            {
                texts.add ("+");
                items.push_back (-1);
            }
            widths = pro::Pills::draw (g, { cw + 8.0f, 0.0f, (float) getWidth() - cw - 8.0f, 22.0f }, texts, sel, 22, 8, 11.0f, 2.0f, look);
            x0 = cw + 8.0f;
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (! e.mouseWasClicked())
                return;
            float x = x0;
            for (size_t i = 0; i < widths.size() && i < items.size(); ++i)
            {
                if (e.position.x >= x && e.position.x < x + widths[i])
                {
                    if (items[i] < 0) { if (onAdd) onAdd(); }
                    else if (onSelect) onSelect (items[i]);
                    return;
                }
                x += widths[i] + 2.0f;
            }
        }

    private:
        mb::Values& values;
        std::vector<int> items;
        std::vector<float> widths;
        float x0 = 0.0f;
    };

    //==============================================================================
    /** Anzeige 0..960 x 308: Analyzer, Bänder, Gesamtkurve, Chips, FREEZE, Skala. */
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Display (juce::AudioProcessorValueTreeState& p, mb::Values& v, Analyzer& a, mb::Meter& m, std::function<double()> rate)
            : params (p), values (v), analyzer (a), meter (m), sampleRate (std::move (rate))
        {
            setWantsKeyboardFocus (true);
        }

        std::function<void (int)> onSelect;
        int selected = -1;
        bool frozen = false;

        float viewRange() const
        {
            const int r = (int) params.state.getProperty (rangeProperty, 12);
            return (float) (r == 6 || r == 12 || r == 24 || r == 36 ? r : 12);
        }

        float liveGain (int b) const   { return frozenGain[(size_t) b]; }

        /** Je Bild (dt = Sekunden seit dem letzten). */
        void update (double dt)
        {
            const bool analyzing = juce::roundToInt (values.analyzer->load()) >= 1;
            if (frozen)
                return;
            if (analyzing)
                analyzer.update (dt);
            for (int b = 0; b < mb::maxBands; ++b)
                frozenGain[(size_t) b] = meter.gainDb[(size_t) b].load();
            // Pegel je Anzeigepunkt, leicht geglättet; Spitzen: langsam fallend (7,5 dB/s)
            const double sr = rate();
            const auto read = [&] (std::vector<float>& levels, Analyzer::Stream stream)
            {
                for (int i = 0; i <= N; ++i)
                    levels[(size_t) i] = spectrumDb (stream, i, sr);
                pb::smooth::gaussian (levels, 1.7f, scratch);
            };
            read (specIn, Analyzer::input);
            read (specOut, Analyzer::output);
            for (int i = 0; i <= N; ++i)
                peak[(size_t) i] = juce::jmax (specOut[(size_t) i], peak[(size_t) i] - 7.5f * (float) dt);
        }

        void createBand (float hz)
        {
            int free = -1;
            for (int b = 0; b < mb::maxBands && free < 0; ++b)
                if (! values.band (b).used)
                    free = b;
            if (free < 0)
                return;
            float gapLo = mb::minHz, gapHi = mb::maxHz;
            for (int o = 0; o < mb::maxBands; ++o)
            {
                const auto other = values.band (o);
                if (! other.used) continue;
                if (other.hiHz <= hz) gapLo = juce::jmax (gapLo, other.hiHz);
                if (other.loHz >= hz) gapHi = juce::jmin (gapHi, other.loHz);
            }
            float lo = juce::jmax (gapLo, hz / 2.0f), hi = juce::jmin (gapHi, hz * 2.0f);
            if (lo < 28.0f && gapLo <= mb::minHz) lo = mb::minHz;
            if (hi > 15000.0f && gapHi >= mb::maxHz) hi = mb::maxHz;
            if (hi / lo < minRatio())
                return;
            const std::pair<const char*, float> defaults[] = { { "slope", 2.0f }, { "mode", 0.0f }, { "thr", -18.0f }, { "range", -12.0f }, { "ratio", 4.0f },
                                                               { "knee", 6.0f }, { "att", 10.0f }, { "rel", 150.0f }, { "la", 5.0f }, { "level", 0.0f },
                                                               { "pan", 0.0f }, { "solo", 0.0f }, { "mute", 0.0f }, { "sc", 0.0f }, { "sclo", 20.0f },
                                                               { "schi", 20000.0f }, { "link", 1.0f }, { "stereo", 0.0f } };
            for (const auto& d : defaults)
                setParam (params, mb::id (free, d.first), d.second);
            setParam (params, mb::id (free, "lo"), lo);
            setParam (params, mb::id (free, "hi"), hi);
            setParam (params, mb::id (free, "used"), 1.0f);
            if (onSelect) onSelect (free);
        }

        /** "+": neues Band in der größten Lücke. */
        void addInLargestGap()
        {
            std::vector<std::pair<float, float>> used;
            for (int b = 0; b < mb::maxBands; ++b)
                if (const auto band = values.band (b); band.used)
                    used.push_back ({ band.loHz, band.hiHz });
            std::sort (used.begin(), used.end());
            float best = 0.0f, bestHz = 1000.0f, prev = mb::minHz;
            used.push_back ({ mb::maxHz, mb::maxHz });
            for (auto& [lo, hi] : used)
            {
                const float span = std::log (lo / prev);
                if (span > best) { best = span; bestHz = std::sqrt (lo * prev); }
                prev = juce::jmax (prev, hi);
            }
            createBand (bestHz);
        }

        void deleteBand (int b)
        {
            setParam (params, mb::id (b, "used"), 0.0f);
            setParam (params, mb::id (b, "solo"), 0.0f);
            hovered = -1;
            repaint();
        }

        bool hitTest (int, int y) override   { return y < 300; }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const double sr = rate();
            const auto settings = values.settings();
            const float R = viewRange();

            // Raster
            for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
            {
                const bool decade = hz == 100.0f || hz == 1000.0f || hz == 10000.0f;
                g.setColour (decade ? T.grid2 : T.grid);
                g.fillRect (juce::Rectangle<float> (xOf (hz) - 0.5f, 8.0f, 1.0f, 272.0f));
                const juce::String l = hz >= 1000.0f ? juce::String (juce::roundToInt (hz / 1000.0f)) + "k" : juce::String (juce::roundToInt (hz));
                pro::drawText (g, l, { xOf (hz) + 4.0f, 284.0f, 40.0f, pro::lineHeight (10.0f) }, scaleFont(), T.faint, juce::Justification::centredLeft);
            }
            for (int k = -4; k <= 4; ++k)
            {
                const float d = R * (float) k / 4.0f;
                if (k != 0)
                {
                    g.setColour (T.grid);
                    g.fillRect (juce::Rectangle<float> (14.0f, Y (d) - 0.5f, 912.0f, 1.0f));
                }
                const juce::String l = k == 0 ? juce::String ("0")
                                              : (k > 0 ? "+" : pro::fmt::realMinus ("-")) + juce::String (juce::roundToInt (std::abs (d)));
                pro::drawText (g, l, { 900.0f, Y (d) - 7.0f, 46.0f, pro::lineHeight (10.0f) }, scaleFont(), T.faint, juce::Justification::centredRight);
            }

            // Analyzer
            {
                juce::Graphics::ScopedSaveState s (g);
                g.reduceClipRegion (juce::Rectangle<int> (14, 8, 912, 273));
                const int mode = juce::roundToInt (values.analyzer->load());
                if (mode >= 1)
                {
                    const auto fillC = look.dark ? juce::Colour (170, 178, 190).withAlpha (0.16f) : juce::Colour (80, 88, 100).withAlpha (0.12f);
                    const auto lineC = look.dark ? juce::Colour (230, 234, 240).withAlpha (0.55f) : juce::Colour (40, 44, 50).withAlpha (0.45f);
                    juce::Path in, out, pk;
                    std::vector<juce::Point<float>> pts ((size_t) N + 1);
                    const auto add = [&] (juce::Path& path, const auto& levels, bool startNew)
                    {
                        for (int i = 0; i <= N; ++i)
                            pts[(size_t) i] = { 14.0f + (float) i * 912.0f / (float) N, SY (levels[(size_t) i]) };
                        pb::smooth::addCurve (path, pts, startNew);
                    };
                    in.startNewSubPath (14.0f, 280.0f);
                    if (mode == 2)
                        add (in, specIn, false);
                    add (out, specOut, true);
                    add (pk, peak, true);
                    in.lineTo (926.0f, 280.0f);
                    in.closeSubPath();
                    if (mode == 2)
                    {
                        g.setColour (fillC);
                        g.fillPath (in);
                    }
                    g.setColour (lineC);
                    g.strokePath (out, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                    g.setColour (lineC.withMultipliedAlpha (0.45f));
                    g.strokePath (pk, juce::PathStrokeType (1.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                }

                // Bänder
                bool anySolo = false;
                for (const auto& b : settings.bands)
                    anySolo = anySolo || (b.used && b.solo);
                const bool linearMode = settings.phase == mb::Phase::linear;
                std::vector<double> total ((size_t) T_N + 1, 1.0), linearSum ((size_t) T_N + 1, 1.0);

                for (int b = 0; b < mb::maxBands; ++b)
                {
                    const auto& band = settings.bands[(size_t) b];
                    if (! band.used)
                        continue;
                    const bool sel = b == selected;
                    const bool faded = band.mute || (anySolo && ! band.solo);
                    const auto col = faded ? T.faint : bandColour (band, look.dark);
                    const float live = band.mute ? 0.0f : frozenGain[(size_t) b];
                    const double f0 = juce::jmax (20.0, band.loHz / 5.0), f1 = juce::jmin (20000.0, band.hiHz * 5.0);
                    juce::Path pot, potL, cur, curL;
                    for (int j = 0; j <= 120; ++j)
                    {
                        const double hz = f0 * std::pow (f1 / f0, j / 120.0);
                        const float x = xOf (hz);
                        const float yp = Yc (dbOf (mb::response (band, band.rangeDb + band.levelDb, hz, sr, settings.phase)));
                        const float yc = Yc (dbOf (mb::response (band, live + band.levelDb, hz, sr, settings.phase)));
                        if (j == 0) { pot.startNewSubPath (x, yp); potL.startNewSubPath (x, yp); cur.startNewSubPath (x, yc); curL.startNewSubPath (x, yc); }
                        else        { pot.lineTo (x, yp); potL.lineTo (x, yp); cur.lineTo (x, yc); curL.lineTo (x, yc); }
                    }
                    for (auto* p : { &pot, &cur })
                    {
                        p->lineTo (xOf (f1), Z);
                        p->lineTo (xOf (f0), Z);
                        p->closeSubPath();
                    }
                    const float op = sel ? 1.0f : 0.75f;
                    g.setColour (col.withAlpha (sel ? (look.dark ? 0.16f : 0.13f) : (look.dark ? 0.10f : 0.08f)));
                    g.fillPath (pot);
                    juce::Path dashed;
                    const float dash[] = { 5.0f, 4.0f };
                    juce::PathStrokeType (1.2f).createDashedStroke (dashed, potL, dash, 2);
                    g.setColour (col.withAlpha (op));
                    g.fillPath (dashed);
                    g.setColour (col.withAlpha (sel ? (look.dark ? 0.55f : 0.42f) : (look.dark ? 0.4f : 0.3f)));
                    g.fillPath (cur);
                    g.setColour ((look.dark ? pro::mix (juce::Colours::white, col, 0.4f) : col).withAlpha (op));
                    g.strokePath (curL, juce::PathStrokeType (sel ? 2.2f : 1.5f));

                    if (sel)
                    {
                        for (float hz : { band.loHz, band.hiHz })
                        {
                            if ((hz == band.loHz && mb::isLoOpen (hz)) || (hz == band.hiHz && mb::isHiOpen (hz)))
                                continue;
                            juce::Path line, d2;
                            line.startNewSubPath (xOf (hz), 8.0f);
                            line.lineTo (xOf (hz), 280.0f);
                            const float dd[] = { 3.0f, 4.0f };
                            juce::PathStrokeType (1.0f).createDashedStroke (d2, line, dd, 2);
                            g.setColour (col.withAlpha (0.8f));
                            g.fillPath (d2);
                        }
                        g.setColour (col.withAlpha (0.9f));
                        g.fillRoundedRectangle (rangeHandle (band), 2.0f);
                    }
                    const float cx = xOf (std::sqrt ((double) band.loHz * band.hiHz));
                    const float r = (sel ? 7.0f : 5.0f) * (hovered == b ? pro::interact::hoverGrow : 1.0f);
                    const auto dot = juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre ({ cx, Yc (live + band.levelDb) });
                    g.setColour (sel ? col : (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white));
                    g.fillEllipse (dot);
                    g.setColour (col);
                    g.drawEllipse (dot, 2.0f);

                    for (int i = 0; i <= T_N; ++i)
                    {
                        const double m = mb::response (band, live + band.levelDb, totalHz (i), sr, settings.phase);
                        if (linearMode) linearSum[(size_t) i] += m - 1.0;
                        else            total[(size_t) i] *= m;
                    }
                }

                // Gesamtkurve
                juce::Path tot;
                for (int i = 0; i <= T_N; ++i)
                {
                    const double m = linearMode ? std::abs (linearSum[(size_t) i]) : total[(size_t) i];
                    const float x = xOf (totalHz (i)), y = Yc (dbOf (m));
                    if (i == 0) tot.startNewSubPath (x, y); else tot.lineTo (x, y);
                }
                const auto totC = look.dark ? juce::Colour (0xffe9edf2) : juce::Colour (0xff2a3038);
                pro::strokeGlow (g, tot, totC, 0.0f, 7.0f, 0.14f);
                g.setColour (totC);
                g.strokePath (tot, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            g.setColour (T.grid2);
            g.fillRect (juce::Rectangle<float> (14.0f, Z - 0.6f, 912.0f, 1.2f));

            // Chips je Band
            for (int b = 0; b < mb::maxBands; ++b)
            {
                const auto& band = settings.bands[(size_t) b];
                if (! band.used)
                    continue;
                const auto r = badge (b, band);
                const bool sel = b == selected;
                const auto col = bandColour (band, look.dark);
                const float op = band.mute ? 0.4f : 1.0f;
                g.setColour ((sel ? col : (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white)).withMultipliedAlpha (op));
                g.fillRoundedRectangle (r, 10.0f);
                g.setColour (col.withMultipliedAlpha (op));
                g.drawRoundedRectangle (r.reduced (0.5f), 9.5f, 1.0f);
                const auto [n, gr] = badgeTexts (b, band);
                const float w1 = pro::textWidth (badgeFont(), n);
                const float w2 = gr.isEmpty() ? 0.0f : 5.0f + pro::textWidth (badgeGrFont(), gr);
                const float x = r.getCentreX() - (w1 + w2) * 0.5f;
                const auto onSel = look.dark ? juce::Colour (0xff111111) : juce::Colours::white;
                pro::drawText (g, n, { x, r.getY(), w1 + 1.0f, r.getHeight() }, badgeFont(), (sel ? onSel : T.text).withMultipliedAlpha (op),
                               juce::Justification::centredLeft);
                if (gr.isNotEmpty())
                    pro::drawText (g, gr, { x + w1 + 5.0f, r.getY(), w2, r.getHeight() }, badgeGrFont(),
                                   (sel ? onSel : T.muted).withMultipliedAlpha (0.8f * op), juce::Justification::centredLeft);
            }

            // Grenzen des gewählten Bandes als Chips
            if (selected >= 0 && settings.bands[(size_t) selected].used)
            {
                const auto& band = settings.bands[(size_t) selected];
                const auto col = bandColour (band, look.dark);
                for (int e : { -1, 1 })
                {
                    if (! edgeVisible (band, e))
                        continue;
                    const auto r = edgeChip (band, e);
                    g.setColour (look.dark ? juce::Colour (0xff16181b) : juce::Colours::white);
                    g.fillRoundedRectangle (r, 10.0f);
                    g.setColour (col);
                    g.drawRoundedRectangle (r.reduced (0.5f), 9.5f, dragBand == selected && dragEdge == e ? 1.6f : 1.0f);
                    pro::drawText (g, edgeText (band, e), r, edgeFont(), T.text);
                }
                if (dragBand == selected && dragEdge == 0)   // Range beim Ziehen
                {
                    const auto txt = pb::tr ("label.range") + " " + pro::fmt::db (band.rangeDb);
                    const auto h = rangeHandle (band);
                    const pro::Look chipLook = pro::Look::make (look.dark, { col, col, col });
                    pro::drawChip (g, { h.getRight() + 8.0f, juce::jlimit (10.0f, 250.0f, h.getCentreY() - 11.0f) }, txt, chipLook);
                }
            }

            // FREEZE und Skala
            drawButton (g, look, freezeButton(), "FREEZE", frozen, false);
            drawButton (g, look, scaleButton(), juce::String (juce::CharPointer_UTF8 ("\xc2\xb1")) + juce::String ((int) R) + " dB", false, true);

            if (! anyBand (settings))
                pro::drawText (g, pb::tr ("label.empty"), { 14.0f, 100.0f, 912.0f, 30.0f }, pro::font (15.0f, pro::Weight::semiBold), T.muted);
        }

        //--- Maus ------------------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            int edge = 0;
            const int h = hit (e.position, edge);
            if (h != hovered)
            {
                hovered = h;
                repaint();
            }
            const bool button = freezeButton().contains (e.position) || scaleButton().contains (e.position) || badgeAt (e.position) >= 0;
            setMouseCursor (button ? juce::MouseCursor::PointingHandCursor
                          : h >= 0 ? (edge != 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::DraggingHandCursor)
                                   : juce::MouseCursor::CrosshairCursor);
        }

        void mouseExit (const juce::MouseEvent&) override   { hovered = -1; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            grabKeyboardFocus();
            if (scaleButton().contains (e.position))
            {
                const int r = (int) viewRange();
                params.state.setProperty (rangeProperty, r == 6 ? 12 : r == 12 ? 24 : r == 24 ? 36 : 6, nullptr);
                repaint();
                return;
            }
            if (freezeButton().contains (e.position))
            {
                frozen = ! frozen;
                repaint();
                return;
            }
            if (const int b = badgeAt (e.position); b >= 0 && ! e.mods.isPopupMenu())
            {
                if (onSelect) onSelect (b);
                return;
            }
            int edge = 0;
            const int b = hit (e.position, edge);
            if (e.mods.isPopupMenu())
            {
                if (b >= 0 && onSelect) onSelect (b);
                showMenu (b, e.position);
                return;
            }
            if (b < 0)
                return;
            if (onSelect) onSelect (b);
            dragBand = b;
            dragEdge = edge;
            dragStart = e.position;
            const auto band = values.band (b);
            startLo = band.loHz;
            startHi = band.hiHz;
            startRange = band.rangeDb;
            partner = edge != 0 ? neighbourTouching (b, edge) : -1;
            for (int id : bandsInDrag())
                for (auto* what : { "lo", "hi", "range" })
                    params.getParameter (mb::id (id, what))->beginChangeGesture();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragBand < 0)
                return;
            const float fine = e.mods.isShiftDown() ? pro::interact::fineFactor : 1.0f;
            const auto d = (e.position - dragStart) * fine;
            const float ratio = std::pow (1000.0f, d.x / 912.0f);
            float lo = startLo, hi = startHi, lowLimit, highLimit;
            limits (dragBand, lowLimit, highLimit);
            if (dragEdge < 0)
            {
                lo = juce::jlimit (partner >= 0 ? values.band (partner).loHz * minRatio() : lowLimit, hi / minRatio(), startLo * ratio);
                if (lo < 21.0f) lo = mb::minHz;
                setValue (mb::id (dragBand, "lo"), lo);
                if (partner >= 0) setValue (mb::id (partner, "hi"), lo);
            }
            else if (dragEdge > 0)
            {
                hi = juce::jlimit (lo * minRatio(), partner >= 0 ? values.band (partner).hiHz / minRatio() : highLimit, startHi * ratio);
                if (hi > 19000.0f) hi = mb::maxHz;
                setValue (mb::id (dragBand, "hi"), hi);
                if (partner >= 0) setValue (mb::id (partner, "lo"), hi);
            }
            else
            {
                if (! mb::isLoOpen (startLo) && ! mb::isHiOpen (startHi))
                {
                    const float r = juce::jlimit (lowLimit / startLo, highLimit / startHi, ratio);
                    setValue (mb::id (dragBand, "lo"), startLo * r);
                    setValue (mb::id (dragBand, "hi"), startHi * r);
                }
                const float range = juce::jlimit (-30.0f, 30.0f, startRange - d.y / 120.0f * viewRange());
                setValue (mb::id (dragBand, "range"), std::round (range * 10.0f) / 10.0f);
            }
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragBand < 0)
                return;
            for (int id : bandsInDrag())
                for (auto* what : { "lo", "hi", "range" })
                    params.getParameter (mb::id (id, what))->endChangeGesture();
            dragBand = -1;
            partner = -1;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (e.position.y > 280.0f || e.mods.isPopupMenu() || freezeButton().contains (e.position) || scaleButton().contains (e.position))
                return;
            int edge = 0;
            if (const int b = hit (e.position, edge); b >= 0)
            {
                if (edge != 0)   // Doppelklick auf eine Grenze: wieder offen bzw. Standard
                    return;
                setParam (params, mb::id (b, "range"), -12.0f);
                return;
            }
            createBand (hzOf (e.position.x));
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
        {
            int edge = 0;
            int b = hit (e.position, edge);
            if (b < 0)
                b = selected;
            if (b < 0 || ! values.band (b).used)
                return;
            const float delta = (std::abs (wheel.deltaY) > std::abs (wheel.deltaX) ? wheel.deltaY : -wheel.deltaX) * (wheel.isReversed ? -1.0f : 1.0f);
            const float stepDb = (delta > 0.0f ? 1.0f : -1.0f) * (e.mods.isShiftDown() ? 0.25f : 1.0f);
            setParam (params, mb::id (b, "thr"), juce::jlimit (-80.0f, 0.0f, values.band (b).thresholdDb + stepDb));
            if (onSelect) onSelect (b);
        }

        bool keyPressed (const juce::KeyPress& key) override
        {
            if ((key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) && selected >= 0)
            {
                deleteBand (selected);
                return true;
            }
            return false;
        }

        juce::String getTooltip() override   { return pb::tr ("label.hint"); }

    private:
        static constexpr const char* rangeProperty = "viewRange";
        static constexpr int N = 260, T_N = 200;
        static constexpr float Z = 140.0f;

        float Y (float db) const    { return Z - db / viewRange() * 120.0f; }
        float Yc (float db) const   { return juce::jlimit (6.0f, 284.0f, Y (db)); }
        static float SY (float db)  { return juce::jlimit (10.0f, 280.0f, 280.0f - (db + 72.0f) / 70.0f * 210.0f); }
        static float dbOf (double m) { return (float) (20.0 * std::log10 (juce::jmax (1.0e-6, m))); }
        static double totalHz (int i) { return 20.0 * std::pow (1000.0, i / (double) T_N); }
        static float minRatio()     { return std::pow (2.0f, 1.0f / 6.0f); }
        double rate() const         { const auto r = sampleRate ? sampleRate() : 0.0; return r > 0.0 ? r : 48000.0; }

        static juce::Font scaleFont()   { return pro::font (10.0f, pro::Weight::semiBold, 0.0f, true); }
        static juce::Font badgeFont()   { return pro::font (11.0f, pro::Weight::bold, 0.0f, true); }
        static juce::Font badgeGrFont() { return pro::font (11.0f, pro::Weight::semiBold, 0.0f, true); }
        static juce::Font edgeFont()    { return pro::font (10.5f, pro::Weight::bold, 0.0f, true); }

        /** Analyzer-Pegel bei Punkt i (0..N), 4,5 dB/Okt geneigt (rosa Rauschen liegt waagerecht). */
        float spectrumDb (Analyzer::Stream s, int i, double sr) const
        {
            const double hz = hzOf (14.0f + (float) i * 912.0f / (float) N);
            if (hz >= sr * 0.5)
                return -150.0f;
            const double width = hz * 0.1;
            return analyzer.levelDb (s, hz, width, sr) + 4.5f * (float) std::log2 (hz / 1000.0) - 6.0f;
        }

        static bool anyBand (const mb::Settings& s)
        {
            for (const auto& b : s.bands)
                if (b.used) return true;
            return false;
        }

        juce::Rectangle<float> rangeHandle (const mb::Band& band) const
        {
            const float cx = xOf (std::sqrt ((double) band.loHz * band.hiHz));
            return { cx - 13.0f, Yc (band.rangeDb + band.levelDb) - 2.0f, 26.0f, 4.0f };
        }

        std::pair<juce::String, juce::String> badgeTexts (int b, const mb::Band& band) const
        {
            const char* stereoTag[] = { "", " M/S", " M", " S" };
            const float gr = band.mute ? 0.0f : frozenGain[(size_t) b];
            const juce::String n = juce::String (b + 1) + stereoTag[(int) band.stereo];
            const juce::String g = std::abs (gr) > 0.05f ? (gr > 0.0f ? "+" : pro::fmt::realMinus ("-")) + pro::fmt::number (std::abs (gr), 1)
                                                        : juce::String();
            return { n, g };
        }

        juce::Rectangle<float> badge (int b, const mb::Band& band) const
        {
            const auto [n, g] = badgeTexts (b, band);
            const float w = pro::textWidth (badgeFont(), n) + (g.isEmpty() ? 0.0f : 5.0f + pro::textWidth (badgeGrFont(), g)) + 16.0f + 2.0f;
            const float cx = (xOf (band.loHz) + xOf (band.hiHz)) * 0.5f;
            const float top = juce::jmax (14.0f, Y (juce::jmax (0.0f, band.rangeDb + band.levelDb)) - 44.0f);
            return { cx - w * 0.5f, top, std::ceil (w), 20.0f };
        }

        int badgeAt (juce::Point<float> p) const
        {
            for (int b = 0; b < mb::maxBands; ++b)
                if (const auto band = values.band (b); band.used && badge (b, band).contains (p))
                    return b;
            return -1;
        }

        static bool edgeVisible (const mb::Band& band, int e)
        {
            return e < 0 ? ! mb::isLoOpen (band.loHz) : ! mb::isHiOpen (band.hiHz);
        }

        static juce::String edgeText (const mb::Band& band, int e)   { return pro::fmt::hz (e < 0 ? band.loHz : band.hiHz); }

        static juce::Rectangle<float> edgeChip (const mb::Band& band, int e)
        {
            const float w = std::ceil (pro::textWidth (edgeFont(), edgeText (band, e))) + 16.0f + 2.0f;
            return { xOf (e < 0 ? band.loHz : band.hiHz) - w * 0.5f, 262.0f, w, 20.0f };
        }

        static juce::Rectangle<float> scaleButton()
        {
            return { 918.0f - 58.0f, 250.0f, 58.0f, 22.0f };
        }

        static juce::Rectangle<float> freezeButton()
        {
            const float w = std::ceil (pro::textWidth (pro::font (10.0f, pro::Weight::bold, 0.12f), "FREEZE")) + 18.0f + 2.0f;
            return { scaleButton().getX() - 6.0f - w, 250.0f, w, 22.0f };
        }

        static void drawButton (juce::Graphics& g, const pro::Look& look, juce::Rectangle<float> r, const juce::String& text, bool on, bool value)
        {
            const auto& T = look.tokens();
            g.setColour (on ? look.A (0.14f) : T.ctrl);
            g.fillRoundedRectangle (r, 11.0f);
            g.setColour (on ? look.acc() : T.line2);
            g.drawRoundedRectangle (r.reduced (0.5f), 10.5f, 1.0f);
            pro::drawText (g, text, r, value ? pro::font (11.0f, pro::Weight::bold, 0.0f, true) : pro::font (10.0f, pro::Weight::bold, 0.12f),
                           value ? T.text : (on ? (look.dark ? look.acc() : T.text) : T.muted));
        }

        /** Band unter der Maus; edge = -1 untere Grenze, +1 obere, 0 Fläche. Grenzen (Chips, Linien) haben Vorrang. */
        int hit (juce::Point<float> pos, int& edge) const
        {
            edge = 0;
            if (pos.y < 4.0f || pos.y > 284.0f || pos.x < 10.0f || pos.x > 930.0f)
                return -1;
            if (selected >= 0)
                if (const auto band = values.band (selected); band.used)
                {
                    for (int e : { -1, 1 })
                        if (edgeVisible (band, e) && edgeChip (band, e).expanded (2.0f).contains (pos)) { edge = e; return selected; }
                    if (rangeHandle (band).expanded (4.0f, 6.0f).contains (pos))
                        return selected;
                }
            for (int pass = 0; pass < 2; ++pass)
                for (int b = 0; b < mb::maxBands; ++b)
                {
                    const auto band = values.band (b);
                    if (! band.used || (pass == 0) != (b == selected))
                        continue;
                    if (! mb::isLoOpen (band.loHz) && std::abs (pos.x - xOf (band.loHz)) <= 5.0f) { edge = -1; return b; }
                    if (! mb::isHiOpen (band.hiHz) && std::abs (pos.x - xOf (band.hiHz)) <= 5.0f) { edge = 1; return b; }
                }
            for (int b = 0; b < mb::maxBands; ++b)
            {
                const auto band = values.band (b);
                if (band.used && pos.x > xOf (band.loHz) && pos.x < xOf (band.hiHz))
                    return b;
            }
            return -1;
        }

        int neighbourTouching (int b, int edge) const
        {
            const auto band = values.band (b);
            const float f = edge < 0 ? band.loHz : band.hiHz;
            for (int o = 0; o < mb::maxBands; ++o)
            {
                if (o == b) continue;
                const auto other = values.band (o);
                if (! other.used) continue;
                const float g = edge < 0 ? other.hiHz : other.loHz;
                if (std::abs (std::log (g / f)) < 0.01f)
                    return o;
            }
            return -1;
        }

        void limits (int b, float& lowLimit, float& highLimit) const
        {
            const auto band = values.band (b);
            lowLimit = mb::minHz;
            highLimit = mb::maxHz;
            for (int o = 0; o < mb::maxBands; ++o)
            {
                if (o == b) continue;
                const auto other = values.band (o);
                if (! other.used) continue;
                if (other.hiHz <= band.loHz * 1.001f) lowLimit = juce::jmax (lowLimit, other.hiHz);
                if (other.loHz >= band.hiHz * 0.999f) highLimit = juce::jmin (highLimit, other.loHz);
            }
        }

        std::vector<int> bandsInDrag() const
        {
            std::vector<int> v { dragBand };
            if (partner >= 0) v.push_back (partner);
            return v;
        }

        void setValue (const juce::String& id, float v)
        {
            if (auto* p = params.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (v));
        }

        void showMenu (int b, juce::Point<float> pos)
        {
            juce::PopupMenu menu;
            if (auto* lnf = dynamic_cast<pro::LookAndFeel*> (&getLookAndFeel()))
                menu.setLookAndFeel (lnf);
            if (b < 0)
            {
                const float hz = hzOf (pos.x);
                menu.addItem (pb::tr ("menu.newBand"), [this, hz] { createBand (hz); });
            }
            else
            {
                const auto band = values.band (b);
                menu.addSectionHeader ("Band " + juce::String (b + 1));
                juce::PopupMenu modes, slopes, stereo;
                for (int i = 0; i < mb::modeNames().size(); ++i)
                    modes.addItem (pb::tr (mb::modeNames()[i]), true, (int) band.mode == i, [this, b, i] { setParam (params, mb::id (b, "mode"), (float) i); });
                for (int i = 0; i < mb::slopeNames().size(); ++i)
                    slopes.addItem (pb::tr (mb::slopeNames()[i]), true, band.slope == i, [this, b, i] { setParam (params, mb::id (b, "slope"), (float) i); });
                for (int i = 0; i < mb::stereoNames().size(); ++i)
                    stereo.addItem (pb::tr (mb::stereoNames()[i]), true, (int) band.stereo == i, [this, b, i] { setParam (params, mb::id (b, "stereo"), (float) i); });
                menu.addSubMenu (pb::tr ("label.mode"), modes);
                menu.addSubMenu (pb::tr ("label.slope"), slopes);
                menu.addSubMenu (pb::tr ("label.stereo"), stereo);
                menu.addSeparator();
                menu.addItem (pb::tr ("label.solo"), true, band.solo, [this, b, s = band.solo] { setParam (params, mb::id (b, "solo"), s ? 0.0f : 1.0f); });
                menu.addItem (pb::tr ("label.mute"), true, band.mute, [this, b, m = band.mute] { setParam (params, mb::id (b, "mute"), m ? 0.0f : 1.0f); });
                menu.addSeparator();
                menu.addItem (pb::tr ("menu.deleteBand"), [this, b] { deleteBand (b); });
            }
            auto* lnf = dynamic_cast<pro::LookAndFeel*> (&getLookAndFeel());
            auto options = (lnf != nullptr ? lnf->menuOptions (*this) : juce::PopupMenu::Options().withTargetComponent (this))
                               .withMinimumWidth (0)
                               .withTargetScreenArea (juce::Rectangle<int> (1, 1).withPosition (localPointToGlobal (pos.toInt())));
            menu.showMenuAsync (options);
        }

        juce::AudioProcessorValueTreeState& params;
        mb::Values& values;
        Analyzer& analyzer;
        mb::Meter& meter;
        std::function<double()> sampleRate;

        std::array<float, mb::maxBands> frozenGain {};
        std::vector<float> specIn = std::vector<float> ((size_t) N + 1, -150.0f), specOut = specIn, scratch;
        std::array<float, N + 1> peak = [] { std::array<float, N + 1> a {}; a.fill (-150.0f); return a; }();
        int hovered = -1, dragBand = -1, dragEdge = 0, partner = -1;
        juce::Point<float> dragStart;
        float startLo = 0.0f, startHi = 0.0f, startRange = 0.0f;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        Editor (pb::Processor& p, Analyzer& analyzer, mb::Meter& meter, std::function<double()> rate, int initialBand)
            : pro::Editor (p, pro::accentFor ("Multiband")), values (p.params),
              display (p.params, values, analyzer, meter, std::move (rate)), tabs (values)
        {
            auto& c = content();
            c.addAndMakeVisible (display);
            c.addAndMakeVisible (shade);
            for (int b = 0; b < mb::maxBands; ++b)
            {
                consoles.push_back (std::make_unique<BandConsole> (p.params, b));
                c.addChildComponent (*consoles.back());
                consoles.back()->deleteTag().onClick = [this, b] { display.deleteBand (b); };
            }
            c.addAndMakeVisible (tabs);

            display.onSelect = [this] (int b) { select (b); };
            tabs.onSelect = [this] (int b) { select (b); };
            tabs.onAdd = [this] { display.addInLargestGap(); };

            setFooterItems ({ { "phase", {} }, { "analyzer", {} }, { "lookahead", {}, true }, { "input", {} }, { "mix", {} }, { "output", {} } });
            setHintKey ("label.hintShort");

            if (initialBand >= 0)
                select (initialBand);
            layoutContent();
            display.update (1.0 / 30.0);
            tick();
            clock = std::make_unique<pb::smooth::FrameClock> (display, [this] (double dt)
            {
                display.update (dt);
                display.repaint();
            });
        }

        void select (int b)
        {
            if (b == selected)
                return;
            selected = b;
            display.selected = b;
            tabs.selected = b;
            for (auto& c : consoles)
                c->setVisible (c->band == b);
            display.repaint();
            tabs.repaint();
        }

    protected:
        void layoutContent() override
        {
            // Konsole: 212 hoch am unteren Rand des Inhalts (Oberkante 308), Maße aus Multiband.dc.html
            constexpr int top = contentH - 212;
            display.setBounds (0, 0, designW, top);
            shade.setBounds (0, top, designW, 212);
            for (auto& c : consoles)
                c->layout (top);
            tabs.setBounds (18, top + 6, 190, 22);
        }

        void tick() override
        {
            if (selected >= 0 && ! values.band (selected).used)
                select (-1);
            if (selected < 0)
                for (int b = 0; b < mb::maxBands && selected < 0; ++b)
                    if (values.band (b).used)
                        select (b);

            const auto& base = look();
            const bool la = values.lookahead->load() > 0.5f;
            tabs.look = base;
            for (auto& c : consoles)
                if (c->isVisible())
                {
                    c->update (base, values.band (c->band), la, std::abs (display.liveGain (c->band)));
                    tabs.look = c->look;
                }
            tabs.repaint();   // die Anzeige zeichnet der Bildtakt
        }

    private:
        mb::Values values;
        Display display;
        pro::ConsoleShade shade;
        std::vector<std::unique_ptr<BandConsole>> consoles;
        BandTabs tabs;
        int selected = -1;
        std::unique_ptr<pb::smooth::FrameClock> clock;   // zuletzt: wird zuerst gelöscht
    };
}
