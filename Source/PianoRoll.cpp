#include "PianoRoll.h"

std::vector<PianoRoll::NoteData> PianoRoll::clipboard;

namespace
{
    const char* toolNames[] { "DRAW", "PAINT", "DELETE", "MUTE", "SLICE", "SELECT", "ZOOM", "PLAY" };
    const char* toolKeys[]  { "P", "B", "D", "T", "C", "E", "Z", "Y" };
    const char* toolTips[]
    {
        "Draw (P): click to add a note, drag it to move. Drag a note's edge to resize. Shift+drag a note to copy it. Right-click deletes.",
        "Paint (B): drag across the grid to paint a run of notes.",
        "Delete (D): click or drag over notes to delete them.",
        "Mute (T): click or drag over notes to mute / unmute them.",
        "Slice (C): click or drag down through notes to cut them in two.",
        "Select (E): drag a box to select notes; Shift adds. Drag selected notes to move them.",
        "Zoom (Z): drag a range to zoom into it; right-click zooms out.",
        "Playback (Y): drag across the grid to hear the notes under the mouse."
    };
    constexpr double minLen = 1.0 / 64.0;

    int parseNoteName (juce::String s, int fallback)
    {
        s = s.trim().toUpperCase();
        if (s.isEmpty()) return fallback;
        if (s.containsOnly ("0123456789")) return juce::jlimit (0, 127, s.getIntValue());
        static const int base[] { 9, 11, 0, 2, 4, 5, 7 };               // A B C D E F G
        const auto ch = s[0];
        if (ch < 'A' || ch > 'G') return fallback;
        int pc = base[ch - 'A'], i = 1;
        if (s[i] == '#') { ++pc; ++i; } else if (s[i] == 'B' && s.length() > 2) { --pc; ++i; }
        const int oct = s.substring (i).getIntValue();
        return juce::jlimit (0, 127, (oct + 2) * 12 + pc);               // middle C = C3 (FL style), MIDI 60
    }
}

//==============================================================================
PianoRoll::PianoRoll (ViewState& v) : vs (v)
{
    menuBtn.setButtonText ("MENU");
    menuBtn.setTooltip ("Piano roll menu: edit, select, tools (quantize, legato, chop, glue, arpeggiate, strum, flip...), velocity, colour, view");
    menuBtn.onClick = [this] { showMenu(); };
    addAndMakeVisible (menuBtn);
    for (int i = 0; i < 8; ++i)
    {
        auto* b = toolBtns.add (new juce::TextButton (toolNames[i]));
        b->setTooltip (toolTips[i]);
        b->setColour (juce::TextButton::buttonOnColourId, VegaColours::accent);
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        b->setClickingTogglesState (false);
        b->onClick = [this, i] { setTool ((Tool) i); };
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }
    snapBox.addItemList ({ "Snap: Line", "Snap: Cell", "Snap: (none)", "Snap: 1/6 step", "Snap: 1/4 step", "Snap: 1/3 step", "Snap: 1/2 step", "Snap: Step",
                           "Snap: 1/6 beat", "Snap: 1/4 beat", "Snap: 1/3 beat", "Snap: 1/2 beat", "Snap: Beat", "Snap: Bar" }, 1);
    snapBox.setSelectedId (1, juce::dontSendNotification);
    snapBox.setTooltip ("Snap, like FL Studio: Line follows the grid you see (finer as you zoom in). A step is a 1/16 note. Hold Alt to move freely.");
    addAndMakeVisible (snapBox);
    laneBox.addItemList ({ "Velocity", "Mod wheel (CC1)", "Breath (CC2)", "Volume (CC7)", "Pan (CC10)", "Expression (CC11)", "Sustain pedal (CC64)",
                           "Filter cutoff (CC74)", "Resonance (CC71)", "Pitch bend", "Aftertouch" }, 1);
    laneBox.setSelectedId (1, juce::dontSendNotification);
    laneBox.setTooltip ("What the bottom lane edits. Velocity: drag over notes (right-drag draws a ramp). Controllers: draw with the mouse, right-click erases.");
    laneBox.onChange = [this] { repaint(); };
    addAndMakeVisible (laneBox);
    colourBtn.setButtonText ("COLOR");
    colourBtn.setTooltip ("Colour for new notes (and to recolour the selection)");
    colourBtn.onClick = [this]
    {
        juce::PopupMenu m;
        for (int i = 0; i < 16; ++i) m.addColouredItem (i + 1, i == 0 ? juce::String ("Clip colour") : "Colour " + juce::String (i + 1), groupColour (i, VegaColours::accent), true, i == curColour);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&colourBtn), [this] (int r)
        {
            if (r <= 0) return;
            curColour = r - 1;
            if (! sel.isEmpty()) setColourOfSelection (curColour);
            repaint();
        });
    };
    addAndMakeVisible (colourBtn);
    stampBtn.setButtonText ("STAMP");
    stampBtn.setTooltip ("Chord stamp: the Draw tool places a whole chord instead of one note");
    stampBtn.onClick = [this]
    {
        juce::PopupMenu m;
        const auto& s = stamps();
        for (int i = 0; i < (int) s.size(); ++i) m.addItem (i + 1, s[(size_t) i].first, true, i == stamp);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&stampBtn), [this] (int r)
        {
            if (r <= 0) return;
            stamp = r - 1;
            stampBtn.setButtonText (stamp == 0 ? juce::String ("STAMP") : stamps()[(size_t) stamp].first.toUpperCase());
            stampBtn.setToggleState (stamp != 0, juce::dontSendNotification);
        });
    };
    stampBtn.setColour (juce::TextButton::buttonOnColourId, VegaColours::accent.withAlpha (0.6f));
    addAndMakeVisible (stampBtn);
    quantBtn.setButtonText ("QUANTIZE");
    quantBtn.setTooltip ("Quantize the selected notes (all notes if none are selected) to the snap. Ctrl+Q");
    quantBtn.onClick = [this] { quantize (false); };
    closeBtn.setButtonText ("CLOSE");
    closeBtn.onClick = [this] { if (onClose) onClose(); };
    for (auto* b : { &quantBtn, &closeBtn }) addAndMakeVisible (b);
    for (auto* b : { &menuBtn, &colourBtn, &stampBtn, &quantBtn, &closeBtn, &detachBtn }) b->setWantsKeyboardFocus (false);
    title.setFont (VegaFonts::ui (12.0f, true)); title.setColour (juce::Label::textColourId, VegaColours::accent);
    title.setMinimumHorizontalScale (0.6f);
    addAndMakeVisible (title);
    addChildComponent (stepEditor);
    stepEditor.onClose = [this] { if (onClose) onClose(); };
    setDetached (false);
    detachBtn.onClick = [this] { if (onDetach) onDetach(); };
    addAndMakeVisible (detachBtn);
    setWantsKeyboardFocus (true);
    setTool (Tool::draw);
    startTimerHz (25);
}

te::MidiClip* PianoRoll::clip() { return dynamic_cast<te::MidiClip*> (vs.getSelectedClip()); }

void PianoRoll::setTool (Tool t)
{
    tool = t;
    for (int i = 0; i < toolBtns.size(); ++i) toolBtns[i]->setToggleState (i == (int) t, juce::dontSendNotification);
    repaint();
}

void PianoRoll::resized()
{
    auto r = getLocalBounds().removeFromTop (toolbarH).reduced (4, 5);
    menuBtn.setBounds (r.removeFromLeft (keysW - 8)); r.removeFromLeft (8);
    for (auto* b : toolBtns) { b->setBounds (r.removeFromLeft (getWidth() > 1300 ? 58 : 50)); r.removeFromLeft (2); }
    r.removeFromLeft (6);
    snapBox.setBounds (r.removeFromLeft (124)); r.removeFromLeft (4);
    colourBtn.setBounds (r.removeFromLeft (58)); r.removeFromLeft (4);
    stampBtn.setBounds (r.removeFromLeft (66)); r.removeFromLeft (4);
    closeBtn.setBounds (r.removeFromRight (62)); r.removeFromRight (4);
    detachBtn.setBounds (r.removeFromRight (66)); r.removeFromRight (4);
    laneBox.setBounds (r.removeFromRight (150)); r.removeFromRight (4);
    quantBtn.setBounds (r.removeFromRight (82)); r.removeFromRight (6);
    title.setBounds (r);
    stepEditor.setBounds (getLocalBounds());
}

//============================================================================== snap
int PianoRoll::lineDiv() const { return ppb >= 160 ? 8 : ppb >= 60 ? 4 : ppb >= 30 ? 2 : 1; }

double PianoRoll::snapStep() const
{
    switch (snapBox.getSelectedItemIndex())
    {
        case 0: case 1: return 1.0 / lineDiv();
        case 2:  return 0.0;
        case 3:  return 1.0 / 24; case 4: return 1.0 / 16; case 5: return 1.0 / 12; case 6: return 1.0 / 8;
        case 7:  return 0.25;
        case 8:  return 1.0 / 6;  case 9: return 0.25;     case 10: return 1.0 / 3; case 11: return 0.5;
        case 12: return 1.0;
        case 13: return (double) vs.edit().tempoSequence.getTimeSig (0)->numerator.get();
        default: return 0.25;
    }
}
double PianoRoll::snapRound (double b, bool bypass) const { const double s = snapStep(); return (s <= 0 || bypass) ? b : std::round (b / s) * s; }
double PianoRoll::snapFloor (double b, bool bypass) const { const double s = snapStep(); return (s <= 0 || bypass) ? b : std::floor (b / s + 1.0e-6) * s; }

