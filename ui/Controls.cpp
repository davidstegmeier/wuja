#include "plugin/ui/Controls.h"

namespace WUJA_THEME_NAMESPACE
{
namespace
{
    constexpr float dimAlpha = 0.42f;

    juce::String typeset (const juce::String& text)
    {
        return text.replace ("-", juce::String::fromUTF8 ("\xe2\x88\x92"));
    }

    juce::Font nameFont() { return font (15.0f, true); }

    // A box's ground: the value boxes, the choice boxes
    void boxGround (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r, bool over) { paint::raised (colours, g, r, 7.0f, over); }
}

Binding::Binding (juce::RangedAudioParameter& p, std::function<void (float)> changed, Parameters enables)
    : parameter (p), switches (std::move (enables)), attachment (p, std::move (changed))
{
}

void Binding::enable()
{
    for (auto* s : switches)
        if (s != nullptr && s->getValue() < 0.5f)
        {
            s->beginChangeGesture();
            s->setValueNotifyingHost (1.0f);
            s->endChangeGesture();
        }
}

bool Binding::live() const
{
    for (auto* s : switches)
        if (s != nullptr && s->getValue() < 0.5f)
            return false;
    return true;
}

void Binding::begin()
{
    enable();
    attachment.beginGesture();
}

void Binding::drag (float value) { attachment.setValueAsPartOfGesture (value); }
void Binding::end() { attachment.endGesture(); }

void Binding::set (float value)
{
    enable();
    attachment.setValueAsCompleteGesture (value);
}

//==============================================================================
Dial::Dial (juce::RangedAudioParameter& p, juce::String label, Options o)
    : name (std::move (label)), options (std::move (o)),
      binding (p,
               [this] (float value)
               {
                   slider.setValue (positionOf (value), juce::dontSendNotification);
                   repaint();
               },
               options.enables)
{
    switch (options.style)
    {
        case Style::knob:
        case Style::compact:
            slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setMouseDragSensitivity (260);
            break;
        case Style::box:
            // A rotary drag, drawn as nothing: the box paints itself, the slider takes the mouse over all of it
            slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
            slider.setMouseDragSensitivity (180);
            slider.getProperties().set ("draw", "none");
            slider.setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
            slider.addMouseListener (this, false);
            break;
    }
    slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    slider.setRange (0.0, 1.0);
    slider.setDoubleClickReturnValue (true, positionOf (p.convertFrom0to1 (p.getDefaultValue())));
    const auto range = p.getNormalisableRange();
    slider.getProperties().set ("bipolar", range.start < 0.0f && range.end > 0.0f && ! options.percent
                                               && std::abs (range.start + range.end) < 1.0e-3f);
    slider.setTitle (name.isNotEmpty() ? name : p.getName (40));
    slider.onDragStart = [this]
    {
        dragging = true;
        binding.begin();
    };
    slider.onDragEnd = [this]
    {
        binding.end();
        dragging = false;
    };
    slider.onValueChange = [this]
    {
        const float v = valueAt (slider.getValue());
        if (dragging)
            binding.drag (v);
        else
            binding.set (v);
        repaint();
    };
    addAndMakeVisible (slider);
    binding.sendInitialUpdate();
}

Dial::~Dial() = default;

float Dial::positionOf (float value) const
{
    const float p = binding.parameter.convertTo0to1 (value);
    return options.inverted ? 1.0f - p : p;
}

float Dial::valueAt (double position) const
{
    const float p = (float) std::clamp (position, 0.0, 1.0);
    return binding.parameter.convertFrom0to1 (options.inverted ? 1.0f - p : p);
}

juce::String Dial::valueText() const
{
    if (options.percent)
        return juce::String (juce::roundToInt (slider.getValue() * 100.0)) + " %";
    auto text = typeset (binding.parameter.getCurrentValueAsText());
    // A box is narrow: a whole number without its ".0" (-24.0 dB reads -24 dB)
    if (options.style == Style::box)
        if (const int dot = text.indexOf (".0 "); dot > 0 && juce::CharacterFunctions::isDigit (text[dot - 1]))
            text = text.replaceSection (dot, 2, {});
    return text;
}

void Dial::setDim (bool now)
{
    if (now == dim)
        return;
    dim = now;
    slider.setAlpha (dim ? dimAlpha : 1.0f);
    repaint();
}

void Dial::resized()
{
    auto r = getLocalBounds();
    if (options.style == Style::box)
    {
        slider.setBounds (r);
        return;
    }
    if (options.style == Style::compact)
    {
        slider.setBounds (r.removeFromLeft (getHeight()));
        return;
    }
    r.removeFromTop (24);
    r.removeFromBottom (24);
    const int side = std::min (r.getWidth(), r.getHeight());
    slider.setBounds (r.withSizeKeepingCentre (side, side).withY (r.getY()));
}

void Dial::paint (juce::Graphics& g)
{
    const juce::Colour valueColour = dim ? palette (*this).faint : palette (*this).text;

    if (options.style == Style::box)
    {
        const juce::Colour nameColour = dim ? palette (*this).faint.withAlpha (0.7f) : palette (*this).faint;
        boxGround (palette (*this), g, getLocalBounds().toFloat(), slider.isMouseOverOrDragging());
        auto r = getLocalBounds().reduced (11, 0);
        g.setFont (font (15.0f, true));
        g.setColour (valueColour);
        if (name.isEmpty())
        {
            g.drawText (valueText(), getLocalBounds(), juce::Justification::centred, false);
            return;
        }
        g.drawText (valueText(), r, juce::Justification::centredRight, false);
        g.setFont (font (12.0f, true));
        g.setColour (nameColour);
        g.drawText (name, r, juce::Justification::centredLeft, false);
        return;
    }

    if (options.style == Style::compact)
    {
        // Its name over its value, beside the knob
        auto text = getLocalBounds().withTrimmedLeft (getHeight() + compactGap);
        const auto nameRow = text.removeFromTop (text.getHeight() / 2);
        g.setFont (font (13.0f, true).withExtraKerningFactor (0.08f));
        g.setColour (dim ? palette (*this).faint.withAlpha (0.7f) : palette (*this).faint);
        g.drawText (name, nameRow.withTrimmedBottom (1), juce::Justification::bottomLeft, false);
        g.setFont (font (17.0f, true));
        g.setColour (valueColour);
        g.drawText (valueText(), text.withTrimmedTop (1), juce::Justification::topLeft, false);
        return;
    }

    auto r = getLocalBounds();
    g.setFont (nameFont());
    g.setColour (dim ? palette (*this).faint : palette (*this).quiet);
    g.drawText (name, r.removeFromTop (18), juce::Justification::centred, false);
    g.setFont (font (21.0f, true));
    g.setColour (valueColour);
    g.drawText (valueText(), r.removeFromBottom (22), juce::Justification::centred, false);
}

//==============================================================================
ChoiceBox::ChoiceBox (juce::RangedAudioParameter& p, juce::String label, Parameters enables)
    : name (std::move (label)),
      binding (p,
               [this] (float value)
               {
                   index = juce::roundToInt (value);
                   repaint();
                   if (onChange)
                       onChange (index);
               },
               std::move (enables))
{
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (&p))
        choices = choice->choices;
    setTitle (name.isNotEmpty() ? name : p.getName (40));
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setRepaintsOnMouseActivity (true);
    binding.sendInitialUpdate();
}

