#include "plugin/ui/Theme.h"

#include WUJA_THEME_DATA_HEADER

#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

namespace WUJA_THEME_NAMESPACE
{
juce::String skinId (Skin s) { return s == Skin::titaniumHeat ? "titanium-heat" : "signal-red"; }
juce::String skinName (Skin s) { return s == Skin::titaniumHeat ? "Titanium heat" : "Signal red"; }
Skin skinFromId (const juce::String& id) { return id == "titanium-heat" ? Skin::titaniumHeat : Skin::signalRed; }

const Palette& palette (Skin skin)
{
    static const Palette red {
        juce::Colour (0xff090a0b), juce::Colour (0xff0d0e10), juce::Colour (0xff1b1c1e), juce::Colour (0xff222326),
        juce::Colour (0xff353638), juce::Colour (0xff232629), juce::Colour (0xffeee9df), juce::Colour (0xffb7b4af),
        juce::Colour (0xff85888b), juce::Colour (0xff3a3c3f), juce::Colour (0xfff15b48), juce::Colour (0xffffb38f), juce::Colour (0xffe7e0d3),
        juce::Colour (0xff1b1c1e), juce::Colour (0xff111214), juce::Colour (0xff454648), juce::Colour (0xff050607),
        juce::Colour (0xff08090a), juce::Colour (0xff141517), juce::Colour (0xff2b2c2e),
        juce::Colour (0xff862e27), juce::Colour (0xff78251f), juce::Colour (0xffb5483a), juce::Colour (0xfff15b48)
    };
    static const Palette amber {
        juce::Colour (0xff0b0b0b), juce::Colour (0xff10100f), juce::Colour (0xff201e1b), juce::Colour (0xff28241f),
        juce::Colour (0xff3d3830), juce::Colour (0xff2a2824), juce::Colour (0xfff0ebe1), juce::Colour (0xffc0b7aa),
        juce::Colour (0xff8c8982), juce::Colour (0xff413e38), juce::Colour (0xffffad48), juce::Colour (0xffff6b51), juce::Colour (0xffede7da),
        juce::Colour (0xff201e1b), juce::Colour (0xff141413), juce::Colour (0xff49453d), juce::Colour (0xff060605),
        juce::Colour (0xff090909), juce::Colour (0xff171613), juce::Colour (0xff302d27),
        juce::Colour (0xff865521), juce::Colour (0xff784b1c), juce::Colour (0xffb97c32), juce::Colour (0xffffad48)
    };
    return skin == Skin::titaniumHeat ? amber : red;
}

const Palette& palette (const Look& look) { return palette (look.skin()); }
const Palette& palette (const juce::Component& component)
{
    if (const auto* look = dynamic_cast<const Look*> (&component.getLookAndFeel()))
        return palette (*look);
    return palette (Skin::signalRed);
}

namespace
{
    juce::Typeface::Ptr regularFace()
    {
        static auto face = juce::Typeface::createSystemTypefaceFor (WUJA_THEME_DATA::BarlowSemiCondensedRegular_ttf,
                                                                   (size_t) WUJA_THEME_DATA::BarlowSemiCondensedRegular_ttfSize);
        return face;
    }

    juce::Typeface::Ptr boldFace()
    {
        static auto face = juce::Typeface::createSystemTypefaceFor (WUJA_THEME_DATA::BarlowSemiCondensedBold_ttf,
                                                                   (size_t) WUJA_THEME_DATA::BarlowSemiCondensedBold_ttfSize);
        return face;
    }
}

juce::Font font (float height, bool bold)
{
    return juce::Font (juce::FontOptions (bold ? boldFace() : regularFace()).withHeight (height));
}

juce::String decibels (float db, int decimals)
{
    const float scale = std::pow (10.0f, (float) decimals);
    float r = std::round (db * scale) / scale;
    if (r == 0.0f)
        r = 0.0f;
    const juce::String number (std::abs (r), decimals);
    return (r < 0.0f ? juce::String::fromUTF8 ("\xe2\x88\x92") : juce::String()) + number;
}

//==============================================================================
namespace paint
{
void artistLogo (juce::Graphics& g, juce::Rectangle<float> bounds)
{
    static const auto artwork = []
    {
        auto xml = juce::XmlDocument::parse (juce::String::fromUTF8 (WUJA_THEME_DATA::SonicMisdemeanorWhite_svg,
                                                                   WUJA_THEME_DATA::SonicMisdemeanorWhite_svgSize));
        if (xml == nullptr)
            return std::unique_ptr<juce::Drawable>();
        xml->setAttribute ("viewBox", "48 48 1320 342");
        xml->setAttribute ("width", "1320");
        xml->setAttribute ("height", "342");
        return juce::Drawable::createFromSVG (*xml);
    }();
    if (artwork != nullptr)
        artwork->drawWithin (g, bounds, juce::RectanglePlacement::centred, 1.0f);
}

void productBrand (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& name,
                   const juce::String& accentTail)
{
    const auto face = font (31.0f, true).withExtraKerningFactor (0.07f);
    const float headWidth = juce::GlyphArrangement::getStringWidth (face, name);
    const float nameWidth = juce::GlyphArrangement::getStringWidth (face, name + accentTail);
    g.setFont (face);
    g.setColour (colours.text);
    g.drawText (name, bounds.withWidth (headWidth + 1.0f), juce::Justification::centredLeft);
    if (accentTail.isNotEmpty())
    {
        g.setColour (colours.accent);
        g.drawText (accentTail, bounds.withTrimmedLeft (headWidth), juce::Justification::centredLeft);
    }
    const float logoWidth = std::min (96.0f, bounds.getWidth() - nameWidth - 12.0f);
    artistLogo (g, { bounds.getX() + nameWidth + 12.0f, bounds.getCentreY() - logoWidth * 0.5f * 342.0f / 1320.0f,
                    logoWidth, logoWidth * 342.0f / 1320.0f });
}

namespace
{
    juce::Path rounded (juce::Rectangle<float> r, float corner)
    {
        juce::Path p;
        p.addRoundedRectangle (r, corner);
        return p;
    }

