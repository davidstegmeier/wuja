#include "wuja/ui/Widgets.h"

namespace wuja::ui
{
namespace
{
    juce::RangedAudioParameter& parameterOf (juce::AudioProcessorValueTreeState& state, const juce::String& id)
    {
        auto* p = state.getParameter (id);
        jassert (p != nullptr);
        return *p;
    }
}

//==============================================================================
Switch::Switch (juce::AudioProcessorValueTreeState& state, const juce::String& id, bool show)
    : attachment (state, id, button), showState (show)
{
    shownOn = button.getToggleState();
    // Button::onStateChange also comes on every hover and press: only a change of on / off is passed on
    button.onStateChange = [this]
    {
        if (button.getToggleState() == shownOn)
            return;
        shownOn = button.getToggleState();
        if (showState)
            repaint();
        if (onChange)
            onChange();
    };
    describe (button, parameterOf (state, id).getName (100));
    focusable (button);
    addAndMakeVisible (button);
}

void Switch::setDimmed (bool dimmed)
{
    if ((bool) button.getProperties()["dimmed"] == dimmed)
        return;
    button.getProperties().set ("dimmed", dimmed);
    button.repaint();
}

void Switch::resized()
{
    button.setBounds (0, (getHeight() - 18) / 2, 32, 18);
}

void Switch::paint (juce::Graphics& g)
{
    if (! showState)
        return;
    g.setFont (font (style().switchStateText, true));
    g.setColour (button.getToggleState() ? style().colours.accent : style().colours.textMuted);
    g.drawText (button.getToggleState() ? "ON" : "OFF", getLocalBounds().withLeft (button.getRight() + 7),
                juce::Justification::centredLeft, false);
}

//==============================================================================
Segmented::Segmented (juce::RangedAudioParameter& parameter, const juce::StringArray& labels, std::vector<int> map)
    : indices (std::move (map)),
      attachment (parameter, [this] (float v) { show (v); })
{
    if (indices.empty())
        for (int i = 0; i < labels.size(); ++i)
            indices.push_back (i);
    jassert ((int) indices.size() == labels.size());

    const auto name = parameter.getName (100);
    describe (*this, name);   // a caption over it may rename it to what it shows
    const bool radio = style().segmentsAsRadioGroup;
    static int groups = 0;   // message thread only
    const int group = radio ? 0x7a00 + ++groups : 0;
    for (int i = 0; i < labels.size(); ++i)
    {
        auto* b = buttons.add (new juce::TextButton (labels[i]));
        b->getProperties().set ("style", "segment");
        b->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < labels.size() - 1 ? juce::Button::ConnectedOnRight : 0));
        if (radio)
            b->setRadioGroupId (group, juce::dontSendNotification);
        b->onClick = [this, i] { attachment.setValueAsCompleteGesture ((float) indices[(size_t) i]); };
        if (radio)
            describe (*b, labels[i], name);
        focusable (*b);
        addAndMakeVisible (b);
    }
    attachment.sendInitialUpdate();
}

std::unique_ptr<juce::AccessibilityHandler> Segmented::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (*this, juce::AccessibilityRole::group);
}

void Segmented::show (float plainValue)
{
    shown = plainValue;
    current = juce::roundToInt (plainValue);
    const int lit = style().segmentsClearWhenDisabled && ! isEnabled() ? -1 : current;
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setToggleState (indices[(size_t) i] == lit, juce::dontSendNotification);
    if (onChange)
        onChange();
}

void Segmented::enablementChanged()
{
    if (style().segmentsClearWhenDisabled)
        show (shown);
}

void Segmented::setDimmed (bool dimmed)
{
    for (auto* b : buttons)
        if ((bool) b->getProperties()["dimmed"] != dimmed)
        {
            b->getProperties().set ("dimmed", dimmed);
            b->repaint();
        }
}

void Segmented::resized()
{
    const int n = buttons.size(), w = getWidth();
    for (int i = 0; i < n; ++i)   // joined: neighbours share their border pixel
    {
        const int x0 = i * w / n, x1 = (i + 1) * w / n;
        buttons[i]->setBounds (x0, 0, x1 - x0 + (i < n - 1 ? 1 : 0), getHeight());
    }
}