juce::String ChoiceBox::valueText() const
{
    return juce::isPositiveAndBelow (index, choices.size()) ? choices[index] : juce::String();
}

void ChoiceBox::pick (int choice) { binding.set ((float) choice); }

void ChoiceBox::paint (juce::Graphics& g)
{
    boxGround (palette (*this), g, getLocalBounds().toFloat(), isMouseOver());

    // The chevron: there is a list
    auto r = getLocalBounds().reduced (11, 0);
    const auto c = r.removeFromRight (12).toFloat().getCentre();
    juce::Path chevron;
    chevron.startNewSubPath (c.x - 4.5f, c.y - 2.25f);
    chevron.lineTo (c.x, c.y + 2.25f);
    chevron.lineTo (c.x + 4.5f, c.y - 2.25f);
    g.setColour (palette (*this).text);
    g.strokePath (chevron, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    r.removeFromRight (6);

    g.setFont (font (16.0f, true));
    g.setColour (palette (*this).text);
    if (name.isEmpty())
    {
        g.drawText (valueText(), getLocalBounds().reduced (14, 0), juce::Justification::centredLeft, false);
        return;
    }
    g.drawText (valueText(), r, juce::Justification::centredRight, false);
    g.setFont (font (13.0f, true));
    g.setColour (palette (*this).faint);
    g.drawText (name, r, juce::Justification::centredLeft, false);
}

void ChoiceBox::mouseDown (const juce::MouseEvent&)
{
    juce::PopupMenu menu;
    for (int i = 0; i < choices.size(); ++i)
        menu.addItem (i + 1, choices[i], true, i == index);
    juce::Component::SafePointer<ChoiceBox> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()),
                        [safe] (int result)
                        {
                            if (safe != nullptr && result > 0)
                                safe->pick (result - 1);
                        });
}