    // A line of light along a shape's top edge, fading down its sides, as on a bevel
    void topEdge (juce::Graphics& g, const juce::Path& shape, juce::Rectangle<float> r, juce::Colour c)
    {
        juce::Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (shape);
        g.setGradientFill (juce::ColourGradient (c, r.getX(), r.getY(), c.withAlpha (0.0f), r.getX(), r.getY() + 0.5f * r.getHeight(), false));
        g.strokePath (shape, juce::PathStrokeType (2.0f));
    }
}

void raisedShape (const Palette& colours, juce::Graphics& g, const juce::Path& shape, juce::Rectangle<float> r, bool over)
{
    g.setGradientFill (juce::ColourGradient (over ? colours.inner.brighter (0.08f) : colours.inner, r.getX(), r.getY(),
                                             over ? colours.panel : colours.slabBottom, r.getX(), r.getBottom(), false));
    g.fillPath (shape);
    topEdge (g, shape, r, juce::Colours::white.withAlpha (0.07f));
    g.setColour (colours.border);
    g.strokePath (shape, juce::PathStrokeType (1.0f));
}

// On: the skin's matte accent, a gentle gradient, a quiet edge; no light of its own
void litShape (const Palette& colours, juce::Graphics& g, const juce::Path& shape, juce::Rectangle<float> r)
{
    g.setGradientFill (juce::ColourGradient (colours.litTop, r.getX(), r.getY(), colours.litBottom, r.getX(), r.getBottom(), false));
    g.fillPath (shape);
    topEdge (g, shape, r, juce::Colours::white.withAlpha (0.12f));
    g.setColour (colours.litEdge);
    g.strokePath (shape, juce::PathStrokeType (1.0f));
}

namespace
{
    // The glows, each blurred once (9 December 2026). A glow was a fresh blur on every paint (juce::DropShadow), and the
    // editors repaint 30 times a second. Now its blurred mask (one channel) is kept, keyed by the shape's points from
    // the mask's corner, the radius, the mask's size and the image type, and drawn in any colour: a knob's cap or ring,
    // an LED, a curve that stands still cost a blit. The mask is made as DropShadow makes it, in the graphics' own
    // (logical) pixels, so a glow looks as it did on every screen; but never cut to the clip, so a glow drawn in parts
    // is the same as drawn whole. At most 192 masks and 8 million pixels, a mask used again kept over one used once (a
    // moving curve's), the oldest going first. Deleted with JUCE's other singletons when the last window's JUCE shuts down.
    class GlowMasks : public juce::DeletedAtShutdown
    {
    public:
        ~GlowMasks() override { clearSingletonInstance(); }

        juce::Image get (juce::Graphics& g, const juce::Path& shape, int radius, juce::Point<int> offset, juce::Rectangle<int> area)
        {
            const auto type = g.getInternalContext().getPreferredImageTypeForTemporaryImages();
            const auto shift = juce::AffineTransform::translation ((float) (offset.x - area.getX()), (float) (offset.y - area.getY()));
            const auto key = hash (shape, shift, radius, area, type->getTypeID());
            const std::scoped_lock lock (mutex);
            ++clock;
            for (auto& m : masks)
                if (m.key == key && m.image.getWidth() == area.getWidth() && m.image.getHeight() == area.getHeight())
                {
                    m.used = clock;
                    m.again = true;
                    return m.image;
                }
            juce::Image image (juce::Image::SingleChannel, area.getWidth(), area.getHeight(), true, *type);
            {
                juce::Graphics mask (image);
                mask.setColour (juce::Colours::white);
                mask.fillPath (shape, shift);
            }
            image.getPixelData()->applySingleChannelBoxBlurEffect (radius);
            const auto size = (std::size_t) area.getWidth() * (std::size_t) area.getHeight();
            if (size <= mostPixels / 8)
            {
                while (! masks.empty() && (masks.size() >= mostMasks || pixels + size > mostPixels))
                    evict();
                masks.push_back ({ key, image, clock, false });
                pixels += size;
            }
            return image;
        }

