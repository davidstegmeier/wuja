#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// The family's look, shared (wuja's ui/Theme.h, .cpp): SHIV's Theme, used by SHIV, SHIV CUT, EVICT and LOCKDOWN. Both
// skins (Signal red, Titanium heat) share the same materials, controls and embedded Barlow typefaces. Palettes belong to
// each editor's Look, so two instances can paint different skins without changing any process-wide colour or audio
// parameter. EVICT's two curves are the palette's accent (LOW) and its off-white, which SHIV's palette calls deess after
// its DE-ESS trace (HIGH). ThemePlace.h, beside this file and each plugin's own, names the namespace and the binary data
// that holds the typefaces and the artist's logo.
#include "ThemePlace.h"

namespace WUJA_THEME_NAMESPACE
{
enum class Skin { signalRed, titaniumHeat };

juce::String skinId (Skin);
juce::String skinName (Skin);
Skin skinFromId (const juce::String&);
inline const juce::Identifier skinProperty { "uiSkin" };

struct Palette
{
    juce::Colour background, bar, panel, inner, border, grid, text, quiet, faint, off, accent, hot, deess;
    juce::Colour slabTop, slabBottom, lip, groove, glassTop, glassBottom, ledOff, litTop, litBottom, litEdge, vivid;
};

class Look;
const Palette& palette (Skin);
const Palette& palette (const Look&);
const Palette& palette (const juce::Component&);

juce::Font font (float height, bool bold = false);

// "-0.0" never, the minus sign typeset
juce::String decibels (float db, int decimals = 1);

// The materials, drawn by the controls and the views alike
namespace paint
{
    void glow (juce::Graphics&, const juce::Path& shape, juce::Colour, int radius, juce::Point<int> offset = {});
    void glowingStroke (juce::Graphics&, const juce::Path&, juce::Colour, float width);   // a curve on a screen
    void raised (const Palette&, juce::Graphics&, juce::Rectangle<float>, float corner, bool over);
    void lit (const Palette&, juce::Graphics&, juce::Rectangle<float>, float corner);
    void raisedShape (const Palette&, juce::Graphics&, const juce::Path&, juce::Rectangle<float> bounds, bool over);
    void litShape (const Palette&, juce::Graphics&, const juce::Path&, juce::Rectangle<float> bounds);
    void slab (const Palette&, juce::Graphics&, juce::Rectangle<float>, float corner);
    void glass (const Palette&, juce::Graphics&, juce::Rectangle<float>);
    void dot (const Palette&, juce::Graphics&, juce::Rectangle<float>, bool on, bool over);
    enum class Leds { lit, quiet, hot };
    void leds (const Palette&, juce::Graphics&, juce::Rectangle<float>, float fraction, Leds);
    void artistLogo (juce::Graphics&, juce::Rectangle<float>);
    // the name, the logo; accentTail follows the name in the accent colour (SHIV + CUT)
    void productBrand (const Palette&, juce::Graphics&, juce::Rectangle<float>, const juce::String& name,
                       const juce::String& accentTail = {});
}

class SkinButton : public juce::Button
{
public:
    SkinButton();
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void clicked() override;
    void lookAndFeelChanged() override;
    std::function<void (Skin)> onSelect;
};

class Look : public juce::LookAndFeel_V4
{
public:
    explicit Look (Skin = Skin::signalRed);
    Skin skin() const noexcept { return currentSkin; }
    void setSkin (Skin);

    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float position, float startAngle,
                           float endAngle, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height, float position, float minPosition,
                           float maxPosition, juce::Slider::SliderStyle, juce::Slider&) override;
    int getSliderThumbRadius (juce::Slider&) override { return 8; }
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    void drawComboBox (juce::Graphics&, int width, int height, bool down, int buttonX, int buttonY, int buttonW, int buttonH,
                       juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Font getTextButtonFont (juce::TextButton&, int height) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getLabelFont (juce::Label&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;

    static bool tiny (const juce::Component& box) { return (bool) box.getProperties()["tiny"]; }

private:
    Skin currentSkin;
};
}
