#include "InspectorPanel.h"
#include "Dialogs.h"
#include "DialogPanel.h"
#include "PanelState.h"
#include "Widgets.h"

namespace vm::ui
{
using namespace panels;

namespace
{
const juce::String dash = juce::String::fromUTF8 ("\xe2\x80\x93");
const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");

juce::String plural (int n, const char* one, const char* many) { return juce::String (n) + " " + (n == 1 ? one : many); }

/** "1:12.4" */
juce::String shortTime (double seconds)
{
    const double s = juce::jmax (0.0, seconds);
    const int minutes = int (s / 60.0);
    return juce::String (minutes) + ":" + juce::String (s - minutes * 60.0, 1).paddedLeft ('0', 4);
}

bool hasId (const edit::NoteIds& sortedIds, NoteId id) { return std::binary_search (sortedIds.begin(), sortedIds.end(), id); }

/** Copies of the track's notes that are in ids, in time order (operations may reorder the track's own list). */
std::vector<Note> picked (const Track& t, const edit::NoteIds& sortedIds)
{
    std::vector<Note> out;
    for (const auto& n : t.notes)
        if (hasId (sortedIds, n.id)) out.push_back (n);
    return out;
}
} // namespace

struct InspectorPanel::Impl : public SessionListener
{
    using NoteOp = std::function<void (Document&, Track&, const edit::NoteIds&)>;
    using ValueOp = std::function<void (Document&, Track&, const edit::NoteIds&, double)>;

    Impl (InspectorPanel& o, AppContext& c) : owner (o), ctx (c), session (c.session), engine (c.engine)
    {
        owner.addAndMakeVisible (viewport);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);

        for (auto* h : { &trackHeader, &notesHeader, &projectHeader }) content.addAndMakeVisible (h);
        for (auto* f : { &trackForm, &notesForm, &projectForm }) content.addAndMakeVisible (f);
        trackHeader.setOpen (flag (session, "inspTrackOpen", true));
        notesHeader.setOpen (flag (session, "inspNotesOpen", true));
        projectHeader.setOpen (flag (session, "inspProjectOpen", true));
        trackHeader.onToggle = [this] { toggle (trackHeader, "inspTrackOpen"); };
        notesHeader.onToggle = [this] { toggle (notesHeader, "inspNotesOpen"); };
        projectHeader.onToggle = [this] { toggle (projectHeader, "inspProjectOpen"); };

        buildTrack();
        buildNotes();
        buildProject();
        session.addListener (this);
        refreshAll();
    }

    ~Impl() override { session.removeListener (this); }

    // ---- layout ------------------------------------------------------------------------------------------

    void toggle (SectionHeader& h, const juce::Identifier& key)
    {
        h.setOpen (! h.isOpen());
        setFlag (session, key, h.isOpen());
        layout();
    }

    int totalHeight() const
    {
        int h = 3 * SectionHeader::height;
        if (trackHeader.isOpen()) h += trackForm.preferredHeight();
        if (notesHeader.isOpen()) h += notesForm.preferredHeight();
        if (projectHeader.isOpen()) h += projectForm.preferredHeight();
        return h;
    }

    void layout()
    {
        viewport.setBounds (owner.getLocalBounds());
        const int h = totalHeight();
        const int w = owner.getWidth() - (h > owner.getHeight() ? viewport.getScrollBarThickness() : 0);
        content.setSize (juce::jmax (0, w), h);
        int y = 0;
        const auto place = [&] (SectionHeader& header, Form& form)
        {
            header.setBounds (0, y, w, SectionHeader::height);
            y += SectionHeader::height;
            form.setVisible (header.isOpen());
            if (header.isOpen())
            {
                const int fh = form.preferredHeight();
                form.setBounds (0, y, w, fh);
                y += fh;
            }
        };
        place (trackHeader, trackForm);
        place (notesHeader, notesForm);
        place (projectHeader, projectForm);
    }

    // ---- track -------------------------------------------------------------------------------------------

    void performTrack (const juce::String& name, std::function<void (Document&, TrackId)> op)
    {
        const auto id = session.activeTrackId();
        session.perform (name, [&] (Document& d)
        {
            op (d, id);
            return RenderRanges {};
        });
    }

    void bindTrackDrag (ValueField& f, const juce::String& name, std::function<double (const Track&)> get,
                        std::function<void (Document&, TrackId, double)> set)
    {
        f.onCommit = [this, name, set] (double v) { performTrack (name, [&] (Document& d, TrackId id) { set (d, id, v); }); };
        f.onDragBegin = [this, name, get]
        {
            const auto* t = session.activeTrack();
            dragBase = t != nullptr ? get (*t) : 0.0;
            session.beginGesture (name);
        };
        f.onDrag = [this, set] (double delta)
        {
            const auto id = session.activeTrackId();
            const double v = dragBase + delta;
            session.updateGesture ([&] (Document& d)
            {
                set (d, id, v);
                return RenderRanges {};
            });
        };
        f.onDragEnd = [this] { session.endGesture(); };
        f.onReset = [this, name, set] { performTrack (name, [&] (Document& d, TrackId id) { set (d, id, 0.0); }); };
    }

