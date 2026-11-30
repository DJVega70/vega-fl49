#pragma once
#include "DawUI.h"
#include "StepEditor.h"
#include "Fl49Keys.h"

/** Note editor for the selected MIDI clip, laid out and driven like FL Studio's piano roll:
    tools (Draw P, Paint B, Delete D, Mute T, Slice C, Select E, Zoom Z, Playback Y), FL's snap list,
    multi-note selection, clipboard, a Tools menu (quantize, legato, chop, glue, arpeggiate, strum,
    flip, humanize, limit to scale...), ghost notes, scale rows, chord stamps and note colours. */
class PianoRoll : public juce::Component, private juce::Timer
{
public:
    explicit PianoRoll (ViewState&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override { hoverNote = nullptr; }
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;
    std::function<void()> onClose, onDetach;
    /** The FL49 key (root + scale) used for scale highlighting and "Limit to scale". */
    std::function<fl49::Settings()> getKey;
    void setDetached (bool d) { detachBtn.setButtonText (d ? "DOCK" : "DETACH"); detachBtn.setTooltip (d ? "Put the piano roll back under the arrangement" : "Float the piano roll in its own window, like FL Studio"); }

    enum class Tool { draw, paint, erase, mute, slice, select, zoom, play };

private:
    struct NoteData { int pitch; double start, len; int vel, colour; bool mute; };
    struct Orig { te::MidiNote* n; double start, len; int pitch; };

    void timerCallback() override
    {   // a step clip is edited in the step sequencer instead
        const bool step = dynamic_cast<te::StepClip*> (vs.getSelectedClip()) != nullptr;
        if (stepEditor.isVisible() != step) { stepEditor.setVisible (step); if (step) { stepEditor.toFront (false); detachBtn.toFront (false); } }
        if (! step) repaint();
    }
    te::MidiClip* clip();
    juce::UndoManager* um() { return &vs.edit().getUndoManager(); }
    int gridTop() const { return toolbarH + rulerH; }
    juce::Rectangle<int> rulerArea() const { return { keysW, toolbarH, getWidth() - keysW, rulerH }; }
    juce::Rectangle<int> gridArea() const { return { keysW, gridTop(), getWidth() - keysW, getHeight() - gridTop() - velH }; }
    juce::Rectangle<int> velArea() const { return { keysW, getHeight() - velH, getWidth() - keysW, velH }; }
    float beatToX (double b) const { return (float) (keysW + (b - scroll) * ppb); }
    double xToBeat (float x) const { return scroll + (x - keysW) / ppb; }
    float noteToY (int n) const { return (float) (gridTop() + (topNote - n) * rowH); }
    int yToNote (float y) const { return juce::jlimit (0, 127, topNote - (int) std::floor ((y - gridTop()) / rowH)); }
    juce::Rectangle<float> noteRect (const te::MidiNote&) const;
    te::MidiNote* noteAt (juce::Point<float>, int& edge);      // edge: -1 left, 0 body, 1 right

    // snap (FL list) ---------------------------------------------------------
    double snapStep() const;                 // beats; 0 = none
    int lineDiv() const;                     // visible grid divisions per beat at this zoom
    double snapRound (double b, bool bypass) const;
    double snapFloor (double b, bool bypass) const;

    // selection + editing -----------------------------------------------------
    juce::Array<te::MidiNote*> sel;
    void cleanSelection();
    bool isSelected (te::MidiNote* n) const { return sel.contains (n); }
    juce::Array<te::MidiNote*> targets();    // the selection, or every note when nothing is selected
    void selectAll(); void deselect(); void invertSelection();
    void deleteNotes (const juce::Array<te::MidiNote*>&, const juce::String& what);
    void copySel(); void cutSel(); void paste(); void duplicateSel();
    void nudge (double beats, int semis);
    te::MidiNote* addNote (const NoteData&);
    NoteData dataOf (const te::MidiNote&) const;
    void createAt (juce::Point<float>, bool bypass, bool alsoSelect);

    // tools menu ---------------------------------------------------------------
    void showMenu();
    void quantize (bool lengthsToo);
    void legato(); void chop(); void glue(); void arpeggiate(); void strum();
    void flip (bool horizontal); void humanize (bool velocity); void velocityOp (int op);
    void transpose (int semis); void limitToScale(); void selectOddEven (bool odd);
    void selectByScale (bool inside); void selectPitch (int pitch, bool add);
    void sliceAt (double beat, int loNote, int hiNote);
    void zoomToClip();
    void showProperties (te::MidiNote&);
    void setColourOfSelection (int c);

    // scale + stamps ----------------------------------------------------------
    bool scaleRows = true, ghosts = true, noteNames = true;
    bool inKey (int note) const;
    int stamp = 0;                          // 0 = single note
    static const std::vector<std::pair<juce::String, std::vector<int>>>& stamps();
    static juce::Colour groupColour (int idx, juce::Colour clipCol);

    void audition (int note, int vel);
    void setTool (Tool);
    void setPlayheadFromX (float x);
    double clipEditBeat (te::MidiClip&) ;    // the clip's start on the timeline, in beats

    ViewState& vs;
    static constexpr int keysW = 64, toolbarH = 32, rulerH = 18, velH = 74;
    float rowH = 12.0f; int topNote = 84; double scroll = 0, ppb = 80;

    Tool tool = Tool::draw;
    enum class Mode { none, move, resizeR, resizeL, box, paint, erase, mute, slice, zoomBox, playScrub, velocity, velLine, ruler, pan } mode = Mode::none;
    std::vector<Orig> orig;
    te::MidiNote* primary = nullptr; te::MidiNote* hoverNote = nullptr;
    juce::Point<float> downPos, curPos; double grabBeat = 0; int grabNote = 0;
    bool boxAdd = false, muteTo = false; double panScroll = 0; int panTop = 0;
    double lastLen = 0.25; int lastVel = 100, curColour = 0;
    double lastPaintBeat = -1; int lastPaintNote = -1; juce::Array<int> scrubNotes;
    static std::vector<NoteData> clipboard;

    juce::OwnedArray<juce::TextButton> toolBtns;
    juce::ComboBox snapBox, laneBox;
    juce::TextButton menuBtn, quantBtn, closeBtn, detachBtn, colourBtn, stampBtn;
    juce::Label title;
    // the bottom lane: velocity, or a controller (CC / pitch bend / aftertouch)
    int laneType() const;                                    // -1 = velocity
    static juce::String laneName (int type);
    float ccToY (int value) const;
    int yToCc (float y) const;
    void drawControllerLane (juce::Graphics&, te::MidiClip&, juce::Colour);
    void paintController (te::MidiClip&, const juce::MouseEvent&, bool erase);
    void paintVelocity (const juce::MouseEvent&);
    double lastCcBeat = -1.0;
    StepEditor stepEditor { vs };     // declared after vs
    te::EditItemID lastClip;
};