//============================================================================== scale + stamps
bool PianoRoll::inKey (int note) const
{
    if (! getKey) return true;
    const auto k = getKey();
    const auto& sc = fl49::scales()[(size_t) juce::jlimit (0, (int) fl49::scales().size() - 1, k.scale)];
    const int pc = ((note - k.root) % 12 + 12) % 12;
    for (int i = 0; i < sc.size; ++i) if (sc.steps[(size_t) i] == pc) return true;
    return false;
}

const std::vector<std::pair<juce::String, std::vector<int>>>& PianoRoll::stamps()
{
    static const std::vector<std::pair<juce::String, std::vector<int>>> s
    {
        { "Off (single note)", { 0 } },
        { "Major", { 0, 4, 7 } }, { "Minor", { 0, 3, 7 } }, { "Sus2", { 0, 2, 7 } }, { "Sus4", { 0, 5, 7 } },
        { "Dim", { 0, 3, 6 } }, { "Aug", { 0, 4, 8 } }, { "Power", { 0, 7, 12 } },
        { "Maj7", { 0, 4, 7, 11 } }, { "Min7", { 0, 3, 7, 10 } }, { "Dom7", { 0, 4, 7, 10 } }, { "Min7b5", { 0, 3, 6, 10 } },
        { "Maj9", { 0, 4, 7, 11, 14 } }, { "Min9", { 0, 3, 7, 10, 14 } }, { "Min11", { 0, 3, 7, 10, 14, 17 } },
        { "6/9", { 0, 4, 7, 9, 14 } }, { "Octave", { 0, 12 } }
    };
    return s;
}

juce::Colour PianoRoll::groupColour (int idx, juce::Colour clipCol)
{
    static const juce::uint32 pal[] { 0, 0xff58c46a, 0xff4fa3e0, 0xffe0574f, 0xffe0c24f, 0xffb36be0, 0xff4fe0d2, 0xffe08a4f,
                                      0xffe04fa8, 0xff9be04f, 0xff6b7ee0, 0xffe0a74f, 0xff4fe08f, 0xffc0c0c0, 0xff8f6b4f, 0xffff4f4f };
    idx = juce::jlimit (0, 15, idx);
    return idx == 0 ? clipCol : juce::Colour (pal[idx]);
}

//============================================================================== helpers
double PianoRoll::clipEditBeat (te::MidiClip& c) { return vs.timeToBeats (c.getPosition().getStart()); }

void PianoRoll::setPlayheadFromX (float x)
{
    if (auto* c = clip())
    {
        const double local = xToBeat (x);
        const double editBeat = std::max (0.0, local - c->getOffsetInBeats().inBeats() + clipEditBeat (*c));
        vs.edit().getTransport().setPosition (vs.beatsToTime (snapRound (editBeat, false)));
    }
}

juce::Rectangle<float> PianoRoll::noteRect (const te::MidiNote& n) const
{
    return { beatToX (n.getStartBeat().inBeats()), noteToY (n.getNoteNumber()), (float) (n.getLengthBeats().inBeats() * ppb), rowH };
}

te::MidiNote* PianoRoll::noteAt (juce::Point<float> p, int& edge)
{
    auto* c = clip(); if (c == nullptr) return nullptr;
    auto& notes = c->getSequence().getNotes();
    for (int i = notes.size(); --i >= 0;)            // topmost (last drawn) first
    {
        auto* n = notes.getUnchecked (i);
        const auto r = noteRect (*n);
        if (r.contains (p))
        {
            const float grip = std::min (7.0f, r.getWidth() * 0.25f);
            edge = p.x > r.getRight() - grip ? 1 : (p.x < r.getX() + grip && r.getWidth() > 18 ? -1 : 0);
            return n;
        }
    }
    return nullptr;
}

PianoRoll::NoteData PianoRoll::dataOf (const te::MidiNote& n) const
{
    return { n.getNoteNumber(), n.getStartBeat().inBeats(), n.getLengthBeats().inBeats(), n.getVelocity(), n.getColour(), n.isMute() };
}

te::MidiNote* PianoRoll::addNote (const NoteData& d)
{
    auto* c = clip(); if (c == nullptr) return nullptr;
    auto* n = c->getSequence().addNote (juce::jlimit (0, 127, d.pitch), te::BeatPosition::fromBeats (std::max (0.0, d.start)),
                                        te::BeatDuration::fromBeats (std::max (minLen, d.len)), juce::jlimit (1, 127, d.vel), d.colour, um());
    if (n != nullptr && d.mute) n->setMute (true, um());
    return n;
}

void PianoRoll::cleanSelection()
{
    auto* c = clip();
    if (c == nullptr) { sel.clear(); return; }
    auto& notes = c->getSequence().getNotes();
    for (int i = sel.size(); --i >= 0;) if (! notes.contains (sel.getUnchecked (i))) sel.remove (i);
}

juce::Array<te::MidiNote*> PianoRoll::targets()
{
    cleanSelection();
    if (! sel.isEmpty()) return sel;
    juce::Array<te::MidiNote*> all;
    if (auto* c = clip()) all.addArray (c->getSequence().getNotes());
    return all;
}

void PianoRoll::audition (int note, int vel)
{
    if (auto* c = clip())
        if (auto* t = dynamic_cast<te::AudioTrack*> (c->getTrack()))
        {
            t->injectLiveMidiMessage (juce::MidiMessage::noteOn (1, note, (juce::uint8) juce::jlimit (1, 127, vel)), {});
            juce::Timer::callAfterDelay (220, [tp = te::AudioTrack::Ptr (t), note] { tp->injectLiveMidiMessage (juce::MidiMessage::noteOff (1, note), {}); });
        }
}

//============================================================================== selection + clipboard
void PianoRoll::selectAll() { sel.clear(); if (auto* c = clip()) sel.addArray (c->getSequence().getNotes()); repaint(); }
void PianoRoll::deselect() { sel.clear(); repaint(); }
void PianoRoll::invertSelection()
{
    cleanSelection();
    juce::Array<te::MidiNote*> inv;
    if (auto* c = clip()) for (auto* n : c->getSequence().getNotes()) if (! sel.contains (n)) inv.add (n);
    sel = inv; repaint();
}

void PianoRoll::deleteNotes (const juce::Array<te::MidiNote*>& list, const juce::String& what)
{
    auto* c = clip(); if (c == nullptr || list.isEmpty()) return;
    if (what.isNotEmpty()) um()->beginNewTransaction (what);
    auto copy = list;
    for (auto* n : copy)
        if (c->getSequence().getNotes().contains (n)) { sel.removeFirstMatchingValue (n); if (hoverNote == n) hoverNote = nullptr; c->getSequence().removeNote (*n, um()); }
}

void PianoRoll::copySel()
{
    clipboard.clear();
    for (auto* n : targets()) clipboard.push_back (dataOf (*n));
}
void PianoRoll::cutSel() { copySel(); deleteNotes (targets(), "Cut notes"); }

void PianoRoll::paste()
{
    if (clipboard.empty() || clip() == nullptr) return;
    um()->beginNewTransaction ("Paste notes");
    sel.clear();
    for (auto& d : clipboard) if (auto* n = addNote (d)) sel.add (n);
    repaint();
}

void PianoRoll::duplicateSel()
{
    auto list = targets(); if (list.isEmpty()) return;
    double lo = 1e9, hi = -1e9;
    for (auto* n : list) { lo = std::min (lo, n->getStartBeat().inBeats()); hi = std::max (hi, (n->getStartBeat() + n->getLengthBeats()).inBeats()); }
    const double unit = (hi - lo) >= 1.0 ? 1.0 : (snapStep() > 0 ? snapStep() : 0.25);
    const double shift = std::max (unit, std::ceil ((hi - lo) / unit - 1.0e-6) * unit);
    um()->beginNewTransaction ("Duplicate notes");
    juce::Array<te::MidiNote*> made;
    for (auto* n : list) { auto d = dataOf (*n); d.start += shift; if (auto* m = addNote (d)) made.add (m); }
    sel = made; repaint();
}

void PianoRoll::nudge (double beats, int semis)
{
    cleanSelection(); if (sel.isEmpty()) return;
    double lo = 1e9; int pLo = 127, pHi = 0;
    for (auto* n : sel) { lo = std::min (lo, n->getStartBeat().inBeats()); pLo = std::min (pLo, n->getNoteNumber()); pHi = std::max (pHi, n->getNoteNumber()); }
    beats = std::max (beats, -lo); semis = juce::jlimit (-pLo, 127 - pHi, semis);
    um()->beginNewTransaction ("Move notes");
    for (auto* n : sel)
    {
        if (beats != 0) n->setStartAndLength (n->getStartBeat() + te::BeatDuration::fromBeats (beats), n->getLengthBeats(), um());
        if (semis != 0) n->setNoteNumber (n->getNoteNumber() + semis, um());
    }
    if (semis != 0 && sel.size() == 1) audition (sel[0]->getNoteNumber(), sel[0]->getVelocity());
    repaint();
}

void PianoRoll::selectPitch (int pitch, bool add)
{
    if (! add) sel.clear();
    if (auto* c = clip()) for (auto* n : c->getSequence().getNotes()) if (n->getNoteNumber() == pitch) sel.addIfNotAlreadyThere (n);
    repaint();
}