//==============================================================================
void drawMenuBox (juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& text, bool hot, bool focused, bool dimmed)
{
    const auto& palette = style().colours;
    auto r = bounds.toFloat().reduced (0.5f);
    const float alpha = dimmed ? style().dimmedAlpha : 1.0f;
    g.setColour (palette.raised.withAlpha ((hot ? 1.0f : 0.6f) * alpha));
    g.fillRoundedRectangle (r, 3.5f);
    g.setColour ((hot ? palette.outlineHot : palette.outline).withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (r, 3.5f, 1.0f);
    g.setFont (font (style().menuBoxText));
    g.setColour (dimmed ? palette.textMuted : palette.text);
    g.drawText (text, bounds.reduced (8, 0).withTrimmedRight (14), juce::Justification::centredLeft, true);
    g.setColour (dimmed ? palette.textMuted : palette.textDim);
    g.strokePath (chevron (r.withTrimmedLeft (r.getWidth() - 20.0f), true), juce::PathStrokeType (1.3f));
    if (focused)
        drawFocusRing (g, FocusRing::menuBox, r, 3.5f);
}

ChoiceMenu::ChoiceMenu (juce::RangedAudioParameter& p, const juce::StringArray& shortList, const juce::StringArray& menuList)
    : shortNames (shortList), menuNames (menuList),
      attachment (p, [this] (float v)
      {
          current = juce::jlimit (0, shortNames.size() - 1, juce::roundToInt (v));
          repaint();
          if (auto* handler = getAccessibilityHandler())
              handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
      })
{
    jassert (shortNames.size() == menuNames.size());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    describe (*this, p.getName (100));   // a caption over it may rename it to what it shows
    focusable (*this);
    attachment.sendInitialUpdate();
}

void ChoiceMenu::setDimmed (bool shouldBeDimmed)
{
    if (dimmed != shouldBeDimmed)
    {
        dimmed = shouldBeDimmed;
        repaint();
    }
}

std::unique_ptr<juce::AccessibilityHandler> ChoiceMenu::createAccessibilityHandler()
{
    return std::make_unique<juce::AccessibilityHandler> (
        *this, juce::AccessibilityRole::comboBox,
        juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, [this] { showMenu(); })
                                    .addAction (juce::AccessibilityActionType::showMenu, [this] { showMenu(); }),
        juce::AccessibilityHandler::Interfaces { std::make_unique<TextValue> ([this] { return menuNames[current]; }) });
}

void ChoiceMenu::paint (juce::Graphics& g)
{
    drawMenuBox (g, getLocalBounds(), shortNames[current], isMouseOver(), showsFocusRing (*this), dimmed);
}

void ChoiceMenu::mouseDown (const juce::MouseEvent&)
{
    showMenu();
}

bool ChoiceMenu::keyPressed (const juce::KeyPress& key)
{
    const int code = key.getKeyCode();
    const bool arrowsStep = style().menuArrowKeysStep;
    if (code == juce::KeyPress::returnKey || code == juce::KeyPress::spaceKey || (code == juce::KeyPress::downKey && ! arrowsStep))
        showMenu();
    else if (arrowsStep && (code == juce::KeyPress::upKey || code == juce::KeyPress::downKey))
    {
        const int to = juce::jlimit (0, shortNames.size() - 1, current + (code == juce::KeyPress::downKey ? 1 : -1));
        if (to != current)
            attachment.setValueAsCompleteGesture ((float) to);
    }
    else
        return false;
    keyboardUsed (*this);
    return true;
}

void ChoiceMenu::showMenu()
{
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    for (int i = 0; i < menuNames.size(); ++i)
        menu.addItem (i + 1, menuNames[i], true, i == current);
    auto options = juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth());
    if (style().menuOpensAtCurrent)
        options = options.withInitiallySelectedItem (current + 1);
    juce::Component::SafePointer<ChoiceMenu> safe (this);
    menu.showMenuAsync (options, [safe] (int result)
    {
        if (safe != nullptr && result >= 1 && result <= safe->menuNames.size())
            safe->attachment.setValueAsCompleteGesture ((float) (result - 1));
    });
}
}