void ChoiceBox::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (choices.isEmpty() || std::abs (wheel.deltaY) < 1.0e-4f)
        return;
    const int step = wheel.deltaY > 0.0f ? -1 : 1;
    binding.set ((float) std::clamp (index + step, 0, choices.size() - 1));
}

//==============================================================================
Segmented::Segmented (juce::RangedAudioParameter& p, juce::StringArray shownAs, Parameters enables)
    : binding (p,
               [this] (float value)
               {
                   index = juce::roundToInt (value);
                   for (int i = 0; i < buttons.size(); ++i)
                       buttons[i]->setToggleState (i == index, juce::dontSendNotification);
                   if (onChange)
                       onChange (index);
               },
               std::move (enables))
{
    juce::StringArray names;
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (&p))
        names = choice->choices;
    for (int i = 0; i < names.size(); ++i)
    {
        auto* b = buttons.add (new juce::TextButton (i < shownAs.size() ? shownAs[i] : names[i].toUpperCase()));
        b->setTitle (p.getName (40) + ": " + names[i]);
        b->onClick = [this, i]
        {
            if (onPick)
                onPick (i);
            binding.set ((float) i);
        };
        addAndMakeVisible (b);
    }
    binding.sendInitialUpdate();
}

void Segmented::setDim (bool dim)
{
    for (auto* b : buttons)
        b->setAlpha (dim ? 0.55f : 1.0f);
}

void Segmented::setDim (int choice, bool dim, const juce::String& why)
{
    if (auto* b = buttons[choice])
    {
        b->setAlpha (dim ? 0.55f : 1.0f);
        b->setTooltip (dim ? why : juce::String());
    }
}

// The choices side by side, a gap between them (or joined)
void Segmented::resized()
{
    auto r = getLocalBounds();
    const int n = std::max (1, buttons.size());
    const int w = (r.getWidth() - gap * (n - 1)) / n;
    for (int i = 0; i < buttons.size(); ++i)
    {
        buttons[i]->setBounds (i == n - 1 ? r : r.removeFromLeft (w));
        r.removeFromLeft (gap);
        if (gap == 0)
            buttons[i]->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < n - 1 ? juce::Button::ConnectedOnRight : 0));
    }
}

//==============================================================================
OnButton::OnButton (juce::AudioProcessorValueTreeState& state, const juce::String& id, const juce::String& module,
                    const juce::String& tooltip)
    : juce::Button (module + " on"), attachment (state, id, *this)
{
    setClickingTogglesState (true);
    setTooltip (tooltip);
    setTitle (module + " on");
}

// The theme's button (dark when off, the skin's matte accent when on; its edges joined to its tab), the power sign on it:
// a ring open at the top, a stroke down into it
void OnButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    getLookAndFeel().drawButtonBackground (g, *this, findColour (juce::TextButton::buttonColourId), over, down);
    const auto& c = palette (*this);
    const bool on = getToggleState();
    const auto sign = getLocalBounds().toFloat().withSizeKeepingCentre (14.0f, 14.0f);
    const auto centre = sign.getCentre();
    const float radius = 0.5f * sign.getWidth() - 0.5f;
    const float gapAngle = 0.62f;   // radians either side of twelve o'clock left open
    juce::Path symbol;
    symbol.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, gapAngle, juce::MathConstants<float>::twoPi - gapAngle, true);
    symbol.startNewSubPath (centre.x, sign.getY() - 1.0f);
    symbol.lineTo (centre.x, centre.y);
    g.setColour (on ? juce::Colours::white : (over ? c.text : c.quiet));
    g.strokePath (symbol, juce::PathStrokeType (1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

//==============================================================================
void MenuButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    auto& look = getLookAndFeel();
    look.drawButtonBackground (g, *this, findColour (buttonColourId), over, down);
    const auto& c = palette (*this);
    auto r = getLocalBounds().reduced (14, 0);
    const auto at = r.removeFromRight (12).toFloat().getCentre();
    juce::Path chevron;
    chevron.startNewSubPath (at.x - 4.5f, at.y - 2.25f);
    chevron.lineTo (at.x, at.y + 2.25f);
    chevron.lineTo (at.x + 4.5f, at.y - 2.25f);
    g.setColour (over ? c.text : c.quiet);
    g.strokePath (chevron, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setFont (look.getTextButtonFont (*this, getHeight()).withExtraKerningFactor (0.05f));
    g.setColour (over ? c.text : c.quiet);
    g.drawFittedText (getButtonText(), r.withTrimmedLeft (12), juce::Justification::centred, 1, 0.8f);
}

//==============================================================================
Toggle::Toggle (juce::AudioProcessorValueTreeState& state, const juce::String& id, const juce::String& label)
    : juce::TextButton (label), attachment (state, id, *this)
{
    setClickingTogglesState (true);
}
}
