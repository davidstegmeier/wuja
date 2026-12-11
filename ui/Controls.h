#pragma once

#include "plugin/ui/Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>
#include <memory>
#include <vector>

// The window's controls, each on one host parameter, shared by EVICT and LOCKDOWN (wuja's ui/Controls.h, .cpp), in
// the Theme's namespace (ThemePlace.h): SHIV's (Vocal chain\src\plugin\ui\Controls.h, .cpp), the ones EVICT uses, the
// same apart from the namespace, what EVICT has no use for (the hold and number buttons) and three additions:
// Segmented's shownAs (names as written, "6 dB" not "6 DB"), Dial::setDim (a control that does nothing in the current
// setting: ATTACK with SHAPE on DRAWN) and OnButton (a module's on button joined to its view's tab, where SHIV has a
// ring). EVICT's ROLE button is in its own file (RoleButton.h).
namespace WUJA_THEME_NAMESPACE
{
using Parameters = std::vector<juce::RangedAudioParameter*>;

// A parameter written from the window: gestures for the host's undo and automation, and the switches a touch turns on
class Binding
{
public:
    Binding (juce::RangedAudioParameter&, std::function<void (float)> changed, Parameters enables = {});

    void begin();                   // a drag starts
    void drag (float value);        // during it (the parameter's own units)
    void end();
    void set (float value);         // a whole gesture: a click, a wheel step, a double-click
    void sendInitialUpdate() { attachment.sendInitialUpdate(); }
    bool live() const;              // every switch it would turn on is on

    juce::RangedAudioParameter& parameter;

private:
    void enable();

    Parameters switches;
    juce::ParameterAttachment attachment;
};

// A number on one parameter: a KNOB (a column's main control: its name above, its value under it), a BOX (a value in a
// small box, its name inside: drag it up or down) or a COMPACT knob (a small knob, its name over its value beside it).
// Double-click: the parameter's default.
class Dial : public juce::Component
{
public:
    enum class Style { knob, box, compact };
    struct Options
    {
        Style style = Style::knob;
        bool percent = false, inverted = false;
        Parameters enables {};
    };

    Dial (juce::RangedAudioParameter&, juce::String label, Options);
    ~Dial() override;

    static constexpr int compactGap = 7;   // a COMPACT knob, then its name and value

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }   // a box lights under the mouse
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

    juce::String valueText() const;
    juce::Slider& control() noexcept { return slider; }
    void setDim (bool);             // drawn faint: the control does nothing in the current setting

private:
    float positionOf (float value) const;
    float valueAt (double position) const;

    juce::Slider slider;
    juce::String name;
    Options options;
    bool dragging = false, dim = false;
    Binding binding;
};

// A choice of many in a box (SHAPE): a click lists them, the wheel steps through them
class ChoiceBox : public juce::Component, public juce::SettableTooltipClient
{
public:
    ChoiceBox (juce::RangedAudioParameter&, juce::String label, Parameters enables = {});

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    juce::String valueText() const;
    int chosen() const noexcept { return index; }
    std::function<void (int)> onChange;   // after the value moved (from here or the host)

private:
    void pick (int choice);

    juce::StringArray choices;
    juce::String name;
    int index = 0;
    Binding binding;
};

// A choice of a few as connected buttons (FULL | SPLIT, 1/16 | 1/8 | 1/4 | 1/2)
class Segmented : public juce::Component
{
public:
    Segmented (juce::RangedAudioParameter&, juce::StringArray shownAs = {}, Parameters enables = {});
    void resized() override;
    void setDim (bool);
    void setDim (int choice, bool dim, const juce::String& why = {});   // one choice faint, why it does nothing as its tooltip
    int chosen() const noexcept { return index; }
    std::function<void (int)> onChange;
    std::function<void (int)> onPick;   // a choice clicked (the user's, not the host's), just before it is set

    int gap = 6;                    // between the buttons; 0 joins them

private:
    juce::OwnedArray<juce::TextButton> buttons;
    int index = 0;
    Binding binding;
};

// Both views' head rows (the display slab's first row), from its inner left: the module's name, the source picker's
// name (KICK FROM, FOLLOW), the picker, the status line. One place, so DUCK's and CARVE's line up.
namespace headRow
{
    inline constexpr int pickerName = 88, picker = 174, pickerWidth = 280, status = picker + pickerWidth + 16;
}

// A module's on button (DUCK, CARVE), joined to its view's tab in the top bar so either module is switched from either
// view: a button like the window's others, dark when off and the skin's colour when on, the power sign on it. A click
// turns the module on or off.
class OnButton : public juce::Button
{
public:
    OnButton (juce::AudioProcessorValueTreeState&, const juce::String& id, const juce::String& module, const juce::String& tooltip);
    void paintButton (juce::Graphics&, bool over, bool down) override;

    static constexpr int width = 40;

private:
    juce::AudioProcessorValueTreeState::ButtonAttachment attachment;
};

// A button that opens a list (CARVE's FOLLOW): the theme's button, its text, a chevron at its right as the preset
// browser and the choice boxes have
class MenuButton : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    void paintButton (juce::Graphics&, bool over, bool down) override;
};

// A switch with its name (BYPASS)
class Toggle : public juce::TextButton
{
public:
    Toggle (juce::AudioProcessorValueTreeState&, const juce::String& id, const juce::String& label);

private:
    juce::AudioProcessorValueTreeState::ButtonAttachment attachment;
};
}