        JUCE_DECLARE_SINGLETON_INLINE (GlowMasks, false)

    private:
        struct Mask
        {
            std::uint64_t key;
            juce::Image image;
            std::uint64_t used;
            bool again;     // drawn more than once
        };
        static constexpr std::size_t mostMasks = 192, mostPixels = (std::size_t) 8 << 20;

        // The oldest used once, else the oldest
        void evict()
        {
            auto gone = masks.begin();
            for (auto m = masks.begin(); m != masks.end(); ++m)
                if (std::make_pair (m->again, m->used) < std::make_pair (gone->again, gone->used))
                    gone = m;
            pixels -= (std::size_t) gone->image.getWidth() * (std::size_t) gone->image.getHeight();
            masks.erase (gone);
        }

        // FNV-1a over the radius, the mask's size, the image type and the shape's points, moved to the mask's corner
        static std::uint64_t hash (const juce::Path& shape, const juce::AffineTransform& shift, int radius,
                                   juce::Rectangle<int> area, int type)
        {
            std::uint64_t k = 14695981039346656037ull;
            const auto mix = [&k] (std::uint32_t v)
            {
                for (int i = 0; i < 4; ++i)
                {
                    k ^= (v >> (8 * i)) & 0xffu;
                    k *= 1099511628211ull;
                }
            };
            const auto point = [&mix, &shift] (float x, float y)
            {
                const float moved[] = { x + shift.getTranslationX(), y + shift.getTranslationY() };
                std::uint32_t bits[2];
                std::memcpy (bits, moved, sizeof bits);
                mix (bits[0]);
                mix (bits[1]);
            };
            for (const int v : { radius, area.getWidth(), area.getHeight(), type, shape.isUsingNonZeroWinding() ? 1 : 0 })
                mix ((std::uint32_t) v);
            for (juce::Path::Iterator it (shape); it.next();)
            {
                mix ((std::uint32_t) it.elementType);
                switch (it.elementType)
                {
                    case juce::Path::Iterator::startNewSubPath:
                    case juce::Path::Iterator::lineTo:      point (it.x1, it.y1); break;
                    case juce::Path::Iterator::quadraticTo: point (it.x1, it.y1); point (it.x2, it.y2); break;
                    case juce::Path::Iterator::cubicTo:     point (it.x1, it.y1); point (it.x2, it.y2); point (it.x3, it.y3); break;
                    case juce::Path::Iterator::closePath:
                    default:                                break;
                }
            }
            return k;
        }

        std::mutex mutex;
        std::vector<Mask> masks;
        std::size_t pixels = 0;
        std::uint64_t clock = 0;
    };
}

void glow (juce::Graphics& g, const juce::Path& shape, juce::Colour c, int radius, juce::Point<int> offset)
{
    // DropShadow's area, its blur and its draw, from the masks kept
    radius = std::max (1, radius);
    const auto area = (shape.getBounds().getSmallestIntegerContainer() + offset).expanded (radius + 1);
    if (area.getWidth() <= 2 || area.getHeight() <= 2 || ! g.clipRegionIntersects (area))
        return;
    const auto mask = GlowMasks::getInstance()->get (g, shape, radius, offset, area);
    g.setColour (c);
    g.drawImageAt (mask, area.getX(), area.getY(), true);
}

void glowingStroke (juce::Graphics& g, const juce::Path& p, juce::Colour c, float width)
{
    juce::Path stroked;
    juce::PathStrokeType (width + 2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (stroked, p);
    glow (g, stroked, c.withAlpha (0.25f), 3);
    g.setColour (c);
    g.strokePath (p, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c.interpolatedWith (juce::Colours::white, 0.12f));
    g.strokePath (p, juce::PathStrokeType (0.45f * width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void raised (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r, float corner, bool over)
{
    raisedShape (colours, g, rounded (r.reduced (0.5f), corner), r, over);
}

void lit (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r, float corner)
{
    litShape (colours, g, rounded (r.reduced (0.5f), corner), r);
}

void slab (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r, float corner)
{
    juce::Path shape;
    shape.addRoundedRectangle (r.reduced (0.5f), corner);
    g.setGradientFill (juce::ColourGradient (colours.slabTop, 0.0f, r.getY(), colours.slabBottom, 0.0f, r.getBottom(), false));
    g.fillPath (shape);
    g.setColour (juce::Colours::black.withAlpha (0.7f));
    g.strokePath (shape, juce::PathStrokeType (1.0f));
    // The lit top lip, fading down the sides
    juce::Graphics::ScopedSaveState s (g);
    g.reduceClipRegion (shape);
    g.setGradientFill (juce::ColourGradient (colours.lip, 0.0f, r.getY(), colours.lip.withAlpha (0.0f), 0.0f, r.getY() + 40.0f, false));
    g.strokePath (shape, juce::PathStrokeType (2.5f));
}

void glass (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r)
{
    // The lip below the screen, the rim, the glass
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    g.drawRoundedRectangle (r.reduced (0.5f).translated (0.0f, 1.0f), 9.0f, 1.0f);
    g.setColour (colours.groove);
    g.fillRoundedRectangle (r.reduced (0.5f), 9.0f);
    const auto inner = r.reduced (3.0f);
    juce::Path screen;
    screen.addRoundedRectangle (inner, 7.0f);
    g.setGradientFill (juce::ColourGradient (colours.glassTop, inner.getX(), inner.getY(), colours.glassBottom, inner.getX(),
                                             inner.getBottom(), false));
    g.fillPath (screen);

    juce::Graphics::ScopedSaveState s (g);
    g.reduceClipRegion (screen);
    // The rim's shadow on the glass, deepest at the top
    g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.6f), inner.getX(), inner.getY(),
                                             juce::Colours::transparentBlack, inner.getX(), inner.getY() + 16.0f, false));
    g.fillRect (inner.withHeight (16.0f));
    for (const bool left : { true, false })
    {
        const float x = left ? inner.getX() : inner.getRight();
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.4f), x, inner.getY(),
                                                 juce::Colours::transparentBlack, x + (left ? 8.0f : -8.0f), inner.getY(), false));
        g.fillRect (left ? inner.withWidth (8.0f) : inner.withLeft (inner.getRight() - 8.0f));
    }
    // A reflection across the top of the glass
    juce::Path sheen;
    sheen.startNewSubPath (inner.getX(), inner.getY());
    sheen.lineTo (inner.getRight(), inner.getY());
    sheen.lineTo (inner.getRight(), inner.getY() + 0.36f * inner.getHeight());
    sheen.lineTo (inner.getX(), inner.getY() + 0.1f * inner.getHeight());
    sheen.closeSubPath();
    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.055f), inner.getX(), inner.getY(),
                                             juce::Colours::white.withAlpha (0.0f), inner.getX(), inner.getY() + 0.36f * inner.getHeight(),
                                             false));
    g.fillPath (sheen);
    g.setColour (juce::Colours::black.withAlpha (0.7f));
    g.strokePath (screen, juce::PathStrokeType (1.0f));
}