void PianoRoll::selectOddEven (bool odd)
{
    auto* c = clip(); if (c == nullptr) return;
    juce::Array<te::MidiNote*> all (c->getSequence().getNotes());
    std::stable_sort (all.begin(), all.end(), [] (auto* a, auto* b) { return a->getStartBeat() < b->getStartBeat(); });
    sel.clear();
    for (int i = 0; i < all.size(); ++i) if ((i % 2 == 0) == odd) sel.add (all[i]);
    repaint();
}

void PianoRoll::selectByScale (bool inside)
{
    sel.clear();
    if (auto* c = clip()) for (auto* n : c->getSequence().getNotes()) if (inKey (n->getNoteNumber()) == inside) sel.add (n);
    repaint();
}

void PianoRoll::setColourOfSelection (int col)
{
    auto list = targets(); if (list.isEmpty()) return;
    um()->beginNewTransaction ("Colour notes");
    for (auto* n : list) n->setColour (col, um());
}

//============================================================================== tools
void PianoRoll::quantize (bool lengthsToo)
{
    auto list = targets(); if (list.isEmpty()) return;
    const double q = snapStep() > 0 ? snapStep() : 0.25;
    um()->beginNewTransaction ("Quantize");
    for (auto* n : list)
    {
        const double s = std::max (0.0, std::round (n->getStartBeat().inBeats() / q) * q);
        double len = n->getLengthBeats().inBeats();
        if (lengthsToo) len = std::max (q, std::round (len / q) * q);
        n->setStartAndLength (te::BeatPosition::fromBeats (s), te::BeatDuration::fromBeats (len), um());
    }
}

void PianoRoll::legato()
{
    auto list = targets(); if (list.size() < 2) return;
    um()->beginNewTransaction ("Legato");
    std::vector<double> starts;
    for (auto* n : list) starts.push_back (n->getStartBeat().inBeats());
    std::sort (starts.begin(), starts.end());
    for (auto* n : list)
    {
        const double s = n->getStartBeat().inBeats();
        auto it = std::upper_bound (starts.begin(), starts.end(), s + 1.0e-6);
        if (it != starts.end()) n->setStartAndLength (n->getStartBeat(), te::BeatDuration::fromBeats (*it - s), um());
    }
}

void PianoRoll::chop()
{
    auto list = targets(); if (list.isEmpty()) return;
    const double q = snapStep() > 0 ? snapStep() : 0.25;
    um()->beginNewTransaction ("Chop");
    for (auto* n : list)
    {
        const auto d = dataOf (*n);
        if (d.len <= q + 1.0e-6) continue;
        n->setStartAndLength (n->getStartBeat(), te::BeatDuration::fromBeats (q), um());
        for (double s = d.start + q; s < d.start + d.len - 1.0e-6; s += q)
        {
            auto p = d; p.start = s; p.len = std::min (q, d.start + d.len - s);
            if (auto* m = addNote (p)) if (sel.contains (n)) sel.add (m);
        }
    }
}

void PianoRoll::glue()
{
    auto list = targets(); if (list.size() < 2) return;
    um()->beginNewTransaction ("Glue");
    std::stable_sort (list.begin(), list.end(), [] (auto* a, auto* b) { return a->getStartBeat() < b->getStartBeat(); });
    juce::Array<te::MidiNote*> gone;
    for (int i = 0; i < list.size(); ++i)
    {
        auto* a = list[i]; if (gone.contains (a)) continue;
        double end = (a->getStartBeat() + a->getLengthBeats()).inBeats();
        for (int j = i + 1; j < list.size(); ++j)
        {
            auto* b = list[j];
            if (gone.contains (b) || b->getNoteNumber() != a->getNoteNumber()) continue;
            if (b->getStartBeat().inBeats() > end + 1.0e-4) break;
            end = std::max (end, (b->getStartBeat() + b->getLengthBeats()).inBeats());
            gone.add (b);
        }
        a->setStartAndLength (a->getStartBeat(), te::BeatDuration::fromBeats (end - a->getStartBeat().inBeats()), um());
    }
    deleteNotes (gone, {});
}

static void forEachChord (juce::Array<te::MidiNote*> list, std::function<void (juce::Array<te::MidiNote*>&)> fn)
{
    std::stable_sort (list.begin(), list.end(), [] (auto* a, auto* b)
    {
        if (std::abs ((a->getStartBeat() - b->getStartBeat()).inBeats()) > 1.0e-4) return a->getStartBeat() < b->getStartBeat();
        return a->getNoteNumber() < b->getNoteNumber();
    });
    for (int i = 0; i < list.size();)
    {
        juce::Array<te::MidiNote*> chord;
        const double s = list[i]->getStartBeat().inBeats();
        while (i < list.size() && std::abs (list[i]->getStartBeat().inBeats() - s) < 1.0e-4) chord.add (list[i++]);
        fn (chord);
    }
}

void PianoRoll::arpeggiate()
{
    auto list = targets(); if (list.isEmpty()) return;
    const double q = snapStep() > 0 ? snapStep() : 0.25;
    um()->beginNewTransaction ("Arpeggiate");
    forEachChord (list, [this, q] (juce::Array<te::MidiNote*>& chord)
    {
        for (int k = 1; k < chord.size(); ++k)
        {
            auto* n = chord[k];
            const double len = std::max (q, n->getLengthBeats().inBeats() - k * q);
            n->setStartAndLength (n->getStartBeat() + te::BeatDuration::fromBeats (k * q), te::BeatDuration::fromBeats (len), um());
        }
    });
}

void PianoRoll::strum()
{
    auto list = targets(); if (list.isEmpty()) return;
    um()->beginNewTransaction ("Strum");
    forEachChord (list, [this] (juce::Array<te::MidiNote*>& chord)
    {
        for (int k = 1; k < chord.size(); ++k)
        {
            auto* n = chord[k]; const double off = k * (1.0 / 24.0);
            n->setStartAndLength (n->getStartBeat() + te::BeatDuration::fromBeats (off), te::BeatDuration::fromBeats (std::max (minLen, n->getLengthBeats().inBeats() - off)), um());
        }
    });
}

void PianoRoll::flip (bool horizontal)
{
    auto list = targets(); if (list.isEmpty()) return;
    double lo = 1e9, hi = -1e9; int pLo = 127, pHi = 0;
    for (auto* n : list)
    {
        lo = std::min (lo, n->getStartBeat().inBeats()); hi = std::max (hi, (n->getStartBeat() + n->getLengthBeats()).inBeats());
        pLo = std::min (pLo, n->getNoteNumber()); pHi = std::max (pHi, n->getNoteNumber());
    }
    um()->beginNewTransaction (horizontal ? "Flip horizontally" : "Flip vertically");
    for (auto* n : list)
    {
        if (horizontal) n->setStartAndLength (te::BeatPosition::fromBeats (lo + hi - (n->getStartBeat() + n->getLengthBeats()).inBeats()), n->getLengthBeats(), um());
        else n->setNoteNumber (pLo + pHi - n->getNoteNumber(), um());
    }
}

void PianoRoll::humanize (bool velocity)
{
    auto list = targets(); if (list.isEmpty()) return;
    auto& rnd = juce::Random::getSystemRandom();
    um()->beginNewTransaction (velocity ? "Humanize velocity" : "Humanize timing");
    for (auto* n : list)
    {
        if (velocity) n->setVelocity (juce::jlimit (1, 127, n->getVelocity() + rnd.nextInt ({ -14, 15 })), um());
        else n->setStartAndLength (te::BeatPosition::fromBeats (std::max (0.0, n->getStartBeat().inBeats() + (rnd.nextDouble() - 0.5) * (1.0 / 24.0))), n->getLengthBeats(), um());
    }
}

void PianoRoll::velocityOp (int op)
{
    auto list = targets(); if (list.isEmpty()) return;
    double lo = 1e9, hi = -1e9;
    for (auto* n : list) { lo = std::min (lo, n->getStartBeat().inBeats()); hi = std::max (hi, n->getStartBeat().inBeats()); }
    um()->beginNewTransaction ("Velocity");
    for (auto* n : list)
    {
        const double t = hi > lo ? (n->getStartBeat().inBeats() - lo) / (hi - lo) : 1.0;
        int v = n->getVelocity();
        switch (op)
        {
            case 0: v = 100; break;
            case 1: v = 127; break;
            case 2: v = (int) std::round (v * 0.8); break;
            case 3: v = (int) std::round (v * 1.2); break;
            case 4: v = (int) std::round (30 + 97 * t); break;
            case 5: v = (int) std::round (127 - 97 * t); break;
            default: break;
        }
        n->setVelocity (juce::jlimit (1, 127, v), um());
    }
}

void PianoRoll::transpose (int semis)
{
    auto list = targets(); if (list.isEmpty()) return;
    int pLo = 127, pHi = 0;
    for (auto* n : list) { pLo = std::min (pLo, n->getNoteNumber()); pHi = std::max (pHi, n->getNoteNumber()); }
    semis = juce::jlimit (-pLo, 127 - pHi, semis);
    um()->beginNewTransaction ("Transpose");
    for (auto* n : list) n->setNoteNumber (n->getNoteNumber() + semis, um());
}

void PianoRoll::limitToScale()
{
    auto list = targets(); if (list.isEmpty()) return;
    um()->beginNewTransaction ("Limit to scale");
    for (auto* n : list)
    {
        const int p = n->getNoteNumber();
        if (inKey (p)) continue;
        for (int d = 1; d < 12; ++d)
        {
            if (p - d >= 0 && inKey (p - d)) { n->setNoteNumber (p - d, um()); break; }
            if (p + d <= 127 && inKey (p + d)) { n->setNoteNumber (p + d, um()); break; }
        }
    }
}

