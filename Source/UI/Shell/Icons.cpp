#include "Icons.h"

namespace vm::ui
{
namespace
{
using juce::Path;

void line (Path& p, float x1, float y1, float x2, float y2)
{
    p.startNewSubPath (x1, y1);
    p.lineTo (x2, y2);
}

/** The note shape: a lens from x1 to x2 around cy, h high in the middle. */
void lens (Path& p, float x1, float x2, float cy, float h)
{
    const float w = x2 - x1, c = h * 0.667f;
    p.startNewSubPath (x1, cy);
    p.cubicTo (x1 + w * 0.3f, cy - c, x2 - w * 0.3f, cy - c, x2, cy);
    p.cubicTo (x2 - w * 0.3f, cy + c, x1 + w * 0.3f, cy + c, x1, cy);
    p.closeSubPath();
}

/** An open arrow head at (x, y) pointing in direction (dx, dy) (unit vector), s long. */
void chevron (Path& p, float x, float y, float dx, float dy, float s = 3.2f)
{
    const float bx = x - dx * s, by = y - dy * s;
    p.startNewSubPath (bx - dy * s, by + dx * s);
    p.lineTo (x, y);
    p.lineTo (bx + dy * s, by - dx * s);
}

void triangle (Path& p, float x1, float y1, float x2, float y2, float x3, float y3)
{
    p.addTriangle (x1, y1, x2, y2, x3, y3);
}

IconShape make (Icon icon)
{
    IconShape s;
    auto& st = s.stroke;
    auto& fi = s.fill;

    switch (icon)
    {
        case Icon::None: break;

        case Icon::Play:
            fi.startNewSubPath (7.5f, 4.5f);
            fi.lineTo (19.5f, 12.0f);
            fi.lineTo (7.5f, 19.5f);
            fi.closeSubPath();
            fi = fi.createPathWithRoundedCorners (2.0f);
            break;
        case Icon::Stop:
            fi.addRoundedRectangle (6.0f, 6.0f, 12.0f, 12.0f, 2.0f);
            break;
        case Icon::ToStart:
            fi.addRoundedRectangle (5.0f, 5.5f, 2.6f, 13.0f, 1.2f);
            {
                Path t;
                t.startNewSubPath (19.0f, 5.5f);
                t.lineTo (9.5f, 12.0f);
                t.lineTo (19.0f, 18.5f);
                t.closeSubPath();
                fi.addPath (t.createPathWithRoundedCorners (1.8f));
            }
            break;
        case Icon::Cycle:
            // two half loops with arrow heads
            st.startNewSubPath (4.5f, 11.0f);
            st.cubicTo (4.5f, 7.5f, 6.5f, 6.5f, 9.5f, 6.5f);
            st.lineTo (18.0f, 6.5f);
            chevron (st, 18.6f, 6.5f, 1.0f, 0.0f, 2.8f);
            st.startNewSubPath (19.5f, 13.0f);
            st.cubicTo (19.5f, 16.5f, 17.5f, 17.5f, 14.5f, 17.5f);
            st.lineTo (6.0f, 17.5f);
            chevron (st, 5.4f, 17.5f, -1.0f, 0.0f, 2.8f);
            break;
        case Icon::Record:
            fi.addEllipse (6.5f, 6.5f, 11.0f, 11.0f);
            break;

        case Icon::Undo:
            st.startNewSubPath (5.5f, 9.5f);
            st.lineTo (14.0f, 9.5f);
            st.cubicTo (17.6f, 9.5f, 19.5f, 11.6f, 19.5f, 14.0f);
            st.cubicTo (19.5f, 16.4f, 17.6f, 18.5f, 14.0f, 18.5f);
            st.lineTo (10.0f, 18.5f);
            chevron (st, 4.8f, 9.5f, -1.0f, 0.0f, 3.4f);
            break;
        case Icon::Redo:
            st.startNewSubPath (18.5f, 9.5f);
            st.lineTo (10.0f, 9.5f);
            st.cubicTo (6.4f, 9.5f, 4.5f, 11.6f, 4.5f, 14.0f);
            st.cubicTo (4.5f, 16.4f, 6.4f, 18.5f, 10.0f, 18.5f);
            st.lineTo (14.0f, 18.5f);
            chevron (st, 19.2f, 9.5f, 1.0f, 0.0f, 3.4f);
            break;
        case Icon::PanelLeft:
            st.addRoundedRectangle (3.5f, 5.0f, 17.0f, 14.0f, 2.5f);
            fi.addRoundedRectangle (5.6f, 7.1f, 4.4f, 9.8f, 1.0f);
            break;
        case Icon::PanelRight:
            st.addRoundedRectangle (3.5f, 5.0f, 17.0f, 14.0f, 2.5f);
            fi.addRoundedRectangle (14.0f, 7.1f, 4.4f, 9.8f, 1.0f);
            break;
        case Icon::Import:
            line (st, 12.0f, 4.0f, 12.0f, 14.0f);
            chevron (st, 12.0f, 14.6f, 0.0f, 1.0f, 3.6f);
            st.startNewSubPath (4.5f, 15.5f);
            st.lineTo (4.5f, 19.5f);
            st.lineTo (19.5f, 19.5f);
            st.lineTo (19.5f, 15.5f);
            break;
        case Icon::Export:
            line (st, 12.0f, 15.0f, 12.0f, 5.0f);
            chevron (st, 12.0f, 4.4f, 0.0f, -1.0f, 3.6f);
            st.startNewSubPath (4.5f, 15.5f);
            st.lineTo (4.5f, 19.5f);
            st.lineTo (19.5f, 19.5f);
            st.lineTo (19.5f, 15.5f);
            break;
        case Icon::Speaker:
        case Icon::Audition:
            fi.startNewSubPath (4.0f, 9.5f);
            fi.lineTo (7.5f, 9.5f);
            fi.lineTo (12.0f, 5.5f);
            fi.lineTo (12.0f, 18.5f);
            fi.lineTo (7.5f, 14.5f);
            fi.lineTo (4.0f, 14.5f);
            fi.closeSubPath();
            fi = fi.createPathWithRoundedCorners (1.2f);
            st.addCentredArc (12.5f, 12.0f, 3.6f, 3.6f, 0.0f, 0.55f, 2.59f, true);
            st.addCentredArc (12.5f, 12.0f, 7.0f, 7.0f, 0.0f, 0.62f, 2.52f, true);
            break;
        case Icon::Menu:
            line (st, 5.0f, 7.0f, 19.0f, 7.0f);
            line (st, 5.0f, 12.0f, 19.0f, 12.0f);
            line (st, 5.0f, 17.0f, 19.0f, 17.0f);
            break;

        case Icon::ToolMain:
            fi.startNewSubPath (6.5f, 3.5f);
            fi.lineTo (6.5f, 18.5f);
            fi.lineTo (10.4f, 15.0f);
            fi.lineTo (13.2f, 21.0f);
            fi.lineTo (15.7f, 19.8f);
            fi.lineTo (12.9f, 14.0f);
            fi.lineTo (18.0f, 13.6f);
            fi.closeSubPath();
            fi = fi.createPathWithRoundedCorners (1.0f);
            break;
        case Icon::ToolPitch:
            lens (fi, 4.0f, 20.0f, 12.0f, 5.6f);
            chevron (st, 12.0f, 3.2f, 0.0f, -1.0f, 3.0f);
            chevron (st, 12.0f, 20.8f, 0.0f, 1.0f, 3.0f);
            break;
        case Icon::ToolPitchModulation:
            st.startNewSubPath (3.0f, 12.0f);
            st.cubicTo (4.8f, 3.5f, 7.2f, 3.5f, 9.0f, 12.0f);
            st.cubicTo (10.8f, 20.5f, 13.2f, 20.5f, 15.0f, 12.0f);
            st.cubicTo (16.8f, 3.5f, 19.2f, 3.5f, 21.0f, 12.0f);
            break;
        case Icon::ToolPitchDrift:
            st.startNewSubPath (3.0f, 17.5f);
            st.cubicTo (9.0f, 17.5f, 13.0f, 6.5f, 21.0f, 6.5f);
            fi.addRoundedRectangle (3.0f, 11.2f, 3.4f, 1.6f, 0.8f);
            fi.addRoundedRectangle (10.3f, 11.2f, 3.4f, 1.6f, 0.8f);
            fi.addRoundedRectangle (17.6f, 11.2f, 3.4f, 1.6f, 0.8f);
            break;
        case Icon::ToolFormant:
            st.startNewSubPath (3.0f, 19.0f);
            st.cubicTo (5.0f, 19.0f, 5.5f, 5.0f, 8.0f, 5.0f);
            st.cubicTo (10.5f, 5.0f, 10.5f, 14.0f, 12.5f, 14.0f);
            st.cubicTo (14.2f, 14.0f, 14.3f, 9.5f, 16.0f, 9.5f);
            st.cubicTo (18.2f, 9.5f, 18.5f, 19.0f, 21.0f, 19.0f);
            break;
        case Icon::ToolAmplitude:
            fi.addRoundedRectangle (4.0f, 14.0f, 3.0f, 6.0f, 1.2f);
            fi.addRoundedRectangle (8.6f, 10.5f, 3.0f, 9.5f, 1.2f);
            fi.addRoundedRectangle (13.2f, 7.0f, 3.0f, 13.0f, 1.2f);
            fi.addRoundedRectangle (17.8f, 4.0f, 3.0f, 16.0f, 1.2f);
            break;
        case Icon::ToolFade:
            st.startNewSubPath (3.5f, 18.5f);
            st.cubicTo (10.0f, 18.5f, 12.0f, 6.0f, 20.5f, 5.5f);
            st.lineTo (20.5f, 18.5f);
            st.closeSubPath();
            break;
        case Icon::ToolTiming:
            line (st, 3.6f, 12.0f, 20.4f, 12.0f);
            chevron (st, 3.2f, 12.0f, -1.0f, 0.0f, 3.2f);
            chevron (st, 20.8f, 12.0f, 1.0f, 0.0f, 3.2f);
            fi.addEllipse (9.6f, 9.6f, 4.8f, 4.8f);
            break;
        case Icon::ToolTimeHandle:
            lens (st, 3.0f, 21.0f, 12.0f, 9.0f);
            line (st, 12.0f, 3.5f, 12.0f, 20.5f);
            fi.startNewSubPath (12.0f, 8.6f);
            fi.lineTo (15.2f, 12.0f);
            fi.lineTo (12.0f, 15.4f);
            fi.lineTo (8.8f, 12.0f);
            fi.closeSubPath();
            break;
        case Icon::ToolAttackSpeed:
            st.startNewSubPath (3.0f, 19.0f);
            st.lineTo (7.0f, 5.0f);
            st.cubicTo (9.0f, 13.0f, 14.0f, 18.0f, 21.0f, 18.5f);
            break;
        case Icon::ToolSeparation:
            line (st, 12.0f, 3.5f, 12.0f, 20.5f);
            st.startNewSubPath (9.2f, 8.5f);
            st.lineTo (6.5f, 8.5f);
            st.cubicTo (2.5f, 8.5f, 2.5f, 15.5f, 6.5f, 15.5f);
            st.lineTo (9.2f, 15.5f);
            st.startNewSubPath (14.8f, 8.5f);
            st.lineTo (17.5f, 8.5f);
            st.cubicTo (21.5f, 8.5f, 21.5f, 15.5f, 17.5f, 15.5f);
            st.lineTo (14.8f, 15.5f);
            break;
        case Icon::ToolScroll:
            line (st, 12.0f, 4.0f, 12.0f, 20.0f);
            line (st, 4.0f, 12.0f, 20.0f, 12.0f);
            chevron (st, 12.0f, 3.4f, 0.0f, -1.0f, 2.8f);
            chevron (st, 12.0f, 20.6f, 0.0f, 1.0f, 2.8f);
            chevron (st, 3.4f, 12.0f, -1.0f, 0.0f, 2.8f);
            chevron (st, 20.6f, 12.0f, 1.0f, 0.0f, 2.8f);
            break;
        case Icon::ToolZoom:
            st.addEllipse (4.5f, 4.5f, 11.5f, 11.5f);
            line (st, 14.6f, 14.6f, 20.0f, 20.0f);
            break;

        case Icon::MacroPitch:
            // notes pulled onto a line
            line (st, 3.0f, 12.0f, 21.0f, 12.0f);
            lens (fi, 7.0f, 17.0f, 12.0f, 4.6f);
            chevron (st, 12.0f, 7.8f, 0.0f, 1.0f, 2.8f);
            line (st, 12.0f, 3.5f, 12.0f, 7.4f);
            chevron (st, 12.0f, 16.2f, 0.0f, -1.0f, 2.8f);
            line (st, 12.0f, 20.5f, 12.0f, 16.6f);
            break;
        case Icon::MacroTime:
            line (st, 12.0f, 3.0f, 12.0f, 21.0f);
            fi.addEllipse (9.7f, 9.7f, 4.6f, 4.6f);
            chevron (st, 7.8f, 12.0f, 1.0f, 0.0f, 2.8f);
            line (st, 3.5f, 12.0f, 7.4f, 12.0f);
            chevron (st, 16.2f, 12.0f, -1.0f, 0.0f, 2.8f);
            line (st, 20.5f, 12.0f, 16.6f, 12.0f);
            break;
        case Icon::MacroLevel:
            line (st, 3.0f, 7.5f, 21.0f, 7.5f);
            fi.addRoundedRectangle (5.0f, 7.5f, 3.2f, 12.5f, 1.2f);
            fi.addRoundedRectangle (10.4f, 11.0f, 3.2f, 9.0f, 1.2f);
            fi.addRoundedRectangle (15.8f, 9.0f, 3.2f, 11.0f, 1.2f);
            break;

        case Icon::PitchCurves:
            // a note outline with the wavering pitch line running through and beyond it
            lens (st, 4.5f, 19.5f, 12.0f, 9.5f);
            st.startNewSubPath (1.5f, 13.5f);
            st.cubicTo (3.0f, 8.5f, 5.0f, 8.5f, 6.5f, 12.0f);
            st.cubicTo (8.0f, 15.5f, 10.0f, 15.5f, 11.5f, 12.0f);
            st.cubicTo (13.0f, 8.5f, 15.0f, 8.5f, 16.5f, 12.0f);
            st.cubicTo (18.0f, 15.5f, 20.5f, 15.0f, 22.5f, 10.5f);
            break;
        case Icon::Reference:
            lens (st, 3.0f, 15.0f, 8.5f, 6.0f);
            lens (fi, 9.0f, 21.0f, 15.5f, 6.0f);
            break;
        case Icon::ChordLane:
            // three stacked note heads on a stem
            fi.addEllipse (5.5f, 15.5f, 6.5f, 4.6f);
            fi.addEllipse (5.5f, 10.2f, 6.5f, 4.6f);
            fi.addEllipse (5.5f, 4.9f, 6.5f, 4.6f);
            line (st, 12.2f, 7.2f, 12.2f, 17.8f);
            line (st, 15.5f, 9.0f, 20.0f, 9.0f);
            line (st, 15.5f, 15.0f, 20.0f, 15.0f);
            break;
        case Icon::TempoLane:
            // metronome
            st.startNewSubPath (9.0f, 4.0f);
            st.lineTo (15.0f, 4.0f);
            st.lineTo (19.0f, 20.0f);
            st.lineTo (5.0f, 20.0f);
            st.closeSubPath();
            line (st, 12.0f, 16.0f, 17.5f, 6.0f);
            break;
        case Icon::Follow:
            line (st, 7.0f, 4.0f, 7.0f, 20.0f);
            line (st, 11.0f, 12.0f, 20.0f, 12.0f);
            chevron (st, 20.6f, 12.0f, 1.0f, 0.0f, 3.2f);
            triangle (fi, 3.6f, 3.5f, 10.4f, 3.5f, 7.0f, 8.0f);
            break;

        case Icon::Plus:
            line (st, 12.0f, 5.5f, 12.0f, 18.5f);
            line (st, 5.5f, 12.0f, 18.5f, 12.0f);
            break;
        case Icon::ChevronDown:
            chevron (st, 12.0f, 15.0f, 0.0f, 1.0f, 4.6f);
            break;
        case Icon::Magnet:
            st.startNewSubPath (6.0f, 4.5f);
            st.lineTo (6.0f, 13.0f);
            st.cubicTo (6.0f, 21.0f, 18.0f, 21.0f, 18.0f, 13.0f);
            st.lineTo (18.0f, 4.5f);
            line (st, 3.8f, 8.5f, 8.2f, 8.5f);
            line (st, 15.8f, 8.5f, 20.2f, 8.5f);
            break;
        case Icon::Grid:
            line (st, 5.0f, 5.0f, 5.0f, 19.0f);
            line (st, 12.0f, 9.0f, 12.0f, 19.0f);
            line (st, 19.0f, 5.0f, 19.0f, 19.0f);
            line (st, 8.5f, 13.0f, 8.5f, 19.0f);
            line (st, 15.5f, 13.0f, 15.5f, 19.0f);
            break;
        case Icon::Note:
            lens (fi, 3.0f, 21.0f, 12.0f, 8.0f);
            break;
        case Icon::Drop:
            st.addRoundedRectangle (3.5f, 3.5f, 17.0f, 17.0f, 3.0f);
            line (st, 12.0f, 7.5f, 12.0f, 15.0f);
            chevron (st, 12.0f, 15.8f, 0.0f, 1.0f, 3.2f);
            break;
    }
    return s;
}
} // namespace

const IconShape& iconShape (Icon icon)
{
    static std::map<Icon, IconShape> cache;
    const auto it = cache.find (icon);
    if (it != cache.end()) return it->second;
    return cache.emplace (icon, make (icon)).first->second;
}

Icon iconForTool (Tool t)
{
    switch (t)
    {
        case Tool::Main: return Icon::ToolMain;
        case Tool::Pitch: return Icon::ToolPitch;
        case Tool::PitchModulation: return Icon::ToolPitchModulation;
        case Tool::PitchDrift: return Icon::ToolPitchDrift;
        case Tool::Formant: return Icon::ToolFormant;
        case Tool::Amplitude: return Icon::ToolAmplitude;
        case Tool::Fade: return Icon::ToolFade;
        case Tool::Timing: return Icon::ToolTiming;
        case Tool::TimeHandle: return Icon::ToolTimeHandle;
        case Tool::AttackSpeed: return Icon::ToolAttackSpeed;
        case Tool::Separation: return Icon::ToolSeparation;
        case Tool::Scroll: return Icon::ToolScroll;
        case Tool::Zoom: return Icon::ToolZoom;
    }
    return Icon::None;
}

void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour colour, float strokeUnits)
{
    if (icon == Icon::None) return;
    const auto& shape = iconShape (icon);
    const float size = juce::jmin (area.getWidth(), area.getHeight());
    const float scale = size / 24.0f;
    const auto transform = juce::AffineTransform::scale (scale).translated (area.getCentreX() - size * 0.5f, area.getCentreY() - size * 0.5f);

    g.setColour (colour);
    if (! shape.fill.isEmpty()) g.fillPath (shape.fill, transform);
    if (! shape.stroke.isEmpty())
        g.strokePath (shape.stroke, juce::PathStrokeType (strokeUnits * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);
}
} // namespace vm::ui