void dot (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r, bool on, bool over)
{
    const float d = std::min (r.getWidth(), r.getHeight()) - 3.0f;
    const auto outer = juce::Rectangle<float> (d, d).withCentre (r.getCentre());
    if (on)
    {
        juce::Path disc;
        disc.addEllipse (outer.reduced (1.0f));
        glow (g, disc, colours.accent.withAlpha (0.25f), 2);
        g.setColour (colours.accent.withAlpha (0.35f));
        g.fillEllipse (outer);
        const auto core = outer.reduced (2.5f);
        g.setGradientFill (juce::ColourGradient (colours.text, core.getCentreX(), core.getCentreY() - 1.0f,
                                                 colours.accent, core.getCentreX(), core.getBottom(), true));
        g.fillEllipse (core);
        return;
    }
    g.setColour (colours.background);
    g.fillEllipse (outer);
    g.setColour (over ? colours.quiet : colours.off.brighter (0.35f));
    g.drawEllipse (outer.reduced (0.75f), 1.5f);
}

void leds (const Palette& colours, juce::Graphics& g, juce::Rectangle<float> r, float fraction, Leds look)
{
    g.setColour (colours.groove);
    g.fillRoundedRectangle (r, 4.0f);
    const auto row = r.reduced (3.0f);
    const int n = 16;
    const float gap = 2.5f, w = (row.getWidth() - gap * (float) (n - 1)) / (float) n;
    const int lit = juce::jlimit (0, n, juce::roundToInt (fraction * (float) n));
    juce::Path on;
    for (int i = 0; i < n; ++i)
    {
        const auto segment = juce::Rectangle<float> (row.getX() + (float) i * (w + gap), row.getY(), w, row.getHeight());
        if (i < lit)
            on.addRoundedRectangle (segment, 1.5f);
        else
        {
            g.setColour (colours.ledOff);
            g.fillRoundedRectangle (segment, 1.5f);
        }
    }
    if (lit == 0)
        return;
    const auto end = colours.accent;
    if (look == Leds::quiet)
    {
        g.setColour (colours.quiet.withAlpha (0.75f));
        g.fillPath (on);
        return;
    }
    glow (g, on, (look == Leds::hot ? colours.hot : end).withAlpha (0.55f), 4);
    if (look == Leds::hot)
        g.setColour (colours.hot);
    else
        g.setGradientFill (juce::ColourGradient (colours.accent.darker (0.1f), row.getX(), 0.0f, end, row.getRight(), 0.0f, false));
    g.fillPath (on);
}
}

//==============================================================================
Look::Look (Skin skin) : currentSkin (skin)
{
    setDefaultSansSerifTypeface (regularFace());
    setSkin (skin);
}