void PianoRoll::sliceAt (double beat, int loNote, int hiNote)
{
    auto* c = clip(); if (c == nullptr) return;
    cleanSelection();
    juce::Array<te::MidiNote*> list (sel.isEmpty() ? c->getSequence().getNotes() : sel);
    um()->beginNewTransaction ("Slice notes");
    for (auto* n : list)
    {
        const auto d = dataOf (*n);
        if (d.pitch < loNote || d.pitch > hiNote || d.start >= beat - minLen || d.start + d.len <= beat + minLen) continue;
        n->setStartAndLength (n->getStartBeat(), te::BeatDuration::fromBeats (beat - d.start), um());
        auto p = d; p.start = beat; p.len = d.start + d.len - beat;
        if (auto* m = addNote (p)) if (sel.contains (n)) sel.add (m);
    }
}

void PianoRoll::zoomToClip()
{
    auto* c = clip(); if (c == nullptr) return;
    scroll = c->getOffsetInBeats().inBeats();
    ppb = juce::jlimit (12.0, 400.0, (getWidth() - keysW - 20) / std::max (1.0, c->getLengthInBeats().inBeats()));
    int lo = 127, hi = 0; for (auto* n : c->getSequence().getNotes()) { lo = std::min (lo, n->getNoteNumber()); hi = std::max (hi, n->getNoteNumber()); }
    const int visibleRows = (int) (gridArea().getHeight() / rowH);
    topNote = hi >= lo ? juce::jlimit (visibleRows, 127, (lo + hi) / 2 + visibleRows / 2) : 84;
    repaint();
}

void PianoRoll::showProperties (te::MidiNote& note)
{
    auto* w = new juce::AlertWindow ("Note properties", "Edit the note, like FL Studio's note properties.", juce::MessageBoxIconType::NoIcon, this);
    const auto d = dataOf (note);
    w->addTextEditor ("pitch", juce::MidiMessage::getMidiNoteName (d.pitch, true, true, 3) + "  (" + juce::String (d.pitch) + ")", "Note (e.g. C5 or 72)");
    w->addTextEditor ("start", juce::String (d.start, 4), "Start (beats)");
    w->addTextEditor ("len", juce::String (d.len, 4), "Length (beats)");
    w->addTextEditor ("vel", juce::String (d.vel), "Velocity (1-127)");
    juce::StringArray cols; for (int i = 0; i < 16; ++i) cols.add (i == 0 ? juce::String ("Clip colour") : "Colour " + juce::String (i + 1));
    w->addComboBox ("colour", cols, "Colour"); w->getComboBoxComponent ("colour")->setSelectedItemIndex (juce::jlimit (0, 15, d.colour));
    w->addComboBox ("mute", { "Plays", "Muted" }, "State"); w->getComboBoxComponent ("mute")->setSelectedItemIndex (d.mute ? 1 : 0);
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    te::MidiNote* np = &note;
    w->enterModalState (true, juce::ModalCallbackFunction::create ([sp = juce::Component::SafePointer<PianoRoll> (this), w, np] (int r)
    {
        if (r != 1 || sp == nullptr) return;
        auto* c = sp->clip(); if (c == nullptr || ! c->getSequence().getNotes().contains (np)) return;
        auto* u = sp->um(); u->beginNewTransaction ("Note properties");
        const int pitch = parseNoteName (w->getTextEditorContents ("pitch").upToFirstOccurrenceOf ("(", false, false), np->getNoteNumber());
        const double st = std::max (0.0, w->getTextEditorContents ("start").getDoubleValue());
        const double ln = std::max (minLen, w->getTextEditorContents ("len").getDoubleValue());
        np->setNoteNumber (pitch, u);
        np->setStartAndLength (te::BeatPosition::fromBeats (st), te::BeatDuration::fromBeats (ln), u);
        np->setVelocity (juce::jlimit (1, 127, w->getTextEditorContents ("vel").getIntValue()), u);
        np->setColour (w->getComboBoxComponent ("colour")->getSelectedItemIndex(), u);
        np->setMute (w->getComboBoxComponent ("mute")->getSelectedItemIndex() == 1, u);
        sp->lastLen = ln; sp->lastVel = np->getVelocity();
    }), true);
}

void PianoRoll::showMenu()
{
    cleanSelection();
    const bool has = ! sel.isEmpty();
    juce::PopupMenu edit, select, tools, vel, colour, view, snapM, m;
    edit.addItem (1, "Undo\tCtrl+Z"); edit.addItem (2, "Redo\tCtrl+Y");
    edit.addSeparator();
    edit.addItem (3, "Cut\tCtrl+X"); edit.addItem (4, "Copy\tCtrl+C"); edit.addItem (5, "Paste\tCtrl+V", ! clipboard.empty());
    edit.addItem (6, "Delete\tDel", has); edit.addItem (7, "Duplicate\tCtrl+B");
    select.addItem (8, "Select all\tCtrl+A"); select.addItem (9, "Deselect\tCtrl+D", has); select.addItem (10, "Invert selection\tCtrl+I");
    select.addSeparator();
    select.addItem (11, "Select odd notes"); select.addItem (12, "Select even notes");
    select.addItem (13, "Select notes in key"); select.addItem (14, "Select notes out of key");
    tools.addItem (20, "Quick quantize\tCtrl+Q"); tools.addItem (21, "Quantize start + length");
    tools.addSeparator();
    tools.addItem (22, "Quick legato\tCtrl+L"); tools.addItem (23, "Quick chop\tCtrl+U"); tools.addItem (24, "Glue\tCtrl+G");
    tools.addItem (25, "Arpeggiate"); tools.addItem (26, "Strum");
    tools.addSeparator();
    tools.addItem (27, "Flip horizontally"); tools.addItem (28, "Flip vertically");
    tools.addItem (29, "Limit to scale (FL49 key)", getKey != nullptr);
    tools.addItem (30, "Humanize timing"); tools.addItem (31, "Randomize velocity");
    tools.addSeparator();
    tools.addItem (32, "Transpose +1 semitone"); tools.addItem (33, "Transpose -1 semitone");
    tools.addItem (34, "Transpose +1 octave"); tools.addItem (35, "Transpose -1 octave");
    vel.addItem (40, "Set to 100"); vel.addItem (41, "Set to 127 (max)"); vel.addItem (42, "Scale down 20%"); vel.addItem (43, "Scale up 20%");
    vel.addItem (44, "Ramp up (crescendo)"); vel.addItem (45, "Ramp down (fade)");
    for (int i = 0; i < 16; ++i) colour.addColouredItem (60 + i, i == 0 ? juce::String ("Clip colour") : "Colour " + juce::String (i + 1), groupColour (i, VegaColours::accent));
    view.addItem (80, "Ghost notes (other clips)", true, ghosts);
    view.addItem (81, "Highlight key rows (FL49 key)", getKey != nullptr, scaleRows);
    view.addItem (82, "Note names", true, noteNames);
    view.addItem (83, "Zoom to clip\tHome");
    for (int i = 0; i < snapBox.getNumItems(); ++i) snapM.addItem (100 + i, snapBox.getItemText (i).fromFirstOccurrenceOf ("Snap: ", false, false), true, snapBox.getSelectedItemIndex() == i);
    const juce::String scope = has ? " (" + juce::String (sel.size()) + " selected)" : juce::String (" (all notes)");
    m.addSectionHeader ("Piano roll" + scope);
    m.addSubMenu ("Edit", edit); m.addSubMenu ("Select", select); m.addSubMenu ("Tools", tools);
    m.addSubMenu ("Velocity", vel); m.addSubMenu ("Colour notes", colour); m.addSubMenu ("Snap", snapM); m.addSubMenu ("View", view);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&menuBtn), [sp = juce::Component::SafePointer<PianoRoll> (this)] (int r)
    {
        if (sp == nullptr || r <= 0) return;
        auto& p = *sp;
        switch (r)
        {
            case 1: p.um()->undo(); break;           case 2: p.um()->redo(); break;
            case 3: p.cutSel(); break;               case 4: p.copySel(); break;
            case 5: p.paste(); break;                case 6: p.deleteNotes (p.sel, "Delete notes"); break;
            case 7: p.duplicateSel(); break;         case 8: p.selectAll(); break;
            case 9: p.deselect(); break;             case 10: p.invertSelection(); break;
            case 11: p.selectOddEven (true); break;  case 12: p.selectOddEven (false); break;
            case 13: p.selectByScale (true); break;  case 14: p.selectByScale (false); break;
            case 20: p.quantize (false); break;      case 21: p.quantize (true); break;
            case 22: p.legato(); break;              case 23: p.chop(); break;
            case 24: p.glue(); break;                case 25: p.arpeggiate(); break;
            case 26: p.strum(); break;               case 27: p.flip (true); break;
            case 28: p.flip (false); break;          case 29: p.limitToScale(); break;
            case 30: p.humanize (false); break;      case 31: p.humanize (true); break;
            case 32: p.transpose (1); break;         case 33: p.transpose (-1); break;
            case 34: p.transpose (12); break;        case 35: p.transpose (-12); break;
            case 80: p.ghosts = ! p.ghosts; break;   case 81: p.scaleRows = ! p.scaleRows; break;
            case 82: p.noteNames = ! p.noteNames; break; case 83: p.zoomToClip(); break;
            default:
                if (r >= 40 && r <= 45) p.velocityOp (r - 40);
                else if (r >= 60 && r < 76) p.setColourOfSelection (r - 60);
                else if (r >= 100 && r < 100 + p.snapBox.getNumItems()) p.snapBox.setSelectedItemIndex (r - 100);
                break;
        }
        p.repaint();
    });
}

