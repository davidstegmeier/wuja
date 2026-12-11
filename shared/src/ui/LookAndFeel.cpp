#include "wuja/ui/LookAndFeel.h"

namespace wuja::ui
{
namespace
{
    // A rectangle whose corners on the joined sides are square (segmented buttons)
    juce::Path joinedRect (juce::Rectangle<float> r, float corner, bool left, bool right)
    {
        juce::Path p;
        p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), corner, corner,
                               ! left, ! right, ! left, ! right);
        return p;
    }
}

KnobShape KnobShape::of (juce::Rectangle<float> bounds)
{
    KnobShape k;
    k.centre = bounds.getCentre();
    k.size = std::min (bounds.getWidth(), bounds.getHeight());
    k.stroke = juce::jlimit (1.6f, 3.2f, k.size * 0.072f);
    k.radius = k.size * 0.5f - k.stroke * 1.6f;
    return k;
}

LookAndFeel::LookAndFeel()
{
    const auto& c = style().colours;
    setColourScheme (LookAndFeel_V4::ColourScheme (c.panel, c.bg, c.raised, c.border, c.text, c.accentDim, c.text, c.accentDeep, c.text));

    setColour (juce::PopupMenu::backgroundColourId, c.raised);
    setColour (juce::PopupMenu::textColourId, c.text);
    setColour (juce::PopupMenu::headerTextColourId, c.textDim);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, c.accentDim);
    setColour (juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
    setColour (juce::TextEditor::backgroundColourId, c.well);
    setColour (juce::TextEditor::textColourId, c.text);
    setColour (juce::TextEditor::outlineColourId, c.outline);
    setColour (juce::TextEditor::focusedOutlineColourId, c.accent);
    setColour (juce::TextEditor::highlightColourId, c.accentDeep);
    setColour (juce::CaretComponent::caretColourId, c.accent);
    setColour (juce::AlertWindow::backgroundColourId, c.panel);
    setColour (juce::AlertWindow::textColourId, c.text);
    setColour (juce::AlertWindow::outlineColourId, c.outline);
    setColour (juce::TextButton::buttonColourId, c.raised);
    setColour (juce::TextButton::textColourOffId, c.textDim);
    setColour (juce::TextButton::textColourOnId, c.text);
    setColour (juce::Label::textColourId, c.text);
    setColour (juce::TooltipWindow::textColourId, c.text);
}

bool LookAndFeel::isDimmed (const juce::Component& c)
{
    return (bool) c.getProperties()["dimmed"];
}

juce::Typeface::Ptr LookAndFeel::getTypefaceForFont (const juce::Font& f)
{
    return f.isBold() ? faces->bold : faces->regular;
}