void Look::setSkin (Skin skin)
{
    currentSkin = skin;
    setColour (juce::ResizableWindow::backgroundColourId, palette (*this).background);
    setColour (juce::Label::textColourId, palette (*this).quiet);
    setColour (juce::Slider::textBoxTextColourId, palette (*this).text);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxHighlightColourId, palette (*this).accent.withAlpha (0.3f));
    setColour (juce::ComboBox::backgroundColourId, palette (*this).inner);
    setColour (juce::ComboBox::outlineColourId, palette (*this).border);
    setColour (juce::ComboBox::textColourId, palette (*this).text);
    setColour (juce::ComboBox::arrowColourId, palette (*this).quiet);
    setColour (juce::PopupMenu::backgroundColourId, palette (*this).inner);
    setColour (juce::PopupMenu::textColourId, palette (*this).text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, palette (*this).accent.withAlpha (0.25f));
    setColour (juce::PopupMenu::highlightedTextColourId, palette (*this).text);
    setColour (juce::TextButton::buttonColourId, palette (*this).inner);
    setColour (juce::TextButton::buttonOnColourId, palette (*this).accent.withAlpha (0.2f));
    setColour (juce::TextButton::textColourOffId, palette (*this).quiet);
    setColour (juce::TextButton::textColourOnId, palette (*this).text);
    setColour (juce::TextEditor::backgroundColourId, palette (*this).inner);
    setColour (juce::TextEditor::textColourId, palette (*this).text);
    setColour (juce::TextEditor::highlightColourId, palette (*this).accent.withAlpha (0.3f));
    setColour (juce::CaretComponent::caretColourId, palette (*this).accent);
    setColour (juce::TooltipWindow::backgroundColourId, palette (*this).inner);
    setColour (juce::TooltipWindow::textColourId, palette (*this).text);
    setColour (juce::TooltipWindow::outlineColourId, palette (*this).border);
}

SkinButton::SkinButton() : juce::Button ("Skin")
{
    setTitle ("Skin");
    setDescription ("Choose Signal red or Titanium heat");
    lookAndFeelChanged();
}

void SkinButton::lookAndFeelChanged()
{
    const auto* look = dynamic_cast<const Look*> (&getLookAndFeel());
    setTooltip ("Skin: " + skinName (look != nullptr ? look->skin() : Skin::signalRed));
    repaint();
}

void SkinButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    const auto& c = palette (*this);
    const auto r = getLocalBounds().toFloat();
    paint::raised (c, g, r, 4.0f, over || down);
    const auto centre = r.getCentre();
    const juce::Colour swatches[] { c.text, c.accent, palette (Skin::titaniumHeat).accent };
    for (int i = 0; i < 3; ++i)
    {
        g.setColour (swatches[i]);
        g.fillRoundedRectangle (centre.x - 7.0f + (float) i * 5.0f, centre.y - 5.0f, 3.0f, 10.0f, 1.0f);
    }
}

void SkinButton::clicked()
{
    const auto* look = dynamic_cast<const Look*> (&getLookAndFeel());
    const auto current = look != nullptr ? look->skin() : Skin::signalRed;
    juce::PopupMenu menu;
    menu.setLookAndFeel (&getLookAndFeel());
    menu.addSectionHeader ("Skin");
    menu.addItem (1, skinName (Skin::signalRed), true, current == Skin::signalRed);
    menu.addItem (2, skinName (Skin::titaniumHeat), true, current == Skin::titaniumHeat);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                       [safe = juce::Component::SafePointer<SkinButton> (this)] (int result)
    {
        if (safe != nullptr && safe->onSelect && (result == 1 || result == 2))
            safe->onSelect (result == 2 ? Skin::titaniumHeat : Skin::signalRed);
    });
}