//============================================================================== paint
void PianoRoll::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff161616));
    g.setColour (juce::Colour (0xff1e1e1e)); g.fillRect (0, 0, getWidth(), toolbarH);
    auto* c = clip();
    if (c == nullptr)
    {
        title.setText ("PIANO ROLL", juce::dontSendNotification);
        g.setColour (VegaColours::textDim); g.setFont (VegaFonts::ui (13.0f));
        g.drawText ("Double-click a MIDI clip (or an empty spot on an instrument track) to edit notes", getLocalBounds(), juce::Justification::centred);
        return;
    }
    if (c->itemID != lastClip) { lastClip = c->itemID; sel.clear(); hoverNote = nullptr; zoomToClip(); }
    cleanSelection();
    title.setText (c->getName() + "  -  " + (c->getTrack() ? c->getTrack()->getName() : juce::String())
                   + (sel.isEmpty() ? juce::String() : "   [" + juce::String (sel.size()) + " selected]"), juce::dontSendNotification);
    const auto grid = gridArea();
    const auto col = dawui::clipColour (*c);
    const bool showKey = scaleRows && getKey != nullptr;
    const auto key = getKey ? getKey() : fl49::Settings();
    const int hoverKey = getMouseXYRelative().x < keysW ? yToNote ((float) getMouseXYRelative().y) : -1;

    g.saveState(); g.reduceClipRegion (grid.withX (0).withWidth (getWidth()));
    // rows + keys
    for (int n = 127; n >= 0; --n)
    {
        const float y = noteToY (n);
        if (y > grid.getBottom() || y + rowH < grid.getY()) continue;
        const bool black = juce::MidiMessage::isMidiNoteBlack (n);
        juce::Colour row (black ? 0xff191919 : 0xff1f1f1f);
        if (showKey)
        {
            if (inKey (n)) row = row.brighter (0.18f);
            else row = row.darker (0.25f);
            if (((n - key.root) % 12 + 12) % 12 == 0) row = row.interpolatedWith (VegaColours::accent, 0.10f);
        }
        g.setColour (row); g.fillRect ((float) keysW, y, (float) grid.getWidth(), rowH);
        g.setColour (juce::Colour (0xff141414)); g.drawHorizontalLine ((int) (y + rowH), (float) keysW, (float) getWidth());
        juce::Colour keyCol = black ? juce::Colour (0xff202020) : juce::Colour (0xffd8d8d8);
        if (n == hoverKey) keyCol = keyCol.interpolatedWith (VegaColours::accent, 0.5f);
        g.setColour (keyCol); g.fillRect (0.0f, y, (float) keysW - 2, rowH - 1);
        if (showKey && inKey (n)) { g.setColour (VegaColours::accent.withAlpha (0.8f)); g.fillRect ((float) keysW - 5, y + 1, 3.0f, rowH - 3); }
        if (n % 12 == 0 && rowH >= 8) { g.setColour (juce::Colours::black); g.setFont (VegaFonts::ui (9.0f, true)); g.drawText (juce::MidiMessage::getMidiNoteName (n, true, true, 3), 2, (int) y, keysW - 9, (int) rowH, juce::Justification::centredRight); }
    }
    // grid lines + clip range
    const double clipStart = c->getOffsetInBeats().inBeats(), clipEnd = clipStart + c->getLengthInBeats().inBeats();
    const int num = vs.edit().tempoSequence.getTimeSig (0)->numerator;
    const int div = lineDiv();
    for (double b = std::floor (scroll * div) / div; b < xToBeat ((float) getWidth()); b += 1.0 / div)
    {
        const bool beat = std::abs (b - std::round (b)) < 1e-6, bar = beat && ((int) std::round (b) % num == 0);
        g.setColour (juce::Colours::white.withAlpha (bar ? 0.16f : beat ? 0.08f : 0.035f));
        g.drawVerticalLine ((int) beatToX (b), (float) grid.getY(), (float) grid.getBottom());
    }
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.fillRect (juce::Rectangle<float> ((float) keysW, (float) grid.getY(), std::max (0.0f, beatToX (clipStart) - keysW), (float) grid.getHeight()));
    g.fillRect (juce::Rectangle<float> (beatToX (clipEnd), (float) grid.getY(), std::max (0.0f, (float) getWidth() - beatToX (clipEnd)), (float) grid.getHeight()));
    g.reduceClipRegion (grid);
    // ghost notes from the other MIDI clips playing at the same time
    if (ghosts)
    {
        const double ce = clipEditBeat (*c), from = ce, to = ce + c->getLengthInBeats().inBeats();
        for (auto* t : te::getAudioTracks (vs.edit()))
            for (auto* oc : t->getClips())
                if (auto* mc = dynamic_cast<te::MidiClip*> (oc); mc != nullptr && mc != c)
                {
                    const double oce = clipEditBeat (*mc), ooff = mc->getOffsetInBeats().inBeats(), olen = mc->getLengthInBeats().inBeats();
                    if (oce >= to || oce + olen <= from) continue;
                    g.setColour (dawui::clipColour (*mc).withAlpha (0.28f));
                    for (auto* n : mc->getSequence().getNotes())
                    {
                        const double s = n->getStartBeat().inBeats();
                        if (s < ooff || s >= ooff + olen) continue;
                        const double local = oce + s - ooff - ce + clipStart;
                        g.drawRoundedRectangle (beatToX (local), noteToY (n->getNoteNumber()) + 1.5f, (float) (n->getLengthBeats().inBeats() * ppb) - 1, rowH - 3, 2.0f, 1.0f);
                    }
                }
    }
    // notes
    const bool anySel = ! sel.isEmpty();
    for (auto* n : c->getSequence().getNotes())
    {
        auto r = noteRect (*n).reduced (0, 1).withTrimmedRight (1);
        if (r.getRight() < keysW || r.getX() > getWidth()) continue;
        const bool s = isSelected (n);
        auto nc = groupColour (n->getColour(), col);
        if (n->isMute())
        {
            g.setColour (juce::Colour (0xff2a2a2a)); g.fillRoundedRectangle (r, 2.0f);
            g.setColour (nc.withAlpha (0.5f)); g.drawRoundedRectangle (r, 2.0f, 1.0f);
        }
        else
        {
            g.setColour ((s ? nc.brighter (0.45f) : nc).withAlpha (0.5f + 0.5f * n->getVelocity() / 127.0f)); g.fillRoundedRectangle (r, 2.0f);
            // a thin velocity bar along the top, like FL
            g.setColour (juce::Colours::white.withAlpha (0.35f)); g.fillRect (r.getX() + 1, r.getY() + 1, (r.getWidth() - 2) * n->getVelocity() / 127.0f, 1.5f);
        }
        g.setColour (s ? juce::Colours::white : (n == hoverNote ? nc.brighter (0.7f) : nc.darker (0.35f)));
        g.drawRoundedRectangle (r, 2.0f, s ? 1.6f : 1.0f);
        if (noteNames && rowH >= 10 && r.getWidth() > 22)
        {
            g.setColour (n->isMute() ? VegaColours::textDim : juce::Colours::black.withAlpha (0.8f));
            g.setFont (VegaFonts::ui (std::min (10.0f, rowH - 2.0f), true));
            g.drawText (juce::MidiMessage::getMidiNoteName (n->getNoteNumber(), true, true, 3), r.reduced (3, 0), juce::Justification::centredLeft, false);
        }
    }
    // gesture overlays
    if (mode == Mode::box || mode == Mode::zoomBox)
    {
        auto r = juce::Rectangle<float> (downPos, curPos);
        if (mode == Mode::zoomBox) r = r.withY ((float) grid.getY()).withHeight ((float) grid.getHeight());
        g.setColour ((mode == Mode::box ? juce::Colour (0xffe05050) : VegaColours::accent).withAlpha (0.16f)); g.fillRect (r);
        g.setColour ((mode == Mode::box ? juce::Colour (0xffff7070) : VegaColours::accent)); g.drawRect (r, 1.0f);
    }
    if (mode == Mode::slice)
    {
        const float x = beatToX (snapRound (xToBeat (downPos.x), false));
        g.setColour (juce::Colour (0xffff6060)); g.drawLine (x, std::min (downPos.y, curPos.y) - 6, x, std::max (downPos.y, curPos.y) + 6, 2.0f);
    }
    // playhead (if inside this clip)
    auto& tr = vs.edit().getTransport();
    const double ph = vs.timeToBeats (tr.getPosition()) - clipEditBeat (*c) + clipStart;
    if (ph >= clipStart && ph <= clipEnd) { g.setColour (VegaColours::gold); g.fillRect (beatToX (ph), (float) grid.getY(), 1.5f, (float) grid.getHeight()); }
    g.restoreState();

    // ruler: bars, the clip range and the playhead; click to move the playhead
    const auto ru = rulerArea();
    g.setColour (juce::Colour (0xff1a1a1a)); g.fillRect (0, ru.getY(), getWidth(), ru.getHeight());
    g.setColour (col.withAlpha (0.25f));
    g.fillRect (juce::Rectangle<float> (beatToX (clipStart), (float) ru.getY(), (float) ((clipEnd - clipStart) * ppb), 4.0f).getIntersection (ru.toFloat()));
    g.saveState(); g.reduceClipRegion (ru);
    g.setFont (VegaFonts::ui (10.0f, true));
    const int barStep = ppb * num < 40 ? 4 : 1;
    for (double b = std::floor (scroll / num) * num; b < xToBeat ((float) getWidth()); b += num)
    {
        const int bar = (int) std::round (b / num);
        const float x = beatToX (b);
        g.setColour (juce::Colours::white.withAlpha (0.3f)); g.drawVerticalLine ((int) x, (float) ru.getY() + 8, (float) ru.getBottom());
        if (bar % barStep == 0) { g.setColour (VegaColours::textDim); g.drawText (juce::String (bar + 1), (int) x + 3, ru.getY(), 40, ru.getHeight(), juce::Justification::centredLeft); }
    }
    if (ph >= scroll - 1)
    {
        const float x = beatToX (ph);
        juce::Path tri; tri.addTriangle (x - 5, (float) ru.getY() + 4, x + 5, (float) ru.getY() + 4, x, (float) ru.getBottom() - 1);
        g.setColour (VegaColours::gold); g.fillPath (tri);
    }
    g.restoreState();
    g.setColour (juce::Colour (0xff1e1e1e)); g.fillRect (0, ru.getY(), keysW, ru.getHeight());
    g.setColour (VegaColours::textDim); g.setFont (VegaFonts::ui (9.0f, true));
    g.drawText (juce::String (toolNames[(int) tool]) + (stamp ? " + " + stamps()[(size_t) stamp].first.toUpperCase() : juce::String()), 4, ru.getY(), keysW - 6, ru.getHeight(), juce::Justification::centredLeft, true);

    // velocity / controller lane
    auto va = velArea();
    g.setColour (juce::Colour (0xff121212)); g.fillRect (0, va.getY(), getWidth(), va.getHeight());
    g.setColour (VegaColours::textDim); g.setFont (VegaFonts::ui (9.5f, true));
    g.drawFittedText (laneName (laneType()).toUpperCase(), 4, va.getY() + 2, keysW - 8, va.getHeight() - 4, juce::Justification::topLeft, 3);
    if (laneType() >= 0) drawControllerLane (g, *c, col);
    else
    {
        g.saveState(); g.reduceClipRegion (va);
        for (int pass = 0; pass < 2; ++pass)                    // unselected first, selected on top
            for (auto* n : c->getSequence().getNotes())
            {
                const bool s = isSelected (n);
                if ((pass == 1) != s) continue;
                const float x = beatToX (n->getStartBeat().inBeats()), h = (va.getHeight() - 10) * n->getVelocity() / 127.0f;
                if (x < keysW - 4 || x > getWidth()) continue;
                auto nc = groupColour (n->getColour(), col);
                g.setColour (n->isMute() ? juce::Colour (0xff555555) : anySel && ! s ? nc.withAlpha (0.35f) : s ? nc.brighter (0.45f) : nc);
                g.fillRect (x, (float) va.getBottom() - h - 2, 2.5f, h); g.fillEllipse (x - 2.5f, (float) va.getBottom() - h - 5, 7, 7);
            }
        if (mode == Mode::velLine) { g.setColour (juce::Colours::white.withAlpha (0.7f)); g.drawLine ({ downPos, curPos }, 1.2f); }
        g.restoreState();
    }
    g.setColour (VegaColours::line); g.drawHorizontalLine (va.getY(), 0, (float) getWidth()); g.drawHorizontalLine (0, 0, (float) getWidth());
}

