#pragma once

#include "wuja/ui/Theme.h"

// The controls KAI and TAIXU both draw, flat, from the plugin's Style (Theme.h): a knob (a track, its value as an arc
// with a glow, a pointer), a text button (outlined, filled with the accent when on; joined with its neighbours in a
// Segmented), a switch (a ToggleButton drawn as a pill), the popup menus and the alert windows' fonts. A button or a
// switch with the property "dimmed" draws faint (does nothing now, still usable); a knob with the property "bipolar"
// draws its value from the middle. Each plugin derives its own LookAndFeel from this one for what only it draws
// (tooltips, its own button styles, a resize corner).
namespace wuja::ui
{
// A knob's circle in its slider's bounds, as drawRotarySlider draws it
struct KnobShape
{
    juce::Point<float> centre;
    float size = 0.0f, stroke = 0.0f, radius = 0.0f;   // the square's side, the track's width, the track's radius

    static KnobShape of (juce::Rectangle<float> bounds);
};

class LookAndFeel : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();

    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;

    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                           float rotaryStartAngle, float rotaryEndAngle, juce::Slider&) override;

    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                               bool isHighlighted, bool isDown) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool isHighlighted, bool isDown) override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool isHighlighted, bool isDown) override;

    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;

    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;
    juce::Font getLabelFont (juce::Label&) override;

protected:
    // A text button's text colour (drawButtonText): the accent's brightest when on, else dim or, under the mouse,
    // bright; muted when dimmed and off
    virtual juce::Colour buttonTextColour (juce::TextButton&, bool isHighlighted);

    static bool isDimmed (const juce::Component&);   // the property "dimmed"

private:
    juce::SharedResourcePointer<Typefaces> faces;   // keeps the embedded typefaces registered
};
}