// A knob: a knurled dark cap on its contact shadow, a dot toward the value, a ring around it lit from the start (or
// from the top for a value either side of zero), in the selected skin's accent
void Look::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float position, float startAngle,
                             float endAngle, juce::Slider& slider)
{
    if (slider.getProperties()["draw"].toString() == "none")   // a value box: it draws itself
        return;
    const auto box = juce::Rectangle<int> (x, y, width, height).toFloat();
    const float size = std::min (box.getWidth(), box.getHeight());
    const auto centre = box.getCentre();
    const float ring = std::max (3.0f, size * 0.068f);
    const float radius = 0.5f * size - 0.5f * ring - 4.0f;
    const bool bipolar = (bool) slider.getProperties().getWithDefault ("bipolar", false);
    const auto at = [&] (float r, float a) { return juce::Point<float> (centre.x + r * std::sin (a), centre.y - r * std::cos (a)); };
    const juce::PathStrokeType ringStroke (ring, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    juce::Path track;
    track.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, startAngle, endAngle, true);
    g.setColour (palette (*this).off);
    g.strokePath (track, ringStroke);

    const float angle = startAngle + position * (endAngle - startAngle);
    const float from = bipolar ? 0.5f * (startAngle + endAngle) : startAngle;
    if (std::abs (angle - from) > 0.01f)
    {
        juce::Path value, stroked;
        value.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, std::min (from, angle), std::max (from, angle), true);
        ringStroke.createStrokedPath (stroked, value);
        paint::glow (g, stroked, palette (*this).vivid.withAlpha (0.25f), std::max (2, juce::roundToInt (size * 0.06f)));
        const auto a = at (radius, startAngle), b = at (radius, 0.5f * (startAngle + endAngle));
        g.setGradientFill (juce::ColourGradient (palette (*this).accent.darker (0.12f), a.x, a.y, palette (*this).vivid, b.x, b.y, false));
        g.fillPath (stroked);
        // The lit core of the ring
        g.setColour (juce::Colours::white.withAlpha (0.3f));
        g.strokePath (value, juce::PathStrokeType (0.35f * ring, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // The cap: its shadow, the knurled rim, the face
    const float cap = radius - 0.5f * ring - std::max (1.5f, size * 0.015f);
    const auto capArea = juce::Rectangle<float> (2.0f * cap, 2.0f * cap).withCentre (centre);
    juce::Path capShape;
    capShape.addEllipse (capArea);
    paint::glow (g, capShape, juce::Colours::black.withAlpha (0.85f), std::max (2, juce::roundToInt (size * 0.07f)),
                 { 0, juce::roundToInt (size * 0.035f) });
    g.setColour (palette (*this).bar);
    g.fillPath (capShape);
    const float rim = std::max (2.5f, cap * 0.13f);
    const int ridges = juce::jlimit (36, 120, juce::roundToInt (cap * 2.8f));
    for (int i = 0; i < ridges; ++i)
    {
        // The ridges catch the light from above
        const float a = juce::MathConstants<float>::twoPi * (float) i / (float) ridges;
        g.setColour (palette (*this).border.interpolatedWith (palette (*this).lip, 0.5f + 0.5f * std::cos (a)));
        g.drawLine (juce::Line<float> (at (cap - rim + 0.5f, a), at (cap - 0.8f, a)), 0.9f);
    }
    const auto face = capArea.reduced (rim);
    g.setGradientFill (juce::ColourGradient (palette (*this).inner.brighter (0.15f), face.getX(), face.getY(),
                                             palette (*this).slabBottom, face.getRight(), face.getBottom(), false));
    g.fillEllipse (face);
    // Spun metal: light swept around the face, brightest toward the top left and the bottom right, in thin wedges so
    // no edge shows
    const int wedges = 48;
    for (int i = 0; i < wedges; ++i)
    {
        const float a0 = juce::MathConstants<float>::twoPi * (float) i / (float) wedges;
        const float a1 = a0 + juce::MathConstants<float>::twoPi / (float) wedges;
        const float c = std::cos (0.5f * (a0 + a1) + 0.8f);
        juce::Path wedge;
        wedge.addPieSegment (face, a0, a1 + 0.01f, 0.0f);
        g.setColour (juce::Colours::white.withAlpha (0.05f * std::pow (c * c, 3.0f)));
        g.fillPath (wedge);
    }
    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.08f), face.getCentreX(), face.getY(),
                                             juce::Colours::white.withAlpha (0.0f), face.getCentreX(), face.getCentreY(), false));
    g.fillEllipse (face.reduced (1.0f));
    g.setColour (juce::Colours::black.withAlpha (0.7f));
    g.drawEllipse (face, 1.0f);

    // The pointer: a lit dot near the face's edge
    const float d = std::max (3.5f, cap * 0.17f);
    const auto pointer = juce::Rectangle<float> (d, d).withCentre (at (face.getWidth() * 0.5f - d * 1.3f, angle));
    juce::Path pointerShape;
    pointerShape.addEllipse (pointer);
    paint::glow (g, pointerShape, palette (*this).accent.withAlpha (0.9f), 3);
    g.setColour (palette (*this).text);
    g.fillPath (pointerShape);

    // What the knob's module is doing now ("meter", 0..1; GLUE's gain change): a thin arc just outside the ring, hanging
    // from the top to the left as a gain change falls, bone white to distinguish the meter. Only a knob given one
    const auto meter = slider.getProperties()["meter"];
    if (! meter.isVoid() && (float) meter > 0.002f)
    {
        const float r = radius + 0.5f * ring + std::max (1.5f, size * 0.035f);
        const float top = juce::MathConstants<float>::twoPi;
        juce::Path arc, stroked;
        arc.addCentredArc (centre.x, centre.y, r, r, 0.0f, top - std::min (1.0f, (float) meter) * 0.6f * juce::MathConstants<float>::pi, top, true);
        juce::PathStrokeType (std::max (1.3f, size * 0.03f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (stroked, arc);
        paint::glow (g, stroked, palette (*this).deess.withAlpha (0.6f), 2);
        g.setColour (palette (*this).deess);
        g.fillPath (stroked);
    }
}

// A fader lying down (PERFORM's BUILD): the same slot, cap and light as the upright one, lit from the left to where it
// acts ("lit", 0..1 of the travel; to the cap without it)
static void drawLyingFader (const Palette& colours, juce::Graphics& g, int x, int y, int width, int height, float position, juce::Slider& slider)
{
    const float cy = (float) y + 0.5f * (float) height;
    const float left = (float) x - 4.0f, right = (float) (x + width) + 4.0f;
    const auto slot = juce::Rectangle<float> (left, cy - 4.5f, right - left, 9.0f);
    g.setColour (juce::Colours::white.withAlpha (0.05f));
    g.fillRoundedRectangle (slot.translated (0.0f, 1.0f), 4.5f);
    g.setColour (colours.groove);
    g.fillRoundedRectangle (slot, 4.5f);

    const double lit = (double) slider.getProperties().getWithDefault ("lit", -1.0);
    const float to = lit >= 0.0 ? (float) x + (float) width * (float) std::clamp (lit, 0.0, 1.0) : position;
    const float from = (float) x - 2.0f;
    if (to > (float) x + 0.5f)
    {
        juce::Path fill;
        fill.addRoundedRectangle (juce::Rectangle<float> (from, cy - 2.0f, to - from, 4.0f), 2.0f);
        paint::glow (g, fill, colours.accent.withAlpha (0.75f), 5);
        g.setGradientFill (juce::ColourGradient (colours.accent.darker (0.12f), from, cy, colours.accent.brighter (0.25f), to, cy, false));
        g.fillPath (fill);
    }

    const auto thumb = juce::Rectangle<float> (14.0f, 24.0f).withCentre ({ position, cy });
    juce::Path cap;
    cap.addRoundedRectangle (thumb, 4.0f);
    paint::glow (g, cap, juce::Colours::black.withAlpha (0.9f), 5, { 0, 3 });
    g.setGradientFill (juce::ColourGradient (colours.lip, thumb.getX(), thumb.getY(),
                                             colours.panel, thumb.getX(), thumb.getBottom(), false));
    g.fillPath (cap);
    g.setColour (juce::Colours::white.withAlpha (0.14f));
    g.drawHorizontalLine (juce::roundToInt (thumb.getY() + 1.0f), thumb.getX() + 3.0f, thumb.getRight() - 3.0f);
    g.setColour (colours.groove);
    g.strokePath (cap, juce::PathStrokeType (1.0f));
    juce::Path line;
    line.addRoundedRectangle (thumb.withSizeKeepingCentre (2.0f, 12.0f), 1.0f);
    paint::glow (g, line, colours.accent.withAlpha (0.9f), 3);
    g.setColour (colours.accent);
    g.fillPath (line);
}

// An upright fader (TONE's bands): a black slot, the value lit from 0 dB (or from the bottom), a dark cap with a lit line
void Look::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float position, float minPosition,
                             float maxPosition, juce::Slider::SliderStyle style, juce::Slider& slider)
{
    if (style == juce::Slider::LinearHorizontal)
    {
        drawLyingFader (palette (*this), g, x, y, width, height, position, slider);
        return;
    }
    if (style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, position, minPosition, maxPosition, style, slider);
        return;
    }
    const float cx = (float) x + 0.5f * (float) width;
    const float top = (float) y - 4.0f, bottom = (float) (y + height) + 4.0f;
    const auto slot = juce::Rectangle<float> (cx - 4.5f, top, 9.0f, bottom - top);
    g.setColour (juce::Colours::white.withAlpha (0.05f));
    g.fillRoundedRectangle (slot.translated (0.0f, 1.0f), 4.5f);
    g.setColour (palette (*this).groove);
    g.fillRoundedRectangle (slot, 4.5f);

    const bool bipolar = (bool) slider.getProperties().getWithDefault ("bipolar", false);
    const float from = bipolar ? 0.5f * ((float) y + (float) (y + height)) : bottom - 2.0f;
    if (bipolar)
    {
        g.setColour (palette (*this).faint.withAlpha (0.6f));
        g.fillRect (juce::Rectangle<float> (cx - 11.0f, from - 0.5f, 4.0f, 1.0f));
        g.fillRect (juce::Rectangle<float> (cx + 7.0f, from - 0.5f, 4.0f, 1.0f));
    }
    if (std::abs (position - from) > 0.5f)
    {
        juce::Path fill;
        fill.addRoundedRectangle (juce::Rectangle<float> (cx - 2.0f, std::min (from, position), 4.0f, std::abs (position - from)), 2.0f);
        paint::glow (g, fill, palette (*this).accent.withAlpha (0.75f), 5);
        g.setGradientFill (juce::ColourGradient (palette (*this).accent.brighter (0.25f), cx, std::min (from, position),
                                                 palette (*this).accent.darker (0.1f), cx, std::max (from, position), false));
        g.fillPath (fill);
    }

    const auto thumb = juce::Rectangle<float> (30.0f, 15.0f).withCentre ({ cx, position });
    juce::Path cap;
    cap.addRoundedRectangle (thumb, 4.0f);
    paint::glow (g, cap, juce::Colours::black.withAlpha (0.9f), 5, { 0, 3 });
    g.setGradientFill (juce::ColourGradient (palette (*this).lip, thumb.getX(), thumb.getY(),
                                             palette (*this).panel, thumb.getX(), thumb.getBottom(), false));
    g.fillPath (cap);
    g.setColour (juce::Colours::white.withAlpha (0.14f));
    g.drawHorizontalLine (juce::roundToInt (thumb.getY() + 1.0f), thumb.getX() + 3.0f, thumb.getRight() - 3.0f);
    g.setColour (palette (*this).groove);
    g.strokePath (cap, juce::PathStrokeType (1.0f));
    juce::Path line;
    line.addRoundedRectangle (thumb.withSizeKeepingCentre (16.0f, 2.0f), 1.0f);
    paint::glow (g, line, palette (*this).accent.withAlpha (0.9f), 3);
    g.setColour (palette (*this).accent);
    g.fillPath (line);
}