    void buildTrack()
    {
        trackName.justification = juce::Justification::centredLeft;
        trackName.draggable = false;
        trackName.onCommitText = [this] (const juce::String& s)
        {
            if (s.isNotEmpty()) performTrack ("Rename Track", [&] (Document& d, TrackId id) { edit::renameTrack (d, id, s.toStdString()); });
        };
        trackName.setTooltip ("Click to rename the track");

        colours.onPick = [this] (juce::Colour c)
        {
            performTrack ("Track Colour", [&] (Document& d, TrackId id) { edit::setTrackColour (d, id, c.getARGB()); });
        };

        algorithm.addItem ("Melodic", 1);
        algorithm.addItem ("Percussive", 2);
        algorithm.addItem ("Universal", 3);
        algorithm.setTooltip ("How the audio is split into notes. Changing it analyses the track again and replaces its notes (undoable).");
        algorithm.onChange = [this]
        {
            const auto* t = session.activeTrack();
            const int id = algorithm.getSelectedId();
            if (t == nullptr || id < 1 || id > 3) return;
            const auto wanted = Algorithm (id - 1);
            if (wanted != t->algorithm && t->audio != nullptr) engine.reanalyse (t->id, wanted);
        };
        reanalyse.setButtonText ("Analyse Again");
        reanalyse.setTooltip ("Detects the notes again with the chosen algorithm. Note edits are lost (undoable).");
        reanalyse.onClick = [this]
        {
            if (const auto* t = session.activeTrack())
                if (t->audio != nullptr) engine.reanalyse (t->id, t->algorithm);
        };

        level.format = [] (double v) { return text::signedNumber (v, 1) + " dB"; };
        level.unitsPerPixel = 0.1;
        level.setTooltip ("Track level. Drag, click to type, Alt-click for 0 dB.");
        bindTrackDrag (level, "Track Level", [] (const Track& t) { return double (t.gainDb); },
                       [] (Document& d, TrackId id, double v) { edit::setTrackGain (d, id, float (v)); });

        pan.format = [] (double v)
        {
            const int p = juce::roundToInt (v);
            return p == 0 ? juce::String ("Centre") : (p < 0 ? "L " : "R ") + juce::String (std::abs (p));
        };
        pan.parse = [] (const juce::String& s, double& v)
        {
            const auto t = s.trim().toUpperCase();
            if (t.startsWith ("C")) { v = 0.0; return true; }
            double n = 0.0;
            if (! text::parseNumber (t, n)) return false;
            v = t.startsWith ("L") ? -std::abs (n) : t.startsWith ("R") ? std::abs (n) : n;
            return true;
        };
        pan.unitsPerPixel = 1.0;
        pan.setTooltip ("Pan, L 100 to R 100. Drag, click to type, Alt-click for centre.");
        bindTrackDrag (pan, "Track Pan", [] (const Track& t) { return double (t.pan) * 100.0; },
                       [] (Document& d, TrackId id, double v) { edit::setTrackPan (d, id, float (juce::jlimit (-100.0, 100.0, v) / 100.0)); });

        mute.setButtonText ("Mute");
        solo.setButtonText ("Solo");
        reference.setButtonText ("Ref");
        reference.setTooltip ("Show this track's notes greyed in the editor while another track is edited");
        mute.onClick = [this]
        {
            performTrack ("Mute Track", [] (Document& d, TrackId id) { if (auto* t = d.findTrack (id)) edit::setTrackMute (d, id, ! t->mute); });
        };
        solo.onClick = [this]
        {
            performTrack ("Solo Track", [] (Document& d, TrackId id) { if (auto* t = d.findTrack (id)) edit::setTrackSolo (d, id, ! t->solo); });
        };
        reference.onClick = [this]
        {
            performTrack ("Show As Reference",
                          [] (Document& d, TrackId id) { if (auto* t = d.findTrack (id)) edit::setTrackShownAsReference (d, id, ! t->showAsReference); });
        };
        file.middleEllipsis = true;

        trackForm.addRow ("Name", { &trackName });
        trackForm.addRow ("Colour", { &colours });
        trackForm.addRow ("Level", { &level });
        trackForm.addRow ("Pan", { &pan });
        trackForm.addRow ("Playback", { &mute, &solo, &reference }, { 1.0f, 1.0f, 0.9f });
        trackForm.addSpace (2);
        trackForm.addRow ("Algorithm", { &algorithm });
        trackForm.addRow ("Analysis", { &analysis });
        trackForm.addRow ({}, { &reanalyse });
        trackForm.addRow ("File", { &file });
        trackForm.addRow ("Length", { &length });
    }

