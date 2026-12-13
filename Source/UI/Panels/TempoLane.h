// Tempo editor lane, hosted by the note editor above the note canvas when view.showTempoLane is on.
// Its x axis is the note canvas' time axis: the host places it so that its left edge is the canvas' left edge.
//
// It draws the tempo map as a stepped line over time with the time signatures in a strip below it.
//   double-click on empty space    adds a tempo change there (at the tempo already in force)
//   drag a handle                  moves the change in time (sideways) or changes its tempo (up / down)
//   drag a tempo line              changes that tempo
//   double-click a handle          removes the change (the first one cannot be removed: it is typed instead)
//   double-click a tempo value     types the tempo; double-click in the signature strip types a signature
//   right-click                    menu: add / remove / type, time signature at that bar, what the notes do
// Everything goes through the TimeGrid.h operations as session gestures or single undo steps.
#pragma once
#include "UI/AppContext.h"

namespace vm::ui
{
class TempoLane : public juce::Component, public juce::SettableTooltipClient, private SessionListener, private juce::ChangeListener
{
public:
    explicit TempoLane (AppContext& c);
    ~TempoLane() override;

    /** Height the lane wants when shown. */
    static int preferredHeight() { return 96; }

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    enum class Part { None, Handle, Line, Label, Signature };
    struct Hit
    {
        Part part = Part::None;
        int index = -1; // tempo event index, or signature event index
    };
    enum class DragMode { None, Undecided, Position, Value };
    enum class Typing { None, Tempo, Signature };

    void documentChanged (const DocumentChange&) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::Rectangle<int> curveArea() const;
    juce::Rectangle<int> signatureArea() const;
    void updateRange();
    double yForBpm (double bpm) const;
    double bpmForY (double y) const;
    double xForBeat (double beat) const;
    juce::Rectangle<float> labelBounds (int index) const;
    juce::Rectangle<float> signatureBounds (int index) const;
    using juce::Component::hitTest;
    Hit hitTest (juce::Point<float>) const;
    void setHover (Hit);
    double snappedBeat (double beat) const;
    int barAt (float x) const;

    void applyDrag (const juce::MouseEvent&);
    void addChangeAt (float x);
    void removeChange (int index);
    void showMenu (juce::Point<float>, Hit);
    void beginTyping (Typing, int index, juce::Rectangle<int> where, const juce::String& initial);
    void finishTyping (bool commit);
    void setSignature (int bar, int numerator, int denominator);

    AppContext& ctx;
    Session& session;
    double rangeLo = 60.0, rangeHi = 180.0;
    Hit hover, pressed;
    DragMode dragMode = DragMode::None;
    TempoMap dragBase;
    double dragStartBpm = 120.0;
    juce::TextEditor editor;
    Typing typing = Typing::None;
    int typingIndex = -1; // tempo event index, or the bar a signature is typed for
    bool finishingTyping = false, gestureStarted = false;
};
} // namespace vm::ui