//============================================================================== mouse
void PianoRoll::mouseMove (const juce::MouseEvent& e)
{
    int edge = 0; auto* n = gridArea().contains (e.getPosition()) ? noteAt (e.position, edge) : nullptr;
    if (n != hoverNote) { hoverNote = n; repaint(); }
    using MC = juce::MouseCursor;
    MC cur = MC::NormalCursor;
    if (e.x < keysW || rulerArea().contains (e.getPosition())) cur = MC::PointingHandCursor;
    else if (gridArea().contains (e.getPosition()))
        switch (tool)
        {
            case Tool::draw: case Tool::paint: case Tool::select:
                cur = n == nullptr ? (tool == Tool::select ? MC::CrosshairCursor : MC::NormalCursor) : edge != 0 ? MC::LeftRightResizeCursor : MC::DraggingHandCursor; break;
            case Tool::slice: case Tool::zoom: cur = MC::CrosshairCursor; break;
            case Tool::erase: case Tool::mute: case Tool::play: cur = MC::PointingHandCursor; break;
        }
    setMouseCursor (cur);
}

void PianoRoll::createAt (juce::Point<float> p, bool bypass, bool alsoSelect)
{
    const double st = std::max (0.0, snapFloor (xToBeat (p.x), bypass));
    const int root = yToNote (p.y);
    bool first = true;
    for (int iv : stamps()[(size_t) stamp].second)
    {
        if (root + iv > 127) continue;
        if (auto* n = addNote ({ root + iv, st, lastLen, lastVel, curColour, false }))
        {
            orig.push_back ({ n, st, lastLen, root + iv });
            if (first) { primary = n; first = false; }
            if (alsoSelect) sel.add (n);
        }
    }
    audition (root, lastVel);
}

void PianoRoll::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    auto* c = clip(); if (c == nullptr) return;
    cleanSelection();
    downPos = curPos = e.position; mode = Mode::none; orig.clear(); primary = nullptr;
    const bool cmd = e.mods.isCommandDown(), shift = e.mods.isShiftDown(), alt = e.mods.isAltDown(), right = e.mods.isPopupMenu();

    if (e.mods.isMiddleButtonDown()) { mode = Mode::pan; panScroll = scroll; panTop = topNote; setMouseCursor (juce::MouseCursor::DraggingHandCursor); return; }
    if (velArea().contains (e.getPosition()))
    {
        lastCcBeat = -1.0;
        mode = laneType() < 0 && right ? Mode::velLine : Mode::velocity;
        um()->beginNewTransaction (laneType() >= 0 ? "Draw " + laneName (laneType()) : juce::String ("Velocity"));
        mouseDrag (e); return;
    }
    if (rulerArea().contains (e.getPosition())) { mode = Mode::ruler; setPlayheadFromX (e.position.x); return; }
    if (! gridArea().contains (e.getPosition()))
    {
        if (e.x < keysW && e.y > gridTop())
        {
            const int note = yToNote ((float) e.y);
            if (cmd) selectPitch (note, shift);           // Ctrl+click a key selects every note of that pitch
            else audition (note, lastVel);
        }
        return;
    }

    int edge = 0;
    auto* n = noteAt (e.position, edge);
    if (right)
    {
        if (tool == Tool::zoom)
        {
            const double anchor = xToBeat (e.position.x);
            ppb = juce::jlimit (8.0, 800.0, ppb * 0.5); scroll = anchor - (e.position.x - keysW) / ppb; repaint(); return;
        }
        mode = Mode::erase; um()->beginNewTransaction ("Delete notes");     // right-click / right-drag deletes, like FL
        if (n != nullptr) deleteNotes ({ n }, {});
        return;
    }
    switch (tool)
    {
        case Tool::zoom: mode = Mode::zoomBox; return;
        case Tool::play: mode = Mode::playScrub; scrubNotes.clear(); mouseDrag (e); return;
        case Tool::erase: mode = Mode::erase; um()->beginNewTransaction ("Delete notes"); if (n != nullptr) deleteNotes ({ n }, {}); return;
        case Tool::mute:
            mode = Mode::mute; um()->beginNewTransaction ("Mute notes");
            muteTo = n == nullptr || ! n->isMute();
            if (n != nullptr) n->setMute (muteTo, um());
            return;
        case Tool::slice: mode = Mode::slice; return;
        default: break;
    }
    if (cmd)
    {   // Ctrl+drag: box select (Ctrl+Shift adds). Ctrl+click a note toggles it.
        if (n != nullptr) { if (isSelected (n)) sel.removeFirstMatchingValue (n); else sel.add (n); repaint(); return; }
        mode = Mode::box; boxAdd = shift; return;
    }
    if (n == nullptr && tool == Tool::select) { mode = Mode::box; boxAdd = shift; return; }

    if (n != nullptr)
    {
        if (! isSelected (n))
        {
            if (tool == Tool::select && shift) sel.add (n);
            else { sel.clear(); if (tool == Tool::select) sel.add (n); }
        }
        juce::Array<te::MidiNote*> group;
        if (isSelected (n)) group = sel; else group.add (n);
        primary = n;
        if (shift && edge == 0 && tool != Tool::select)
        {   // Shift+drag: copy the notes and drag the copies
            um()->beginNewTransaction ("Copy notes");
            juce::Array<te::MidiNote*> copies;
            for (auto* g : group) if (auto* m = addNote (dataOf (*g))) { copies.add (m); if (g == n) primary = m; }
            group = copies;
            if (! sel.isEmpty() || group.size() > 1) sel = copies;
        }
        else um()->beginNewTransaction (edge != 0 ? "Resize notes" : "Move notes");
        for (auto* g : group) orig.push_back ({ g, g->getStartBeat().inBeats(), g->getLengthBeats().inBeats(), g->getNoteNumber() });
        mode = edge == 1 ? Mode::resizeR : edge == -1 ? Mode::resizeL : Mode::move;
        grabBeat = xToBeat (e.position.x); grabNote = yToNote (e.position.y);
        lastLen = primary->getLengthBeats().inBeats(); lastVel = primary->getVelocity();
        if (mode == Mode::move) audition (primary->getNoteNumber(), lastVel);
        repaint();
        return;
    }
    // empty grid
    sel.clear();
    if (tool == Tool::paint)
    {
        um()->beginNewTransaction ("Paint notes");
        mode = Mode::paint; lastPaintBeat = -1; lastPaintNote = -1;
        mouseDrag (e); return;
    }
    um()->beginNewTransaction ("Add note");
    createAt (e.position, alt, false);
    if (primary != nullptr)
    {   // the new note follows the mouse until you let go, like FL
        mode = Mode::move; grabBeat = xToBeat (e.position.x); grabNote = yToNote (e.position.y);
        orig.clear();
        // keep the whole chord stamp together
        for (auto* m : c->getSequence().getNotes())
            if (std::abs (m->getStartBeat().inBeats() - primary->getStartBeat().inBeats()) < 1.0e-6 && std::abs (m->getLengthBeats().inBeats() - lastLen) < 1.0e-6)
                for (int iv : stamps()[(size_t) stamp].second)
                    if (m->getNoteNumber() == primary->getNoteNumber() + iv) { orig.push_back ({ m, m->getStartBeat().inBeats(), lastLen, m->getNoteNumber() }); break; }
    }
}