// A button: raised and dark when off, the skin's matte accent when on
void Look::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    const auto r = b.getLocalBounds().toFloat();
    const auto s = r.reduced (0.5f);
    const float corner = 6.0f;
    juce::Path shape;
    shape.addRoundedRectangle (s.getX(), s.getY(), s.getWidth(), s.getHeight(), corner, corner,
                               ! b.isConnectedOnLeft() && ! b.isConnectedOnTop(), ! b.isConnectedOnRight() && ! b.isConnectedOnTop(),
                               ! b.isConnectedOnLeft() && ! b.isConnectedOnBottom(), ! b.isConnectedOnRight() && ! b.isConnectedOnBottom());
    if (b.getToggleState())
        paint::litShape (palette (*this), g, shape, r);
    else
        paint::raisedShape (palette (*this), g, shape, r, over || down);
}

void Look::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool over, bool)
{
    const bool on = b.getToggleState();
    g.setFont (getTextButtonFont (b, b.getHeight()).withExtraKerningFactor (0.05f));
    g.setColour ((on ? juce::Colours::white : (over ? palette (*this).text : palette (*this).quiet)).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.5f));
    // A name too long for its button is narrowed a little (Barlow is condensed already) rather than cut
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (3, 0), juce::Justification::centred, 1, 0.8f);
}