    void refreshTrack()
    {
        const auto* t = session.activeTrack();
        trackForm.setEnabled (t != nullptr);
        if (t == nullptr)
        {
            trackHeader.setSummary ("no track");
            trackName.setNone();
            level.setNone();
            pan.setNone();
            colours.setCurrent ({});
            algorithm.setSelectedId (0, juce::dontSendNotification);
            for (auto* b : { &mute, &solo, &reference }) b->setToggleState (false, juce::dontSendNotification);
            analysis.setText (dash, theme::textFaint);
            file.setText (dash, theme::textFaint);
            length.setText (dash, theme::textFaint);
            file.setTooltip ({});
            return;
        }
        const int index = edit::trackIndex (session.document(), t->id);
        trackHeader.setSummary (juce::String (index + 1) + " of " + juce::String (int (session.document().tracks.size())));
        if (! trackName.isBeingEdited()) trackName.setText (t->name);
        colours.setCurrent (juce::Colour (t->colour));
        if (! level.isBeingEdited()) level.setValue (t->gainDb);
        if (! pan.isBeingEdited()) pan.setValue (double (t->pan) * 100.0);
        mute.setToggleState (t->mute, juce::dontSendNotification);
        solo.setToggleState (t->solo, juce::dontSendNotification);
        reference.setToggleState (t->showAsReference, juce::dontSendNotification);
        algorithm.setSelectedId (int (t->algorithm) + 1, juce::dontSendNotification);

        const bool busy = engine.isTrackBusy (t->id);
        algorithm.setEnabled (t->audio != nullptr && ! busy);
        reanalyse.setEnabled (t->audio != nullptr && ! busy);
        if (busy)
        {
            juce::String s = "Waiting";
            for (const auto& j : engine.jobs())
                if (j.track == t->id)
                {
                    s = j.stage == JobInfo::Stage::Analysing ? "Analysing " + juce::String (juce::roundToInt (j.progress * 100.0f)) + " %"
                        : j.stage == JobInfo::Stage::Loading ? juce::String ("Loading") : juce::String ("Waiting");
                    break;
                }
            analysis.setText (s, theme::accent);
        }
        else if (t->audio == nullptr) analysis.setText ("No audio", theme::textFaint);
        else if (t->pitch == nullptr) analysis.setText ("Not analysed", theme::warn);
        else analysis.setText ("Done" + dot + plural (int (t->notes.size()), "note", "notes"), theme::text);

        const auto* extra = session.trackExtra (t->id);
        if (extra != nullptr && extra->sourceFile.isNotEmpty())
        {
            file.setText (juce::File (extra->sourceFile).getFileName(), theme::text);
            file.setTooltip (extra->sourceFile);
        }
        else
        {
            file.setText (t->audio != nullptr ? "Recorded in the plugin" : dash, theme::textDim);
            file.setTooltip ({});
        }
        if (t->audio != nullptr)
            length.setText (shortTime (t->audio->duration()) + dot + sampleRateText (t->audio->sampleRate) + dot
                                + (t->audio->numChannels() == 1 ? juce::String ("mono") : t->audio->numChannels() == 2 ? juce::String ("stereo")
                                                                                         : juce::String (int (t->audio->numChannels())) + " ch"),
                            theme::text);
        else
            length.setText (dash, theme::textFaint);
    }

    // ---- notes -------------------------------------------------------------------------------------------

    void runOnSelection (Document& d, const edit::NoteIds& ids, const NoteOp& op)
    {
        for (auto& t : d.tracks)
        {
            bool any = false;
            for (const auto& n : t.notes)
                if (hasId (ids, n.id))
                {
                    any = true;
                    break;
                }
            if (any) op (d, t, ids);
        }
    }

    void performNotes (const juce::String& name, const NoteOp& op)
    {
        const auto ids = ctx.selectedNotes(); // sorted: it comes from a std::set
        if (ids.empty()) return;
        session.perform (name, [&] (Document& d)
        {
            runOnSelection (d, ids, op);
            return RenderRanges {};
        });
        audition();
    }

    void bindNotes (ValueField& f, const juce::String& name, ValueOp set, ValueOp adjust, unsigned resetFlags)
    {
        f.onCommit = [this, name, set] (double v)
        {
            performNotes (name, [&] (Document& d, Track& t, const edit::NoteIds& ids) { set (d, t, ids, v); });
        };
        f.onDragBegin = [this, name]
        {
            dragIds = ctx.selectedNotes();
            session.beginGesture (name);
        };
        f.onDrag = [this, adjust] (double delta)
        {
            session.updateGesture ([&] (Document& d)
            {
                runOnSelection (d, dragIds, [&] (Document& doc, Track& t, const edit::NoteIds& ids) { adjust (doc, t, ids, delta); });
                return RenderRanges {};
            });
        };
        f.onDragEnd = [this]
        {
            session.endGesture();
            refreshNotes();
            audition();
        };
        if (resetFlags != 0)
            f.onReset = [this, name, resetFlags]
            {
                performNotes ("Reset " + name, [&] (Document&, Track& t, const edit::NoteIds& ids) { edit::resetEdits (t, ids, resetFlags); });
            };
    }

    void audition()
    {
        if (! ctx.view.auditionOnEdit || engine.isRunning() || session.selection().size() != 1) return;
        const auto id = *session.selection().begin();
        for (const auto& t : session.document().tracks)
            if (t.findNote (id) != nullptr)
            {
                engine.auditionNote (t.id, id);
                return;
            }
    }

