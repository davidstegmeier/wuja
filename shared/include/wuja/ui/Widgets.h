#pragma once

#include "wuja/ui/Theme.h"

#include <juce_audio_processors/juce_audio_processors.h>

// The parameter controls KAI and TAIXU share. Each binds to one parameter through a JUCE attachment, so every change
// is a host gesture (begin, value, end) and the host's automation moves the control. Each is named for screen readers
// after its parameter and takes the keyboard focus as the plugin's Style says (Theme.h). The knobs and the values
// written as text are each plugin's own (their gestures differ).
namespace wuja::ui
{
    using Format = std::function<juce::String (float plainValue)>;

    //==========================================================================
    // A switch (a pill) for an on / off parameter, with ON / OFF written after it when `showState`
    class Switch : public juce::Component
    {
    public:
        Switch (juce::AudioProcessorValueTreeState&, const juce::String& parameterId, bool showState = false);

        bool isOn() const { return button.getToggleState(); }
        void setTooltip (const juce::String& tip) { button.setTooltip (tip); }
        void setButtonTitle (const juce::String& title) { button.setTitle (title); }   // the button is what a screen reader meets
        void setDimmed (bool);                       // the pill faint (does nothing now, still usable)
        juce::Button& getButton() noexcept { return button; }
        std::function<void()> onChange;              // on or off changed (never a hover or a press)

        void paint (juce::Graphics&) override;
        void resized() override;

    private:
        juce::ToggleButton button;
        juce::AudioProcessorValueTreeState::ButtonAttachment attachment;
        const bool showState;
        bool shownOn = false;
    };

    //==========================================================================
    // A choice parameter (or a switch) as joined buttons. `indices` maps each button to the parameter's index, so a
    // row may show them in its own order.
    class Segmented : public juce::Component
    {
    public:
        Segmented (juce::RangedAudioParameter&, const juce::StringArray& labels, std::vector<int> indices = {});

        int selectedIndex() const noexcept { return current; }   // the parameter's index
        void setTooltip (const juce::String& tip) { for (auto* b : buttons) b->setTooltip (tip); }
        void setDimmed (bool);
        std::function<void()> onChange;

        void resized() override;
        void enablementChanged() override;   // Style::segmentsClearWhenDisabled: disabled, it shows no choice
        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;   // a group: its title, then the buttons

    private:
        void show (float plainValue);

        juce::OwnedArray<juce::TextButton> buttons;
        std::vector<int> indices;
        int current = -1;
        float shown = 0.0f;   // the parameter's value
        juce::ParameterAttachment attachment;
    };

    //==========================================================================
    // A menu's closed box: its text and a chevron; faint with its text muted when dimmed, the focus ring when focused
    void drawMenuBox (juce::Graphics&, juce::Rectangle<int> bounds, const juce::String& text, bool hot, bool focused = false,
                      bool dimmed = false);

    // A choice parameter as a menu: the box shows a short name, the menu the full ones. Return or Space opens it; Up and
    // Down step through it or Down opens it (Style::menuArrowKeysStep).
    class ChoiceMenu : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        // The menu may list fewer choices than the parameter has: a value past the last shows as the last
        ChoiceMenu (juce::RangedAudioParameter&, const juce::StringArray& shortNames, const juce::StringArray& menuNames);
        void setDimmed (bool);   // unused now, still usable
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseEnter (const juce::MouseEvent&) override { repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }
        bool keyPressed (const juce::KeyPress&) override;
        void focusGained (FocusChangeType) override { repaint(); }
        void focusLost (FocusChangeType) override { repaint(); }
        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;   // a combo box; press opens it

    private:
        void showMenu();

        const juce::StringArray shortNames, menuNames;
        int current = 0;
        bool dimmed = false;
        juce::ParameterAttachment attachment;
    };
}