// The preset browser: a raised box, the name, a chevron
void Look::drawComboBox (juce::Graphics& g, int width, int height, bool, int, int, int, int, juce::ComboBox& box)
{
    const auto r = juce::Rectangle<int> (width, height).toFloat();
    paint::raised (palette (*this), g, r, 6.0f, box.isMouseOver (true));
    // A tiny box (its "tiny" property: ADVANCED's FX table, EQ's cards) has a smaller chevron nearer its edge, so its name
    // has the room
    const bool tiny = Look::tiny (box);
    const float half = tiny ? 4.0f : 5.0f;
    const auto c = juce::Point<float> ((float) width - (tiny ? 12.0f : 20.0f), 0.5f * (float) height);
    juce::Path chevron;
    chevron.startNewSubPath (c.x - half, c.y - 0.5f * half);
    chevron.lineTo (c.x, c.y + 0.5f * half);
    chevron.lineTo (c.x + half, c.y - 0.5f * half);
    g.setColour (palette (*this).text);
    g.strokePath (chevron, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void Look::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    // A narrow box (ADVANCED's choices) takes a smaller size, a tiny one smaller still, nearer its edges (its chevron is
    // too), and a long name is narrowed rather than cut
    const bool narrow = box.getWidth() < 120, tiny = Look::tiny (box);
    if (tiny)
    {
        label.setBorderSize ({ 1, 2, 1, 2 });
        label.setBounds (3, 1, box.getWidth() - 21, box.getHeight() - 2);
    }
    else
        label.setBounds (narrow ? 6 : 8, 1, box.getWidth() - (narrow ? 28 : 40), box.getHeight() - 2);
    label.setFont (font (tiny ? 14.0f : narrow ? 15.0f : 17.0f, true));
    label.setMinimumHorizontalScale (0.7f);
}

juce::Font Look::getTextButtonFont (juce::TextButton&, int height) { return font (std::min (15.0f, 0.54f * (float) height), true); }
juce::Font Look::getComboBoxFont (juce::ComboBox&) { return font (14.0f); }
juce::Font Look::getPopupMenuFont() { return font (15.0f); }
juce::Font Look::getLabelFont (juce::Label& label)
{
    if (dynamic_cast<juce::ComboBox*> (label.getParentComponent()) != nullptr)   // the preset's name, set by positionComboBoxText
        return label.getFont();
    return font (13.0f);
}

juce::Label* Look::createSliderTextBox (juce::Slider& s)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (s);
    l->setFont (font (14.0f, true));
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::outlineWhenEditingColourId, palette (*this).accent);
    return l;
}
}