void PianoRoll::paintVelocity (const juce::MouseEvent& e)
{
    auto* c = clip(); if (c == nullptr) return;
    const auto va = velArea();
    const int v = juce::jlimit (1, 127, (int) std::round ((va.getBottom() - 2 - e.position.y) / (va.getHeight() - 10) * 127));
    const bool onlySel = ! sel.isEmpty();
    for (auto* n : c->getSequence().getNotes())
        if ((! onlySel || isSelected (n)) && std::abs (beatToX (n->getStartBeat().inBeats()) - e.position.x) < 5)
            n->setVelocity (v, um());
}

void PianoRoll::mouseDrag (const juce::MouseEvent& e)
{
    auto* c = clip(); if (c == nullptr) return;
    curPos = e.position;
    const bool bypass = e.mods.isAltDown();
    switch (mode)
    {
        case Mode::pan:
            scroll = panScroll - (e.position.x - downPos.x) / ppb;
            topNote = juce::jlimit ((int) (gridArea().getHeight() / rowH), 127, panTop + (int) std::round ((e.position.y - downPos.y) / rowH));
            break;
        case Mode::ruler: setPlayheadFromX (e.position.x); break;
        case Mode::velocity:
            if (laneType() >= 0) paintController (*c, e, e.mods.isPopupMenu());
            else paintVelocity (e);
            break;
        case Mode::velLine:
        {
            const auto va = velArea();
            const float x0 = std::min (downPos.x, curPos.x), x1 = std::max (downPos.x, curPos.x);
            const bool onlySel = ! sel.isEmpty();
            for (auto* n : c->getSequence().getNotes())
            {
                const float x = beatToX (n->getStartBeat().inBeats());
                if (x < x0 || x > x1 || (onlySel && ! isSelected (n))) continue;
                const float t = x1 > x0 ? (x - downPos.x) / (curPos.x - downPos.x) : 1.0f;
                const float y = downPos.y + t * (curPos.y - downPos.y);
                n->setVelocity (juce::jlimit (1, 127, (int) std::round ((va.getBottom() - 2 - y) / (va.getHeight() - 10) * 127)), um());
            }
            break;
        }
        case Mode::move:
        {
            if (primary == nullptr || orig.empty()) break;
            const Orig* po = &orig.front();
            for (auto& o : orig) if (o.n == primary) po = &o;
            double d = snapRound (po->start + xToBeat (e.position.x) - grabBeat, bypass) - po->start;
            double lo = 1e9; int pLo = 127, pHi = 0;
            for (auto& o : orig) { lo = std::min (lo, o.start); pLo = std::min (pLo, o.pitch); pHi = std::max (pHi, o.pitch); }
            d = std::max (d, -lo);
            const int dn = juce::jlimit (-pLo, 127 - pHi, yToNote (e.position.y) - grabNote);
            const int before = primary->getNoteNumber();
            for (auto& o : orig)
            {
                o.n->setStartAndLength (te::BeatPosition::fromBeats (o.start + d), te::BeatDuration::fromBeats (o.len), um());
                if (o.n->getNoteNumber() != o.pitch + dn) o.n->setNoteNumber (o.pitch + dn, um());
            }
            if (primary->getNoteNumber() != before) audition (primary->getNoteNumber(), primary->getVelocity());
            break;
        }
        case Mode::resizeR:
        {
            if (primary == nullptr) break;
            const Orig* po = &orig.front(); for (auto& o : orig) if (o.n == primary) po = &o;
            const double dl = snapRound (xToBeat (e.position.x), bypass) - (po->start + po->len);
            for (auto& o : orig) o.n->setStartAndLength (te::BeatPosition::fromBeats (o.start), te::BeatDuration::fromBeats (std::max (minLen, o.len + dl)), um());
            lastLen = primary->getLengthBeats().inBeats();
            break;
        }
        case Mode::resizeL:
        {
            if (primary == nullptr) break;
            const Orig* po = &orig.front(); for (auto& o : orig) if (o.n == primary) po = &o;
            const double ds = snapRound (xToBeat (e.position.x), bypass) - po->start;
            for (auto& o : orig)
            {
                const double end = o.start + o.len, s = juce::jlimit (0.0, end - minLen, o.start + ds);
                o.n->setStartAndLength (te::BeatPosition::fromBeats (s), te::BeatDuration::fromBeats (end - s), um());
            }
            lastLen = primary->getLengthBeats().inBeats();
            break;
        }
        case Mode::erase:
        {
            int edge = 0;
            if (auto* n = noteAt (e.position, edge)) deleteNotes ({ n }, {});
            break;
        }
        case Mode::mute:
        {
            int edge = 0;
            if (auto* n = noteAt (e.position, edge)) if (n->isMute() != muteTo) n->setMute (muteTo, um());
            break;
        }
        case Mode::paint:
        {
            const double b = std::max (0.0, snapFloor (xToBeat (e.position.x), bypass));
            const int note = yToNote (e.position.y);
            double at = b;
            if (lastPaintBeat >= 0)
            {   // notes follow each other at the current note length
                const double k = std::floor ((b - lastPaintBeat) / lastLen + 1.0e-6);
                if (k == 0 && note == lastPaintNote) break;
                at = lastPaintBeat + k * lastLen;
                if (k == 0) break;                                   // same slot, wait for the next one
            }
            if (at < 0) break;
            bool exists = false;
            for (auto* n : c->getSequence().getNotes())
                if (n->getNoteNumber() == note && std::abs (n->getStartBeat().inBeats() - at) < 1.0e-6) exists = true;
            if (! exists)
                for (int iv : stamps()[(size_t) stamp].second)
                    if (note + iv <= 127) addNote ({ note + iv, at, lastLen, lastVel, curColour, false });
            if (note != lastPaintNote) audition (note, lastVel);
            lastPaintBeat = at; lastPaintNote = note;
            break;
        }
        case Mode::playScrub:
        {
            const double b = xToBeat (e.position.x);
            juce::Array<int> now;
            for (auto* n : c->getSequence().getNotes())
                if (! n->isMute() && b >= n->getStartBeat().inBeats() && b < (n->getStartBeat() + n->getLengthBeats()).inBeats()) now.addIfNotAlreadyThere (n->getNoteNumber());
            if (auto* t = dynamic_cast<te::AudioTrack*> (c->getTrack()))
            {
                for (int p : now) if (! scrubNotes.contains (p)) t->injectLiveMidiMessage (juce::MidiMessage::noteOn (1, p, (juce::uint8) 100), {});
                for (int p : scrubNotes) if (! now.contains (p)) t->injectLiveMidiMessage (juce::MidiMessage::noteOff (1, p), {});
            }
            scrubNotes = now;
            break;
        }
        default: break;
    }
    repaint();
}

void PianoRoll::mouseUp (const juce::MouseEvent& e)
{
    auto* c = clip();
    if (c != nullptr)
    {
        if (mode == Mode::box)
        {
            const auto r = juce::Rectangle<float> (downPos, curPos);
            if (! boxAdd) sel.clear();
            for (auto* n : c->getSequence().getNotes()) if (noteRect (*n).intersects (r)) sel.addIfNotAlreadyThere (n);
        }
        else if (mode == Mode::zoomBox)
        {
            const double b0 = xToBeat (std::min (downPos.x, curPos.x)), b1 = xToBeat (std::max (downPos.x, curPos.x));
            if (std::abs (curPos.x - downPos.x) > 6) { ppb = juce::jlimit (8.0, 800.0, (getWidth() - keysW) / (b1 - b0)); scroll = b0; }
            else { const double anchor = xToBeat (e.position.x); ppb = juce::jlimit (8.0, 800.0, ppb * 2); scroll = anchor - (e.position.x - keysW) / ppb; }
        }
        else if (mode == Mode::slice)
        {
            const bool click = downPos.getDistanceFrom (curPos) < 4;
            const int a = yToNote (downPos.y), b = yToNote (curPos.y);
            sliceAt (snapRound (xToBeat (downPos.x), e.mods.isAltDown()), click ? 0 : std::min (a, b), click ? 127 : std::max (a, b));
        }
        else if (mode == Mode::playScrub)
        {
            if (auto* t = dynamic_cast<te::AudioTrack*> (c->getTrack())) for (int p : scrubNotes) t->injectLiveMidiMessage (juce::MidiMessage::noteOff (1, p), {});
            scrubNotes.clear();
        }
    }
    mode = Mode::none; orig.clear(); primary = nullptr;
    mouseMove (e);
    repaint();
}

