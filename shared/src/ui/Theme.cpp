#include "wuja/ui/Theme.h"

namespace wuja::ui
{
namespace
{
    constexpr float pi = juce::MathConstants<float>::pi;
}

Typefaces::Typefaces()
    : regular (juce::Typeface::createSystemTypefaceFor (style().regularFont, style().regularFontSize)),
      bold (juce::Typeface::createSystemTypefaceFor (style().boldFont, style().boldFontSize))
{
}

juce::Typeface::Ptr typeface (bool bold)
{
    const juce::SharedResourcePointer<Typefaces> faces;
    return bold ? faces->bold : faces->regular;
}

juce::Font font (float height, bool bold)
{
    return juce::Font (juce::FontOptions (typeface (bold)).withHeight (height));
}

juce::Font numbers (float height, bool bold)
{
    return juce::Font (juce::FontOptions (typeface (bold)).withHeight (height).withFeatureEnabled (juce::FontFeatureTag { "tnum" }));
}

juce::Font heading (float height, float tracking)
{
    return juce::Font (juce::FontOptions (typeface (true)).withHeight (height).withKerningFactor (tracking));
}

float textWidth (const juce::Font& f, const juce::String& s)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText (f, s, 0.0f, 0.0f);
    return glyphs.getBoundingBox (0, -1, true).getWidth();
}

//==============================================================================
namespace units
{
    juce::String minus (const juce::String& s)
    {
        return s.replace ("-", juce::String::charToString ((juce::juce_wchar) 0x2212));
    }

    juce::String ms (float v)
    {
        return minus (std::abs (v) < 9.95f ? juce::String (v, 1) : juce::String (juce::roundToInt (v))) + " ms";
    }
}

//==============================================================================
juce::Path gearPath (juce::Rectangle<float> r)
{
    const auto c = r.getCentre();
    const float outer = std::min (r.getWidth(), r.getHeight()) * 0.5f, inner = outer * 0.74f, hole = outer * 0.34f;
    juce::Path p;
    constexpr int teeth = 8;
    for (int k = 0; k < teeth; ++k)
    {
        const float a = (float) k * 2.0f * pi / (float) teeth;
        const std::array<std::pair<float, float>, 4> corners { { { a - 0.26f, inner }, { a - 0.15f, outer }, { a + 0.15f, outer }, { a + 0.26f, inner } } };
        for (size_t i = 0; i < corners.size(); ++i)
        {
            const auto point = c.getPointOnCircumference (corners[i].second, corners[i].first);
            if (k == 0 && i == 0)
                p.startNewSubPath (point);
            else
                p.lineTo (point);
        }
    }
    p.closeSubPath();
    p.addEllipse (c.x - hole, c.y - hole, hole * 2.0f, hole * 2.0f);
    p.setUsingNonZeroWinding (false);
    return p;
}

juce::Path chevron (juce::Rectangle<float> r, bool open)
{
    const auto c = r.getCentre();
    const float s = std::min (r.getWidth(), r.getHeight()) * 0.32f;
    juce::Path p;
    if (open)
    {
        p.startNewSubPath (c.x - s, c.y - s * 0.5f);
        p.lineTo (c.x, c.y + s * 0.5f);
        p.lineTo (c.x + s, c.y - s * 0.5f);
    }
    else
    {
        p.startNewSubPath (c.x - s * 0.5f, c.y - s);
        p.lineTo (c.x + s * 0.5f, c.y);
        p.lineTo (c.x - s * 0.5f, c.y + s);
    }
    return p;
}

//==============================================================================
void describe (juce::Component& c, const juce::String& title, const juce::String& description)
{
    c.setTitle (title);
    if (description.isNotEmpty())
        c.setDescription (description);
}

void tabFocusable (juce::Component& c)
{
    c.setWantsKeyboardFocus (true);
    c.setMouseClickGrabsKeyboardFocus (false);
}

void focusable (juce::Component& c)
{
    if (style().tabFocusOnly)
        tabFocusable (c);
    else
        c.setWantsKeyboardFocus (true);
}

bool showsFocusRing (const juce::Component& c)
{
    return style().showsFocusRing != nullptr ? style().showsFocusRing (c) : c.hasKeyboardFocus (false);
}

void keyboardUsed (juce::Component& c)
{
    if (style().keyboardUsed != nullptr)
        style().keyboardUsed (c);
}

void drawFocusRing (juce::Graphics& g, FocusRing what, juce::Rectangle<float> shape, float corner)
{
    if (style().drawFocusRing != nullptr)
        style().drawFocusRing (g, what, shape, corner);
}
}
