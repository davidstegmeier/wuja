#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// What KAI's and TAIXU's windows share: one font family (Barlow Semi Condensed, embedded by each plugin), a palette and
// a few choices each plugin makes for itself (Style, below), and small helpers. The LookAndFeel and the controls built
// on this (LookAndFeel.h, Widgets.h) draw from the plugin's Style, so each window looks and behaves as its own.
namespace wuja::ui
{
    // The colours the shared drawing uses, in each plugin's own values
    struct Palette
    {
        juce::Colour bg, panel, raised, well, line;
        juce::Colour border;                  // the decorative outline (JUCE's colour scheme)
        juce::Colour outline, outlineHot;     // a control's outline and a knob's track, and the same under the mouse
        juce::Colour text, textDim, textMuted;
        juce::Colour accent, accentBright, accentDeep, accentDim;   // KAI's amber, TAIXU's ice
        juce::Colour knobFace, switchOff;     // a knob's face, a switch's pill when off
    };

    // Which of a control's shapes a focus ring goes around (Style::drawFocusRing)
    enum class FocusRing
    {
        knob,      // shape: the slider's square (KnobShape::of() has its circle), corner 0
        button,    // shape: the button's outline, corner its corner
        toggle,    // shape: the switch's pill, corner half its height
        menuBox    // shape: the menu box's outline, corner its corner
    };

    // A plugin's look and the few things its controls do differently. Each plugin defines style() (its Theme.cpp);
    // the shared code reads it, so a plugin binary holds exactly one.
    struct Style
    {
        Palette colours;

        // The embedded typefaces: Barlow Semi Condensed regular and bold, as the plugin's binary data holds them
        const void* regularFont = nullptr;
        size_t regularFontSize = 0;
        const void* boldFont = nullptr;
        size_t boldFontSize = 0;

        // Text sizes at 100 %
        float buttonText = 13.0f;          // a text button's, at most (it shrinks with a low button)
        float menuText = 14.0f;            // a popup menu's items
        float menuBoxText = 14.0f;         // a ChoiceMenu's box
        float switchStateText = 13.0f;     // a Switch's ON / OFF (bold)
        float alertTitleText = 13.0f, alertMessageText = 14.0f, alertButtonText = 13.0f;

        bool buttonTextEllipsis = true;    // a text button's name too long for it ends in "..." (else it is cut)
        float dimmedAlpha = 0.45f;         // a control with the property "dimmed": does nothing now, still usable

        // Keyboard focus. tabFocusOnly: the controls take it from Tab only, never from a click, so the host keeps its
        // shortcuts (TAIXU); else a click focuses too (KAI). showsFocusRing: whether a focused control shows its ring now
        // (null: whenever it has the focus); keyboardUsed: what a control's keyPressed calls when it used a key (KAI
        // shows the rings from then on); drawFocusRing: the ring around a control's shape.
        bool tabFocusOnly = false;
        bool (*showsFocusRing) (const juce::Component&) = nullptr;
        void (*keyboardUsed) (juce::Component&) = nullptr;
        void (*drawFocusRing) (juce::Graphics&, FocusRing, juce::Rectangle<float> shape, float corner) = nullptr;

        // Segmented: its buttons a radio group named after the parameter, each described by it (TAIXU); a disabled
        // one shows no choice (KAI: another source sets the value)
        bool segmentsAsRadioGroup = false;
        bool segmentsClearWhenDisabled = false;

        // ChoiceMenu: Up / Down step through the choices (KAI) or Down opens the menu (TAIXU); the menu opens at the
        // current choice
        bool menuArrowKeysStep = false;
        bool menuOpensAtCurrent = false;
    };

    // Each plugin's own (defined in its Theme.cpp)
    const Style& style();

    //==========================================================================
    // Barlow Semi Condensed from the plugin's Style. numbers() is the same with tabular figures (OpenType tnum), so
    // values do not jitter; heading() is bold with wide tracking.
    juce::Font font (float height, bool bold = false);
    juce::Font numbers (float height, bool bold = false);
    juce::Font heading (float height, float tracking);
    juce::Typeface::Ptr typeface (bool bold);
    float textWidth (const juce::Font&, const juce::String&);   // the string's advance, as drawText lays it out

    // The embedded typefaces stay registered while one of these lives (the editor and its LookAndFeel hold one)
    struct Typefaces
    {
        Typefaces();
        juce::Typeface::Ptr regular, bold;
    };

    // Values as the windows write them: a real minus sign, units after a space
    namespace units
    {
        juce::String minus (const juce::String&);   // '-' -> U+2212
        juce::String ms (float);                    // "18 ms", "1.5 ms"
    }

    juce::Path gearPath (juce::Rectangle<float>);
    juce::Path chevron (juce::Rectangle<float>, bool open);   // a menu's: open points down

    //==========================================================================
    // Accessibility: a control's title (what a screen reader names it) and description, set together
    void describe (juce::Component&, const juce::String& title, const juce::String& description = {});

    // Focusable by Tab (and screen readers), not by a click
    void tabFocusable (juce::Component&);

    // Focusable as the plugin's controls are (Style::tabFocusOnly)
    void focusable (juce::Component&);

    // The focus ring, as the plugin's Style has it: whether `c` shows it now, the call a control's keyPressed makes when
    // it used a key, and the ring around one of a control's shapes
    bool showsFocusRing (const juce::Component& c);
    void keyboardUsed (juce::Component& c);
    void drawFocusRing (juce::Graphics&, FocusRing, juce::Rectangle<float> shape, float corner);

    // An accessibility value read (and, with `set`, written) as text, for the controls JUCE does not know
    class TextValue : public juce::AccessibilityTextValueInterface
    {
    public:
        TextValue (std::function<juce::String()> getter, std::function<void (const juce::String&)> setter = {})
            : get (std::move (getter)), set (std::move (setter)) {}
        bool isReadOnly() const override { return ! set; }
        juce::String getCurrentValueAsString() const override { return get ? get() : juce::String(); }
        void setValueAsString (const juce::String& v) override { if (set) set (v); }

    private:
        std::function<juce::String()> get;
        std::function<void (const juce::String&)> set;
    };
}