void PianoRoll::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! gridArea().contains (e.getPosition()) || e.mods.isPopupMenu()) return;
    if (tool != Tool::draw && tool != Tool::paint && tool != Tool::select) return;
    int edge = 0;
    if (auto* n = noteAt (e.position, edge)) showProperties (*n);
}

void PianoRoll::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const bool cmd = e.mods.isCommandDown() || e.mods.isCtrlDown();
    int edge = 0;
    if (cmd && e.mods.isAltDown())
    {   // vertical zoom
        const int anchor = yToNote (e.position.y);
        rowH = juce::jlimit (6.0f, 30.0f, rowH + (w.deltaY > 0 ? 1.0f : -1.0f));
        topNote = juce::jlimit ((int) (gridArea().getHeight() / rowH), 127, anchor + (int) ((e.position.y - gridTop()) / rowH));
    }
    else if (cmd)
    {
        const double anchor = xToBeat (e.position.x);
        ppb = juce::jlimit (8.0, 800.0, ppb * (w.deltaY > 0 ? 1.15 : 1 / 1.15));
        scroll = anchor - (e.position.x - keysW) / ppb;
    }
    else if (e.mods.isAltDown() && noteAt (e.position, edge) != nullptr)
    {   // Alt+wheel over a note changes its velocity (and the selection's, if it's selected)
        auto* n = noteAt (e.position, edge);
        juce::Array<te::MidiNote*> list; if (isSelected (n)) list = sel; else list.add (n);
        um()->beginNewTransaction ("Velocity");
        for (auto* m : list) m->setVelocity (juce::jlimit (1, 127, m->getVelocity() + (w.deltaY > 0 ? 4 : -4)), um());
    }
    else if (e.mods.isShiftDown()) scroll -= (w.deltaY != 0 ? w.deltaY : w.deltaX) * 200 / ppb;
    else topNote = juce::jlimit ((int) (gridArea().getHeight() / rowH), 127, topNote + (w.deltaY > 0 ? 3 : -3));
    repaint();
}

bool PianoRoll::keyPressed (const juce::KeyPress& k)
{
    if (clip() == nullptr)
    {
        if (k == juce::KeyPress::escapeKey && onClose) { onClose(); return true; }
        return false;
    }
    const auto mods = k.getModifiers();
    const bool cmd = mods.isCommandDown(), shift = mods.isShiftDown(), alt = mods.isAltDown();
    const int kc = k.getKeyCode();
    const int ch = (kc >= 'a' && kc <= 'z') ? kc - 32 : kc;
    cleanSelection();

    if (kc == juce::KeyPress::escapeKey) { if (! sel.isEmpty()) deselect(); else if (onClose) onClose(); return true; }
    if (kc == juce::KeyPress::spaceKey && ! cmd)
    {
        auto& tr = vs.edit().getTransport();
        if (tr.isPlaying()) tr.stop (false, false); else tr.play (false);
        return true;
    }
    if (kc == juce::KeyPress::deleteKey || kc == juce::KeyPress::backspaceKey) { deleteNotes (sel, "Delete notes"); return true; }
    if (kc == juce::KeyPress::homeKey) { zoomToClip(); return true; }
    if (cmd && ! alt)
    {
        switch (ch)
        {
            case 'A': selectAll(); return true;
            case 'D': deselect(); return true;
            case 'I': invertSelection(); return true;
            case 'C': copySel(); return true;
            case 'X': cutSel(); return true;
            case 'V': paste(); return true;
            case 'B': duplicateSel(); return true;
            case 'Q': quantize (shift); return true;
            case 'L': legato(); return true;
            case 'U': chop(); return true;
            case 'G': glue(); return true;
            case 'Z': if (shift) um()->redo(); else um()->undo(); return true;
            case 'Y': um()->redo(); return true;
            default: break;
        }
    }
    if (! cmd && ! alt && ! shift)
    {
        static const char keys[] { 'P', 'B', 'D', 'T', 'C', 'E', 'Z', 'Y' };
        for (int i = 0; i < 8; ++i) if (ch == keys[i]) { setTool ((Tool) i); return true; }
    }
    const double q = snapStep() > 0 ? snapStep() : 0.25;
    if (kc == juce::KeyPress::upKey || kc == juce::KeyPress::downKey)
    {
        const int dir = kc == juce::KeyPress::upKey ? 1 : -1;
        if (! sel.isEmpty()) nudge (0, dir * (cmd || shift ? 12 : 1));
        else { topNote = juce::jlimit ((int) (gridArea().getHeight() / rowH), 127, topNote + dir * (cmd ? 12 : 1)); repaint(); }
        return true;
    }
    if (kc == juce::KeyPress::leftKey || kc == juce::KeyPress::rightKey)
    {
        const int dir = kc == juce::KeyPress::rightKey ? 1 : -1;
        if (! sel.isEmpty()) nudge (dir * (shift ? 1.0 / 48.0 : cmd ? 1.0 : q), 0);
        else { scroll += dir * (cmd ? 4.0 : 1.0); repaint(); }
        return true;
    }
    return false;
}

//============================================================================== controller lane
int PianoRoll::laneType() const
{
    static const int types[] { -1, 1, 2, 7, 10, 11, 64, 74, 71, te::MidiControllerEvent::pitchWheelType, te::MidiControllerEvent::channelPressureType };
    return types[juce::jlimit (0, 10, laneBox.getSelectedItemIndex())];
}

juce::String PianoRoll::laneName (int type)
{
    if (type < 0) return "Velocity";
    if (type == te::MidiControllerEvent::pitchWheelType) return "Pitch bend";
    if (type == te::MidiControllerEvent::channelPressureType) return "Aftertouch";
    if (type == 64) return "Sustain";
    if (type == 1) return "Mod wheel";
    if (type == 11) return "Expression";
    return "CC " + juce::String (type);
}

float PianoRoll::ccToY (int v) const
{
    const auto va = velArea();
    return (float) va.getBottom() - 3.0f - (va.getHeight() - 8) * juce::jlimit (0, 16383, v) / 16383.0f;
}
int PianoRoll::yToCc (float y) const
{
    const auto va = velArea();
    const int v = (int) std::round (((float) va.getBottom() - 3.0f - y) / (float) (va.getHeight() - 8) * 16383.0f);
    if (laneType() == 64) return v >= 8192 ? 127 << 7 : 0;             // the pedal is on or off
    return juce::jlimit (0, 16383, v);
}

void PianoRoll::drawControllerLane (juce::Graphics& g, te::MidiClip& c, juce::Colour col)
{
    const int type = laneType();
    const auto va = velArea();
    juce::Array<te::MidiControllerEvent*> evs;
    for (auto* e : c.getSequence().getControllerEvents()) if (e->getType() == type) evs.add (e);
    if (type == te::MidiControllerEvent::pitchWheelType)
    {   // centre line
        g.setColour (juce::Colours::white.withAlpha (0.12f)); g.drawHorizontalLine ((int) ccToY (8192), (float) keysW, (float) getWidth());
    }
    if (evs.isEmpty())
    {
        g.setColour (VegaColours::textDim.withAlpha (0.7f)); g.setFont (VegaFonts::ui (10.5f));
        g.drawText ("Draw " + laneName (type) + " moves here (right-click to erase)", va.withTrimmedLeft (8), juce::Justification::centredLeft);
        return;
    }
    juce::Path p, fill;
    const float x0 = beatToX (evs[0]->getBeatPosition().inBeats());
    p.startNewSubPath (x0, ccToY (evs[0]->getControllerValue()));
    for (int i = 1; i < evs.size(); ++i)
    {   // controller values hold until the next one: draw steps
        const float x = beatToX (evs[i]->getBeatPosition().inBeats());
        p.lineTo (x, ccToY (evs[i - 1]->getControllerValue()));
        p.lineTo (x, ccToY (evs[i]->getControllerValue()));
    }
    p.lineTo ((float) getWidth(), ccToY (evs.getLast()->getControllerValue()));
    fill = p; fill.lineTo ((float) getWidth(), (float) va.getBottom()); fill.lineTo (x0, (float) va.getBottom()); fill.closeSubPath();
    g.saveState(); g.reduceClipRegion (va);
    g.setColour (col.withAlpha (0.18f)); g.fillPath (fill);
    g.setColour (col); g.strokePath (p, juce::PathStrokeType (1.5f));
    for (auto* e : evs) { const float x = beatToX (e->getBeatPosition().inBeats()); g.fillEllipse (x - 2.5f, ccToY (e->getControllerValue()) - 2.5f, 5, 5); }
    g.restoreState();
}

void PianoRoll::paintController (te::MidiClip& c, const juce::MouseEvent& e, bool erase)
{
    const int type = laneType();
    double step = snapStep();
    step = step > 0 ? std::min (step, 1.0 / 8.0) : 1.0 / 16.0;            // at most 1/8 beat apart, so lines are smooth
    const double beat = std::max (0.0, std::floor (xToBeat (e.position.x) / step) * step);
    // fill any gap from a fast mouse move, so a drawn line has no holes
    const double from = lastCcBeat >= 0 ? std::min (lastCcBeat, beat) : beat, to = lastCcBeat >= 0 ? std::max (lastCcBeat, beat) : beat;
    for (double b = from; b <= to + 1.0e-6; b += step)
    {
        auto& seq = c.getSequence();
        seq.removeControllersBetween (type, te::BeatPosition::fromBeats (b - 1.0e-6), te::BeatPosition::fromBeats (b + step - 1.0e-6), um());
        if (! erase) seq.addControllerEvent (te::BeatPosition::fromBeats (b), type, yToCc (e.position.y), um());
    }
    lastCcBeat = beat;
}