    double selectionStart() const
    {
        double start = std::numeric_limits<double>::max();
        const auto& sel = session.selection();
        for (const auto& t : session.document().tracks)
            for (const auto& n : t.notes)
                if (sel.count (n.id) != 0) start = juce::jmin (start, n.start);
        return start;
    }

    void buildNotes()
    {
        const char* hint = " Drag, click to type, Alt-click to reset.";

        // pitch: name, cents from the nearest tone, frequency
        pitchName.justification = juce::Justification::centred;
        pitchName.format = [this] (double m) { return juce::String (edit::noteName (juce::roundToInt (m), session.document().scale)); };
        pitchName.parse = [this] (const juce::String& s, double& v)
        {
            int m = 0;
            if (! text::parseNoteName (s, juce::roundToInt (pitchName.value()), m)) return false;
            v = m;
            return true;
        };
        pitchName.unitsPerPixel = 1.0 / 8.0;
        pitchName.setTooltip (juce::String ("Nearest tone of the pitch centre. Type a note name such as F#3; drag to move in semitones.") + hint);
        bindNotes (pitchName, "Pitch",
                   [] (Document& d, Track& t, const edit::NoteIds& ids, double m) { edit::setPitch (t, ids, edit::tunedPitch (d.tuning, juce::roundToInt (m))); },
                   [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { edit::movePitch (d, t, ids, std::round (delta)); },
                   edit::Reset::PitchCenter);

        pitchCents.format = [] (double c) { return text::signedNumber (c, 0) + " ct"; };
        pitchCents.unitsPerPixel = 1.0;
        pitchCents.setTooltip (juce::String ("Offset of the pitch centre from the nearest tone, in cents.") + hint);
        bindNotes (pitchCents, "Pitch",
                   [] (Document& d, Track& t, const edit::NoteIds& ids, double cents)
                   {
                       for (const auto& n : picked (t, ids))
                           if (n.kind == NoteKind::Pitched)
                               edit::setPitch (t, { n.id }, edit::tunedPitch (d.tuning, edit::nearestTunedNote (d.tuning, n.pitch())) + juce::jlimit (-100.0, 100.0, cents) / 100.0);
                   },
                   [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { edit::movePitch (d, t, ids, delta / 100.0); },
                   edit::Reset::PitchCenter);

        pitchHz.format = [] (double hz) { return text::number (hz, 1) + " Hz"; };
        pitchHz.unitsPerPixel = 1.0; // cents per pixel
        pitchHz.setTooltip (juce::String ("Frequency of the pitch centre.") + hint);
        bindNotes (pitchHz, "Pitch",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double hz) { if (hz > 1.0) edit::setPitch (t, ids, hzToMidi (hz)); },
                   [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { edit::movePitch (d, t, ids, delta / 100.0); },
                   edit::Reset::PitchCenter);

        modulation.format = [] (double v) { return text::number (v, 1) + " %"; };
        modulation.setTooltip (juce::String ("Vibrato and other fast pitch movement: 100 % as sung, 0 % flat.") + hint);
        bindNotes (modulation, "Pitch Modulation",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double v) { edit::setPitchModulation (t, ids, float (v / 100.0)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d) { edit::adjustPitchModulation (t, ids, float (d / 100.0)); },
                   edit::Reset::PitchModulation);

        drift.format = [] (double v) { return text::number (v, 1) + " %"; };
        drift.setTooltip (juce::String ("Slow pitch drift across the note: 100 % as sung, 0 % none.") + hint);
        bindNotes (drift, "Pitch Drift",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double v) { edit::setPitchDrift (t, ids, float (v / 100.0)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d) { edit::adjustPitchDrift (t, ids, float (d / 100.0)); },
                   edit::Reset::PitchDrift);

        // formants: the value is kept in cents, shown in cents or semitones
        formantSemitones = flag (session, "inspFormantSemitones", false);
        formants.format = [this] (double cents)
        {
            return formantSemitones ? text::signedNumber (cents / 100.0, 2) + " st" : text::signedNumber (cents, 0) + " ct";
        };
        formants.parse = [this] (const juce::String& s, double& v)
        {
            if (! text::parseNumber (s, v)) return false;
            const auto lower = s.toLowerCase();
            const bool semis = lower.contains ("st") || (formantSemitones && ! lower.contains ("ct"));
            if (semis) v *= 100.0;
            return true;
        };
        formants.unitsPerPixel = 5.0;
        formants.setTooltip (juce::String ("Formant shift: moves the vocal colour independently of the pitch.") + hint);
        bindNotes (formants, "Formants",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double c) { edit::setFormantShift (t, ids, float (c / 100.0)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d) { edit::adjustFormantShift (t, ids, float (d / 100.0)); },
                   edit::Reset::Formants);
        formantUnit.setTooltip ("Show formants in cents or semitones");
        formantUnit.onClick = [this]
        {
            formantSemitones = ! formantSemitones;
            setFlag (session, "inspFormantSemitones", formantSemitones);
            formantUnit.setButtonText (formantSemitones ? "st" : "ct");
            refreshNotes();
        };
        formantUnit.setButtonText (formantSemitones ? "st" : "ct");

        gain.format = [] (double v) { return text::signedNumber (v, 1) + " dB"; };
        gain.unitsPerPixel = 0.1;
        gain.setTooltip (juce::String ("Level of the note.") + hint);
        bindNotes (gain, "Level",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double v) { edit::setGain (t, ids, float (v)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d) { edit::adjustGain (t, ids, float (d)); },
                   edit::Reset::Gain);

        const auto ms = [] (double v) { return text::number (v, 0) + " ms"; };
        fadeIn.format = fadeOut.format = ms;
        fadeIn.unitsPerPixel = fadeOut.unitsPerPixel = 2.0;
        fadeIn.setTooltip (juce::String ("Fade in from the note start.") + hint);
        fadeOut.setTooltip (juce::String ("Fade out to the note end.") + hint);
        bindNotes (fadeIn, "Fade In",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double v) { edit::setFadeIn (t, ids, float (juce::jmax (0.0, v) / 1000.0)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d)
                   {
                       for (const auto& n : picked (t, ids)) edit::setFadeIn (t, { n.id }, float (juce::jmax (0.0, double (n.fadeIn) + d / 1000.0)));
                   },
                   edit::Reset::Fades);
        bindNotes (fadeOut, "Fade Out",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double v) { edit::setFadeOut (t, ids, float (juce::jmax (0.0, v) / 1000.0)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d)
                   {
                       for (const auto& n : picked (t, ids)) edit::setFadeOut (t, { n.id }, float (juce::jmax (0.0, double (n.fadeOut) + d / 1000.0)));
                   },
                   edit::Reset::Fades);

        attack.format = [] (double v) { return text::signedNumber (v, 0) + " %"; };
        attack.setTooltip (juce::String ("Attack speed: negative is softer and slower, positive harder and faster.") + hint);
        bindNotes (attack, "Attack Speed",
                   [] (Document&, Track& t, const edit::NoteIds& ids, double v) { edit::setAttackSpeed (t, ids, float (v / 100.0)); },
                   [] (Document&, Track& t, const edit::NoteIds& ids, double d) { edit::adjustAttackSpeed (t, ids, float (d / 100.0)); },
                   edit::Reset::AttackSpeed);

        // position: the start of the (earliest) selected note, as bar.beat.tick and as time
        const ValueOp moveTo = [this] (Document& d, Track& t, const edit::NoteIds& ids, double seconds)
        {
            // A typed position may jump over other notes into free space; failing that it pushes against its
            // neighbours as far as they give, as a drag does.
            edit::TimeMove jump;
            jump.stretchNeighbours = false;
            if (! edit::moveNotes (d.tempo, t, ids, seconds - commitBase, jump)) edit::moveNotes (d.tempo, t, ids, seconds - commitBase);
        };
        const ValueOp moveBy = [] (Document& d, Track& t, const edit::NoteIds& ids, double delta) { edit::moveNotes (d.tempo, t, ids, delta); };
        startBars.format = [this] (double s) { return juce::String (edit::formatBarBeat (session.document().tempo, s)); };
        startBars.parse = [this] (const juce::String& s, double& v)
        {
            const auto bb = edit::parseBarBeat (s.trim().toStdString());
            if (! bb) return false;
            v = edit::secondsOf (session.document().tempo, *bb);
            commitBase = selectionStart();
            return true;
        };
        startSeconds.format = [] (double s) { return juce::String (edit::formatSeconds (s)); };
        startSeconds.parse = [this] (const juce::String& s, double& v)
        {
            if (! text::parseSeconds (s, v)) return false;
            commitBase = selectionStart();
            return true;
        };
        startBars.unitsPerPixel = startSeconds.unitsPerPixel = 0.005;
        startBars.setTooltip (juce::String ("Start as bar.beat.tick; several notes move together.") + hint);
        startSeconds.setTooltip (juce::String ("Start in minutes:seconds; several notes move together.") + hint);
        bindNotes (startBars, "Move Notes", moveTo, moveBy, edit::Reset::Timing);
        bindNotes (startSeconds, "Move Notes", moveTo, moveBy, edit::Reset::Timing);

        const auto setEnd = [] (Track& t, const Note& n, double newEnd)
        {
            edit::moveNoteEdge (t, n.id, edit::NoteEdge::End, newEnd, newEnd > n.end);
        };
        lengthBeats.format = [] (double b) { return text::number (b, 3) + " b"; };
        lengthBeats.unitsPerPixel = 0.01;
        lengthBeats.setTooltip (juce::String ("Length in quarter-note beats.") + hint);
        bindNotes (lengthBeats, "Note Length",
                   [setEnd] (Document& d, Track& t, const edit::NoteIds& ids, double beats)
                   {
                       for (const auto& snapshot : picked (t, ids))
                           if (const auto* n = t.findNote (snapshot.id))
                               setEnd (t, *n, d.tempo.secondsAtBeat (d.tempo.beatAtSeconds (n->start) + juce::jmax (0.0, beats)));
                   },
                   [setEnd] (Document& d, Track& t, const edit::NoteIds& ids, double delta)
                   {
                       for (const auto& snapshot : picked (t, ids))
                           if (const auto* n = t.findNote (snapshot.id))
                               setEnd (t, *n, d.tempo.secondsAtBeat (d.tempo.beatAtSeconds (n->start) + d.tempo.beatAtSeconds (snapshot.end)
                                                                    - d.tempo.beatAtSeconds (snapshot.start) + delta));
                   },
                   edit::Reset::Timing);
        lengthSeconds.format = [] (double s) { return text::number (s, 3) + " s"; };
        lengthSeconds.unitsPerPixel = 0.005;
        lengthSeconds.setTooltip (juce::String ("Length in seconds.") + hint);
        bindNotes (lengthSeconds, "Note Length",
                   [setEnd] (Document&, Track& t, const edit::NoteIds& ids, double seconds)
                   {
                       for (const auto& snapshot : picked (t, ids))
                           if (const auto* n = t.findNote (snapshot.id)) setEnd (t, *n, n->start + juce::jmax (0.0, seconds));
                   },
                   [setEnd] (Document&, Track& t, const edit::NoteIds& ids, double delta)
                   {
                       for (const auto& snapshot : picked (t, ids))
                           if (const auto* n = t.findNote (snapshot.id)) setEnd (t, *n, n->start + snapshot.duration() + delta);
                   },
                   edit::Reset::Timing);

        kindBox.addItem ("Pitched", 1);
        kindBox.addItem ("Sibilant", 2);
        kindBox.addItem ("Noise", 3);
        kindBox.setTextWhenNothingSelected ("mixed");
        kindBox.setTooltip ("What the note is: pitched, a sibilant (s, sh, breath) or other noise");
        kindBox.onChange = [this]
        {
            const int id = kindBox.getSelectedId();
            if (id < 1 || id > 3) return;
            performNotes ("Note Kind", [&] (Document&, Track& t, const edit::NoteIds& ids) { edit::setNoteKind (t, ids, NoteKind (id - 1)); });
        };
        muted.setButtonText ("Muted");
        muted.onClick = [this]
        {
            const bool on = muted.getToggleState();
            performNotes (on ? "Mute Notes" : "Unmute Notes", [&] (Document&, Track& t, const edit::NoteIds& ids) { edit::setMuted (t, ids, on); });
        };
        resetAll.setButtonText ("Reset all");
        resetAll.setTooltip ("Puts pitch, formants, level, fades and timing of the selected notes back as analysed");
        resetAll.onClick = [this]
        {
            performNotes ("Reset Notes", [] (Document&, Track& t, const edit::NoteIds& ids) { edit::resetEdits (t, ids, edit::Reset::All); });
        };
        noteCount.fontSize = 12.0f;

        notesForm.addWide (&noteCount, 18);
        notesForm.addRow ("Pitch", { &pitchName, &pitchCents }, { 1.0f, 1.2f });
        notesForm.addRow ("Frequency", { &pitchHz });
        notesForm.addRow ("Modulation", { &modulation });
        notesForm.addRow ("Drift", { &drift });
        notesForm.addRow ("Formants", { &formants, &formantUnit }, { 1.0f, 0.3f });
        notesForm.addSpace (2);
        notesForm.addRow ("Level", { &gain });
        notesForm.addRow ("Fade in / out", { &fadeIn, &fadeOut });
        notesForm.addRow ("Attack", { &attack });
        notesForm.addSpace (2);
        notesForm.addRow ("Start", { &startBars, &startSeconds });
        notesForm.addRow ("Length", { &lengthBeats, &lengthSeconds });
        notesForm.addSpace (2);
        notesForm.addRow ("Kind", { &kindBox });
        notesForm.addRow ({}, { &muted, &resetAll }, { 1.0f, 1.0f });
    }

    template <typename Get>
    static void show (ValueField& f, const std::vector<const Note*>& notes, Get&& get, double tolerance)
    {
        if (f.isBeingEdited()) return;
        if (notes.empty())
        {
            f.setNone();
            return;
        }
        const double first = get (*notes.front());
        for (const auto* n : notes)
            if (std::abs (get (*n) - first) > tolerance)
            {
                f.setMixed();
                return;
            }
        f.setValue (first);
    }

    void refreshNotes()
    {
        const auto& doc = session.document();
        const auto& sel = session.selection();
        std::vector<const Note*> all, pitched;
        int sibilant = 0, noise = 0, edited = 0, mutedCount = 0;
        // the selected notes of the active track: the same notes the toolbar, the menus and the note editor work on
        if (const auto* active = session.activeTrack(); active != nullptr && ! sel.empty())
            for (const auto& n : active->notes)
                if (sel.count (n.id) != 0)
                {
                    all.push_back (&n);
                    if (n.kind == NoteKind::Pitched) pitched.push_back (&n);
                    else if (n.kind == NoteKind::Sibilant) ++sibilant;
                    else ++noise;
                    if (n.isEdited (active->offset)) ++edited;
                    if (n.muted) ++mutedCount;
                }

        const bool any = ! all.empty();
        notesForm.setEnabled (any);
        notesHeader.setSummary (any ? juce::String (int (all.size())) + " selected" : juce::String ("none selected"));
        if (! any) noteCount.setText ("Select notes to see and edit their values", theme::textFaint);
        else
        {
            juce::StringArray parts;
            if (! pitched.empty()) parts.add (juce::String (int (pitched.size())) + " pitched");
            if (sibilant > 0) parts.add (plural (sibilant, "sibilant", "sibilants"));
            if (noise > 0) parts.add (juce::String (noise) + " noise");
            parts.add (edited == 0 ? juce::String ("unedited") : juce::String (edited) + " edited");
            noteCount.setText (parts.joinIntoString (dot), theme::textDim);
        }

        const auto describe = [&doc] (const Note& n) { return edit::describePitch (n.pitch(), doc.scale, doc.tuning); };
        show (pitchName, pitched, [&] (const Note& n) { return double (describe (n).midiNote); }, 0.0);
        show (pitchCents, pitched, [&] (const Note& n) { return std::round (describe (n).cents); }, 0.0);
        show (pitchHz, pitched, [&] (const Note& n) { return describe (n).hz; }, 0.05);
        show (modulation, pitched, [] (const Note& n) { return double (n.pitchModulation) * 100.0; }, 0.05);
        show (drift, pitched, [] (const Note& n) { return double (n.pitchDrift) * 100.0; }, 0.05);
        show (formants, pitched, [] (const Note& n) { return double (n.formantShift) * 100.0; }, 0.5);
        formantUnit.setEnabled (any);
        show (gain, all, [] (const Note& n) { return double (n.gainDb); }, 0.05);
        show (fadeIn, all, [] (const Note& n) { return double (n.fadeIn) * 1000.0; }, 0.5);
        show (fadeOut, all, [] (const Note& n) { return double (n.fadeOut) * 1000.0; }, 0.5);
        show (attack, all, [] (const Note& n) { return double (n.attackSpeed) * 100.0; }, 0.5);

        // Start: the selection's start (several notes move together, so "mixed" would say nothing useful).
        if (any)
        {
            double start = std::numeric_limits<double>::max();
            for (const auto* n : all) start = juce::jmin (start, n->start);
            if (! startBars.isBeingEdited()) startBars.setValue (start);
            if (! startSeconds.isBeingEdited()) startSeconds.setValue (start);
        }
        else
        {
            startBars.setNone();
            startSeconds.setNone();
        }
        show (lengthBeats, all, [&doc] (const Note& n) { return doc.tempo.beatAtSeconds (n.end) - doc.tempo.beatAtSeconds (n.start); }, 0.0005);
        show (lengthSeconds, all, [] (const Note& n) { return n.duration(); }, 0.0005);

        int kindId = 0;
        if (any) kindId = int (pitched.size()) == int (all.size()) ? 1 : sibilant == int (all.size()) ? 2 : noise == int (all.size()) ? 3 : 0;
        kindBox.setTextWhenNothingSelected (any ? "mixed" : dash);
        kindBox.setSelectedId (kindId, juce::dontSendNotification);
        muted.setToggleState (any && mutedCount == int (all.size()), juce::dontSendNotification);
        muted.setButtonText (mutedCount > 0 && mutedCount < int (all.size()) ? "Muted (" + juce::String (mutedCount) + "/" + juce::String (int (all.size())) + ")"
                                                                                : juce::String ("Muted"));
        resetAll.setEnabled (any && edited > 0);
    }

    // ---- project -----------------------------------------------------------------------------------------

    void buildProject()
    {
        editScale.setButtonText ("Edit");
        editScale.setTooltip ("Key, scale, tuning system and reference pitch");
        editScale.onClick = [this] { showScaleEditor (ctx, &editScale); };
        editTempo.setButtonText ("Edit");
        editTempo.setTooltip ("Tempo, time signature, tap and detect");
        editTempo.onClick = [this] { showTempoDialog (ctx, &editTempo); };

        referencePitch.format = [] (double hz) { return text::number (hz, 1) + " Hz"; };
        referencePitch.unitsPerPixel = 0.1;
        referencePitch.setTooltip ("Frequency of A4. Drag, click to type, Alt-click for 440 Hz.");
        const auto setRef = [this] (double hz)
        {
            session.perform ("Reference Pitch", [&] (Document& d)
            {
                edit::setReferencePitch (d, hz);
                return RenderRanges {};
            });
        };
        referencePitch.onCommit = setRef;
        referencePitch.onReset = [setRef] { setRef (440.0); };
        referencePitch.onDragBegin = [this]
        {
            dragBase = session.document().tuning.referenceHz;
            session.beginGesture ("Reference Pitch");
        };
        referencePitch.onDrag = [this] (double delta)
        {
            session.updateGesture ([&] (Document& d)
            {
                edit::setReferencePitch (d, dragBase + delta);
                return RenderRanges {};
            });
        };
        referencePitch.onDragEnd = [this] { session.endGesture(); };

        tempo.format = [] (double bpm) { return text::number (bpm, 2) + " bpm"; };
        tempo.unitsPerPixel = 0.1;
        tempo.setTooltip ("Tempo. Typing a value sets one constant tempo; use Edit or the tempo lane for tempo changes.");
        tempo.onCommit = [this] (double bpm)
        {
            const auto timing = noteTimingPreference (session);
            session.perform ("Set Tempo", [&] (Document& d)
            {
                edit::setConstantTempo (d, bpm, timing);
                return RenderRanges {};
            });
        };
        tempo.onDragBegin = [this]
        {
            dragBase = session.document().tempo.tempos.front().bpm;
            session.beginGesture ("Set Tempo");
        };
        tempo.onDrag = [this] (double delta)
        {
            const auto timing = noteTimingPreference (session);
            session.updateGesture ([&] (Document& d)
            {
                edit::setConstantTempo (d, dragBase + delta, timing);
                return RenderRanges {};
            });
        };
        tempo.onDragEnd = [this] { session.endGesture(); };

        projectForm.addRow ("Key", { &keyText, &editScale }, { 1.0f, 0.42f });
        projectForm.addRow ("Tuning", { &tuningName });
        projectForm.addRow ("Reference", { &referencePitch });
        projectForm.addSpace (2);
        projectForm.addRow ("Tempo", { &tempo, &editTempo }, { 1.0f, 0.42f });
        projectForm.addRow ("Signature", { &signature });
        projectForm.addSpace (2);
        projectForm.addRow ("Contents", { &counts });
        projectForm.addRow ("Length", { &projectLength });
    }

    void refreshProject()
    {
        const auto& doc = session.document();
        keyText.setText (juce::String (edit::keyName (doc.scale)), theme::text);
        tuningName.setText (juce::String (doc.tuning.name), theme::text);
        if (! referencePitch.isBeingEdited()) referencePitch.setValue (doc.tuning.referenceHz);

        const auto& tempos = doc.tempo.tempos;
        tempo.draggable = tempos.size() == 1;
        if (! tempo.isBeingEdited())
        {
            if (tempos.size() == 1) tempo.setValue (tempos.front().bpm);
            else
            {
                double lo = tempos.front().bpm, hi = lo;
                for (const auto& t : tempos)
                {
                    lo = juce::jmin (lo, t.bpm);
                    hi = juce::jmax (hi, t.bpm);
                }
                tempo.setText (text::number (lo, 0) + dash + text::number (hi, 0)); // "96-120": the tempo changes over time
            }
        }
        const auto& sigs = doc.tempo.signatures;
        signature.setText (signatureText (sigs.front()) + (sigs.size() > 1 ? "  (+" + plural (int (sigs.size()) - 1, "change", "changes") + ")" : juce::String()),
                           theme::text);

        int notes = 0;
        for (const auto& t : doc.tracks) notes += int (t.notes.size());
        counts.setText (plural (int (doc.tracks.size()), "track", "tracks") + dot + plural (notes, "note", "notes"), theme::text);
        const double end = doc.endTime();
        if (end > 0.0)
            projectLength.setText (shortTime (end) + dot + plural (edit::barAtBeat (doc.tempo, doc.tempo.beatAtSeconds (end)) + 1, "bar", "bars"),
                                   theme::text);
        else
            projectLength.setText (dash, theme::textFaint);
        projectHeader.setSummary (juce::String (edit::keyName (doc.scale)));
    }

    void refreshAll()
    {
        refreshTrack();
        refreshNotes();
        refreshProject();
    }

    // ---- SessionListener ---------------------------------------------------------------------------------

    void documentChanged (const DocumentChange&) override { refreshAll(); }
    void selectionChanged() override { refreshNotes(); }
    void activeTrackChanged() override { refreshTrack(); }
    void analysisProgressChanged() override { refreshTrack(); }

    InspectorPanel& owner;
    AppContext& ctx;
    Session& session;
    Engine& engine;

    juce::Viewport viewport;
    juce::Component content;
    SectionHeader trackHeader { "Track" }, notesHeader { "Notes" }, projectHeader { "Project" };
    Form trackForm, notesForm, projectForm;

    ValueField trackName, level, pan;
    ColourStrip colours;
    juce::ComboBox algorithm;
    juce::TextButton reanalyse, mute, solo, reference;
    TextLine analysis, file, length;

    TextLine noteCount;
    ValueField pitchName, pitchCents, pitchHz, modulation, drift, formants, gain, fadeIn, fadeOut, attack;
    ValueField startBars, startSeconds, lengthBeats, lengthSeconds;
    juce::TextButton formantUnit, resetAll;
    juce::ComboBox kindBox;
    juce::ToggleButton muted;

    TextLine keyText, tuningName, signature, counts, projectLength;
    ValueField referencePitch, tempo;
    juce::TextButton editScale, editTempo;

    edit::NoteIds dragIds;
    double dragBase = 0.0, commitBase = 0.0;
    bool formantSemitones = false;
};

InspectorPanel::InspectorPanel (AppContext& c)
{
    setOpaque (true);
    impl = std::make_unique<Impl> (*this, c);
    addHostHint (c, *this);
}

InspectorPanel::~InspectorPanel() { removeHostHint (*this); }

void InspectorPanel::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    g.setColour (theme::outline);
    g.fillRect (getWidth() - 1, 0, 1, getHeight());
}

void InspectorPanel::resized() { impl->layout(); }
} // namespace vm::ui