//==============================================================================
void LookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float pos,
                                    float start, float end, juce::Slider& s)
{
    const auto& palette = style().colours;
    const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat();
    const auto knob = KnobShape::of (bounds);
    const float stroke = knob.stroke, radius = knob.radius;
    const auto c = knob.centre;
    const float alpha = s.isEnabled() ? 1.0f : 0.35f;
    const bool hover = s.isEnabled() && s.isMouseOverOrDragging();
    const float angle = start + pos * (end - start);
    const float from = (bool) s.getProperties()["bipolar"] ? (start + end) * 0.5f : start;

    g.setColour (palette.knobFace.withMultipliedAlpha (alpha));
    g.fillEllipse (c.x - radius + stroke, c.y - radius + stroke, 2.0f * (radius - stroke), 2.0f * (radius - stroke));

    juce::Path track;
    track.addCentredArc (c.x, c.y, radius, radius, 0.0f, start, end, true);
    g.setColour ((hover ? palette.outlineHot : palette.outline).withMultipliedAlpha (alpha));
    g.strokePath (track, juce::PathStrokeType (stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (std::abs (angle - from) > 0.01f)
    {
        juce::Path value;
        value.addCentredArc (c.x, c.y, radius, radius, 0.0f, std::min (from, angle), std::max (from, angle), true);
        g.setColour (palette.accent.withAlpha ((hover ? 0.24f : 0.15f) * alpha));
        g.strokePath (value, juce::PathStrokeType (stroke * 2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (palette.accent.withMultipliedAlpha (alpha));
        g.strokePath (value, juce::PathStrokeType (stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // The pointer: a short line into the knob, for reading the value precisely
    g.setColour (palette.text.withMultipliedAlpha (0.85f * alpha));
    g.drawLine (juce::Line<float> (c.getPointOnCircumference (radius * 0.30f, angle), c.getPointOnCircumference (radius * 0.72f, angle)),
                std::max (1.2f, stroke * 0.65f));

    if (showsFocusRing (s))
        drawFocusRing (g, FocusRing::knob, bounds, 0.0f);
}

//==============================================================================
void LookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down)
{
    const auto& palette = style().colours;
    const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const bool on = b.getToggleState();
    const float alpha = ! b.isEnabled() ? 0.4f : isDimmed (b) ? style().dimmedAlpha : 1.0f;
    const float corner = 3.5f;
    const auto shape = joinedRect (r, corner, b.isConnectedOnLeft(), b.isConnectedOnRight());

    if (on)
    {
        g.setColour (palette.accentDim.withMultipliedAlpha (alpha));
        g.fillPath (shape);
        g.setColour (palette.accent.withMultipliedAlpha (0.85f * alpha));
        g.strokePath (shape, juce::PathStrokeType (1.0f));
    }
    else
    {
        g.setColour ((down ? palette.raised.brighter (0.1f) : highlighted ? palette.raised : palette.raised.withAlpha (0.55f)).withMultipliedAlpha (alpha));
        g.fillPath (shape);
        g.setColour ((highlighted ? palette.outlineHot : palette.outline).withMultipliedAlpha (alpha));
        g.strokePath (shape, juce::PathStrokeType (1.0f));
    }
    if (showsFocusRing (b))
        drawFocusRing (g, FocusRing::button, r, corner);
}

juce::Font LookAndFeel::getTextButtonFont (juce::TextButton&, int height)
{
    return numbers (std::min (style().buttonText, (float) height * 0.6f));
}

juce::Colour LookAndFeel::buttonTextColour (juce::TextButton& b, bool highlighted)
{
    const auto& palette = style().colours;
    const bool on = b.getToggleState();
    if (isDimmed (b) && ! on)
        return palette.textMuted;   // the one grey of what does nothing now
    return on ? palette.accentBright : highlighted ? palette.text : palette.textDim;
}

void LookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool highlighted, bool)
{
    g.setColour (buttonTextColour (b, highlighted).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.4f));
    g.setFont (getTextButtonFont (b, b.getHeight()));
    g.drawText (b.getButtonText(), b.getLocalBounds().reduced (3, 0), juce::Justification::centred, style().buttonTextEllipsis);
}

void LookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool)
{
    const auto& palette = style().colours;
    const auto area = b.getLocalBounds().toFloat();
    const float h = std::min (16.0f, area.getHeight()), w = std::min (area.getWidth(), h * 1.9f);
    const auto pill = juce::Rectangle<float> (area.getX(), area.getCentreY() - h * 0.5f, w, h).reduced (0.5f);
    const bool on = b.getToggleState();
    const float alpha = ! b.isEnabled() ? 0.4f : isDimmed (b) ? style().dimmedAlpha : 1.0f;

    g.setColour ((on ? palette.accentDeep : palette.switchOff).withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
    g.setColour ((on ? palette.accent : highlighted ? palette.outlineHot : palette.outline).withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (pill, pill.getHeight() * 0.5f, 1.0f);

    const float d = pill.getHeight() - 4.0f;
    const float kx = on ? pill.getRight() - 2.0f - d : pill.getX() + 2.0f;
    if (on)
    {
        g.setColour (palette.accent.withAlpha (0.35f * alpha));
        g.fillEllipse (kx - 2.0f, pill.getY(), d + 4.0f, d + 4.0f);
    }
    g.setColour ((on ? palette.accentBright : palette.textMuted).withMultipliedAlpha (alpha));
    g.fillEllipse (kx, pill.getY() + 2.0f, d, d);
    if (showsFocusRing (b))
        drawFocusRing (g, FocusRing::toggle, pill, pill.getHeight() * 0.5f);
}

//==============================================================================
juce::Font LookAndFeel::getPopupMenuFont() { return font (style().menuText); }

void LookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    g.fillAll (style().colours.raised);
    g.setColour (style().colours.outline);
    g.drawRect (0, 0, width, height, 1);
}

juce::Font LookAndFeel::getAlertWindowTitleFont() { return heading (style().alertTitleText, 0.12f); }
juce::Font LookAndFeel::getAlertWindowMessageFont() { return font (style().alertMessageText); }
juce::Font LookAndFeel::getAlertWindowFont() { return font (style().alertButtonText); }
juce::Font LookAndFeel::getLabelFont (juce::Label& l) { return l.getFont(); }
}
