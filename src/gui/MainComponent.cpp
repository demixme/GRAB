#include "MainComponent.h"
#include "ContributePanel.h"
#include "CapturePanel.h"
#include "ProbePanel.h"
#include "ExplorePanel.h"
#include "WelcomePanel.h"
#include "DiagnosePanel.h"
#include "AirwavePanel.h"
#include "RoliArchivePanel.h"
#include "FlashPanel.h"
#include "GrandRecoveryPanel.h"
#include "../common/FirmwareApiKey.h"   // account-free firmware X-API-Key (gitignored value)
#include "GrabPaths.h"
#include "AirwaveTesterPanel.h"
#include "AppInspectorPanel.h"
#include "Help.h"

#include <algorithm>
#include <map>
#include <thread>

#ifndef GRAB_VERSION
 #define GRAB_VERSION "0.0.0-dev"
#endif

namespace
{
// Item ids for the unified Preset combo. Factory (ROLI) presets are 1..N; the user's saved presets
// start at kUserPresetBase (index = id - kUserPresetBase); the trailing actions use high ids.
enum PresetMenuId
{
    kUserPresetBase = 1000,
    kPresetSaveAs   = 90001,
    kPresetImport   = 90002,
    kPresetExport   = 90003,
    kPresetReveal   = 90004
};

// Rough key-range (octaves) for the keyboard graphic, from the device's port/name.
// {leftmost MIDI note, key count} for a RISE/GRAND port, so the keybed graphic draws the real board
// (exact key count, incl. the top C of a C-to-C board) and the touch ring lands on the pressed key.
std::pair<int, int> riseKeyRange (const juce::String& name)
{
    // Low MIDI note of the leftmost key. The RISE 2's lowest key is MIDI 48 (hardware-verified by
    // LucidCZ: the board sends an octave higher than a naive C2=36 guess) - both Seaboards start at
    // 48, the 49 just extends an octave higher than the 25. GRAND 88 is a real piano (A0..C8).
    if (name.containsIgnoreCase ("grand"))                                        // Seaboard GRAND
        return name.contains ("88") ? std::pair<int, int> { 21, 88 }             // GRAND 88: A0..C8 (piano)
             :                        std::pair<int, int> { 48, 61 };            // GRAND 61/62 (inferred)
    if (name.contains ("25")) return { 48, 25 };                                  // RISE 25: 48..72 (25 keys)
    if (name.contains ("49")) return { 48, 49 };                                  // RISE 49: 48..96 (49 keys)
    if (name.containsIgnoreCase ("RISE 2") || name.containsIgnoreCase ("RISE2"))  // RISE 2: 48..96 (verified)
        return { 48, 49 };
    return { 48, 25 };                                                            // original RISE / default: 2 octaves
}

// A sensible leftmost C for a GRAND of `keyCount` keys (the device reports its exact count), keeping
// middle C roughly centred; an 88-key board is a real piano, so it starts at A0.
int lowNoteForKeyCount (int keyCount)
{
    if (keyCount >= 85) return 21;                                     // 88-key: A0 (real piano range)
    const int octs = juce::jlimit (1, 8, (keyCount + 6) / 12);
    return 72 - 12 * (octs / 2);   // ROLI keyboards sit an octave above the naive centre (see riseKeyRange)
}

// Fred's rule: sentence case everywhere, capitals only for acronyms and product names. Keep the
// first word as-is (it's either a normal word, correctly capitalised to start the phrase, or an
// acronym); for later words, lower-case the first letter unless the whole word is an acronym
// (all-caps, e.g. MIDI / MPE / CC) or has no lower-casable letter (e.g. "No.").
static juce::String toSentenceCase (const juce::String& s)
{
    auto words = juce::StringArray::fromTokens (s, " ", "");
    for (int i = 1; i < words.size(); ++i)
    {
        auto& w = words.getReference (i);
        if (w.isEmpty()) continue;
        bool allCaps = true, hasLetter = false;
        for (auto c : w)
            if (juce::CharacterFunctions::isLetter (c))
            {
                hasLetter = true;
                if (! juce::CharacterFunctions::isUpperCase (c)) { allCaps = false; break; }
            }
        if (hasLetter && allCaps && w.length() >= 2) continue;   // acronym, keep it
        w = w.substring (0, 1).toLowerCase() + w.substring (1);
    }
    return words.joinIntoString (" ");
}
}

//==============================================================================
ConfigRow::ConfigRow (const roli::Block::ConfigMetaData& meta, juce::int32 value, ChangeFn onChange,
                      bool buttonConfig)
    : buttonCfg (buttonConfig), id (meta.item), type (meta.type), range (meta.range),
      initialValue (value), change (std::move (onChange))
{
    // A few fields take Fred's name rather than the firmware's.
    juce::String displayName = meta.name;
    if (displayName == "No. MIDI Channels") displayName = "Member channels";
    nameLabel.setText (toSentenceCase (displayName), juce::dontSendNotification);
    addAndMakeVisible (nameLabel);

    // Coloured dots after the label link the setting to the 5D dimension(s) it affects (Fred's design);
    // a setting can touch more than one (e.g. "Glide & slide tracking").
    {
        using namespace grab::theme;
        const auto& n = meta.name;
        if (n.containsIgnoreCase ("strike")) dimDots.push_back (strike);
        if (n.containsIgnoreCase ("glide"))  dimDots.push_back (glide);
        if (n.containsIgnoreCase ("slide"))  dimDots.push_back (slide);
        if (n.containsIgnoreCase ("press"))  dimDots.push_back (press);   // "Press mode", "Pressure tracking"
        if (n.containsIgnoreCase ("lift"))   dimDots.push_back (lift);
    }

    if (buttonCfg)
    {
        // Composite: CC + mode + default/min/max, which together are the packed button int. Matches
        // the fields in ROLI Dashboard's control-block editor (On/Off colour live in separate rows).
        static const char* const modes[] = { "Toggle", "Pulse", "Gate", "Trigger", "Cycle", "Inc/Dec", "Tri-state" };
        slider.setSliderStyle (juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 40, 20);
        slider.setRange (0.0, 127.0, 1.0);
        slider.setValue ((double) buttonCC (value), juce::dontSendNotification);
        slider.setTooltip ("MIDI CC this button sends");
        slider.onValueChange = [this] { fireChange(); };
        for (int i = 0; i < 7; ++i) modeCombo.addItem (modes[i], i + 1);   // itemId = mode + 1
        modeCombo.setSelectedId (buttonMode (value) + 1, juce::dontSendNotification);
        modeCombo.setTooltip ("Button behaviour");
        modeCombo.onChange = [this] { fireChange(); };

        auto stepper = [this] (juce::Slider& s, juce::int32 v, const char* tip)
        {
            s.setSliderStyle (juce::Slider::IncDecButtons);
            s.setTextBoxStyle (juce::Slider::TextBoxLeft, false, 50, 22);
            s.setIncDecButtonsMode (juce::Slider::incDecButtonsNotDraggable);
            s.setRange (0.0, 127.0, 1.0);
            s.setValue ((double) v, juce::dontSendNotification);
            s.setTooltip (tip);
            s.onValueChange = [this] { fireChange(); };
            addAndMakeVisible (s);
            s.addMouseListener (this, true);
        };
        stepper (defSlider, buttonVal (value), "Default value");
        stepper (minSlider, buttonMin (value), "Minimum value");
        stepper (maxSlider, buttonMax (value), "Maximum value");

        auto cap = [this] (juce::Label& l, const char* t)
        {
            l.setText (t, juce::dontSendNotification);
            l.setFont (juce::Font (juce::FontOptions (11.5f)));
            l.setColour (juce::Label::textColourId, grab::theme::textPrimary.withAlpha (0.62f));
            l.setJustificationType (juce::Justification::centred);
            addAndMakeVisible (l);
        };
        cap (ccCap, "CC"); cap (modeCap, "Behaviour"); cap (defCap, "Default"); cap (minCap, "Min"); cap (maxCap, "Max");

        addAndMakeVisible (slider);
        addAndMakeVisible (modeCombo);
        control = &slider;
        slider.addMouseListener (this, true);
        modeCombo.addMouseListener (this, true);
        return;
    }

    switch (type)
    {
        case ConfigType::boolean:
            toggle.setToggleState (value != 0, juce::dontSendNotification);
            toggle.onClick = [this] { fireChange(); };
            control = &toggle;
            break;

        case ConfigType::options:
        {
            // Only offer options that map to an in-range value. optionNames[i] maps to
            // value range.start + i, so valid i is 0..range.getLength(). Some items
            // (e.g. Glide/Slide Tracking: range 1..4) carry a trailing name ("Disabled")
            // beyond max; showing it would let the user write an out-of-range value.
            juce::StringArray names;
            for (int i = 0; i <= range.getLength() && i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                if (meta.optionNames[i].isNotEmpty())
                    names.add (meta.optionNames[i]);

            // Compact labels for segments: drop a redundant " Channel" suffix (Multi Channel -> Multi).
            // segVals[i] is the device value the label maps to (range.start + name index), so the
            // display order can differ from the firmware's value order.
            juce::StringArray shortNames;
            juce::Array<int>  segVals;
            for (int i = 0; i < names.size(); ++i)
            {
                auto& n = names[i];
                // Drop a redundant trailing " Channel" / " Zone" so the label fits the lozenge
                // (Multi Channel -> Multi, Lower Zone -> Lower, Upper Zone -> Upper).
                shortNames.add (n.endsWith (" Channel") ? n.dropLastCharacters (8)
                              : n.endsWith (" Zone")    ? n.dropLastCharacters (5) : n);
                segVals.add (range.getStart() + i);
            }

            // MIDI mode reads MPE first everywhere (Fred's design), whatever value the firmware gives
            // it: the real Block reports Multi/MPE/Single, RISE reports MPE/Multi/Single. Move the MPE
            // segment to the front, keeping the value map intact so we still write the firmware's value.
            const int mpeIdx = shortNames.indexOf ("MPE");
            if (mpeIdx > 0)
            {
                shortNames.move (mpeIdx, 0);
                segVals.move    (mpeIdx, 0);
            }

            // A few short labels -> segmented buttons (MIDI mode, zone, pedal type); otherwise a
            // dropdown (long labels, or many options like the 19 scales).
            int maxLen = 0; for (auto& n : shortNames) maxLen = juce::jmax (maxLen, n.length());
            useSegmented = names.size() >= 2 && names.size() <= 3 && maxLen <= 10;
            if (useSegmented)
            {
                segmented.setItems (shortNames, segVals);
                segmented.setSelectedValue (value, false);
                segmented.onChange = [this] { fireChange(); };
                control = &segmented;
            }
            else
            {
                for (int i = 0; i < names.size(); ++i) combo.addItem (names[i], i + 1);   // itemId = index + 1
                // Clamp into the valid set: some devices report an out-of-range option value (the GRAND
                // sends 0 for Glide & Slide Tracking, range 1-4, so it never reports it) - show the first
                // option rather than a blank box.
                combo.setSelectedId (juce::jlimit (0, names.size() - 1, value - range.getStart()) + 1,
                                     juce::dontSendNotification);
                combo.onChange = [this] { fireChange(); };
                control = &combo;
            }
            break;
        }

        case ConfigType::integer:
        {
            // Fred renders most integers as a -/+ stepper; a continuous few (pitch bend range,
            // glide rate) stay sliders.
            const bool asSlider = meta.name == "Pitch Bend Range"
                               || meta.name.containsIgnoreCase ("Glide Rate");
            useStepper = ! asSlider;
            if (useStepper)
            {
                intStepper.setRange (range.getStart(), range.getEnd());
                intStepper.setValue (value, false);
                intStepper.onChange = [this] { fireChange(); };
                // Member channels: show the actual MPE member channel span (lower zone: ch 2..N+1).
                if (meta.name == "No. MIDI Channels")
                    intStepper.setUnitFn ([] (int n) { return "ch 2-" + juce::String (n + 1); });
                control = &intStepper;
            }
            else
            {
                slider.setSliderStyle (juce::Slider::LinearHorizontal);
                slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 22);
                // Fred shows the slider value as plain text (no boxed field), with its unit.
                slider.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
                slider.setColour (juce::Slider::textBoxOutlineColourId,    juce::Colours::transparentBlack);
                slider.setColour (juce::Slider::textBoxTextColourId,       grab::theme::ink);
                if (meta.name == "Pitch Bend Range") slider.setTextValueSuffix (" st");
                slider.setRange ((double) range.getStart(), (double) range.getEnd(), 1.0);
                slider.setValue ((double) value, juce::dontSendNotification);
                slider.setDoubleClickReturnValue (true, (double) value);  // double-click reverts to the device value
                slider.onValueChange = [this] { fireChange(); };
                control = &slider;
            }
            break;
        }

        case ConfigType::colour:
            colourWell.setSwatchColour (juce::Colour ((juce::uint32) value));
            colourWell.onColourChanged = [this] (juce::Colour) { fireChange(); };
            control = &colourWell;
            break;

        case ConfigType::floating:
        default:
            readOnly.setText (juce::String (value) + "  (read-only)", juce::dontSendNotification);
            readOnly.setColour (juce::Label::textColourId, juce::Colours::grey);
            control = &readOnly;
            break;
    }

    addAndMakeVisible (control);

    // Hover help (shown in the footer bar) + right-click reset.
    const auto help = grab::helpForParameter (meta.name);
    setTooltip (help);
    nameLabel.setTooltip (help);
    if (auto* tc = dynamic_cast<juce::SettableTooltipClient*> (control))
        tc->setTooltip (help);
    if (control != nullptr)
        control->addMouseListener (this, true);

    nameLabel.setFont (grab::theme::type::font (grab::theme::type::Role::body));
    nameLabel.setMinimumHorizontalScale (1.0f);   // never horizontally compress a long label (JUCE's default squashes)
    refreshChangedLook();   // start dim (ink2); brightens to ink when changed
}

void ConfigRow::refreshChangedLook()
{
    nameLabel.setColour (juce::Label::textColourId,
                         getValue() != initialValue ? grab::theme::ink : grab::theme::ink2);
    repaint();
    if (auto* card = getParentComponent()) card->repaint();   // keep the card's "N changed" count live
}

void ConfigRow::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isRightButtonDown())   // right-click resets to the device value (no ctrl-click)
        resetToDevice();
}

void ConfigRow::mouseDoubleClick (const juce::MouseEvent&)
{
    // The integer Stepper owns its own double-click (opens an inline editor on the number; a fast double-tap
    // on +/- is just two steps). Don't also reset it here, or a quick second click snapped the value back to
    // the device value - issue #48's "Slide CC resets to 74". Right-click still resets any row.
    if (useStepper && control == &intStepper)
        return;
    resetToDevice();   // double-click resets other controls
}

void ConfigRow::resetToDevice()
{
    setValue (initialValue);
    fireChange();
}

void ConfigRow::fireChange()
{
    refreshChangedLook();
    if (change != nullptr)
        change (id, getValue());
}

juce::int32 ConfigRow::getValue() const
{
    if (buttonCfg)
        return packButton ((juce::int32) juce::roundToInt (defSlider.getValue()),
                           (juce::int32) juce::roundToInt (maxSlider.getValue()),
                           (juce::int32) juce::roundToInt (minSlider.getValue()),
                           (juce::int32) juce::roundToInt (slider.getValue()),
                           modeCombo.getSelectedId() - 1);
    switch (type)
    {
        case ConfigType::boolean: return toggle.getToggleState() ? 1 : 0;
        case ConfigType::options: return useSegmented ? segmented.getSelectedValue()
                                                      : range.getStart() + combo.getSelectedId() - 1;
        case ConfigType::integer: return useStepper ? (juce::int32) intStepper.getValue()
                                                    : (juce::int32) juce::roundToInt (slider.getValue());
        case ConfigType::colour:  return (juce::int32) colourWell.getSwatchColour().getARGB();
        default:                  return readOnly.getText().getIntValue();
    }
}

void ConfigRow::setValue (juce::int32 v)
{
    if (buttonCfg)
    {
        slider.setValue    ((double) buttonCC   (v), juce::dontSendNotification);
        modeCombo.setSelectedId (buttonMode (v) + 1, juce::dontSendNotification);
        defSlider.setValue ((double) buttonVal  (v), juce::dontSendNotification);
        minSlider.setValue ((double) buttonMin  (v), juce::dontSendNotification);
        maxSlider.setValue ((double) buttonMax  (v), juce::dontSendNotification);
        refreshChangedLook();
        return;
    }
    switch (type)
    {
        case ConfigType::boolean: toggle.setToggleState (v != 0, juce::dontSendNotification); break;
        case ConfigType::options:
            if (useSegmented) segmented.setSelectedValue (v, false);
            else              combo.setSelectedId ((v - range.getStart()) + 1, juce::dontSendNotification);
            break;
        case ConfigType::integer:
            if (useStepper) intStepper.setValue (v, false);
            else            slider.setValue ((double) v, juce::dontSendNotification);
            break;
        case ConfigType::colour:  colourWell.setSwatchColour (juce::Colour ((juce::uint32) v)); break;
        default:                  readOnly.setText (juce::String (v) + "  (read-only)", juce::dontSendNotification); break;
    }
    refreshChangedLook();
}

void ConfigRow::setChangedFromDevice (bool c)
{
    if (changed != c) { changed = c; repaint(); }
}

void ConfigRow::resized()
{
    auto r = getLocalBounds().reduced (4, 1);
    if (! buttonCfg)
    {
        // Fred's .row: the label flexes on the left, a fixed ~200px control column on the right; the
        // control fills the row height (~32px), not a thin strip.
        const int ctrlW = juce::jlimit (140, 200, r.getWidth() - 100);
        auto c = r.removeFromRight (ctrlW);
        r.removeFromRight (12);   // gap between the label and the control
        nameLabel.setBounds (r);
        if (control != nullptr) control->setBounds (c);
        return;
    }
    r = getLocalBounds().reduced (4, 2);   // button rows keep their original vertical inset

    // Button rows pack a lot into one row, so give the "Button N" label a slim column and hand the
    // rest to the CC/behaviour line and the default/min/max steppers (otherwise the steppers truncate).
    const int labelW = juce::jlimit (64, 96, (int) (r.getWidth() * 0.18f));
    nameLabel.setBounds (r.removeFromLeft (labelW));
    {
        const int capH = 12;
        const int rowH = r.getHeight() / 2;
        const int ctlH = rowH - capH;
        const int modeW = juce::jmin (120, r.getWidth() / 2);
        const int w3 = r.getWidth() / 3;
        // Top: CC slider + behaviour dropdown, captions beneath.
        juce::Rectangle<int> top (r.getX(), r.getY(), r.getWidth(), ctlH);
        juce::Rectangle<int> topCap (r.getX(), r.getY() + ctlH, r.getWidth(), capH);
        modeCombo.setBounds (top.removeFromRight (modeW)); top.removeFromRight (6); slider.setBounds (top);
        modeCap.setBounds (topCap.removeFromRight (modeW)); topCap.removeFromRight (6); ccCap.setBounds (topCap);
        // Bottom: default / min / max steppers, captions beneath.
        juce::Rectangle<int> bot (r.getX(), r.getY() + rowH, r.getWidth(), ctlH);
        juce::Rectangle<int> botCap (r.getX(), r.getY() + rowH + ctlH, r.getWidth(), capH);
        defSlider.setBounds (bot.removeFromLeft (w3).reduced (3, 0));
        minSlider.setBounds (bot.removeFromLeft (w3).reduced (3, 0));
        maxSlider.setBounds (bot.reduced (3, 0));
        defCap.setBounds (botCap.removeFromLeft (w3));
        minCap.setBounds (botCap.removeFromLeft (w3));
        maxCap.setBounds (botCap);
    }
}

void ConfigRow::paint (juce::Graphics& g)
{
    using namespace grab::theme;
    if (buttonCfg) return;

    // After the label text: coloured dots for the 5D dimension(s) this setting affects, then a white
    // dot if the value has been changed from the device value (Fred's design - markers on the right).
    const juce::Font f = type::font (type::Role::body);
    const int tw = juce::GlyphArrangement::getStringWidthInt (f, nameLabel.getText());
    float dx = (float) nameLabel.getX() + (float) juce::jmin (tw, nameLabel.getWidth()) + 8.0f;
    const float cy = (float) getHeight() * 0.5f;

    for (auto col : dimDots)
    {
        g.setColour (col);
        g.fillEllipse (dx, cy - 3.0f, 6.0f, 6.0f);
        dx += 10.0f;
    }

    if (getValue() != initialValue)
    {
        g.setColour (ink);
        g.fillEllipse (dx, cy - 2.5f, 5.0f, 5.0f);
    }
}

//==============================================================================
static constexpr int rowHeight = 34;   // control fills ~32px (Fred's size.control), not a thin 26px
static constexpr int buttonRowHeight = 74;   // Control-block button rows: CC+behaviour over default/min/max, two lines of captions
static constexpr int sectionHeaderHeight = 30;

// Fred's section + order for a BLOCKS field, by name (the real device's ids differ from the sim, so
// name is the robust key). Unmatched names keep their original group. See template.html device tiles.
static juce::String fredGroupBlocks (const juce::String& n, const juce::String& fallback)
{
    if (fallback == "Sensitivity") return "Sensitivity";   // 5D curves + fixed velocity stay put
    // Per-mode settings (Piano / LUMI: Color Scheme, Enable Pitch Bend, Enable Pressure for Mode 1..4)
    // stay in their mode card - don't let the keyword rules below pull "Enable Pressure" into
    // Expression or "Color Scheme" into Colors (they belong under each mode, like ROLI Dashboard).
    if (fallback.startsWith ("Mode ")) return fallback;
    if (n == "MIDI Mode" || n.containsIgnoreCase ("MPE Zone")) return "MIDI output";
    // Channel fields: "MIDI Channel", "MIDI Start/End Channel", "No. MIDI Channels", "Member channels".
    if (n.containsIgnoreCase ("Channel") || n.containsIgnoreCase ("Member")) return "MIDI output";
    if (n == "Pitch Bend Range") return "MIDI output";
    if (n == "Octave" || n == "Transpose" || n == "Semitone Legato" || n == "Scale" || n == "Key"
        || n == "Active Mode" || n == "Key Pitch Bend Amount") return "Keyboard";
    if (n.containsIgnoreCase ("Press") || n.containsIgnoreCase ("Glide") || n.containsIgnoreCase ("Slide")
        || n == "Pitch Bend Tracking") return "Expression";
    if (n.containsIgnoreCase ("Pedal")) return "Controller CCs";
    if (n.containsIgnoreCase ("Port") || n.containsIgnoreCase ("Sleep")) return "Ports & power";
    if (n.containsIgnoreCase ("Colour") || n.containsIgnoreCase ("Color") || n == "Brightness") return "Colors";
    return fallback;   // Buttons, Mode N, Rhythm, etc.
}
static int fredOrderBlocks (const juce::String& n)
{
    if (n == "MIDI Mode") return 0;
    if (n.containsIgnoreCase ("MPE Zone")) return 1;
    if (n.containsIgnoreCase ("Start Channel") || n == "MIDI Channel") return 2;
    if (n.containsIgnoreCase ("End Channel") || n == "No. MIDI Channels" || n.containsIgnoreCase ("Member")) return 3;
    if (n == "Pitch Bend Range") return 4;
    if (n == "Octave") return 0; if (n == "Transpose") return 1; if (n == "Semitone Legato") return 2;
    if (n == "Scale") return 3; if (n == "Key") return 4; if (n == "Active Mode") return 5; if (n == "Key Pitch Bend Amount") return 6;
    if (n.containsIgnoreCase ("Slide Mode")) return 2; if (n.containsIgnoreCase ("Slide CC")) return 3;
    if (n.containsIgnoreCase ("Glide")) return 0; if (n.containsIgnoreCase ("Press") || n == "Pitch Bend Tracking") return 1;
    if (n.containsIgnoreCase ("Port Forward")) return 0; if (n.containsIgnoreCase ("Throttle")) return 1; if (n.containsIgnoreCase ("Sleep")) return 2;
    return 0;
}

// Order config sections like Fred's layout (Sensitivity graph first, then the job-based groups).
static int groupRank (const juce::String& g)
{
    static const char* order[] = {
        "Sensitivity", "MIDI output", "Expression", "Keyboard", "Controller CCs", "Colors",
        "Ports & power", "Pedal", "Rhythm", "Mode 1", "Mode 2", "Mode 3", "Mode 4", "Buttons"
    };
    for (int i = 0; i < (int) (sizeof (order) / sizeof (order[0])); ++i)
        if (g == order[i])
            return i;
    return g.isEmpty() ? 100 : 50; // unknown groups after, empty/"Other" last
}

// Control Block per-type button names, from the ROLI Control Blocks Creator Manual (sections 4.2-4.5).
// idx 0-7 = the eight round caps (top row 0-4, lower row 5-7); idx 8/9 = the - / + pill. Returns
// empty for an unknown/generic type so the caller keeps the generic "Button N" label.
static juce::String controlButtonName (KeyboardView::Control type, int idx)
{
    static const char* live[10]  = { "Mode", "Volume", "Scale", "Chord", "Arp", "Sustain", "Octave", "Love", "-", "+" };
    static const char* loop[10]  = { "Mode", "Volume", "Click", "Snap", "Undo", "Play/Pause", "Record", "Learn", "-", "+" };
    static const char* touch[10] = { "Strike", "Glide", "Slide", "Press", "Lift", "Strike Lock", "Glide Lock", "Piano Mode", "-", "+" };
    static const char* dev[10]   = { "0", "1", "2", "3", "4", "5", "6", "7", "-", "+" };

    const char* const* tbl = type == KeyboardView::Control::live      ? live
                           : type == KeyboardView::Control::loop      ? loop
                           : type == KeyboardView::Control::touch     ? touch
                           : type == KeyboardView::Control::developer ? dev
                                                                      : nullptr;
    if (tbl != nullptr && idx >= 0 && idx < 10)
        return juce::String (tbl[idx]);
    return {};
}

MainComponent::MainComponent()
{
    addAndMakeVisible (statusLabel);
    statusLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (deviceInfo);   // persistent device state (battery icon+%, name, fw, transport)

    addAndMakeVisible (diagnoseBtn);
    diagnoseBtn.onClick = [this] { openDialog (new DiagnosePanel(), "Diagnose connection"); };

    // Bento "Tools..." menu - one button folding the three tool actions so the controls tile stays
    // tidy. It drives the existing buttons (triggerClick), which stay as the logic owners (hidden).
    addChildComponent (toolsBtn);   // hidden logic owner; toolsIconBtn is the visible control
    auto showToolsMenu = [this]
    {
        juce::PopupMenu m;
        m.addItem (1, "Diagnose connection...");
        m.addItem (2, "Advanced...");
        m.addItem (3, "Contribute...");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (toolsIconBtn),
            [this] (int r)
            {
                if (r == 1) diagnoseBtn.triggerClick();
                else if (r == 2) advancedBtn.triggerClick();
                else if (r == 3) contributeBtn.triggerClick();
            });
    };
    // Fred's actions row: Live keys / read from device / Tools icons.
    addChildComponent (liveViewBtn);
    addChildComponent (readIconBtn);
    addChildComponent (toolsIconBtn);
    liveViewBtn.onClick = [this] { enterLiveKeys (! liveKeys); };
    readIconBtn.onClick = [this] { reloadFromDevice(); };
    toolsIconBtn.onClick = showToolsMenu;
    liveViewBtn.setTooltip (TRANS ("Live keys: see where and how hard you play."));
    readIconBtn.setTooltip (TRANS ("Read from device: load every setting again. Unsaved changes are dropped."));
    toolsIconBtn.setTooltip (TRANS ("Tools: diagnostics, advanced settings and more."));
    addAndMakeVisible (reloadButton);
    addAndMakeVisible (saveButton);
    addAndMakeVisible (autosaveToggle);
    reloadButton.onClick  = [this] { reloadFromDevice(); };
    saveButton.onClick    = [this] { saveToDevice(); };
    liveWriter.onTick     = [this] { flushLiveWrites(); };

    // Autosave on (default): edits write live and Save just flashes "Saved" when a write lands, rather
    // than strobing on/off per keystroke. Off: edits queue until you click Save.
    autosaveToggle.setToggleState (true, juce::dontSendNotification);
    autosaveToggle.setTooltip ("On: changes write to the device as you make them. Off: changes wait until you click Save.");
    autosaveToggle.onClick = [this]
    {
        if (autosaveToggle.getToggleState() && ! dirtyWrites.empty())
            liveWriter.nudge();     // switched autosave on with edits pending - write them now
        updateSaveEnabled();
    };

    // Localised labels for the top bar (TRANS resolves against the loaded language; English if none).
    // This is the localisation scaffold - see localization/README.md to extend coverage.
    reloadButton.setButtonText   (TRANS ("Reload from device"));
    saveButton.setButtonText     (TRANS ("Save to device"));
    autosaveToggle.setButtonText (TRANS ("Autosave"));
    saveButton.setTooltip   (TRANS ("Write your pending changes to the device."));
    reloadButton.setTooltip (TRANS ("Reload every setting from the device, dropping any unsaved changes."));
    saveButton.getProperties().set   ("primary", true);   // Fred's primary (near-white) Save button
    reloadButton.getProperties().set ("ghost",   true);   // Fred's Revert / In sync text link
    contributeBtn.setButtonText  (TRANS ("Contribute..."));
    advancedBtn.setButtonText    (TRANS ("Advanced..."));
    diagnoseBtn.setButtonText    (TRANS ("Diagnose..."));

    // One "Preset" menu: ROLI's built-in presets (Seaboard) and the user's own saved presets in
    // one list, plus Save / Import / Export - the way ROLI Dashboard presents presets.
    addChildComponent (presetBox);   // the model (list + apply logic); the visible control is presetBar
    presetBox.setTextWhenNothingSelected (TRANS ("Preset..."));
    presetBox.onChange = [this]
    {
        const int id = presetBox.getSelectedId();
        if (id <= 0) { updatePresetBar(); return; }

        if (id >= 1 && id < kUserPresetBase)
            applyBlockPreset (presetBox.getText());
        else if (id >= kUserPresetBase && id < kPresetSaveAs)
        {
            const size_t idx = (size_t) (id - kUserPresetBase);
            if (idx < userPresetFiles.size())
                applyUserPreset (userPresetFiles[idx]);
        }
        else   // action items: run, then put the selection back on the current preset
        {
            if (id == kPresetSaveAs) saveUserPresetAs();
            else if (id == kPresetImport) loadPreset();
            else if (id == kPresetExport) savePreset();
            else if (id == kPresetReveal) { auto d = presetDir(); d.createDirectory(); d.revealToUser(); }
            presetBox.setSelectedId (lastRealPresetId, juce::dontSendNotification);
            updatePresetBar();
            return;
        }

        lastRealPresetId = id;   // a real preset is now loaded; the bar shows its name
        updatePresetBar();
    };

    addChildComponent (presetBar);   // Fred's .pbar, over presetBox; the arrows step, the name opens the list
    presetBar.setTooltip (TRANS ("Presets: step through them with the arrows, or click the name to pick one."));
    presetBar.onPrev = [this] { stepPreset (-1); };
    presetBar.onNext = [this] { stepPreset (+1); };
    presetBar.onOpen = [this] { presetBox.showPopup(); };
    saveButton.setEnabled (false);

    addChildComponent (transportLabel);   // connection type lives in the DeviceMenu callout now
    transportLabel.setText (TRANS ("Connection Type:"), juce::dontSendNotification);
    transportLabel.setJustificationType (juce::Justification::centredRight);
    addChildComponent (transportBox);     // model only; the pill's menu drives it
    transportBox.addItem (TRANS ("Auto"), 1);
    transportBox.addItem (TRANS ("USB"),  2);
    transportBox.addItem (TRANS ("BLE"),  3);
    transportBox.setSelectedId (1, juce::dontSendNotification);
    transportBox.onChange = [this]
    {
        const auto t = transportBox.getSelectedId() == 2 ? seaprobe::Transport::Usb
                     : transportBox.getSelectedId() == 3 ? seaprobe::Transport::Ble
                                                         : seaprobe::Transport::Auto;
        connect (t);
    };

    addAndMakeVisible (blockLabel);
    blockLabel.setText (TRANS ("ROLI device:"), juce::dontSendNotification);
    blockLabel.setJustificationType (juce::Justification::centredRight);
    addChildComponent (blockBox);   // selection model only; the visible control is the pill below
    blockBox.onChange = [this] { onDeviceBoxChanged(); };

    // Fred's device switcher: a pill in the dashboard tile that opens the rich DeviceMenu callout
    // (device list + connection type). blockBox stays as the hidden selection model behind it.
    addChildComponent (deviceMenuBtn);
    deviceMenuBtn.setTooltip (TRANS ("The connected ROLI device. Click to switch devices or change the connection type."));
    deviceMenuBtn.onClick = [this] { showDeviceMenu(); };

    addAndMakeVisible (contributeBtn);
    contributeBtn.onClick = [this] { contribute(); };
    addAndMakeVisible (advancedBtn);
    advancedBtn.onClick = [this]
    {
        juce::PopupMenu m;
        m.addItem (6, "Diagnose connection...");
        m.addItem (1, "Capture MIDI...");            // capture + decode: config changes, keepalives, notes, topology
        m.addItem (8, "Help add device (auto-explore)...");  // one-click device->host probe + submit
        m.addItem (2, "Active probe...");
        m.addItem (5, "Download firmware for archiving...");   // always enabled; explains if unmapped
        m.addItem (15, "Download ALL firmware (archive sweep)...");   // every confirmed build -> per-device folders
        m.addItem (12, "Archive my ROLI downloads (apps + firmware)...");  // reads Connect's cache; download-only
        m.addSeparator();
        m.addItem (3, "Factory reset (presets only)...", block != nullptr);  // Blocks only; confirm dialog follows
        m.addItem (14, "Flash firmware (advanced)...", block != nullptr);     // Blocks only; guided, ACK-gated, confirms first
        m.addItem (16, "Recover Seaboard GRAND (microSD)...");                // GRAND-only onboard-Linux restore; guided, download+verify, hands off the write
        m.addSeparator();
        juce::PopupMenu airwave;                               // documentation/research; talks to no ROLI device
        airwave.addItem (9,  "About Airwave (documentation)...");
        airwave.addItem (10, "Airwave CC tester (emulator)...");   // sends CC21-31 for DAW mapping, no hardware
        m.addSubMenu ("Airwave (experimental)", airwave);
        m.addItem (11, "BLOCKS app inspector (experimental)...");   // read a .littlefoot app; preview only for now
        m.addItem (13, "New device art (preview)", true, deviceArtV2);   // phase-1 toggle: designer SVG kit vs drawn art
        m.addSeparator();
        m.addItem (4, "How you can help...");
        m.addItem (17, "Donate to GRAB...");         // voluntary donation; opens the demix.me donate page in the browser
        // advancedBtn is a hidden, zero-size logic owner on the bento pages (it's reached through the
        // Tools menu), and a popup anchored to a zero-size component never shows. Anchor to the visible
        // Tools icon in that case.
        juce::Component* anchor = advancedBtn.getWidth() > 0 ? static_cast<juce::Component*> (&advancedBtn)
                                                             : static_cast<juce::Component*> (&toolsIconBtn);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor),
            [this] (int r)
            {
                if      (r == 1) openCaptureWindow();
                else if (r == 2) openDialog (new ProbePanel(),  "Active probe");
                else if (r == 3) factoryReset();
                else if (r == 4) showHelpWanted();
                else if (r == 17)   // Donate: open the demix.me donate page (Stripe-backed) in the browser.
                {                   // GRAB stays free - this is voluntary; no licence, no key, nothing comes back to the app.
                    juce::PropertiesFile::Options po; po.millisecondsBeforeSaving = 0;
                    juce::PropertiesFile props (grab::dataDir().getChildFile ("settings.properties"), po);
                    // Overridable via settings.properties ("donateUrl"); default is the demix.me donate page.
                    // ?src=grab lets demix.me attribute GRAB donations in their Stripe webhook.
                    const auto url = props.getValue ("donateUrl", "https://www.demix.me/donate?src=grab");
                    juce::URL (url).launchInDefaultBrowser();
                }
                else if (r == 5) downloadFirmware();
                else if (r == 15) downloadAllFirmware();
                else if (r == 14) openDialog (new FlashPanel (block, roliProductName(), (int) writeTargets().size()), "Flash firmware");
                else if (r == 16) openDialog (new GrandRecoveryPanel (roliProductName()), "Recover Seaboard GRAND");
                else if (r == 12) openDialog (new RoliArchivePanel (roliProductName()), "Archive my ROLI downloads");
                else if (r == 6) openDialog (new DiagnosePanel(), "Diagnose connection");
                else if (r == 8) launchAutoExplore();
                else if (r == 9) openDialog (new AirwavePanel(), "Airwave & gesture control (experimental)");
                else if (r == 10) openDialog (new AirwaveTesterPanel(), "Airwave CC tester (experimental)");
                else if (r == 11)
                {
                    auto* p = new AppInspectorPanel();
                    p->setDeviceLoader ([this] { return appLoadTargetName(); },
                                        [this] (const juce::String& s, const juce::Array<juce::File>& sp) { return loadAppToDevice (s, sp); });
                    p->setUseDeviceArtV2 (deviceArtV2);
                    openDialog (p, "BLOCKS app inspector (experimental)");
                }
                else if (r == 13)   // toggle device art V2 (persisted), apply to the keybed view live
                {
                    deviceArtV2 = ! deviceArtV2;
                    juce::PropertiesFile::Options po; po.millisecondsBeforeSaving = 0;
                    juce::PropertiesFile props (grab::dataDir().getChildFile ("settings.properties"), po);
                    props.setValue ("deviceArtV2", deviceArtV2);
                    keyboardView.setUseDeviceArtV2 (deviceArtV2);
                    resized();   // the art's aspect may differ (e.g. GRAND gains its surround), so re-size the keyboard
                }
            });
    };

    addAndMakeVisible (viewport);
    viewport.setViewedComponent (&rowHolder, false);
    viewport.setScrollBarsShown (true, false);

    addAndMakeVisible (footer);
    footer.setVersion (GRAB_VERSION);
    checkForUpdate();   // ask GitHub for the latest release; lights up the footer if newer
    addChildComponent (keyboardView);   // shown only for keyboard devices
    keyboardView.setTooltip (TRANS ("The connected device. Click it to open Live keys and watch your playing in real time."));
    keyboardView.onTileClicked = [this] (juce::uint64 uid) { selectBlockByUid (uid); }; // Dashboard-style click-to-select
    keyboardView.onDeviceClicked = [this] { enterLiveKeys (! liveKeys); };   // click the device -> Live keys
    addChildComponent (liveStrip);
    addChildComponent (liveKeysLabel);
    liveKeysLabel.setText ("Live keys", juce::dontSendNotification);
    liveKeysLabel.setFont (grab::theme::type::font (grab::theme::type::Role::title));
    addChildComponent (backToSettingsBtn);
    backToSettingsBtn.onClick = [this] { enterLiveKeys (false); };
    addChildComponent (viewToggle);   // drawing-tile Device drawing | Keystroke map switch
    viewToggle.setTooltip (TRANS ("Switch the top-left view between the device drawing and the live keystroke map."));
    viewToggle.onChange = [this] (int i) { setDrawingView (i == 1); };
    addChildComponent (keystrokeMap);
    keystrokeMap.setCompact (true);
    keystrokeMap.setTooltip (TRANS ("Live keystroke map: where and how hard you play. Click to open the full Live keys view."));
    keystrokeMap.onClick = [this] { enterLiveKeys (! liveKeys); };   // clicking the map opens Live keys too
    {   // restore the device-art V2 preference (Advanced -> New device art)
        juce::PropertiesFile::Options po; po.millisecondsBeforeSaving = 0;
        juce::PropertiesFile props (grab::dataDir().getChildFile ("settings.properties"), po);
        deviceArtV2 = props.getBoolValue ("deviceArtV2", true);   // Fred's SVG kit is the default art now
        keyboardView.setUseDeviceArtV2 (deviceArtV2);
    }

    addChildComponent (busyLabel);      // shown only while a factory reset reboots the device
    busyLabel.setJustificationType (juce::Justification::centred);
    busyLabel.setColour (juce::Label::textColourId, grab::theme::textSecondary);
    busyLabel.setFont (juce::Font (juce::FontOptions (18.0f)));

    setSize (920, 910);   // tall enough for the RISE page + the keyboard graphic
    setWantsKeyboardFocus (true);   // so the secret RISE-preview shortcut reaches keyPressed
    // Grab focus once the window is on screen, so the shortcut works without clicking first.
    juce::Component::SafePointer<MainComponent> sp (this);
    // No longer pops the "how you can help" dialog on launch (it's reachable any time from
    // Advanced > How you can help); just take keyboard focus so shortcuts work without a click.
    juce::MessageManager::callAsync ([sp] { if (sp != nullptr) sp->grabKeyboardFocus(); });

    // Logs go to a stable per-user dir (same base as settings.properties), not the
    // current working directory — a Finder/Explorer-launched app has an unpredictable
    // CWD (e.g. "/" on macOS) where it can't write. Windows: %APPDATA%\GRAB\logs;
    // macOS: ~/Library/Application Support/GRAB/logs; Linux: ~/.config/GRAB/logs.
    const auto logFile = grab::dataDir()
                             .getChildFile ("logs")
                             .getChildFile ("GRAB-"
                                 + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".log");
    logger = std::make_unique<seaprobe::RawLogger> (logFile);
    logger->line ("GRAB log: " + logFile.getFullPathName());
    logFolder = logFile.getParentDirectory();

    connect (seaprobe::Transport::Auto);

    // Re-scan when the MIDI device list changes. Previously this only picked up a RISE; now,
    // when nothing is connected, any ROLI device appearing (plugged in, paired, or freed by
    // another app) triggers a (re-)connect using the current Connection Type - so "Auto" keeps
    // watching instead of giving up after launch. A live session or dev preview is left alone.
    deviceList = juce::MidiDeviceListConnection::make ([this]
    {
        // Keep the device switcher current as keyboards are plugged in / powered off (a RISE
        // appearing while on BLOCKS, or vice versa) - this only updates the list, never the session.
        refreshDeviceBox();

        // Already connected: leave the live session alone UNLESS a port we're using has vanished
        // (the device was unplugged or powered off). The stock library can be slow to drop the
        // block then, leaving a stale keybed on screen, so reconnect to rebuild the topology - that
        // clears the gone device. (Physically separating two BLE Seaboards does NOT drop a port, so
        // this never fires for a DNA separate - that's handled by the link tracker.)
        if (source != nullptr)
        {
            if (detector != nullptr)
            {
                const auto avail = juce::MidiInput::getAvailableDevices();
                for (auto& p : detector->getSelectedPairs())
                {
                    bool present = false;
                    for (auto& a : avail) if (a.identifier == p.input.identifier) { present = true; break; }
                    if (! present) { connect (requestedTransport); return; }
                }
            }
            return;
        }

        // Otherwise only (re-)scan when fully idle.
        if (block != nullptr || rise2Page != nullptr || ! simConfig.empty() || grandPreview)
            return;
        auto looksRoli = [] (const juce::MidiDeviceInfo& d)
        {
            return d.identifier.containsIgnoreCase ("vid_2af4")
                || d.name.containsIgnoreCase ("roli")     || d.name.containsIgnoreCase ("seaboard")
                || d.name.containsIgnoreCase ("rise")     || d.name.containsIgnoreCase ("grand")
                || d.name.containsIgnoreCase ("piano")    || d.name.containsIgnoreCase ("lumi")
                || d.name.containsIgnoreCase ("lightpad") || d.name.containsIgnoreCase ("airwave")
                || d.name.containsIgnoreCase ("block")
                || d.identifier.containsIgnoreCase ("seaboardblock") || d.identifier.containsIgnoreCase ("pianofortynine");
        };
        for (auto& d : juce::MidiInput::getAvailableDevices())
            if (looksRoli (d)) { connect (requestedTransport); return; }
    });
}

MainComponent::~MainComponent()
{
    stopTimer();
    liveWriter.cancel();
    setTouchListening ({});   // remove touch listeners while the blocks are still alive
    setListeningBlock (nullptr);
    if (source != nullptr)
    {
        source->removeListener (this);
        source->setActive (false);
    }
}

void MainComponent::connect (seaprobe::Transport transport)
{
    requestedTransport = transport;
    simConfig.clear();        // leave any dev preview
    grandPreview = false;

    if (liveKeys)             // a reconnect while playing drops back to the settings view
    {
        liveKeys = false;
        viewport.setVisible (true);
        liveStrip.setVisible (false);
        liveKeysLabel.setVisible (false);
        backToSettingsBtn.setVisible (false);
    }

    // Tear down any existing session.
    stopTimer();
    liveWriter.cancel();
    dirtyWrites.clear();
    setListeningBlock (nullptr);
    setTouchListening ({});   // drop touch listeners before the source (and its blocks) go away
    if (source != nullptr)
    {
        source->removeListener (this);
        source->setActive (false);
        source.reset();
    }
    detector.reset();
    rise2Page.reset();
    setBlocksControlsVisible (true);
    keyboardView.setVisible (false);   // re-shown below for a keyboard device
    block = nullptr;
    selectedBlockUid = 0;
    currentRiseId = {};         // cleared here; set again if this connect shows a RISE/GRAND
    deviceEntries.clear();
    deviceInfo.clear();         // blank the shared bar until a device reports in
    learnedForType = {};
    learnedNames.clear();
    blockOrder.clear();
    blockBox.clear (juce::dontSendNotification);
    rows.clear();
    sensGraph.reset();
    sectionHeaders.clear();
    layoutOrder.clear();
    rowHolder.removeAllChildren();
    deviceValues.clear();
    pendingValues.clear();
    dirtyWrites.clear();
    liveWriter.cancel();
    configRequested = false;
    rowsBuilt = false;
    deviceSeen = false;
    connectTimeoutShown = false;
    sourceActiveAtMs = 0.0;
    saveButton.setEnabled (false);

    setStatus ("Scanning (" + juce::String (seaprobe::transportName (transport)) + ")...");

    detector = std::make_unique<seaprobe::LoggingDeviceDetector> (*logger, transport);

    // Decide which device to show. By default BLOCKS wins when present (its topology handles the
    // keyboard + multi-block), and a RISE/GRAND is shown only when no BLOCKS are found. The device
    // switcher can override this: Prefer::rise forces the RISE page even with a BLOCKS present.
    const bool haveBlocks = ! detector->getSelectedPairs().empty();
    const bool riseHere   = Rise2Component::isConnected();
    const bool goRise      = riseHere && (preferredKind == Prefer::rise || ! haveBlocks);

    if (goRise)
    {
        // Target the preferred RISE/GRAND output port if the switcher asked for one; else the first.
        juce::MidiDeviceInfo chosen;
        for (auto& d : juce::MidiOutput::getAvailableDevices())
            if (rise2::isRisePort (d.name))
            {
                if (d.identifier == preferredRiseId) { chosen = d; break; }
                if (chosen.identifier.isEmpty()) chosen = d;
            }
        const juce::String riseName = chosen.name.isNotEmpty() ? chosen.name : juce::String ("Seaboard RISE");
        currentRiseId = chosen.identifier;
        const bool isGrand = rise2::isGrandName (riseName);

        setTransient (riseName + " found.", true);
        rise2Page = std::make_unique<Rise2Component> (*logger, chosen.identifier);
        addAndMakeVisible (*rise2Page);
        setBlocksControlsVisible (false);

        // The RISE/GRAND page feeds the same shared bar + status line as the BLOCKS page.
        rise2Page->onDeviceInfo = [this] (juce::String name, juce::String fw, float batt, juce::String transport)
        { deviceInfo.setInfo (name, fw, batt, transport); };
        rise2Page->onStatus = [this] (juce::String s) { setStatus (s); };

        const auto kr = riseKeyRange (riseName);
        keyboardView.setKeyboardRange (kr.first, kr.second);   // exact board (e.g. RISE 2 = 49 keys, C2..C6)
        keyboardView.setFamily (isGrand ? KeyboardView::Family::grand : KeyboardView::Family::rise);
        keyboardView.setBlocks (1);   // a RISE/GRAND is a single keybed (no DNA chaining)
        keyboardView.setChord ({});   // RISE/GRAND have no Chord mode - clear any Seaboard ghosts
        keyboardView.setVisible (true);

        // Size the GRAND keyboard from its reported key count (Studio 37 / Stage 61 / 88): the port
        // name carries no size, so the name-based guess defaults to 5 octaves. keyCount is exact.
        rise2Page->onKeyCount = [this] (int keyCount)
        {
            keyboardView.setKeyboardRange (lowNoteForKeyCount (keyCount), keyCount);   // exact GRAND size
            updateLiveStripRange();   // keep the keystroke map / Live-keys strip the same width
            resized();
        };

        // Live touch rings from the RISE/GRAND's performance MIDI (they have no BLOCKS touch surface).
        keyboardView.startTouchDisplay();
        updateLiveStripRange();   // match the strips to this RISE/GRAND's keybed from the start
        rise2Page->onTouch = [this] (int chan, int note, float pressure, float bend, float slide, float strike, bool end)
        {
            // The keybed is C-rooted and may be a partial octave (49-key boards), so KeyboardView maps
            // the note to the true key centre - rings land exactly on the pressed key (bend nudges x
            // for Glide). y comes from Slide (vertical finger position): slide 0..1 up the key maps to
            // y 1..0 (the drawn keybed has y=0 at the top). GRAND is 4D (no Slide), so it stays centred.
            // Glide: a Seaboard's pitch bend maps 1 semitone per key, so the finger has moved
            // bend * pitchBendRange keys - scale the ring's x by the device's real range (usually 48),
            // not a fixed 2 (which made a big glide look almost stationary vs Dashboard).
            const float x = keyboardView.legacyNoteToX (note, bend * (float) rise2Page->pitchBendRange());
            const float y = 1.0f - juce::jlimit (0.0f, 1.0f, slide);
            // Tile 0 is the single RISE/GRAND keybed (not a DNA block).
            keyboardView.setTouch (0, chan, x, y, pressure, strike, end);   // setTouch is thread-safe

            // Also feed the drawing-tile keystroke map and the big Live-keys strip (they map a MIDI
            // note to the drawn key layout; bend shows as the ring's glide). chan is a stable finger id.
            keystrokeMap.setTouch (chan, keystrokeMap.nxForNote (note), y, pressure, strike, bend, end);
            liveStrip.setTouch    (chan, liveStrip.nxForNote (note),    y, pressure, strike, bend, end);
        };

        // Mirror the RISE's touch faders + XY pad onto the device graphic (the SVG's own panel layers),
        // from the same live-CC source the editable FaderPanel uses. GRAND never fires this (no faders).
        rise2Page->onPanel = [this] (float l, float m, float r, float x, float y)
        {
            keyboardView.setRisePanel (l, m, r, x, y);
        };

        rebuildRiseDeviceEntries();   // list this + any other RISE/GRAND, and a "Blocks" switch entry
        resized();
        return;
    }

    if (! haveBlocks)
    {
        setStatus ("No " + juce::String (seaprobe::transportName (transport)) + " Seaboard found. "
                   "Check the cable / Bluetooth, and that ROLI Dashboard isn't holding the port - "
                   "click 'Diagnose...' for help.");
        return;
    }

    setStatus ("Connecting over " + detector->getActiveTransport() + " to '"
               + detector->getSelectedPairs().front().input.name + "'...");
    source = std::make_unique<roli::PhysicalTopologySource> (*detector);
    source->addListener (this);
    source->setActive (true);
    sourceActiveAtMs = juce::Time::getMillisecondCounterHiRes(); // start the connect timeout
    startTimer (250);
}

void MainComponent::setBlocksControlsVisible (bool visible)
{
    // Note: blockLabel/blockBox (the "ROLI device:" switcher) are NOT here - they're shown in both
    // BLOCKS and RISE modes and their visibility is driven by fillDeviceBox() (hidden for one device).
    for (auto* c : std::initializer_list<juce::Component*> { &reloadButton, &saveButton, &autosaveToggle,
                                                            &presetBar, &contributeBtn, &liveViewBtn, &readIconBtn,
                                                            &toolsIconBtn, &viewport })
        c->setVisible (visible);
}

void MainComponent::setStatus (const juce::String& s)
{
    ++statusGen;   // cancel any pending auto-clear from a previous transient
    statusLabel.setText (s, juce::dontSendNotification);
    footer.setStatus (s);   // shown in the footer (Fred's layout), not the control tile
}

// A status message that fades back to idle on its own (so "Reading..." / "Saved" never stick). The
// generation guard means only the newest message's timer actually clears the label.
void MainComponent::setTransient (const juce::String& s, bool autoClear)
{
    const int gen = ++statusGen;
    statusLabel.setText (s, juce::dontSendNotification);
    footer.setStatus (s);
    if (autoClear)
        juce::Timer::callAfterDelay (2600, [this, gen, safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr && statusGen == gen)
            {
                statusLabel.setText ({}, juce::dontSendNotification);
                footer.setStatus ({});
            }
        });
}

// Fill the shared DeviceInfoBar from the connected BLOCKS device (battery icon + %, name, fw,
// transport, and a faint item-count suffix). The RISE/GRAND page feeds the same bar via onDeviceInfo.
void MainComponent::updateDeviceInfo()
{
    if (block == nullptr)
    {
        deviceInfo.clear();
        return;
    }
    const int items = (int) rows.size();
    deviceInfo.setInfo (block->serialNumber,
                        block->versionNumber,
                        juce::jlimit (0.0f, 1.0f, block->getBatteryLevel()),
                        detector != nullptr ? detector->getActiveTransport() : juce::String(),
                        items > 0 ? juce::String (items) + " settings" : juce::String());
}

void MainComponent::topologyChanged()
{
    if (source == nullptr)
        return;

    const auto topo = source->getCurrentTopology();

    if (topo.blocks.isEmpty())
    {
        setListeningBlock (nullptr);
        block = nullptr;
        selectedBlockUid = 0;
        blockOrder.clear();
        clusterMembers.clear();
        setTouchListening ({});   // device gone: stop the live rings
        deviceEntries.clear();
        deviceInfo.clear();        // device gone: blank the shared info bar
        blockBox.clear (juce::dontSendNotification);
        blockLabel.setVisible (false);
        blockBox.setVisible (false);
        deviceMenuBtn.setVisible (false);
        rowsBuilt = false;
        configRequested = false;
        rows.clear();
        sensGraph.reset();
        sectionHeaders.clear();
        layoutOrder.clear();
        rowHolder.removeAllChildren();
        pendingValues.clear();
        dirtyWrites.clear();
        liveWriter.cancel();
        saveButton.setEnabled (false);

        // A factory reset drops the device off the bus while it reboots — that's expected, not a
        // disconnect. Keep the "Resetting..." overlay/status until it comes back (or ~30s passes).
        const bool rebooting = resettingSinceMs > 0.0
                            && juce::Time::getMillisecondCounterHiRes() - resettingSinceMs < 30000.0;
        if (rebooting)
        {
            busyLabel.setVisible (true);
            busyLabel.toFront (false);
            setStatus (grab::u8 ("Resetting - please wait for the device to reboot..."));
        }
        else
        {
            resettingSinceMs = 0.0;
            busyLabel.setVisible (false);
            if (deviceSeen)
                setStatus ("Seaboard disconnected.");
            // else: we never got a device on this connection — keep the "Connecting…"
            // status; checkConnectTimeout() will give specific guidance if it stays empty.
        }
        return;
    }

    updateBlockList (topo);
}

void MainComponent::updateBlockList (const roli::BlockTopology& topo)
{
    blockOrder.clear();
    clusterMembers.clear();
    deviceEntries.clear();

    // Group DNA-chained, same-type blocks under one logical device: they share one config
    // (edit one, the chain mirrors it), exactly like ROLI Dashboard. A block connected only
    // via its magnetic port reports isMasterBlock()==false and getConnectedMasterUID()==<the
    // USB master>, so grouping by (master uid, type) collapses a homogeneous chain into one
    // entry and leaves two separate USB cables (two masters) as two entries. Mixed-type
    // chains stay separate too (a Lightpad on the same master is configured on its own).
    struct Group { roli::Block::UID master; roli::Block::Type type; std::vector<roli::Block::Ptr> members; };
    std::vector<Group> groups;
    for (auto& b : topo.blocks)
    {
        const auto m = b->isMasterBlock() ? b->uid : b->getConnectedMasterUID();
        Group* g = nullptr;
        for (auto& c : groups)
            if (c.master == m && c.type == b->getType()) { g = &c; break; }
        if (g == nullptr) { groups.push_back ({ m, b->getType(), {} }); g = &groups.back(); }
        g->members.push_back (b);
    }

    int selectId = 0;
    roli::Block::UID newSelected = 0;
    for (int i = 0; i < (int) groups.size(); ++i)
    {
        auto& g = groups[(size_t) i];
        // left-to-right within the chain, so the keyboard halves draw in physical order
        std::sort (g.members.begin(), g.members.end(), [] (const roli::Block::Ptr& a, const roli::Block::Ptr& b)
                   { return a->getBlockAreaWithinLayout().x < b->getBlockAreaWithinLayout().x; });

        // Representative we read/display from: the USB master if present, else the left-most.
        roli::Block::Ptr rep = g.members.front();
        for (auto& mb : g.members) if (mb->isMasterBlock()) { rep = mb; break; }

        std::vector<roli::Block::UID> uids;
        for (auto& mb : g.members) uids.push_back (mb->uid);
        clusterMembers[rep->uid] = uids;
        blockOrder.push_back (rep->uid);

        juce::String label = rep->getDeviceDescription();
        if (g.members.size() > 1)
            label += "  x" + juce::String ((int) g.members.size()) + " (chained)";
        label += "  " + rep->serialNumber;

        DeviceEntry e;
        e.kind   = DeviceEntry::Kind::blocksCluster;
        e.repUid = rep->uid;
        e.label  = label;
        deviceEntries.push_back (e);   // combo id i+1; BLOCKS clusters stay first, so blockOrder[i] maps

        // Keep the selection if the previously-selected uid is any member of this group.
        for (auto& mb : g.members)
            if (mb->uid == selectedBlockUid) { selectId = i + 1; newSelected = rep->uid; }
    }

    if (selectId == 0) // first time, or previously-selected block is gone
    {
        selectId = 1;
        newSelected = blockOrder.empty() ? 0 : blockOrder.front();
    }
    selectedBlockUid = newSelected;

    appendRiseDeviceEntries();        // also offer any connected RISE/GRAND as switch targets
    fillDeviceBox (selectId);         // mirror deviceEntries into the combo (BLOCKS cluster selected)

    const bool blockChanged = (block == nullptr) || (block->uid != selectedBlockUid);
    block = topo.getBlockWithUID (selectedBlockUid);
    setListeningBlock (block); // live config updates for the selected block
    deviceSeen = true;             // a real BLOCKS device responded; disarm the connect timeout
    connectTimeoutShown = false;

    updateKeyboardForBlock(); // joined keywave for a Seaboard (chain draws side-by-side)

    // Count distinct devices (a dual-homed device appears on both transports with the same uid).
    std::vector<juce::uint64> uniqueUids;
    for (auto& b : topo.blocks)
        if (b != nullptr && std::find (uniqueUids.begin(), uniqueUids.end(), (juce::uint64) b->uid) == uniqueUids.end())
            uniqueUids.push_back ((juce::uint64) b->uid);
    const int blockCount = (int) uniqueUids.size();
    const int dnaLinks   = detector != nullptr ? (int) detector->getDnaLinks().size() : 0;

    const bool unseen = blockCount == 1 && detector != nullptr && detector->hasUnseenDnaNeighbour();

    // Persistent device state (serial / fw / battery icon+% / transport) lives in the shared bar now.
    updateDeviceInfo();
    // The status line carries only the transient connect confirmation (block/DNA count + the
    // actionable "unseen neighbour" hint), and fades out on its own. The "unseen" hint stays put.
    const juce::String connected = "Connected (" + (detector != nullptr ? detector->getActiveTransport() : juce::String())
               + "): " + juce::String (blockCount) + " block(s)"
               + (blockCount > 1 ? ", " + juce::String (dnaLinks) + " DNA link(s)" : juce::String());
    if (unseen)
        setStatus (connected + grab::u8 ("   -   DNA-linked block visible over Bluetooth - switch to Auto to see it"));
    else
        setTransient (connected, true);

    // Diagnostic: log what the SDK reports about the physical arrangement, so we can see whether DNA
    // join/separate is detectable (does connections[] change? do block positions become adjacent?).
    if (logger != nullptr)
    {
        logger->line ("TOPOLOGY: " + juce::String (topo.blocks.size()) + " block(s), "
                      + juce::String (topo.connections.size()) + " connection(s)");
        for (auto& b : topo.blocks)
            if (b != nullptr)
            {
                const auto a = b->getBlockAreaWithinLayout();
                logger->line ("  block " + b->serialNumber
                              + "  master=" + juce::String (b->isMasterBlock() ? "yes" : "no")
                              + "  area=(" + juce::String (a.x) + "," + juce::String (a.y) + " "
                              + juce::String (a.width) + "x" + juce::String (a.height) + ")"
                              + "  rot=" + juce::String (b->getRotation()));
            }
        for (auto& c : topo.connections)
            logger->line ("  connection: " + juce::String ((juce::int64) c.device1)
                          + " <-> " + juce::String ((juce::int64) c.device2));
    }

    if (block != nullptr)
    {
        const auto type = juce::String (grab::blockTypeName (block->getType()));
        if (learnedForType != type)
            fetchNames ("BLOCKS", type); // self-learn: pull names for this device type
    }

    if (block != nullptr && (blockChanged || ! configRequested))
        requestConfig();
}

//==============================================================================
// Unified "ROLI device:" switcher. deviceEntries is the single source of truth for the combo;
// fillDeviceBox mirrors it. Switching to another connected device re-binds live (connect() for a
// cross-type change, selectBlock within the live BLOCKS topology) - no power-cycle, no restart.

bool MainComponent::anyBlocksPortPresent() const
{
    // A ROLI port that is NOT a RISE/GRAND and not the input-only Airwave: a Seaboard Block,
    // Lightpad, ROLI Piano or Piano M / LUMI - i.e. something the BLOCKS page can drive.
    auto roliBlocks = [] (const juce::MidiDeviceInfo& d)
    {
        if (rise2::isRisePort (d.name))             return false;   // RISE/GRAND get their own entries
        if (d.name.containsIgnoreCase ("airwave"))  return false;   // input-only, nothing to configure
        return d.name.containsIgnoreCase ("seaboard") || d.name.containsIgnoreCase ("block")
            || d.name.containsIgnoreCase ("lightpad") || d.name.containsIgnoreCase ("piano")
            || d.name.containsIgnoreCase ("lumi")     || d.name.containsIgnoreCase ("roli")
            || d.identifier.containsIgnoreCase ("seaboardblock")
            || d.identifier.containsIgnoreCase ("pianofortynine");
    };
    for (auto& d : juce::MidiInput::getAvailableDevices())  if (roliBlocks (d)) return true;
    for (auto& d : juce::MidiOutput::getAvailableDevices()) if (roliBlocks (d)) return true;
    return false;
}

void MainComponent::appendRiseDeviceEntries()
{
    for (auto& d : juce::MidiOutput::getAvailableDevices())
        if (rise2::isRisePort (d.name))
        {
            DeviceEntry e;
            e.kind       = DeviceEntry::Kind::risePort;
            e.identifier = d.identifier;
            e.portName   = d.name;
            e.grand      = rise2::isGrandName (d.name);
            e.label      = d.name;
            deviceEntries.push_back (e);
        }
}

void MainComponent::rebuildRiseDeviceEntries()
{
    // RISE mode: list every RISE/GRAND port (one is the page we're showing) and, if a BLOCKS
    // device is also connected, one entry to switch back to it.
    deviceEntries.clear();
    appendRiseDeviceEntries();

    int selectId = 0;
    for (int i = 0; i < (int) deviceEntries.size(); ++i)
        if (deviceEntries[(size_t) i].identifier == currentRiseId) selectId = i + 1;
    if (selectId == 0 && ! deviceEntries.empty()) selectId = 1;

    if (anyBlocksPortPresent())
    {
        DeviceEntry e;
        e.kind  = DeviceEntry::Kind::blocksSwitch;
        e.label = grab::u8 ("Seaboard Block / Lightpad / Piano...");
        deviceEntries.push_back (e);
    }

    fillDeviceBox (selectId);
}

void MainComponent::fillDeviceBox (int selectId)
{
    blockBox.clear (juce::dontSendNotification);
    for (int i = 0; i < (int) deviceEntries.size(); ++i)
        blockBox.addItem (deviceEntries[(size_t) i].label, i + 1);
    blockBox.setSelectedId (selectId, juce::dontSendNotification);
    blockLabel.setVisible (false);
    blockBox.setVisible (false);   // model only; the pill is the visible switcher

    // The pill shows whenever a device is present - even one - so the connection type (now inside the
    // menu) is always reachable. It names the selected device with a chevron.
    const int sel = selectId - 1;
    const bool show = ! deviceEntries.empty();
    if (show && sel >= 0 && sel < (int) deviceEntries.size())
    {
        auto label = deviceEntries[(size_t) sel].label.upToFirstOccurrenceOf ("  ", false, false)
                                                      .upToFirstOccurrenceOf (" (", false, false).trim()
                                                      .replace ("BLOCK", "Block");   // ROLI brands "Block" proper-case (RISE/GRAND stay caps)
        deviceMenuBtn.setButtonText (label);   // the chevron is drawn by DeviceNameButton (no cluster suffix)
    }
    deviceMenuBtn.setVisible (show);
    resized();   // the pill's visibility affects the dashboard tile layout
}

// The device-art SVG filename for a Block type (same names KeyboardView's v2 art uses), or "".
static juce::String deviceArtFileForType (roli::Block::Type t)
{
    switch (t)
    {
        case roli::Block::seaboardBlock:         return "seaboard-block-24.svg";
        case roli::Block::lightPadBlock:
        case roli::Block::lightpadProBlock:      return "lightpad-block.svg";
        case roli::Block::liveBlock:             return "control-live.svg";
        case roli::Block::loopBlock:             return "control-loop.svg";
        case roli::Block::touchBlock:            return "control-touch.svg";
        case roli::Block::developerControlBlock: return "control-developer.svg";
        case roli::Block::lumiKeysBlock:         return "lumi-24.svg";
        case roli::Block::roliPiano49:           return "piano-49.svg";
        default:                                 return {};
    }
}

juce::Array<grab::DeviceMenu::Item> MainComponent::buildDeviceMenuItems() const
{
    juce::Array<grab::DeviceMenu::Item> out;
    const int selId = blockBox.getSelectedId();
    auto transport = detector != nullptr ? detector->getActiveTransport() : juce::String();
    if (transport == "BLE") transport = "Bluetooth";

    const auto topo = source != nullptr ? source->getCurrentTopology() : roli::BlockTopology();

    for (int i = 0; i < (int) deviceEntries.size(); ++i)
    {
        const auto& e = deviceEntries[(size_t) i];
        grab::DeviceMenu::Item it;
        it.id = i + 1;
        it.selected = (it.id == selId);

        switch (e.kind)
        {
            case DeviceEntry::Kind::blocksCluster:
            {
                auto b = topo.getBlockWithUID (e.repUid);
                if (b != nullptr)
                {
                    it.name = b->getDeviceDescription();
                    auto cm = clusterMembers.find (e.repUid);
                    if (cm != clusterMembers.end() && cm->second.size() > 1)
                        it.name += "  x" + juce::String ((int) cm->second.size());
                    it.artFile = deviceArtFileForType (b->getType());
                    juce::String meta = transport;
                    if (b->versionNumber.isNotEmpty())
                        meta += (meta.isNotEmpty() ? ", fw " : "fw ") + b->versionNumber;
                    it.meta = meta;
                }
                else { it.name = e.label; }
                break;
            }
            case DeviceEntry::Kind::risePort:
                it.name    = e.portName;
                it.meta    = (e.identifier == currentRiseId && currentRiseId.isNotEmpty()) ? transport : juce::String ("USB");
                it.artFile = e.grand ? "grand-stage-61.svg" : "rise-25.svg";
                break;

            case DeviceEntry::Kind::blocksSwitch:
                it.name    = e.label;
                it.artFile = "seaboard-block-24.svg";
                break;
        }
        out.add (it);
    }
    return out;
}

void MainComponent::showDeviceMenu()
{
    auto menu = std::make_unique<grab::DeviceMenu>();
    menu->onPick = [this] (int id) { blockBox.setSelectedId (id, juce::sendNotification); };
    menu->onTransport = [this] (int idx)
    {
        transportBox.setSelectedId (idx + 1, juce::sendNotification);   // 0 Auto / 1 USB / 2 BLE -> ids 1/2/3
    };
    menu->setContent (buildDeviceMenuItems(), transportBox.getSelectedId() - 1);
    menu->setSize (grab::DeviceMenu::width, menu->contentHeight());

    auto& box = juce::CallOutBox::launchAsynchronously (std::move (menu),
                                                        deviceMenuBtn.getScreenBounds(), nullptr);
    box.setArrowSize (0.0f);   // a plain rounded dropdown, not a pointer callout (Fred's design)
    box.setDismissalMouseClicksAreAlwaysConsumed (true);
}

void MainComponent::refreshDeviceBox()
{
    if (source != nullptr)
    {
        const auto topo = source->getCurrentTopology();
        if (! topo.blocks.isEmpty())
            updateBlockList (topo);        // rebuilds BLOCKS clusters + RISE entries + fills the box
    }
    else if (rise2Page != nullptr)
    {
        rebuildRiseDeviceEntries();
    }
}

void MainComponent::onDeviceBoxChanged()
{
    const int idx = blockBox.getSelectedId() - 1;
    if (idx < 0 || idx >= (int) deviceEntries.size())
        return;

    const auto e = deviceEntries[(size_t) idx];   // copy: a re-bind clears deviceEntries
    switch (e.kind)
    {
        case DeviceEntry::Kind::blocksCluster:
            selectBlock (e.repUid);                // within the live topology - no reconnect
            break;

        case DeviceEntry::Kind::risePort:
            if (rise2Page != nullptr && e.identifier == currentRiseId)
                break;                             // already showing this RISE/GRAND
            preferredKind   = Prefer::rise;
            preferredRiseId = e.identifier;
            juce::MessageManager::callAsync ([this] { connect (requestedTransport); });
            break;

        case DeviceEntry::Kind::blocksSwitch:
            preferredKind   = Prefer::blocks;
            preferredRiseId = {};
            juce::MessageManager::callAsync ([this] { connect (requestedTransport); });
            break;
    }
}

void MainComponent::updateLumiKeyboardColours()
{
    // Reads the current (edited) config values; the KeyboardView only uses them when it's showing
    // the LUMI/Piano family, so this is a no-op for other devices. Works for the dev preview too
    // (values live in pendingValues whether or not a real block is connected).
    const auto val = [this] (juce::uint32 id, int def)
    {
        auto it = pendingValues.find (id);
        return it != pendingValues.end() ? (int) it->second : def;
    };

    const int  scale      = val (22, 0);                       // Scale (0..18)
    const int  key        = val (27, 0);                       // Key / root (0..11)
    const auto globalC     = (juce::uint32) val (34, (int) 0xff00b0bb);  // Global Key Color (in-scale)
    const auto rootC       = (juce::uint32) val (35, (int) 0xffffffff);  // Root Key Color
    const int  activeMode = juce::jlimit (0, 3, val (20, 0));  // Active Mode (0..3)
    const int  schemeId   = 100 + 7 * activeMode;              // that mode's Color Scheme id
    const int  scheme     = val (schemeId, 1);                 // 0 Pro, 1 User, 2 Piano, 3 Stage, 4 Rainbow

    keyboardView.setColourScheme (scheme, scale, key, globalC, rootC, val (36, 100));  // id 36 = Brightness
}

// Chord-mode intervals (semitones above the played note) per ROLI's Chord config (id 24), in the
// device's option order (see ConfigOverrides::chordNames). Value 0 = Off = no ghost notes. Verified
// against ROLI Dashboard / a Seaboard Block (fixed shapes rooted on the played note, not diatonic).
static std::vector<int> chordIntervalsFor (int chord)
{
    switch (chord)
    {
        case 1:  return { 12 };             // Octave
        case 2:  return { 7 };              // Fifth
        case 3:  return { 4, 7 };           // Major
        case 4:  return { 3, 7 };           // minor
        case 5:  return { 5, 7 };           // Sus4
        case 6:  return { 2, 7 };           // Sus2
        case 7:  return { 4, 7, 10 };       // 7th
        case 8:  return { 4, 7, 11 };       // Major7
        case 9:  return { 3, 7, 10 };       // minor7
        case 10: return { 4, 7, 10, 14 };   // 9th
        case 11: return { 3, 7, 10, 14 };   // minor9
        case 12: return { 3, 6 };           // Diminished
        case 13: return { 4, 8 };           // Augmented
        case 14: return { 3, 6, 10 };       // m7b5
        default: return {};                 // 0 Off (or unknown)
    }
}

void MainComponent::pushChordGhosts()
{
    // Chord ghosts only make sense on the Seaboard Block (the one touch-ring family with a Chord
    // config), so clear them otherwise - a stale chord must never haunt another device's rings.
    const bool seaboard = block != nullptr && block->getType() == roli::Block::Type::seaboardBlock;
    if (! seaboard) { keyboardView.setChord ({}); return; }

    auto it = pendingValues.find (24);                                   // Chord (id 24): 0 = Off
    keyboardView.setChord (chordIntervalsFor (it != pendingValues.end() ? (int) it->second : 0));
}

// Map each block in the selected device's DNA group to a drawn tile, positioned by the SDK's
// shared-unit layout (getBlockAreaWithinLayout + rotation). However the user snaps the blocks,
// this reproduces the real X/Y arrangement — Seaboard keybed, Lightpad pad-grid, Control row, LUMI.
std::vector<KeyboardView::Tile> MainComponent::buildBlockTiles()
{
    std::vector<KeyboardView::Tile> out;
    if (source == nullptr || block == nullptr)
        return out;

    const auto topo = source->getCurrentTopology();

    // Draw EVERY connected block, like ROLI Dashboard. In Auto (USB+BLE) a device reachable on both
    // transports is reported twice with the SAME uid; dedup so it draws once. The selected block is
    // highlighted; tiles with no usable layout (not DNA-joined) get reflowed into a gapped row.
    std::vector<juce::uint64> seen;
    std::map<juce::uint64, juce::String> serialOf;
    for (auto& b : topo.blocks)
    {
        if (b == nullptr || std::find (seen.begin(), seen.end(), (juce::uint64) b->uid) != seen.end())
            continue;
        seen.push_back ((juce::uint64) b->uid);
        serialOf[(juce::uint64) b->uid] = b->serialNumber;

        KeyboardView::Tile t;
        t.uid      = (juce::uint64) b->uid;
        t.rotation = ((b->getRotation() % 4) + 4) % 4;

        // Default footprint per model (logical units, from roli_BlockModels.h), used if the SDK
        // reports a degenerate layout area.
        int dw = 2, dh = 2;
        switch (b->getType())
        {
            case roli::Block::Type::seaboardBlock:    t.family = KeyboardView::Family::block;    t.octaves = 2; dw = 6; dh = 3; break;
            case roli::Block::Type::lumiKeysBlock:    t.family = KeyboardView::Family::lumi;      t.octaves = 2; dw = 6; dh = 3; break;
            case roli::Block::Type::roliPiano49:      t.family = KeyboardView::Family::lumi;      t.octaves = 4; dw = 14; dh = 4; break;
            case roli::Block::Type::lightPadBlock:    t.family = KeyboardView::Family::lightpad;  t.grid = 15;   dw = 2; dh = 2; break;
            case roli::Block::Type::lightpadProBlock: t.family = KeyboardView::Family::lightpad;  t.grid = 15;   dw = 4; dh = 4; break;
            case roli::Block::Type::liveBlock:  t.family = KeyboardView::Family::control; t.control = KeyboardView::Control::live;  dw = 2; dh = 1; break;
            case roli::Block::Type::loopBlock:  t.family = KeyboardView::Family::control; t.control = KeyboardView::Control::loop;  dw = 2; dh = 1; break;
            case roli::Block::Type::touchBlock: t.family = KeyboardView::Family::control; t.control = KeyboardView::Control::touch; dw = 2; dh = 1; break;
            case roli::Block::Type::developerControlBlock: t.family = KeyboardView::Family::control; t.control = KeyboardView::Control::developer; dw = 2; dh = 1; break;
            default: continue;   // airwave / unknown: not drawn
        }

        const auto area = b->getBlockAreaWithinLayout();
        t.ux = (float) area.x;  t.uy = (float) area.y;
        t.uw = (float) (area.width  > 0 ? area.width  : dw);
        t.uh = (float) (area.height > 0 ? area.height : dh);
        out.push_back (t);
    }

    // The SDK only lays a cluster out when it sees the DNA link as a topology connection; otherwise
    // every block comes back at the origin and the tiles would stack on top of each other. Detect
    // that (any overlap) and fall back to a left-to-right row so a chain still draws as two bodies.
    bool overlap = false;
    for (size_t i = 0; i < out.size() && ! overlap; ++i)
        for (size_t j = i + 1; j < out.size() && ! overlap; ++j)
        {
            const auto& a = out[i]; const auto& c = out[j];
            overlap = a.ux < c.ux + c.uw && c.ux < a.ux + a.uw && a.uy < c.uy + c.uh && c.uy < a.uy + a.uh;
        }
    if (overlap && out.size() > 1)
    {
        // The stock library doesn't lay a cross-transport DNA cluster out, so lay it out ourselves,
        // using the links we stitched from the raw topology packets: DNA-joined neighbours draw
        // touching (gap 0), independent blocks keep a gap so they read as separate boards.
        const auto links = (detector != nullptr) ? detector->getDnaLinks()
                                                  : std::vector<std::pair<juce::String, juce::String>>{};
        auto linked = [&links] (const juce::String& a, const juce::String& b)
        {
            for (auto& l : links)
                if ((l.first == a && l.second == b) || (l.first == b && l.second == a)) return true;
            return false;
        };
        std::sort (out.begin(), out.end(), [] (const KeyboardView::Tile& a, const KeyboardView::Tile& b)
                   { return a.ux != b.ux ? a.ux < b.ux : a.uy != b.uy ? a.uy < b.uy : a.uid < b.uid; });
        float x = 0.0f;
        for (size_t i = 0; i < out.size(); ++i)
        {
            out[i].ux = x; out[i].uy = 0.0f; out[i].rotation = 0;
            x += out[i].uw;
            if (i + 1 < out.size())
                x += linked (serialOf[out[i].uid], serialOf[out[i + 1].uid]) ? 0.0f : 1.0f;
        }
    }

    return out;
}

void MainComponent::selectBlockByUid (juce::uint64 clickedUid)
{
    // The dropdown lists one entry per group (rep uid in blockOrder); a clicked tile may be any
    // member of a group. Find the group that owns the clicked block and drive the dropdown, which
    // fires its onChange -> selectBlock on the rep. Selecting the already-current group is a no-op.
    for (size_t i = 0; i < blockOrder.size(); ++i)
    {
        const auto rep = blockOrder[i];
        bool match = (rep == (roli::Block::UID) clickedUid);
        if (! match)
        {
            auto it = clusterMembers.find (rep);
            if (it != clusterMembers.end())
                for (auto m : it->second)
                    if (m == (roli::Block::UID) clickedUid) { match = true; break; }
        }
        if (match) { blockBox.setSelectedId ((int) i + 1, juce::sendNotification); return; }
    }
}

void MainComponent::updateKeyboardForBlock()
{
    const auto type  = block != nullptr ? block->getType() : roli::Block::Type::unknown;
    auto       tiles = buildBlockTiles();

    if (! tiles.empty())
    {
        keyboardView.setLayout (tiles);        // the real DNA arrangement, tiled by topology
        keyboardView.setVisible (true);

        // Highlight the selected device's block(s) within the arrangement (dims the rest, like Dashboard).
        std::vector<juce::uint64> selUids;
        auto cit = clusterMembers.find (selectedBlockUid);
        if (cit != clusterMembers.end()) for (auto m : cit->second) selUids.push_back ((juce::uint64) m);
        else                             selUids.push_back ((juce::uint64) selectedBlockUid);
        keyboardView.setSelected (selUids);

        // Listen for touches on every member; setTouchListening skips blocks with no touch surface
        // (control blocks, un-surfaced keybeds), so the arrangement still draws statically for those.
        std::vector<roli::Block::UID> members;
        for (auto& t : tiles) members.push_back ((roli::Block::UID) t.uid);
        setTouchListening (members);

        if (type == roli::Block::Type::lumiKeysBlock || type == roli::Block::Type::roliPiano49)
            updateLumiKeyboardColours();        // light any LUMI/Piano tile from its scale/colours
    }
    else
    {
        keyboardView.setVisible (false);
        setTouchListening ({});
    }

    pushChordGhosts();     // Seaboard/Lightpad: feed the active Chord mode to the touch-ring ghosts (clears otherwise)
    populatePresetBox();   // ROLI preset picker: shown + filled only for a Seaboard
}

void MainComponent::setTouchListening (const std::vector<roli::Block::UID>& members)
{
    for (auto& b : listenedBlocks)
        if (auto* ts = b->getTouchSurface())
            ts->removeListener (this);
    listenedBlocks.clear();

    std::map<roli::Block::UID, TouchGeom> geom;
    if (source != nullptr && ! members.empty())
    {
        const auto topo = source->getCurrentTopology();
        const int n = (int) members.size();
        for (int i = 0; i < n; ++i)
            if (auto b = topo.getBlockWithUID (members[(size_t) i]))
                if (auto* ts = b->getTouchSurface())
                {
                    ts->addListener (this);
                    listenedBlocks.push_back (b);   // keep the block (and its surface) alive
                    geom[b->uid] = { i, n, (float) juce::jmax (1, b->getWidth()), (float) juce::jmax (1, b->getHeight()),
                                     ((b->getRotation() % 4) + 4) % 4 };
                }
    }

    { const juce::ScopedLock sl (touchGeomLock); touchGeometry = std::move (geom); }

    if (listenedBlocks.empty()) keyboardView.stopTouchDisplay();
    else                        keyboardView.startTouchDisplay();
}

void MainComponent::touchChanged (roli::TouchSurface&, const roli::TouchSurface::Touch& t)
{
    TouchGeom g;
    {
        const juce::ScopedLock sl (touchGeomLock);
        auto it = touchGeometry.find (t.blockUID);
        if (it == touchGeometry.end())
            return;
        g = it->second;
    }

    // nx/ny are 0..1 within this block's own surface; the keyboard view places them on the block's
    // tile, so no cross-chain remap is needed any more (each block is its own positioned tile).
    const float nx = juce::jlimit (0.0f, 1.0f, t.x / g.w);
    const float ny = juce::jlimit (0.0f, 1.0f, t.y / g.h);
    const juce::uint64 id = t.blockUID ^ ((juce::uint64) (juce::uint32) t.index * 0x9E3779B97F4A7C15ULL);

    // Strike = how hard the finger hit, captured ONCE at contact and held for the note's life, so the
    // solid disc reflects only the initial impact (Press - the ring - tracks live z). The Seaboard
    // reports strike as the touch-start's zVelocity (initial contact velocity, already 0..1 - this is
    // exactly what ROLI's own stack stores as the strike pressure), not the instantaneous z, which is
    // still ramping at that instant. Fall back to z only if the device didn't send a velocity.
    const float z = juce::jlimit (0.0f, 1.0f, t.z);
    float strike;
    if (t.isTouchEnd)
    {
        blockTouchStrike.erase (id);
        strike = 0.0f;
    }
    else if (t.isTouchStart)
    {
        strike = juce::jlimit (0.0f, 1.0f, t.zVelocity > 0.0f ? t.zVelocity : z);
        blockTouchStrike[id] = strike;
    }
    else
    {
        auto s = blockTouchStrike.find (id);
        strike = s != blockTouchStrike.end() ? s->second : z;
    }

    // Glide = signed horizontal travel from where the finger landed (pitch bend direction/amount).
    const float startNx = juce::jlimit (0.0f, 1.0f, t.startX / g.w);
    const float glide    = juce::jlimit (-1.0f, 1.0f, nx - startNx);

    // Feed every live view: the device graphic, the drawing-tile keystroke map, and the big Live-keys
    // strip (Fred keeps the device graphic live while Live keys is open).
    const int fingerId = (int) (((juce::uint32) t.blockUID * 131u) ^ (juce::uint32) t.index);
    // A Lightpad rotated relative to the master auto-rotates its own touch coordinates (setAutoRotate),
    // so (nx, ny) are already in the master's frame. KeyboardView rotates the whole tile - art AND touch
    // markers - by getRotation(), which would turn the touches a second time. Undo that here (rotate
    // counter-clockwise by the same steps) so the marker lands under the finger.
    float vx = nx, vy = ny;
    for (int r = 0; r < g.rotation; ++r)
    {
        const float px = vx;
        vx = vy;
        vy = 1.0f - px;
    }
    keyboardView.setTouch ((juce::uint64) t.blockUID, (int) t.index, vx, vy, z, strike, t.isTouchEnd);
    keystrokeMap.setTouch (fingerId, nx, ny, z, strike, glide, t.isTouchEnd);
    liveStrip.setTouch    (fingerId, nx, ny, z, strike, glide, t.isTouchEnd);

    // Live dots on the 5D graph: one per held finger, latest last (it gets the value guides).
    if (t.isTouchEnd) liveInputs.erase (fingerId);
    else              liveInputs[fingerId] = { strike, juce::jlimit (0.0f, 1.0f, 0.5f + glide), 1.0f - ny, z };   // slide: up = more
    if (sensGraph != nullptr)
    {
        std::vector<SensitivityGraph::LiveInput> v;
        for (auto& kv : liveInputs) if (kv.first != fingerId) v.push_back (kv.second);
        if (! t.isTouchEnd) v.push_back (liveInputs[fingerId]);
        sensGraph->setLiveInputs (std::move (v));

        // Lift = release speed: on note-off the surface reports a negative zVelocity (pressing out).
        // Some devices (Seaboard Block) send a fixed note-off / no release velocity - detect that
        // (a release observed but never any velocity) and mark Lift unsupported.
        if (t.isTouchEnd)
        {
            const float lift = juce::jlimit (0.0f, 1.0f, -t.zVelocity);
            liftObserved = true;
            if (lift > 0.02f) { liftReported = true; sensGraph->setLiftPulse (lift); }
            sensGraph->setLiftUnsupported (liftObserved && ! liftReported);
        }
    }
}

void MainComponent::selectBlock (roli::Block::UID uid)
{
    selectedBlockUid = uid;
    if (source == nullptr)
        return;

    block = source->getCurrentTopology().getBlockWithUID (uid);
    setListeningBlock (block);

    // Keyboard graphic for keyboard-family blocks (Seaboard); hidden for pad/control blocks.
    updateKeyboardForBlock();

    // Reset per-block config state and re-read for the newly selected block.
    rows.clear();
    sensGraph.reset();
    sectionHeaders.clear();
    layoutOrder.clear();
    rowHolder.removeAllChildren();
    deviceValues.clear();
    pendingValues.clear();
    dirtyWrites.clear();
    liveWriter.cancel();
    configRequested = false;
    rowsBuilt = false;
    saveButton.setEnabled (false);

    if (block != nullptr)
    {
        setStatus ("Reading " + block->serialNumber + "...");
        requestConfig();
    }
}

void MainComponent::openDialog (juce::Component* panel, const juce::String& title)
{
    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = title;
    o.dialogBackgroundColour = getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId);
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;   // JUCE-drawn title bar: dark, matches the window, no OS app icon
    o.resizable = true;
    o.launchAsync();
}

// Release GRAB's own hold on the device's MIDI ports (mirrors connect()'s teardown), so the auto-
// explore probe can open them. Only used when the probe actually can't open a port - i.e. the classic
// Windows one-app-per-port stack with GRAB as the holder. connect(Auto) rebuilds afterwards.
void MainComponent::releaseDeviceForProbe()
{
    stopTimer();
    liveWriter.cancel();
    dirtyWrites.clear();
    setListeningBlock (nullptr);
    setTouchListening ({});
    if (source != nullptr) { source->removeListener (this); source->setActive (false); source.reset(); }
    detector.reset();
    rise2Page.reset();                 // releases the RISE/GRAND ports; connect(Auto) rebuilds it after
    block = nullptr;
    keyboardView.setVisible (false);
    setStatus ("Freed the device port so the probe can read it - your settings return when it closes.");
}

// Auto-explore (Help add device) opens the device's ports itself. It tries first and only asks us to
// free our hold if that fails (onPortBusy) - so on multi-client systems (Windows MIDI Services / Mac /
// Linux) the main window is never disturbed; only the legacy one-app-per-port case releases + reconnects.
void MainComponent::launchAutoExplore()
{
    releasedForProbe = false;
    auto* p = new ExplorePanel();
    p->onPortBusy = [this]() -> bool
    {
        if (releasedForProbe) return false;        // we already freed ours; another app is holding it
        releaseDeviceForProbe();
        releasedForProbe = true;
        return true;
    };
    p->onFinished = [this]
    {
        if (releasedForProbe) { releasedForProbe = false; connect (seaprobe::Transport::Auto); }
    };
    openDialog (p, "Help add this device");
}

void MainComponent::checkForUpdate()
{
    // Compare dotted versions ("0.1.31" vs "0.1.30"); returns true if `latest` is newer than `cur`.
    auto isNewer = [] (juce::String latest, juce::String cur)
    {
        latest = latest.trimCharactersAtStart ("vV");
        cur    = cur.trimCharactersAtStart ("vV");
        juce::StringArray a, b;
        a.addTokens (latest, ".", ""); b.addTokens (cur, ".", "");
        for (int i = 0; i < juce::jmax (a.size(), b.size()); ++i)
        {
            const int x = i < a.size() ? a[i].getIntValue() : 0;
            const int y = i < b.size() ? b[i].getIntValue() : 0;
            if (x != y) return x > y;
        }
        return false;
    };

    juce::Component::SafePointer<MainComponent> safe (this);
    std::thread ([safe, isNewer]
    {
        juce::String tag, htmlUrl;
        {
            juce::URL url ("https://api.github.com/repos/demixme/GRAB/releases/latest");
            juce::WebInputStream web (url, false);
            web.withExtraHeaders ("Accept: application/vnd.github+json\r\nUser-Agent: GRAB");
            web.withConnectionTimeout (8000);
            if (web.connect (nullptr) && web.getStatusCode() == 200)
            {
                const auto json = juce::JSON::parse (web.readEntireStreamAsString());
                tag     = json.getProperty ("tag_name", {}).toString();
                htmlUrl = json.getProperty ("html_url", {}).toString();
            }
        }
        if (tag.isEmpty())
            return;

        juce::MessageManager::callAsync ([safe, tag, htmlUrl, isNewer]
        {
            auto* p = safe.getComponent();
            if (p != nullptr && isNewer (tag, GRAB_VERSION))
                p->footer.setUpdateAvailable (tag, htmlUrl.isNotEmpty() ? htmlUrl
                                                  : "https://github.com/demixme/GRAB/releases/latest");
        });
    }).detach();
}

void MainComponent::openCaptureWindow()
{
    // Give the capture tool a way to turn config item ids into plain-English names + values, using
    // whatever device is currently connected (falls back to "item N" when nothing is connected).
    juce::Component::SafePointer<MainComponent> self (this);
    CapturePanel::DescribeFn describe = [self] (juce::uint32 item, juce::int32 value)
        -> std::pair<juce::String, juce::String>
    {
        if (auto* p = self.getComponent())
            return p->describeConfig (item, value);
        return { "item " + juce::String (item), juce::String (value) };
    };

    // Open the capture window NON-modally, so you can keep using GRAB (change settings, Reload from
    // device) while it records - a modal window would block that, which is the whole point of watching
    // the device's replies live. Self-deletes on close; only one at a time.
    if (captureWindow != nullptr)
    {
        captureWindow->toFront (true);
        return;
    }

    struct CaptureWindow : juce::DialogWindow
    {
        CaptureWindow (juce::Colour bg) : juce::DialogWindow ("MIDI capture", bg, true, true) {}
        void closeButtonPressed() override { delete this; }
    };

    auto* w = new CaptureWindow (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
    w->setUsingNativeTitleBar (false);   // themed title bar + close button, matching the other dialogs
    w->setContentOwned (new CapturePanel (std::move (describe)), true);
    w->setResizable (true, false);
    w->centreAroundComponent (this, w->getWidth(), w->getHeight());
    w->setVisible (true);
    captureWindow = w;   // SafePointer clears itself when the window self-deletes
}

std::pair<juce::String, juce::String> MainComponent::describeConfig (juce::uint32 item, juce::int32 value) const
{
    if (block != nullptr && item < block->getMaxConfigIndex())
    {
        auto meta = block->getLocalConfigMetaData (item);
        seaprobe::applyConfigOverrides (meta);
        grab::applyLearnedNames (meta, learnedNames);

        juce::String name = meta.name.isNotEmpty() ? meta.name : ("item " + juce::String (item));

        using ConfigType = roli::Block::ConfigMetaData::ConfigType;
        juce::String val;
        if (meta.type == ConfigType::boolean)
        {
            val = (value != 0) ? "On" : "Off";
        }
        else if (meta.type == ConfigType::options)
        {
            const int i = value - meta.range.getStart();
            if (i >= 0 && i < roli::Block::ConfigMetaData::numOptionNames && meta.optionNames[i].isNotEmpty())
                val = meta.optionNames[i] + "  (" + juce::String (value) + ")";
            else
                val = juce::String (value);
        }
        else
        {
            val = juce::String (value);
        }
        return { name, val };
    }

    // Item the connected device doesn't model (or no block): show it raw — still useful for
    // spotting a setting GRAB can't see yet.
    return { "item " + juce::String (item), juce::String (value) };
}

void MainComponent::showHelpWanted()
{
    openDialog (new WelcomePanel(), "How you can help");
}

void MainComponent::contribute()
{
    if (block == nullptr)
    {
        setStatus ("Connect a device first, then Contribute.");
        return;
    }
    openDialog (new ContributePanel (block, detector != nullptr ? detector->getActiveTransport()
                                                                : juce::String ("unknown")),
                "Contribute device profile");
}

void MainComponent::fetchNames (const juce::String& family, const juce::String& type)
{
    learnedForType = type; // mark attempted so topology churn doesn't refetch

    // Derive the names URL from the saved contribute endpoint (.../profiles -> .../names).
    juce::PropertiesFile::Options po; po.millisecondsBeforeSaving = 0;
    juce::PropertiesFile props (grab::dataDir().getChildFile ("settings.properties"), po);
    const auto base = props.getValue ("profileEndpoint", "https://www.demix.me/grab/v1/profiles");

    juce::URL url (base.replace ("profiles", "names"));
    url = url.withParameter ("family", family).withParameter ("type", type);

    juce::Component::SafePointer<MainComponent> safe (this);
    std::thread ([safe, url, type]
    {
        juce::String resp;
        {
            juce::WebInputStream web (url, false);
            web.withConnectionTimeout (10000);
            if (web.connect (nullptr) && web.getStatusCode() == 200)
                resp = web.readEntireStreamAsString();
        }
        auto map = grab::parseNamesJson (resp);
        juce::MessageManager::callAsync ([safe, type, map]
        {
            if (auto* p = safe.getComponent())
                p->onNamesFetched (type, map);
        });
    }).detach();
}

void MainComponent::onNamesFetched (juce::String type, grab::LearnedMap learned)
{
    if (block == nullptr || juce::String (grab::blockTypeName (block->getType())) != type)
        return; // the selected device changed since we asked
    if (learned.empty())
        return;
    learnedNames = std::move (learned);
    if (rowsBuilt)
        rebuildRows(); // re-label items with the learned names
}

void MainComponent::requestConfig()
{
    if (block == nullptr)
        return;
    block->requestFactoryConfigSync();
    configRequested = true;
    rowsBuilt = false;
    configRequestedAtMs = juce::Time::getMillisecondCounterHiRes();
}

void MainComponent::timerCallback()
{
    // Fallback only: normally handleConfigSyncEnded() builds the rows the moment the
    // device signals the config dump is complete. This covers the case where that
    // message never arrives (so the UI still appears after a short wait).
    if (block != nullptr && configRequested && ! rowsBuilt
        && juce::Time::getMillisecondCounterHiRes() - configRequestedAtMs > 2500.0)
    {
        rebuildRows();
        rowsBuilt = true;
    }

    // DNA join/separate doesn't change the block set (both blocks stay present over BLE), so the
    // topology callback won't fire. Poll our stitched link state and re-lay-out when it changes:
    // blocks snap touching when DNA-joined, gap apart when separated.
    if (source != nullptr && detector != nullptr)
    {
        juce::String sig (detector->hasUnseenDnaNeighbour() ? "U;" : "");
        for (auto& l : detector->getDnaLinks()) sig << l.first << "~" << l.second << ";";
        if (sig != lastDnaSig) { lastDnaSig = sig; updateBlockList (source->getCurrentTopology()); }
    }

    checkConnectTimeout();
}

void MainComponent::checkConnectTimeout()
{
    // A port was opened but no BLOCKS topology ever arrived. The usual cause is a
    // non-BLOCKS device that our name match still picked up — a Seaboard RISE/GRAND
    // (different protocol), or a port held by another app. Turn the silent wait into
    // clear guidance + a request to report, instead of hanging on "Connecting…".
    if (source == nullptr || deviceSeen || connectTimeoutShown || sourceActiveAtMs <= 0.0)
        return;
    if (juce::Time::getMillisecondCounterHiRes() - sourceActiveAtMs < 6000.0)
        return;

    connectTimeoutShown = true;

    juce::String name;
    if (detector != nullptr && ! detector->getSelectedPairs().empty())
        name = detector->getSelectedPairs().front().input.name;

    const auto path = logFolder.getFullPathName();

    // RISE and GRAND are excluded from the BLOCKS detector and handled by the RISE page, so a port
    // that opens here and never returns a BLOCKS topology is a device GRAB doesn't model yet, or a
    // port held by another app.
    setStatus ("Opened '" + name + "' but no ROLI BLOCKS device replied. It may be a device GRAB "
               "doesn't support yet, or the port is held by another app - click 'Diagnose...', or try "
               "Advanced -> Help add device.");

    // Full guidance (incl. the log path to attach to a report) goes to the log.
    logger->line ("CONNECT TIMEOUT: opened '" + name + "' but received no BLOCKS topology in 6s.");
    logger->line ("  To report: open an issue at https://github.com/demixme/GRAB/issues and attach the "
                  "'=== MIDI inputs ===' lines above. Log file: " + path);
}

void MainComponent::setListeningBlock (roli::Block::Ptr b)
{
    if (listeningBlock == b)
        return;
    if (listeningBlock != nullptr)
        listeningBlock->removeConfigItemListener (this);
    listeningBlock = b;
    if (listeningBlock != nullptr)
        listeningBlock->addConfigItemListener (this);
}

void MainComponent::handleConfigSyncEnded (roli::Block& b)
{
    // The device finished dumping its config (after requestFactoryConfigSync). Build
    // from the complete, current set — reliable, and picks up any change in which items
    // are active (e.g. switching MIDI Mode changes the available controls).
    if (block == nullptr || &b != block.get())
        return;
    rebuildRows();
    rowsBuilt = true;
    configRequested = false;
}

void MainComponent::handleConfigItemChanged (roli::Block& b, const roli::Block::ConfigMetaData&,
                                             juce::uint32 index)
{
    if (block == nullptr || &b != block.get())
        return;
    if (! rowsBuilt)
        return; // still syncing; handleConfigSyncEnded() builds the full set
    applyLiveConfigChange (block->getLocalConfigMetaData (index), index);
}

bool MainComponent::controlExistsFor (juce::uint32 id) const
{
    for (auto& r : rows)   if (r->getId() == id) return true;
    // A curve owns its sensitivity id AND its min/max end-node ids (50-55). Those have no row
    // of their own, so without this a live-write echo of a min/max value looked like the visible
    // set had changed and triggered a full rebuildRows() mid-drag (jerky handles, flashing Save).
    if (sensGraph != nullptr && sensGraph->owns (id))
        return true;
    return false;
}

void MainComponent::applyLiveConfigChange (const roli::Block::ConfigMetaData& meta, juce::uint32 index)
{
    if (block == nullptr)
        return;

    // If an item just became active or inactive, the set of visible controls changed
    // (e.g. a mode switch) — rebuild the whole thing so new controls appear / go away.
    if (meta.isActive != controlExistsFor (index))
    {
        rebuildRows();
        rowsBuilt = true;
        return;
    }
    if (! meta.isActive)
        return;

    // Value-only change: mirror it into the control, but never clobber an unsaved edit.
    const auto v   = block->getLocalConfigValue (index);
    const auto dv  = deviceValues.find (index);
    const bool userEdited = dv != deviceValues.end()
                            && pendingValues.count (index)
                            && pendingValues[index] != dv->second;
    deviceValues[index] = v;

    if (! userEdited)
    {
        pendingValues[index] = v;
        for (auto& r : rows)   if (r->getId() == index) { r->setValue (v); r->setChangedFromDevice (false); }
        if (sensGraph != nullptr) { sensGraph->setValue (index, v); sensGraph->setMinMax (index, v); sensGraph->setChanged (index, false); sensGraph->updateFixedVel (index, v); }
    }
    else
    {
        const bool stillDiffers = pendingValues[index] != v;
        for (auto& r : rows)   if (r->getId() == index) r->setChangedFromDevice (stillDiffers);
        if (sensGraph != nullptr) sensGraph->setChanged (index, stillDiffers);
    }

    updateSaveEnabled();
    updateLumiKeyboardColours();   // a device-reported change (scale/key/colour/mode) re-lights the graphic
    pushChordGhosts();             // ...and a Chord-mode change re-aims the touch ghosts
    if (liveKeys) updateLiveStripRange();   // Octave/Transpose from the device move the Live-keys labels
}

void MainComponent::rebuildRows()
{
    // Config is back (e.g. the device finished rebooting after a factory reset): clear the overlay.
    resettingSinceMs = 0.0;
    busyLabel.setVisible (false);

    cards.clear();          // un-parents the rows/curves it holds
    rows.clear();
    sensGraph.reset();
    sensitivityCard = nullptr;
    liftObserved = liftReported = false;   // re-assess lift support for the (possibly new) device
    rowHolder.removeAllChildren();
    deviceValues.clear();
    pendingValues.clear();
    dirtyWrites.clear();
    liveWriter.cancel();

    if (block == nullptr && simConfig.empty())
        return;

    // Which control-block type (if any) we're showing: real device -> its hardware type;
    // dev preview -> the cycled type. Drives the per-type button names on ids 66-75.
    KeyboardView::Control ctrlSub = KeyboardView::Control::generic;
    if (block != nullptr)
    {
        switch (block->getType())
        {
            case roli::Block::Type::liveBlock:             ctrlSub = KeyboardView::Control::live;      break;
            case roli::Block::Type::loopBlock:             ctrlSub = KeyboardView::Control::loop;      break;
            case roli::Block::Type::touchBlock:            ctrlSub = KeyboardView::Control::touch;     break;
            case roli::Block::Type::developerControlBlock: ctrlSub = KeyboardView::Control::developer; break;
            default: break;
        }
    }
    else   // dev preview (Ctrl+Alt+Shift+C): 0 Loop, 1 Live, 2 Touch, 3 Developer
    {
        ctrlSub = controlPreviewStep == 1 ? KeyboardView::Control::live
                : controlPreviewStep == 2 ? KeyboardView::Control::touch
                : controlPreviewStep == 3 ? KeyboardView::Control::developer
                : controlPreviewStep == 0 ? KeyboardView::Control::loop
                                          : KeyboardView::Control::generic;
    }

    const auto onChange = [this] (juce::uint32 id, juce::int32 v) { onItemChanged (id, v); };

    // Collect active items grouped by their device-reported group, preserving id
    // order within a group and first-seen order of groups.
    struct Item { roli::Block::ConfigMetaData meta; juce::int32 value; };
    std::vector<juce::String> groupOrder;
    std::map<juce::String, std::vector<Item>> groups;

    // One item -> its card/group, after overrides and learned names are applied.
    const auto collect = [&] (roli::Block::ConfigMetaData meta, juce::int32 value)
    {
        if (! meta.isActive)            // only items the device actually reports
            return;
        seaprobe::applyConfigOverrides (meta);        // built-in overrides (e.g. Chord, Scale)

        // Control-block button data (ids 66-75): replace the generic "Button N" with the real
        // per-type function name from the manual (Mode/Volume/Scale..., Strike/Glide..., 0-7, etc).
        if (ctrlSub != KeyboardView::Control::generic && meta.item >= 66 && meta.item <= 75)
        {
            const auto fn = controlButtonName (ctrlSub, (int) meta.item - 66);
            if (fn.isNotEmpty())
                meta.name = fn;
        }

        grab::applyLearnedNames (meta, learnedNames);  // names pulled from the store (user renames win)

        meta.group = fredGroupBlocks (meta.name, meta.group);   // regroup into Fred's job-based sections

        deviceValues[meta.item] = value;
        pendingValues[meta.item] = value;

        auto g = meta.group;
        if (std::find (groupOrder.begin(), groupOrder.end(), g) == groupOrder.end())
            groupOrder.push_back (g);
        groups[g].push_back ({ meta, value });
    };

    if (block != nullptr)
    {
        const auto maxId = block->getMaxConfigIndex();
        for (juce::uint32 id = 0; id < maxId; ++id)
            collect (block->getLocalConfigMetaData (id), block->getLocalConfigValue (id));
    }
    else
    {
        for (const auto& item : simConfig)   // dev preview: synthetic device
            collect (item.first, item.second);
    }

    // Order sections roughly like ROLI Dashboard.
    std::stable_sort (groupOrder.begin(), groupOrder.end(),
                      [] (const juce::String& a, const juce::String& b) { return groupRank (a) < groupRank (b); });

    // Order fields within each card to Fred's tile order (MIDI Mode first in MIDI output, etc.).
    for (auto& kv : groups)
        std::stable_sort (kv.second.begin(), kv.second.end(), [] (const Item& a, const Item& b)
        { return fredOrderBlocks (a.meta.name) < fredOrderBlocks (b.meta.name); });

    // The 5D sensitivity config ids -> curve panels (Strike/Glide/Slide/Press/Lift).
    struct Dim { juce::uint32 id; const char* label; juce::uint32 colour; int minId; int maxId; };
    static const Dim dims[] = {
        { 10, "Strike", grab::theme::strike.getARGB(), 50, 51 }, { 11, "Glide", grab::theme::glide.getARGB(), -1, -1 },
        { 12, "Slide",  grab::theme::slide.getARGB(),  -1, -1 }, { 13, "Press", grab::theme::press.getARGB(), 52, 53 },
        { 14, "Lift",   grab::theme::lift.getARGB(),   54, 55 } };

    for (const auto& g : groupOrder)
    {
        auto card = std::make_unique<SectionCard> (g.isEmpty() ? "Other" : g);
        if (g == "Sensitivity")
            card->setGraphRow (true);   // transparent holder: the graph + inspector are two sibling tiles

        auto emitRow = [&] (const Item& item)
        {
            // Control Block packed button-data (ids 66-75) gets the split CC + mode editor.
            const bool buttonCfg = item.meta.item >= 66 && item.meta.item <= 75;
            auto row = std::make_unique<ConfigRow> (item.meta, item.value, onChange, buttonCfg);
            card->addItem (*row, buttonCfg ? buttonRowHeight : rowHeight);
            rows.push_back (std::move (row));
        };

        if (g == "Sensitivity")
        {
            // The 5D overlay graph + inspector spans the top of the card; remaining items
            // (fixed velocity) stack as rows below.
            auto sg = std::make_unique<SensitivityGraph> (onChange);
            for (const auto& d : dims)
            {
                if (deviceValues.find (d.id) == deviceValues.end())
                    continue;
                const int mn = (d.minId > 0 && deviceValues.count ((juce::uint32) d.minId)) ? deviceValues[(juce::uint32) d.minId] : 0;
                const int mx = (d.maxId > 0 && deviceValues.count ((juce::uint32) d.maxId)) ? deviceValues[(juce::uint32) d.maxId] : 127;
                sg->addDimension (d.id, d.label, juce::Colour (d.colour), deviceValues[d.id],
                                  juce::jmax (0, d.minId), mn, juce::jmax (0, d.maxId), mx);
            }
            if (! sg->isEmpty())
            {
                card->addItem (*sg, 280);   // tall enough for the inspector panel (knobs + fixed velocity)
                sensGraph = std::move (sg);
            }

            // Fixed velocity moves into the inspector panel (Fred's design): hand its two config ids
            // to the graph and don't emit them as separate rows.
            juce::uint32 fvToggle = 0, fvValue = 0; bool fvOn = false; int fvVal = 100;
            for (const auto& item : groups[g])
            {
                if (item.meta.name == juce::String ("Fixed Velocity"))            { fvToggle = item.meta.item; fvOn = item.value != 0; }
                else if (item.meta.name == juce::String ("Fixed Velocity Value")) { fvValue  = item.meta.item; fvVal = item.value; }
            }
            if (sensGraph != nullptr && fvToggle != 0)
                sensGraph->setFixedVelocity (fvToggle, fvOn, fvValue, fvVal);

            // Min/max are now set by dragging the curve end-nodes, so skip their rows.
            auto isCurveMinMax = [&] (juce::uint32 itemId)
            {
                for (const auto& d : dims)
                    if ((d.minId > 0 && (juce::uint32) d.minId == itemId) || (d.maxId > 0 && (juce::uint32) d.maxId == itemId))
                        return true;
                return false;
            };
            for (const auto& item : groups[g])
                if ((item.meta.item < 10 || item.meta.item > 14) && ! isCurveMinMax (item.meta.item)
                    && item.meta.item != fvToggle && item.meta.item != fvValue)
                    emitRow (item);
        }
        else if (g == "Buttons")
        {
            // Control Block: interleave each button's data row (66..75) with its on (76..85) and
            // off (86..95) colour rows, so one button's CC/behaviour/default/min/max/colours sit
            // together. Any item outside those ranges (shouldn't happen) is appended afterwards.
            auto findItem = [&] (juce::uint32 id) -> const Item*
            {
                for (const auto& it : groups[g]) if (it.meta.item == id) return &it;
                return nullptr;
            };
            for (int i = 0; i < 10; ++i)
            {
                if (auto* d = findItem ((juce::uint32) (66 + i))) emitRow (*d);
                if (auto* on = findItem ((juce::uint32) (76 + i))) emitRow (*on);
                if (auto* off = findItem ((juce::uint32) (86 + i))) emitRow (*off);
            }
            for (const auto& item : groups[g])
                if (item.meta.item < 66 || item.meta.item > 95)
                    emitRow (item);
        }
        else
        {
            for (const auto& item : groups[g])
                emitRow (item);
        }

        if (g == "Sensitivity") sensitivityCard = card.get();   // kept visible above Live keys
        rowHolder.addAndMakeVisible (*card);
        cards.push_back (std::move (card));
    }

    resized(); // positions the cards and sizes rowHolder
    saveButton.setEnabled (false);
    updateSaveEnabled();   // set the Save/Revert button text ("In sync" when freshly loaded)
    updateLumiKeyboardColours();   // (re)light the LUMI/Piano keyboard from the freshly-read config

    // The read is done: refresh the shared device bar (incl. the item count) and clear any lingering
    // "Reading..." / "Reloading..." transient so it never sticks. (No dev preview has a real block.)
    if (block != nullptr)
    {
        updateDeviceInfo();
        const auto s = statusLabel.getText();
        if (s.startsWith ("Reading") || s.startsWith ("Reloading"))
            setTransient ("Up to date", true);
    }
}

void MainComponent::onItemChanged (juce::uint32 id, juce::int32 value)
{
    pendingValues[id] = value;
    const bool differs = deviceValues.count (id) && deviceValues[id] != value;
    for (auto& r : rows)
        if (r->getId() == id)
            r->setChangedFromDevice (differs);
    if (sensGraph != nullptr) sensGraph->setChanged (id, differs);
    for (auto& c : cards) c->repaint();   // refresh each card's "N changed" header count
    updateSaveEnabled();
    updateLumiKeyboardColours();   // live-light the keyboard as scale/key/colours/mode are edited
    pushChordGhosts();             // live-update the chord ghosts as Chord mode is edited
    if (liveKeys) updateLiveStripRange();   // Octave/Transpose edits move the Live-keys C labels

    // Live-write, Dashboard-style: queue this edit and let the throttle flush it to the
    // device within ~75 ms. A drag coalesces into one burst per window instead of a write
    // per pixel. (Preset loads don't come through here, so they still wait for Save.)
    if (differs)
    {
        dirtyWrites.insert (id);
        if (autosaveToggle.getToggleState())
            liveWriter.nudge();     // live-write; otherwise the edit waits for a Save click
    }
}

std::vector<roli::Block::Ptr> MainComponent::writeTargets() const
{
    // Fan writes out to every block in the DNA cluster so the shared config stays in sync,
    // the way Dashboard does (edit one, the whole chain mirrors it). A lone block writes once.
    std::vector<roli::Block::Ptr> targets;
    if (source != nullptr)
    {
        const auto topo = source->getCurrentTopology();
        auto it = clusterMembers.find (selectedBlockUid);
        if (it != clusterMembers.end())
            for (auto uid : it->second)
                if (auto b = topo.getBlockWithUID (uid)) targets.push_back (b);
    }
    if (targets.empty() && block != nullptr)
        targets.push_back (block);
    return targets;
}

void MainComponent::flushLiveWrites()
{
    if (dirtyWrites.empty() || block == nullptr)
    {
        dirtyWrites.clear();
        liveWriter.cancel();   // nothing left to write; stop ticking until the next edit
        return;
    }

    auto targets = writeTargets();
    for (auto id : dirtyWrites)
    {
        auto pv = pendingValues.find (id);
        if (pv == pendingValues.end())
            continue;
        for (auto& t : targets)
            t->setLocalConfigValue (id, pv->second);   // setConfig write (persists on fw 1.4.3)
        deviceValues[id] = pv->second;                 // optimistic; a reload re-reads the truth
    }
    dirtyWrites.clear();
    flashSaved();   // a write landed - confirm it clearly instead of strobing the button

    // The device now matches (optimistically), so clear the "changed" markers + Save button.
    for (auto& r : rows)
        r->setChangedFromDevice (deviceValues.count (r->getId())
                                 && pendingValues.count (r->getId())
                                 && deviceValues[r->getId()] != pendingValues[r->getId()]);
    if (sensGraph != nullptr)
        for (auto cid : sensGraph->sensIds())
            sensGraph->setChanged (cid, deviceValues.count (cid) && pendingValues.count (cid)
                                        && deviceValues[cid] != pendingValues[cid]);
    updateSaveEnabled();
}

void MainComponent::updateSaveEnabled()
{
    if (savedFlash)   // during the "Saved" flash the button is intentionally lit; don't fight it
        return;

    int n = 0;
    for (auto& kv : pendingValues)
    {
        auto d = deviceValues.find (kv.first);
        if (d != deviceValues.end() && d->second != kv.second)
            ++n;
    }
    const bool any = n > 0;

    // Fred's save row: a primary "Save N changes" button (disabled "Save to device" when in sync),
    // and a Revert link that reloads from the device - quiet "In sync" when there's nothing to revert.
    // Autosave on: edits write themselves, so Save stays the (disabled) flash target, no strobing.
    saveButton.setEnabled (! autosaveToggle.getToggleState() && any);
    saveButton.setButtonText (any ? TRANS ("Save ") + juce::String (n) + (n == 1 ? TRANS (" change") : TRANS (" changes"))
                                  : TRANS ("Save to device"));
    reloadButton.setButtonText (any ? TRANS ("Revert") : TRANS ("In sync"));
    reloadButton.setEnabled (any);

    // The preset bar's "Edited" badge: a preset is loaded and something now differs from the device.
    presetBar.setEdited (any && lastRealPresetId > 0 && lastRealPresetId < kPresetSaveAs);
}

void MainComponent::flashSaved()
{
    savedFlash = true;
    const int gen = ++savedFlashGen;   // supersede any pending revert so a drag keeps the flash lit
    saveButton.setButtonText (grab::u8 ("Saved"));   // "Saved <checkmark>"
    saveButton.setColour (juce::TextButton::buttonColourId, grab::theme::accent.withAlpha (0.85f));
    saveButton.setColour (juce::TextButton::buttonOnColourId, grab::theme::accent.withAlpha (0.85f));
    saveButton.setEnabled (true);   // show the colour (disabled buttons grey out)
    saveButton.repaint();

    juce::Component::SafePointer<MainComponent> safe (this);
    juce::Timer::callAfterDelay (1100, [safe, gen]
    {
        if (safe == nullptr || safe->savedFlashGen != gen) return;   // a newer write re-lit it
        safe->savedFlash = false;
        safe->saveButton.setButtonText ("Save to device");
        safe->saveButton.removeColour (juce::TextButton::buttonColourId);
        safe->saveButton.removeColour (juce::TextButton::buttonOnColourId);
        safe->updateSaveEnabled();
    });
}

void MainComponent::saveToDevice()
{
    if (block == nullptr)
        return;

    // Save is now a flush-all / force-resync: live-write already sent most edits as you made
    // them, but this still catches anything outstanding (e.g. a just-loaded preset) and then
    // re-reads to confirm. Drain the live queue so the throttle doesn't double-write.
    dirtyWrites.clear();
    liveWriter.cancel();

    auto targets = writeTargets();
    int written = 0;
    for (auto& kv : pendingValues)
    {
        auto it = deviceValues.find (kv.first);
        if (it != deviceValues.end() && it->second != kv.second)
        {
            for (auto& t : targets)
                t->setLocalConfigValue (kv.first, kv.second); // setConfig write (persists on fw 1.4.3)
            ++written;
        }
    }

    setStatus ("Wrote " + juce::String (written) + " item(s)"
               + (targets.size() > 1 ? " to " + juce::String ((int) targets.size()) + " chained blocks" : juce::String())
               + "; re-reading from device...");
    if (written > 0) flashSaved();            // confirm the manual save
    else             saveButton.setEnabled (false);
    requestConfig(); // re-sync + rebuild confirms the values that stuck
}

void MainComponent::reloadFromDevice()
{
    if (block == nullptr)
    {
        setStatus ("Not connected.");
        return;
    }
    setStatus ("Reloading from device...");
    requestConfig();
}

// ROLI's firmware download URLs are keyed by a product *name*. We only map names we've
// confirmed resolve on my.roli.com. The endpoint validates the name ("Lightpad Block" 404s),
// so every mapping here has been tested to return a .syx.zip:
//   Seaboard Block                       -> "Seaboard Block ... .syx.zip"
//   Live/Loop/Touch/Developer control    -> all four return "BLOCKS control 1.1.0.syx.zip"
//     (the control blocks share one byte-identical 'control' firmware, so any of the names
//      resolves to the same build; we send the type-appropriate name).
//   Lightpad (Block) M (the 2x2 Pad BLOCK = apiType lightPadBlock) -> "Lightpad M" resolves (303).
//     (NOT "Lightpad Block M" and NOT "Lightpad Block" - both 404. Confirmed against the server
//      2026-11-15; see FIRMWARE.md. The rare 4x4 lightpadProBlock has no confirmed name.)
// Still unmapped: Piano/LUMI/GRAND, and the 4x4 Lightpad Pro (names not confirmed).
juce::String MainComponent::roliProductName() const
{
    if (block != nullptr)
    {
        switch (block->getType())
        {
            case roli::Block::Type::seaboardBlock:         return "Seaboard Block";
            case roli::Block::Type::lightPadBlock:         return "Lightpad M";   // 2x2 Pad BLOCK; "Lightpad Block M" 404s
            case roli::Block::Type::liveBlock:             return "Live Block";
            case roli::Block::Type::loopBlock:             return "Loop Block";
            case roli::Block::Type::touchBlock:            return "Touch Block";
            case roli::Block::Type::developerControlBlock: return "Control Block";   // confirmed name
            default: break;
        }
    }
    if (rise2Page != nullptr)
        return rise2Page->firmwareDownloadProduct();   // "Seaboard RISE" for an original RISE
    return {};
}

// Download-only, never flashes. Fetches ROLI's version-robust "update_to" firmware directly, reusing
// ROLI Connect's signed-in session token (my.roli.com accepts it and 303-redirects to the signed
// builds.roli.com .syx.zip). GRAB holds no credentials — the token comes from Connect's on-disk cache
// or Local Storage. No web browser involved.
void MainComponent::downloadFirmware()
{
    const auto product = roliProductName();
    if (product.isEmpty())
    {
        // Explain why rather than doing nothing (the menu item is always enabled).
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::InfoIcon)
                .withTitle ("Download firmware for archiving")
                .withMessage (grab::u8 ("GRAB doesn't have a confirmed firmware download for this device yet.\n\n"
                              "Confirmed: Seaboard Block, every Seaboard RISE (original 25 & 49, and RISE 2), "
                              "Lightpad Block M, and the Control Blocks (Live / Loop / Touch / Developer - all "
                              "share the BLOCKS 'control' firmware).\n\n"
                              "The Seaboard GRAND is registered with ROLI but has no downloadable firmware build. "
                              "LUMI Keys, ROLI Piano and the 4x4 Lightpad Pro aren't mapped yet.\n\n"
                              "Use Advanced -> Help add device to help map this one."))
                .withButton ("OK"),
            nullptr);
        return;
    }

    const auto candidates = RoliArchivePanel::connectTokenCandidates();
    const auto apiKey     = grab::firmwareApiKey();   // account-free fallback (empty if this build has no key)
    if (candidates.isEmpty() && apiKey.isEmpty())
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::InfoIcon)
                .withTitle ("Download firmware for archiving")
                .withMessage ("This build has no account-free firmware key, and no signed-in ROLI Connect "
                              "was found. Open ROLI Connect, sign in, then try again.")
                .withButton ("OK"),
            nullptr);
        return;
    }

    // Name-based + any version -> ROLI resolves to the latest build (no hard-coded versionId).
    const auto url = "https://my.roli.com/firmware_versions/update_to/"
                   + juce::URL::addEscapeChars (product, false) + "/1.0.0";

    chooser = std::make_unique<juce::FileChooser> ("Save " + product + " firmware to a folder",
                                                   juce::File::getSpecialLocation (juce::File::userDesktopDirectory));
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this, url, product, candidates, apiKey] (const juce::FileChooser& fc)
        {
            const auto dir = fc.getResult();
            if (! dir.isDirectory()) return;
            const auto dest = dir.getChildFile (product.replaceCharacter (' ', '_') + "-firmware.syx.zip");
            setStatus ("Downloading " + product + " firmware...");
            juce::Component::SafePointer<MainComponent> safe (this);
            std::thread ([safe, url, dest, product, candidates, apiKey]
            {
                const bool ok = RoliArchivePanel::fetchFirmware (url, dest, candidates, apiKey);
                juce::MessageManager::callAsync ([safe, ok, dest, product]
                {
                    if (auto* self = safe.getComponent())
                        self->setStatus (ok ? "Saved " + product + " firmware to " + dest.getFullPathName()
                                            : "Firmware download failed - open ROLI Connect, sign in, and try again.");
                    if (ok) dest.revealToUser();
                });
            }).detach();
        });
}

// Archive sweep: download EVERY confirmed firmware build in one signed-in Connect session, each into
// its own per-device subfolder, so the whole catalogue is banked locally before my.roli.com goes dark.
// The owner of a used/orphaned device with no account can't download at all once the server is gone -
// so whoever still has a live Connect session is the one who can harvest the files now. Download-only,
// never flashes. (The four Control Blocks share one byte-identical 'control' build, so one entry covers
// all of them; the GRAND has no downloadable build; LUMI/Piano names aren't confirmed, so they're left
// out of the sweep - grab those individually via "Download firmware" if a name is later confirmed.)
void MainComponent::downloadAllFirmware()
{
    // {destination subfolder, ROLI product name for the URL}. Product names are the server-confirmed ones
    // from roliProductName()/firmwareDownloadProduct() - each tested to return a real .syx.zip.
    struct Entry { const char* folder; const char* product; };
    static const std::vector<Entry> kCatalogue {
        { "Seaboard Block",                    "Seaboard Block"   },
        { "Lightpad Block M",                  "Lightpad M"       },   // server name is "Lightpad M", NOT "Lightpad Block M" (FIRMWARE.md)
        { "Control Blocks (Live-Loop-Touch-Dev)", "Control Block" },   // one build for all four control types
        { "Seaboard RISE (original 49)",       "Seaboard RISE"    },
        { "Seaboard RISE 25",                  "Seaboard RISE 25" },
        { "Seaboard RISE 2",                   "Seaboard RISE2"   },
    };

    const auto candidates = RoliArchivePanel::connectTokenCandidates();
    const auto apiKey     = grab::firmwareApiKey();   // account-free fallback (empty if this build has no key)
    if (candidates.isEmpty() && apiKey.isEmpty())
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::InfoIcon)
                .withTitle ("Download ALL firmware (archive sweep)")
                .withMessage ("This build has no account-free firmware key, and no signed-in ROLI Connect "
                              "was found - open ROLI Connect, sign in, then try again.\n\nThis sweep matters "
                              "most while the ROLI servers are still up: once they're gone, a used device with "
                              "no account can't fetch firmware at all.")
                .withButton ("OK"),
            nullptr);
        return;
    }

    chooser = std::make_unique<juce::FileChooser> ("Choose a folder to archive ALL ROLI firmware into",
                                                   juce::File::getSpecialLocation (juce::File::userDesktopDirectory));
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this, candidates, apiKey] (const juce::FileChooser& fc)
        {
            const auto root = fc.getResult();
            if (! root.isDirectory()) return;

            setStatus ("Archiving all firmware - starting...");
            juce::Component::SafePointer<MainComponent> safe (this);
            std::thread ([safe, root, candidates, apiKey]
            {
                const int total = (int) kCatalogue.size();
                int okCount = 0;
                juce::StringArray failed;
                juce::StringArray log;   // one line per entry for the archive index

                for (int i = 0; i < total; ++i)
                {
                    const auto& e = kCatalogue[(size_t) i];
                    const juce::String folder (e.folder), product (e.product);

                    juce::MessageManager::callAsync ([safe, i, total, folder]
                    {
                        if (auto* self = safe.getComponent())
                            self->setStatus ("Archiving firmware " + juce::String (i + 1) + "/" + juce::String (total)
                                             + ": " + folder + "...");
                    });

                    auto sub = root.getChildFile (folder);
                    sub.createDirectory();
                    const auto dest = sub.getChildFile (product.replaceCharacter (' ', '_') + "-latest.syx.zip");
                    const auto url  = "https://my.roli.com/firmware_versions/update_to/"
                                    + juce::URL::addEscapeChars (product, false) + "/1.0.0";

                    const bool got = RoliArchivePanel::fetchFirmware (url, dest, candidates, apiKey);

                    if (got) { ++okCount; log.add (product + "  ->  " + folder + "/" + dest.getFileName() + "   OK"); }
                    else     { failed.add (product); log.add (product + "  ->  " + folder + "   FAILED"); }
                }

                // Leave an index behind so the archive is self-describing years from now.
                auto index = root.getChildFile ("GRAB-firmware-archive.txt");
                index.replaceWithText ("ROLI firmware archive - saved by GRAB on "
                                       + juce::Time::getCurrentTime().toString (true, true) + "\n"
                                       + "Source: my.roli.com (via a signed-in ROLI Connect session)\n"
                                       + "These are ROLI's signed firmware images - keep them private; GRAB can flash a\n"
                                       + ".syx/.syx.zip from here later with no account and no server.\n\n"
                                       + log.joinIntoString ("\n") + "\n");

                juce::MessageManager::callAsync ([safe, root, okCount, total, failed]
                {
                    if (auto* self = safe.getComponent())
                    {
                        juce::String msg = "Archived " + juce::String (okCount) + "/" + juce::String (total)
                                         + " firmware builds to " + root.getFullPathName();
                        if (! failed.isEmpty())
                            msg += "  (failed: " + failed.joinIntoString (", ") + " - try again while signed in)";
                        self->setStatus (msg);
                    }
                    root.revealToUser();
                });
            }).detach();
        });
}

void MainComponent::factoryReset()
{
    if (block == nullptr)
        return;

    // Reset every block in the DNA cluster (they're shown as one device). Uses the library's
    // block->factoryReset(): it restores config defaults and reboots — settings only, firmware
    // untouched, recoverable. Blocks only; the RISE 0x78 reset is unknown and not offered here.
    auto targets = writeTargets();
    const int n = (int) targets.size();
    const juce::String name = blockBox.getText().isNotEmpty() ? blockBox.getText() : juce::String ("this device");

    // JUCE's 2-button AlertWindow gives the FIRST button Enter + return value 1, and the
    // SECOND Escape + return value 0 (and Escape always returns 0). So to keep the panic key
    // (Escape) safe we must make Cancel the second button; the reset fires only on result 1.
    auto opts = juce::MessageBoxOptions()
        .withIconType (juce::MessageBoxIconType::WarningIcon)
        .withTitle ("Factory reset (presets only)")
        .withMessage ("Reset " + name + (n > 1 ? "  (" + juce::String (n) + " chained blocks)" : juce::String())
                      + juce::String::fromUTF8 (
                            " to factory defaults?\n\n"
                            "This restores every setting to its default and reboots the device. "
                            "It can't be undone - but it only touches settings; firmware is left alone."))
        .withButton ("Factory reset")     // button 1: the action (Enter); Escape/Cancel both abort
        .withButton ("Cancel");           // button 2: returns 0, bound to Escape

    juce::Component::SafePointer<MainComponent> sp (this);
    juce::AlertWindow::showAsync (opts, [sp, targets, n] (int result)
    {
        if (sp == nullptr || result != 1)   // 1 = "Factory reset"; 0 = Cancel/Escape
            return;

        for (auto& t : targets)
            if (t != nullptr)
                t->factoryReset();

        // Drop any unsaved edits; the device reboots and we re-read fresh defaults on reconnect.
        sp->dirtyWrites.clear();
        sp->liveWriter.cancel();
        sp->pendingValues = sp->deviceValues;

        // The device will drop off the bus and reboot. Show a clear "resetting" overlay so the
        // empty UI isn't mistaken for a disconnect; cleared when config comes back (rebuildRows).
        sp->resettingSinceMs = juce::Time::getMillisecondCounterHiRes();
        sp->busyLabel.setText (grab::u8 ("Resetting - please wait for the device to reboot..."),
                               juce::dontSendNotification);
        sp->busyLabel.setVisible (true);
        sp->busyLabel.toFront (false);
        sp->setStatus ("Resetting " + juce::String (n) + grab::u8 (" block(s) - please wait for the device to reboot..."));
        sp->logger->line ("FACTORY RESET sent to " + juce::String (n) + " block(s) (user-confirmed).");
    });
}

//==============================================================================
// Experimental BLOCKS app loader (Advanced ▸ app inspector). Apps are Littlefoot programs that run
// on Lightpad Blocks, so loading targets a connected Lightpad only. We upload with
// ProgramPersistency::setAsTemp - the app runs now but is NOT flashed, so a power-cycle restores the
// device's previous app. GRAB never uploads firmware or bootloader images (hard rule).
namespace
{
    struct DeviceAppProgram : public roli::Block::Program
    {
        DeviceAppProgram (roli::Block& b, juce::String src, juce::Array<juce::File> paths)
            : roli::Block::Program (b), source (std::move (src)), searchPaths (std::move (paths)) {}

        juce::String            getLittleFootProgram() override { return source; }
        juce::Array<juce::File> getSearchPaths()       override { return searchPaths; }

        juce::String            source;
        juce::Array<juce::File> searchPaths;
    };
}

juce::String MainComponent::appLoadTargetName() const
{
    if (block != nullptr && block->getType() == roli::Block::Type::lightPadBlock)
    {
        auto name = blockBox.getText();
        return name.isNotEmpty() ? name : juce::String (grab::blockTypeName (block->getType()));
    }
    return {};   // apps run on Lightpad Blocks; "" tells the UI to disable loading
}

juce::Result MainComponent::loadAppToDevice (const juce::String& appSource, const juce::Array<juce::File>& searchPaths)
{
    if (block == nullptr)
        return juce::Result::fail ("No device connected.");
    if (block->getType() != roli::Block::Type::lightPadBlock)
        return juce::Result::fail ("The connected device is not a Lightpad Block. BLOCKS apps run on Lightpad Blocks.");

    // Prepend the generated <metadata> code so metadata-driven apps compile - the same bytes the
    // preview compiles. setProgram() compiles first and only transfers on success, so a bad app is
    // rejected before anything reaches the device.
    const auto full = grab::generateMetadataPreamble (appSource) + appSource;

    const auto r = block->setProgram (std::make_unique<DeviceAppProgram> (*block, full, searchPaths),
                                      roli::Block::ProgramPersistency::setAsTemp);

    if (logger != nullptr)
        logger->line (r.wasOk() ? "APP LOAD (temp) sent to Lightpad (user-confirmed)."
                                : "APP LOAD failed: " + r.getErrorMessage());
    return r;
}

void MainComponent::savePreset()   // Export to file...
{
    if (rows.empty())
        return;

    chooser = std::make_unique<juce::FileChooser> ("Export preset", juce::File(), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file == juce::File())
                return;

            auto* obj = new juce::DynamicObject();
            obj->setProperty ("tool", "GRAB");
            if (block != nullptr)
            {
                obj->setProperty ("serial", block->serialNumber);
                obj->setProperty ("firmware", block->versionNumber);
            }
            auto* values = new juce::DynamicObject();
            for (auto& kv : pendingValues) // all items incl. the 5D curve dimensions
                values->setProperty (juce::String ((int) kv.first), kv.second);
            obj->setProperty ("values", juce::var (values));

            file.replaceWithText (juce::JSON::toString (juce::var (obj)));
            setStatus ("Preset exported: " + file.getFileName());
        });
}

void MainComponent::loadPreset()   // Import from file...
{
    if (rows.empty())
    {
        setStatus ("Connect and load config before importing a preset.");
        return;
    }

    chooser = std::make_unique<juce::FileChooser> ("Import preset", juce::File(), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file != juce::File())
                applyUserPreset (file);   // same load + apply path as a saved preset
        });
}

//==============================================================================
// Built-in ROLI presets for the Seaboard Block, transcribed from ROLI Dashboard's
// own .mode files (Seaboard.littlefootModes/*.mode). Values are config id -> value.
// These are factual setting bundles (not ROLI's files), applied via live-write.
namespace
{
    struct BlockPreset { const char* name; std::vector<std::pair<juce::uint32, juce::int32>> values; };

    // Fields common to the three MIDI-mode presets (everything but the mode itself).
    static std::vector<std::pair<juce::uint32, juce::int32>> withMode (juce::int32 midiMode)
    {
        std::vector<std::pair<juce::uint32, juce::int32>> v {
            { 0, 1 }, { 2, midiMode }, { 3, 48 }, { 4, 0 }, { 5, 0 }, { 6, 74 }, { 7, 0 },
            { 10, 127 }, { 11, 102 }, { 12, 127 }, { 13, 127 }, { 14, 127 },
            { 15, 0 }, { 16, 127 }, { 17, 0 }, { 18, 0 }, { 19, 0 }, { 24, 0 },
            { 30, 1 }, { 31, 1 }, { 32, 1 }   // Glide/Slide/Pressure Tracking = Last Played (1)
        };
        return v;
    }

    static const std::vector<BlockPreset>& seaboardPresets()
    {
        static const std::vector<BlockPreset> presets = {
            { "MPE",            withMode (1) },   // id 2: Multi=0, MPE=1, Single=2
            { "Multi Channel",  withMode (0) },
            { "Single Channel", withMode (2) },
            // Piano = Single Channel + Piano Mode on, with Slide/Press/Lift off. ROLI's
            // Piano.mode leaves Glide Sensitivity (id 11) untouched, so we omit it too.
            { "Piano", { { 0, 1 }, { 2, 2 }, { 3, 48 }, { 4, 0 }, { 5, 0 }, { 6, 74 }, { 7, 0 },
                         { 10, 127 }, { 12, 0 }, { 13, 0 }, { 14, 0 },
                         { 15, 0 }, { 16, 127 }, { 17, 1 }, { 18, 0 }, { 19, 0 }, { 24, 0 },
                         { 30, 1 }, { 31, 1 }, { 32, 1 } } }
        };
        return presets;
    }

    static bool isControlBlockType (roli::Block::Type t)
    {
        return t == roli::Block::Type::liveBlock || t == roli::Block::Type::loopBlock
            || t == roli::Block::Type::touchBlock || t == roli::Block::Type::developerControlBlock;
    }

    // Control-block button-config presets (ids 64/66-95). Only portable layouts: in MIDI-CC mode every
    // control block behaves identically (buttons send their configured CCs), so these apply to any of them.
    static const std::vector<BlockPreset>& controlBlockPresets()
    {
        static const std::vector<BlockPreset> presets = []
        {
            auto pack = [] (int val, int mx, int mn, int cc, int mode)
            { return (juce::int32) (((val & 0x7F) << 24) | ((mx & 0x7F) << 17) | ((mn & 0x7F) << 10)
                                    | ((cc & 0x7F) << 3) | (mode & 0x7)); };
            std::vector<BlockPreset> v;
            // Blank: every button a plain MIDI CC (102-111, gate), cyan/white - turns any control block into
            // a generic 10-button MIDI controller (this IS the Developer block's factory layout). Fully portable.
            {
                BlockPreset p; p.name = "Blank - buttons send CC 102-111";
                p.values.push_back ({ 64, 1 });   // Button Mode = MIDI CC
                for (int i = 0; i < 10; ++i)
                {
                    p.values.push_back ({ (juce::uint32) (66 + i), pack (0, 127, 0, 102 + i, 2 /*gate*/) });
                    p.values.push_back ({ (juce::uint32) (76 + i), (juce::int32) 0xFF00FFFF });   // on  = cyan
                    p.values.push_back ({ (juce::uint32) (86 + i), (juce::int32) 0xFFFFFFFF });   // off = white
                }
                v.push_back (std::move (p));
            }
            // Reset: write 0 to the reset id; the block re-applies ITS OWN type default (Loop gets Loop
            // defaults, Live gets Live, etc.) - the faithful way to restore factory behaviour.
            { BlockPreset p; p.name = "Reset to factory default"; p.values.push_back ({ 65, 0 }); v.push_back (std::move (p)); }
            return v;
        }();
        return presets;
    }
}

juce::File MainComponent::presetDir() const
{
    // Scoped per device type so a Seaboard preset never shows up for (or is applied to) a LUMI.
    const juce::String type = block != nullptr ? juce::String (grab::blockTypeName (block->getType())) : "block";
    return grab::dataDir().getChildFile ("presets").getChildFile (type);
}

void MainComponent::populatePresetBox()
{
    presetBox.clear (juce::dontSendNotification);
    userPresetFiles.clear();

    // Built-in ROLI presets - Seaboard only for now (other Block types have their own; reports welcome).
    const bool seaboard = block != nullptr && block->getType() == roli::Block::Type::seaboardBlock;
    if (seaboard)
    {
        presetBox.addSectionHeading ("ROLI presets");
        int id = 1;
        for (auto& p : seaboardPresets())
            presetBox.addItem (p.name, id++);
    }

    // Control-block layout presets (Blank / Reset-to-factory).
    const bool controlBlk = block != nullptr && isControlBlockType (block->getType());
    if (controlBlk)
    {
        presetBox.addSectionHeading ("Control Block");
        int id = 1;
        for (auto& p : controlBlockPresets())
            presetBox.addItem (p.name, id++);
    }

    // The user's own saved presets for this device type.
    auto dir = presetDir();
    if (dir.isDirectory())
    {
        auto files = dir.findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();
        if (! files.isEmpty())
        {
            if (seaboard) presetBox.addSeparator();
            presetBox.addSectionHeading ("My presets");
            for (auto& f : files)
            {
                presetBox.addItem (f.getFileNameWithoutExtension(),
                                   kUserPresetBase + (int) userPresetFiles.size());
                userPresetFiles.push_back (f);
            }
        }
    }

    presetBox.addSeparator();
    presetBox.addItem ("Save current as...",      kPresetSaveAs);
    presetBox.addItem ("Import from file...",     kPresetImport);
    presetBox.addItem ("Export to file...",       kPresetExport);
    presetBox.addItem ("Reveal presets folder...", kPresetReveal);

    presetBox.setSelectedId (0, juce::dontSendNotification);
    lastRealPresetId = 0;
    // Default the bar to the first real preset (MPE) for display rather than the "Preset..."
    // placeholder - it does not apply the preset (the device config was just read).
    for (int i = 0; i < presetBox.getNumItems(); ++i)
    {
        const int id = presetBox.getItemId (i);
        if (id > 0 && id < kPresetSaveAs)
        {
            presetBox.setSelectedId (id, juce::dontSendNotification);
            lastRealPresetId = id;
            break;
        }
    }
    updatePresetBar();
    resized();
}

// Apply a set of id -> value into the UI (and, when live, queue them to write like any edit).
// Shared by the ROLI presets, the user's saved presets, and file import.
int MainComponent::applyPresetValues (const std::map<juce::uint32, juce::int32>& values, bool live)
{
    if (rows.empty())
        return 0;

    int applied = 0;
    for (auto& [id, v] : values)
    {
        if (pendingValues.find (id) == pendingValues.end())
            continue;   // only items this device actually reports
        pendingValues[id] = v;
        const bool differs = deviceValues.count (id) && deviceValues[id] != v;
        for (auto& r : rows)
            if (r->getId() == id) { r->setValue (v); r->setChangedFromDevice (differs); }
        if (sensGraph != nullptr) { sensGraph->setValue (id, v); sensGraph->setMinMax (id, v); sensGraph->setChanged (id, differs); }
        if (live && differs)
            dirtyWrites.insert (id);
        ++applied;
    }

    if (live)
        liveWriter.nudge();   // live-write flushes the changed items to the device
    updateSaveEnabled();
    return applied;
}

void MainComponent::applyBlockPreset (const juce::String& name)
{
    if (block == nullptr)
        return;

    const BlockPreset* preset = nullptr;
    for (auto& p : seaboardPresets())
        if (name == p.name) { preset = &p; break; }
    if (preset == nullptr)
        for (auto& p : controlBlockPresets())
            if (name == p.name) { preset = &p; break; }
    if (preset == nullptr)
        return;

    std::map<juce::uint32, juce::int32> m;
    for (auto& [id, v] : preset->values)   // later pairs override earlier (none here, but be safe)
        m[id] = v;

    const int applied = applyPresetValues (m, true);
    setStatus ("Applied ROLI preset '" + name + "' (" + juce::String (applied) + " items).");
}

void MainComponent::applyUserPreset (const juce::File& file)
{
    const auto parsed = juce::JSON::parse (file.loadFileAsString());
    const auto* values = parsed.getProperty ("values", juce::var()).getDynamicObject();
    if (values == nullptr)
    {
        setStatus ("Preset has no 'values' object.");
        return;
    }

    std::map<juce::uint32, juce::int32> m;
    for (const auto& prop : values->getProperties())
        m[(juce::uint32) prop.name.toString().getIntValue()] = (juce::int32) (int) prop.value;

    const int applied = applyPresetValues (m, true);
    setStatus ("Applied preset '" + file.getFileNameWithoutExtension() + "' (" + juce::String (applied) + " items).");
}

void MainComponent::saveUserPresetAs()
{
    if (rows.empty())
    {
        setStatus ("Connect and load config before saving a preset.");
        return;
    }

    auto* aw = new juce::AlertWindow ("Save preset",
        "Name this preset. It's saved with GRAB and appears in the Preset menu for this device.",
        juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("name", "My preset");
    aw->addButton ("Save",   1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    aw->enterModalState (true, juce::ModalCallbackFunction::create (
        [this, aw] (int result)
        {
            if (result == 1)
            {
                const auto name = juce::File::createLegalFileName (aw->getTextEditorContents ("name").trim());
                if (name.isNotEmpty())
                {
                    auto dir = presetDir();
                    dir.createDirectory();
                    const auto file = dir.getChildFile (name + ".json");

                    auto* obj = new juce::DynamicObject();
                    obj->setProperty ("tool", "GRAB");
                    if (block != nullptr)
                    {
                        obj->setProperty ("serial", block->serialNumber);
                        obj->setProperty ("firmware", block->versionNumber);
                    }
                    auto* values = new juce::DynamicObject();
                    for (auto& kv : pendingValues)   // all items incl. the 5D curve dimensions
                        values->setProperty (juce::String ((int) kv.first), kv.second);
                    obj->setProperty ("values", juce::var (values));
                    file.replaceWithText (juce::JSON::toString (juce::var (obj)));

                    populatePresetBox();
                    setStatus ("Preset saved: " + name);
                }
            }
            delete aw;
        }), false);
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    // Secret dev shortcut: Ctrl+Alt+Shift+R forces a local RISE preview (synthetic data,
    // no hardware). Each press toggles the verified (RISE 2) / unverified (old RISE) view.
    // Sibling shortcuts: +P previews a synthetic ROLI Piano page, +L a Piano M / LUMI Keys,
    // +G a GRAND, +B a Lightpad, +A the BLOCKS app LED preview (runs the built-in demo, no device).
    const auto mods = key.getModifiers();
    if (mods.isCtrlDown() && mods.isAltDown() && mods.isShiftDown())
    {
        switch (key.getKeyCode())
        {
            case 'R': forceRisePreview();  return true;
            case 'P': forcePianoPreview(); return true;
            case 'L': forceLumiPreview();  return true;
            case 'G': forceGrandPreview(); return true;
            case 'B': forceLightpadPreview(); return true;
            case 'C': forceControlPreview();  return true;
            case 'A': { auto* p = new AppInspectorPanel();
                        p->setDeviceLoader ([this] { return appLoadTargetName(); },
                                            [this] (const juce::String& s, const juce::Array<juce::File>& sp) { return loadAppToDevice (s, sp); });
                        p->setUseDeviceArtV2 (deviceArtV2);
                        p->previewDemo();
                        openDialog (p, "BLOCKS app inspector (experimental)"); return true; }
            default:  break;
        }
    }
    return false;
}

void MainComponent::forceRisePreview()
{
    if (source != nullptr) { source->setActive (false); source.reset(); }
    block = nullptr;
    stopTimer();

    if (rise2Page == nullptr)
    {
        rise2Page = std::make_unique<Rise2Component> (*logger);
        addAndMakeVisible (*rise2Page);
        rise2Page->onDeviceInfo = [this] (juce::String name, juce::String fw, float batt, juce::String transport)
        { deviceInfo.setInfo (name, fw, batt, transport); };
        rise2Page->onStatus = [this] (juce::String s) { setStatus (s); };
        setBlocksControlsVisible (false);
    }

    if (risePreviewVerified) keyboardView.setKeyboardRange (48, 49);   // RISE 2: 49 keys, MIDI 48..96
    else                     keyboardView.setKeyboardRange (48, 25);   // original RISE: 25 keys, MIDI 48..72
    keyboardView.setFamily (KeyboardView::Family::rise);
    keyboardView.setBlocks (1);
    keyboardView.setVisible (true);
    rise2Page->previewSyntheticState (risePreviewVerified);
    // Spell out model + firmware so it's clear the Min/Max difference is firmware-driven (fw 2.x honours
    // them, fw 1.x ignores + hides them), not a 49-vs-25-key thing.
    setStatus (juce::String (risePreviewVerified
                   ? "RISE 2 preview - fw 2.0.2, 49 keys (Strike/Press/Lift Min/Max shown; honoured on fw 2.x)."
                   : "Original RISE preview - fw 1.1.8, 25 keys (Min/Max hidden; fw 1.x ignores those writes).")
               + "  Ctrl+Alt+Shift+R to toggle.");
    risePreviewVerified = ! risePreviewVerified;   // next press shows the other
    resized();
}

// Build a synthetic config page for a device we may not have on hand. Metadata comes from the
// vendored library's own default table (authentic names/ranges/types/options), with the items
// a ROLI Piano reports (see PIANO.md) marked active and given representative values.
void MainComponent::forcePianoPreview()
{
    if (! simConfig.empty()) { connect (seaprobe::Transport::Auto); return; }  // toggle off

    if (source != nullptr) { source->setActive (false); source.reset(); }
    block = nullptr;
    stopTimer();
    if (rise2Page != nullptr) { removeChildComponent (rise2Page.get()); rise2Page.reset(); }
    setBlocksControlsVisible (true);
    presetBar.setVisible (false);   // bar is the visible preset control; presetBox is the model   // presets are Seaboard-only for now

    using CT = roli::Block::ConfigMetaData::ConfigType;
    const auto mk = [] (int id, juce::int32 val, const char* name, CT type, int mn, int mx,
                        const char* group, std::initializer_list<const char*> opts)
    {
        const char* arr[roli::Block::ConfigMetaData::numOptionNames] = {};
        int i = 0; for (auto* o : opts) if (i < roli::Block::ConfigMetaData::numOptionNames) arr[i++] = o;
        return roli::Block::ConfigMetaData ((juce::uint32) id, val, { mn, mx }, true, name, type, arr, group);
    };

    // The items a Piano 49 reports (PIANO.md), with representative values. Scale (22) and the
    // tracking items get their names from applyConfigOverrides in rebuildRows.
    simConfig.clear();
    auto add = [&] (roli::Block::ConfigMetaData m, juce::int32 v) { simConfig.push_back ({ m, v }); };
    add (mk (2, 1, "MIDI Mode", CT::options, 0, 2, "MIDI Settings", { "Multi Channel", "MPE", "Single Channel" }), 1);
    add (mk (9, 15, "No. MIDI Channels", CT::integer, 1, 15, "MIDI Settings", {}), 15);
    add (mk (3, 48, "Pitch Bend Range", CT::integer, 0, 96, "Pitch", {}), 48);
    add (mk (4, 0, "Octave", CT::integer, -4, 3, "Pitch", {}), 0);
    add (mk (5, 0, "Transpose", CT::integer, -11, 11, "Pitch", {}), 0);
    add (mk (41, 2, "Key Pitch Bend Amount", CT::integer, 1, 12, "Pitch", {}), 2);
    add (mk (10, 70, "Strike Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 70);
    add (mk (11, 64, "Glide Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 64);
    add (mk (13, 90, "Pressure Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 90);
    add (mk (14, 40, "Lift Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 40);
    add (mk (15, 0, "Fixed Velocity", CT::boolean, 0, 1, "Sensitivity", {}), 0);
    add (mk (16, 100, "Fixed Velocity Value", CT::integer, 1, 127, "Sensitivity", {}), 100);
    add (mk (20, 0, "Active Mode", CT::options, 0, 3, "Play mode", { "Mode 1", "Mode 2", "Mode 3", "Mode 4" }), 0);
    add (mk (22, 6 /* Blues: shows the Scale dropdown off its default */, "Scale", CT::integer, 0, 18, "Play mode", {}), 6);
    add (mk (27, 0, "Key", CT::options, 0, 11, "Play mode",
             { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }), 0);
    add (mk (30, 2, "Pitch Bend Tracking", CT::integer, 1, 4, "Play mode", {}), 2);
    add (mk (32, 1, "Pressure Tracking", CT::options, 0, 1, "Play mode", { "Poly Aftertouch", "Channel Pressure" }), 1);
    add (mk (34, (juce::int32) 0xFF3D0707, "Global Key Color", CT::colour, 0, 0, "Colors", {}), (juce::int32) 0xFF3D0707);
    add (mk (35, (juce::int32) 0xFF0A84FF, "Root Key Color", CT::colour, 0, 0, "Colors", {}), (juce::int32) 0xFF0A84FF);
    add (mk (36, 80, "Brightness", CT::integer, 0, 100, "Colors", {}), 80);
    add (mk (47, 64, "Pedal Control Change", CT::integer, 0, 127, "Pedal", {}), 64);
    add (mk (48, 0, "Pedal Type", CT::options, 0, 1, "Pedal", { "Sustain", "Expression" }), 0);
    add (mk (100, 1 /* User: enables scale lighting */, "Color Scheme", CT::options, 0, 4, "Mode 1",
             { "Pro", "User", "Piano", "Stage", "Rainbow" }), 1);
    add (mk (102, 1, "Enable Pitch Bend", CT::boolean, 0, 1, "Mode 1", {}), 1);
    add (mk (103, 1, "Enable Pressure", CT::boolean, 0, 1, "Mode 1", {}), 1);

    keyboardView.setFamily (KeyboardView::Family::lumi);   // ROLI Piano is a flat light-up keybed (LUMI family), not a keywave
    keyboardView.setOctaves (4);   // Piano 49 ≈ 4 octaves
    keyboardView.setBlocks (1);
    keyboardView.setVisible (true);
    setStatus ("ROLI Piano preview (simulated, no hardware).  Ctrl+Alt+Shift+P to exit.");
    if (logger != nullptr) logger->line ("DEV: ROLI Piano preview (" + juce::String ((int) simConfig.size()) + " synthetic items)");
    rebuildRows();
    updateLumiKeyboardColours();   // light the keyboard from the synthetic scale/key/colours
}

// Secret dev shortcut (Ctrl+Alt+Shift+C): a synthetic Control Block config page - the decoded
// ids 0/64/66-75/76-95 at firmware defaults, so you can eyeball the per-button CC + mode editors and
// the On/Off colour wells without a control block to hand. Repeated presses CYCLE the graphic/type
// Loop -> Live -> Touch (the config is identical - one firmware - so only the drawn block art and the
// status line change), then a 4th press exits. Lets you see all three button layouts.
void MainComponent::forceControlPreview()
{
    controlPreviewStep = (controlPreviewStep + 1) % 5;   // 0 Loop, 1 Live, 2 Touch, 3 Developer, 4 -> exit
    if (controlPreviewStep == 4)
    {
        controlPreviewStep = -1;
        connect (seaprobe::Transport::Auto);             // toggle off, back to live device scan
        return;
    }

    const auto sub = controlPreviewStep == 1 ? KeyboardView::Control::live
                   : controlPreviewStep == 2 ? KeyboardView::Control::touch
                   : controlPreviewStep == 3 ? KeyboardView::Control::developer
                                             : KeyboardView::Control::loop;
    const char* subName = controlPreviewStep == 1 ? "Live" : controlPreviewStep == 2 ? "Touch"
                        : controlPreviewStep == 3 ? "Developer" : "Loop";

    if (source != nullptr) { source->setActive (false); source.reset(); }
    block = nullptr;
    stopTimer();
    if (rise2Page != nullptr) { removeChildComponent (rise2Page.get()); rise2Page.reset(); }
    setBlocksControlsVisible (true);
    presetBar.setVisible (false);   // bar is the visible preset control; presetBox is the model

    using CT = roli::Block::ConfigMetaData::ConfigType;
    const auto mk = [] (int id, juce::int32 val, const char* name, CT type, int mn, int mx, const char* group)
    {
        const char* arr[roli::Block::ConfigMetaData::numOptionNames] = {};
        return roli::Block::ConfigMetaData ((juce::uint32) id, val, { mn, mx }, true, name, type, arr, group);
    };
    auto add  = [&] (roli::Block::ConfigMetaData m, juce::int32 v) { simConfig.push_back ({ m, v }); };
    auto pack = [] (int cc, int mode) { return (100 << 24) | (0x7F << 17) | (0 << 10) | ((cc & 0x7F) << 3) | (mode & 0x7); };

    simConfig.clear();
    add (mk (0,  2, "MIDI Channel", CT::integer, 0, 16, "MIDI Settings"), 2);
    add (mk (64, 1, "Button Mode",  CT::integer, 0, 2,  "MIDI Settings"), 1);   // -> options in rebuildRows
    for (int i = 0; i < 10; ++i)                                                 // buttons default CC 102..111, gate
        add (mk (66 + i, pack (102 + i, 2), "Button", CT::integer, 0, 0, "Buttons"), pack (102 + i, 2));
    static const juce::int32 onCol[10] = { (juce::int32) 0xFF00FFFF, (juce::int32) 0xFFFF3B30, (juce::int32) 0xFF34C759,
        (juce::int32) 0xFFFF2D55, (juce::int32) 0xFFFFD60A, (juce::int32) 0xFF5AC8FA, (juce::int32) 0xFFFF9500,
        (juce::int32) 0xFF0A84FF, (juce::int32) 0xFFBF5AF2, (juce::int32) 0xFF30D158 };
    // group/name below are overridden by applyConfigOverrides (-> "Buttons", "On/Off colour") so the
    // colours interleave with their button rows in one card.
    for (int i = 0; i < 10; ++i) add (mk (76 + i, onCol[i], "On",  CT::colour, 0, 0, "Buttons"), onCol[i]);
    for (int i = 0; i < 10; ++i) add (mk (86 + i, (juce::int32) 0xFFFFFFFF, "Off", CT::colour, 0, 0, "Buttons"), (juce::int32) 0xFFFFFFFF);

    std::vector<KeyboardView::Tile> tiles;
    KeyboardView::Tile t; t.uid = 1; t.family = KeyboardView::Family::control; t.control = sub;
    t.ux = 0; t.uy = 0; t.uw = 2; t.uh = 1;
    tiles.push_back (t);
    keyboardView.setLayout (tiles);
    keyboardView.setVisible (true);
    setStatus (juce::String ("Control Block preview (") + subName
               + ", simulated, no hardware).  Ctrl+Alt+Shift+C cycles Loop/Live/Touch, then exits.");
    if (logger != nullptr) logger->line ("DEV: Control Block preview (" + juce::String ((int) simConfig.size()) + " synthetic items)");
    rebuildRows();
}

// Secret dev shortcut (Ctrl+Alt+Shift+L): a synthetic Piano M / LUMI Keys page. The Piano M is
// the rebranded LUMI Keys and reports the same BLOCKS config items as the ROLI Piano minus Glide
// and the pedal, with four modes' Color Scheme (29 items / 9 sections, per LUMI.md). Layout only,
// no hardware — handy for eyeballing the colour picker and the per-mode cards.
void MainComponent::forceLumiPreview()
{
    if (! simConfig.empty()) { connect (seaprobe::Transport::Auto); return; }  // toggle off

    if (source != nullptr) { source->setActive (false); source.reset(); }
    block = nullptr;
    stopTimer();
    if (rise2Page != nullptr) { removeChildComponent (rise2Page.get()); rise2Page.reset(); }
    setBlocksControlsVisible (true);
    presetBar.setVisible (false);   // bar is the visible preset control; presetBox is the model   // presets are Seaboard-only for now

    using CT = roli::Block::ConfigMetaData::ConfigType;
    const auto mk = [] (int id, juce::int32 val, const char* name, CT type, int mn, int mx,
                        const char* group, std::initializer_list<const char*> opts)
    {
        const char* arr[roli::Block::ConfigMetaData::numOptionNames] = {};
        int i = 0; for (auto* o : opts) if (i < roli::Block::ConfigMetaData::numOptionNames) arr[i++] = o;
        return roli::Block::ConfigMetaData ((juce::uint32) id, val, { mn, mx }, true, name, type, arr, group);
    };

    simConfig.clear();
    auto add = [&] (roli::Block::ConfigMetaData m, juce::int32 v) { simConfig.push_back ({ m, v }); };

    add (mk (2, 1, "MIDI Mode", CT::options, 0, 2, "MIDI Settings", { "Multi Channel", "MPE", "Single Channel" }), 1);
    add (mk (9, 15, "No. MIDI Channels", CT::integer, 1, 15, "MIDI Settings", {}), 15);
    add (mk (3, 48, "Pitch Bend Range", CT::integer, 0, 96, "Pitch", {}), 48);
    add (mk (4, 0, "Octave", CT::integer, -4, 5, "Pitch", {}), 0);          // Piano M octave range is -4..5
    add (mk (5, 0, "Transpose", CT::integer, -11, 11, "Pitch", {}), 0);
    add (mk (41, 2, "Key Pitch Bend Amount", CT::integer, 1, 12, "Pitch", {}), 2);
    add (mk (10, 70, "Strike Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 70);  // no Glide (11) on a Piano M
    add (mk (13, 90, "Pressure Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 90);
    add (mk (14, 40, "Lift Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 40);
    add (mk (15, 0, "Fixed Velocity", CT::boolean, 0, 1, "Sensitivity", {}), 0);
    add (mk (16, 100, "Fixed Velocity Value", CT::integer, 1, 127, "Sensitivity", {}), 100);
    add (mk (20, 0, "Active Mode", CT::options, 0, 3, "Play mode", { "Mode 1", "Mode 2", "Mode 3", "Mode 4" }), 0);
    add (mk (22, 6, "Scale", CT::integer, 0, 18, "Play mode", {}), 6);
    add (mk (27, 0, "Key", CT::options, 0, 11, "Play mode",
             { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }), 0);
    add (mk (30, 2, "Pitch Bend Tracking", CT::integer, 1, 4, "Play mode", {}), 2);
    add (mk (32, 1, "Pressure Tracking", CT::options, 0, 1, "Play mode", { "Poly Aftertouch", "Channel Pressure" }), 1);
    add (mk (34, (juce::int32) 0xFF0A84FF, "Global Key Color", CT::colour, 0, 0, "Colors", {}), (juce::int32) 0xFF0A84FF);
    add (mk (35, (juce::int32) 0xFFFF2D55, "Root Key Color", CT::colour, 0, 0, "Colors", {}), (juce::int32) 0xFFFF2D55);
    add (mk (36, 80, "Brightness", CT::integer, 0, 100, "Colors", {}), 80);

    // Four modes, each with its own Color Scheme + Enable Pitch Bend / Pressure (ids +7 per mode).
    // Static group names so the const char* they're passed as stays valid for the whole session.
    static const char* const modeGroups[] = { "Mode 1", "Mode 2", "Mode 3", "Mode 4" };
    for (int m = 0; m < 4; ++m)
    {
        const int base = 100 + 7 * m;
        const char* group = modeGroups[m];
        add (mk (base,     m == 0 ? 1 : 0, "Color Scheme", CT::options, 0, 4, group,
                 { "Pro", "User", "Piano", "Stage", "Rainbow" }), m == 0 ? 1 : 0);
        add (mk (base + 2, 1, "Enable Pitch Bend", CT::boolean, 0, 1, group, {}), 1);
        add (mk (base + 3, 1, "Enable Pressure",   CT::boolean, 0, 1, group, {}), 1);
    }

    keyboardView.setFamily (KeyboardView::Family::lumi);
    keyboardView.setOctaves (2);   // Piano M / LUMI = 24 keys ≈ 2 octaves
    keyboardView.setBlocks (1);
    keyboardView.setVisible (true);
    setStatus ("Piano M / LUMI Keys preview (simulated, no hardware).  Ctrl+Alt+Shift+L to exit.");
    if (logger != nullptr) logger->line ("DEV: Piano M / LUMI preview (" + juce::String ((int) simConfig.size()) + " synthetic items)");
    rebuildRows();
    updateLumiKeyboardColours();   // light the keyboard from the synthetic scale/key/colours
}

// The GRAND is a 0x78 RISE-family device, fully supported (read + write; see RISE-GRAND.md). A real
// GRAND routes to the RISE page from its decoded 0x3a reply. This dev shortcut previews that GRAND
// page (4D, 3 pedals) from a synthetic reply, no hardware.
void MainComponent::forceGrandPreview()
{
    if (grandPreview)   // toggle off -> back to a real device
    {
        grandPreview = false;
        if (rise2Page != nullptr) { removeChildComponent (rise2Page.get()); rise2Page.reset(); }
        setBlocksControlsVisible (true);
        connect (seaprobe::Transport::Auto);
        return;
    }

    if (source != nullptr) { source->setActive (false); source.reset(); }
    block = nullptr;
    simConfig.clear();
    stopTimer();
    if (rise2Page == nullptr)
    {
        rise2Page = std::make_unique<Rise2Component> (*logger);
        addAndMakeVisible (*rise2Page);
        rise2Page->onDeviceInfo = [this] (juce::String name, juce::String fw, float batt, juce::String transport)
        { deviceInfo.setInfo (name, fw, batt, transport); };
        rise2Page->onStatus = [this] (juce::String s) { setStatus (s); };
    }
    setBlocksControlsVisible (false);
    grandPreview = true;

    keyboardView.setFamily (KeyboardView::Family::grand);
    keyboardView.setOctaves (5);   // GRAND is large
    keyboardView.setBlocks (1);
    keyboardView.setVisible (true);
    rise2Page->previewSyntheticGrand();
    if (logger != nullptr) logger->line ("DEV: Seaboard GRAND preview (RISE page, preliminary 4D/3-pedal)");
    resized();
}

// Secret dev shortcut (Ctrl+Alt+Shift+B): the Lightpad's decoded config page, plus a synthetic DNA
// arrangement (Seaboard + two Lightpad/Control columns) so the topology tiling is visible without
// hardware. Values are from the DB Lightpad profiles; the layout mimics the Dashboard screenshots.
void MainComponent::forceLightpadPreview()
{
    if (! simConfig.empty()) { connect (seaprobe::Transport::Auto); return; }  // toggle off

    if (source != nullptr) { source->setActive (false); source.reset(); }
    block = nullptr;
    stopTimer();
    if (rise2Page != nullptr) { removeChildComponent (rise2Page.get()); rise2Page.reset(); }
    setBlocksControlsVisible (true);
    presetBar.setVisible (false);   // bar is the visible preset control; presetBox is the model   // presets are Seaboard-only for now

    using CT = roli::Block::ConfigMetaData::ConfigType;
    const auto mk = [] (int id, juce::int32 val, const char* name, CT type, int mn, int mx,
                        const char* group, std::initializer_list<const char*> opts)
    {
        const char* arr[roli::Block::ConfigMetaData::numOptionNames] = {};
        int i = 0; for (auto* o : opts) if (i < roli::Block::ConfigMetaData::numOptionNames) arr[i++] = o;
        return roli::Block::ConfigMetaData ((juce::uint32) id, val, { mn, mx }, true, name, type, arr, group);
    };

    // The 25 items a Lightpad reports (DB profile #15, fw 1.1.0). Scale (22), Chord (24) and
    // Glide/Slide Tracking (30/31) get their names from applyConfigOverrides in rebuildRows.
    simConfig.clear();
    auto add = [&] (roli::Block::ConfigMetaData m, juce::int32 v) { simConfig.push_back ({ m, v }); };
    add (mk (2, 1, "MIDI Mode", CT::options, 0, 2, "MIDI Settings", { "Multi Channel", "MPE", "Single Channel" }), 1);
    add (mk (3, 48, "Pitch Bend Range", CT::integer, 0, 96, "MIDI Settings", {}), 48);
    add (mk (9, 15, "No. MIDI Channels", CT::integer, 1, 15, "MIDI Settings", {}), 15);
    add (mk (40, 0, "MPE Zone", CT::options, 0, 1, "MIDI Settings", { "Lower Zone", "Upper Zone" }), 0);
    add (mk (4, 0, "Octave", CT::integer, -4, 6, "Pitch", {}), 0);
    add (mk (5, 0, "Transpose", CT::integer, -11, 11, "Pitch", {}), 0);
    add (mk (6, 74, "Slide CC", CT::integer, 0, 127, "Play mode", {}), 74);
    add (mk (7, 2, "Slide Mode", CT::options, 0, 2, "Play mode", { "Absolute", "Relative Unipolar", "Relative Bipolar" }), 2);
    add (mk (17, 0, "Piano Mode", CT::boolean, 0, 1, "Play mode", {}), 0);
    add (mk (18, 0, "Glide Rate", CT::integer, 0, 127, "Play mode", {}), 0);
    add (mk (19, 0, "Glide Lock Enable", CT::boolean, 0, 1, "Play mode", {}), 0);
    add (mk (20, 4, "Mode", CT::integer, 1, 5, "Play mode", {}), 4);
    add (mk (22, 0, "Scale", CT::integer, 0, 18, "Play mode", {}), 0);
    add (mk (23, 0, "Hide Mode", CT::boolean, 0, 1, "Play mode", {}), 0);
    add (mk (24, 0, "Chord", CT::integer, 0, 14, "Play mode", {}), 0);
    add (mk (30, 1, "Glide Tracking", CT::integer, 1, 4, "Play mode", {}), 1);
    add (mk (31, 1, "Slide Tracking", CT::integer, 1, 4, "Play mode", {}), 1);
    add (mk (32, 1, "Pressure Tracking", CT::options, 0, 5, "Play mode",
             { "Poly Aftertouch", "Last Played", "Highest", "Lowest", "Disabled", "Hardest" }), 1);
    add (mk (10, 50, "Strike Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 50);
    add (mk (11, 100, "Glide Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 100);
    add (mk (12, 127, "Slide Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 127);
    add (mk (13, 72, "Pressure Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 72);
    add (mk (14, 127, "Lift Sensitivity", CT::integer, 0, 127, "Sensitivity", {}), 127);
    add (mk (15, 0, "Fixed Velocity", CT::boolean, 0, 1, "Sensitivity", {}), 0);
    add (mk (16, 127, "Fixed Velocity Value", CT::integer, 1, 127, "Sensitivity", {}), 127);

    // Synthetic DNA arrangement: a Seaboard (6x3) beside two Lightpad(2x2)+Control(2x1) columns.
    std::vector<KeyboardView::Tile> tiles;
    auto tile = [] (juce::uint64 uid, KeyboardView::Family fam, float x, float y, float w, float h, int oct)
    {
        KeyboardView::Tile t; t.uid = uid; t.family = fam; t.ux = x; t.uy = y; t.uw = w; t.uh = h; t.octaves = oct; return t;
    };
    tiles.push_back (tile (101, KeyboardView::Family::block,    0, 0, 6, 3, 2));
    tiles.push_back (tile (102, KeyboardView::Family::lightpad, 6, 0, 2, 2, 0));
    tiles.push_back (tile (103, KeyboardView::Family::control,  6, 2, 2, 1, 0));
    tiles.back().control = KeyboardView::Control::touch;   // preview: show the per-type control art
    tiles.push_back (tile (104, KeyboardView::Family::lightpad, 8, 0, 2, 2, 0));
    tiles.push_back (tile (105, KeyboardView::Family::control,  8, 2, 2, 1, 0));
    tiles.back().control = KeyboardView::Control::loop;
    tiles.push_back (tile (106, KeyboardView::Family::lightpad, 10, 0, 2, 2, 0));
    tiles.push_back (tile (107, KeyboardView::Family::control, 10, 2, 2, 1, 0));
    tiles.back().control = KeyboardView::Control::live;
    keyboardView.setLayout (tiles);
    keyboardView.setSelected ({ 102 });   // highlight the Lightpad, dim the rest (demo the selection look)
    keyboardView.setVisible (true);

    setStatus ("Lightpad + DNA arrangement preview (simulated, no hardware).  Ctrl+Alt+Shift+B to exit.");
    if (logger != nullptr) logger->line ("DEV: Lightpad preview (" + juce::String ((int) simConfig.size()) + " synthetic items, 5-tile layout)");
    rebuildRows();
    resized();
}

// Feed the Live-keys strip the physical key span and the octave/transpose shift so its C labels read
// correctly. Called when Live keys opens and whenever Octave/Transpose change.
void MainComponent::updateLiveStripRange()
{
    // RISE / GRAND: match the device's real keybed (e.g. RISE 2 = 49 keys) instead of the Seaboard's
    // 24, so the strip is the right width and note-based touches land on the right keys.
    if (rise2Page != nullptr)
    {
        const int lo  = keyboardView.getKeyboardLow();
        const int cnt = keyboardView.getKeyboardCount() > 0 ? keyboardView.getKeyboardCount() : 25;
        liveStrip.setRange (lo, cnt);
        keystrokeMap.setRange (lo, cnt);
        liveStrip.setLabelShift (0);       // RISE octave label-tracking can follow later
        keystrokeMap.setLabelShift (0);
        return;
    }

    liveStrip.setRange (48, 24);   // Seaboard Block: 24 keys C3..B4 (matches the device art's keys)
    keystrokeMap.setRange (48, 24);

    // Live keys shows the physical key you're on, octave-adjusted - so the labels stay on C and track
    // the Octave setting. Transpose is a MIDI-output transform (it doesn't move which key you press),
    // so it's deliberately NOT applied here: a C key reads C6, not A#5, whatever the transpose.
    int oct = 0;
    if (block != nullptr)
    {
        const auto maxId = block->getMaxConfigIndex();
        for (juce::uint32 id = 0; id < maxId; ++id)
        {
            auto meta = block->getLocalConfigMetaData (id);
            if (juce::String (meta.name) != "Octave") continue;
            auto pv = pendingValues.find (meta.item);
            oct = pv != pendingValues.end() ? (int) pv->second : (int) block->getLocalConfigValue (id);
            break;
        }
    }
    liveStrip.setLabelShift (oct * 12);
    keystrokeMap.setLabelShift (oct * 12);
}

void MainComponent::updatePresetBar()
{
    const int id = presetBox.getSelectedId();
    const bool real = id > 0 && id < kPresetSaveAs;
    presetBar.setName (real ? presetBox.getText() : juce::String ("Preset..."), ! real);
}

void MainComponent::stepPreset (int dir)
{
    const int n = presetBox.getNumItems();
    int cur = presetBox.getSelectedItemIndex();
    if (cur < 0) cur = dir > 0 ? -1 : n;   // nothing selected: start before the first / after the last
    for (int i = cur + dir; i >= 0 && i < n; i += dir)
    {
        const int id = presetBox.getItemId (i);   // 0 for headings / separators
        if (id > 0 && id < kPresetSaveAs)
        {
            presetBox.setSelectedItemIndex (i, juce::sendNotification);   // applies + updates the bar
            return;
        }
    }
}

void MainComponent::updateSensitivityLayout()
{
    // Below Fred's ~760 fold the 5D inspector drops below the graph as a horizontal strip, so the
    // sensitivity card needs to grow. Decide from the grid's available width (the sensitivity card is
    // full-width, so the graph gets exactly this), and keep the graph's own narrow flag in step.
    if (sensGraph == nullptr || sensitivityCard == nullptr) return;
    const int availW = juce::jmax (260, viewport.getWidth() - 14);
    const bool narrow = availW < 740;
    sensGraph->setNarrow (narrow);
    sensitivityCard->setItemHeight (sensGraph.get(),
                                    narrow ? SensitivityGraph::narrowHeight : SensitivityGraph::fullHeight);
}

void MainComponent::layoutDrawingTile (juce::Rectangle<int> tile)
{
    // Fit the device art (or the compact keystroke map) inside the tile, and - when the Device|Keys
    // toggle shows - reserve a column for it on the right so it always clears the drawing, never
    // floating over it. Keeps the drawing tile self-contained on both the BLOCKS and RISE pages.
    const int padX = grab::theme::space::tilePadX, padY = grab::theme::space::tilePadY;
    const bool showToggle = keyboardView.isVisible();   // keyboardView visibility == "has a keyboard device"
    viewToggle.setVisible (showToggle);
    keystrokeMap.setVisible (showToggle && drawingIsMap);

    auto drawArea = tile.reduced (padX, 6);   // small vertical inset so the art fills the compact band
    if (showToggle)
    {
        auto col = drawArea.removeFromRight (viewToggle.preferredWidth());
        viewToggle.setBounds (col.removeFromTop (viewToggle.preferredHeight()));
        drawArea.removeFromRight (grab::theme::space::gutter);   // gap between art and toggle
    }
    // Keep the graphic from growing beyond the band if the tile is ever taller than Fred's device zone.
    const int artMaxH = 116;
    if (drawArea.getHeight() > artMaxH)
        drawArea = drawArea.withSizeKeepingCentre (drawArea.getWidth(), artMaxH);

    // Show the device art or the compact keystroke map; the hidden one gets no bounds.
    if (showToggle && drawingIsMap) { keystrokeMap.setBounds (drawArea); keyboardView.setBounds ({}); }
    else if (keyboardView.isVisible()) keyboardView.setBounds (drawArea);
}

void MainComponent::setDrawingView (bool map)
{
    if (drawingIsMap == map)
        return;
    drawingIsMap = map;
    viewToggle.setIndex (map ? 1 : 0, false);
    if (map) updateLiveStripRange();   // make sure the compact map has the right range/labels
    resized();
    setTransient (map ? grab::u8 ("Showing the keystroke map.")
                      : grab::u8 ("Showing the device drawing."), false);
}

void MainComponent::enterLiveKeys (bool on)
{
    if (liveKeys == on || rise2Page != nullptr)   // BLOCKS keyboard page only (for now)
        return;
    if (on && ! keyboardView.isVisible())          // only a keyboard device can be "played"
        return;
    liveKeys = on;

    // Fred's layout: the sensitivity curves stay (the viewport is clipped to just that card) and the
    // Live-keys strip fills the space below, replacing only the control cards. The top band stays too.
    viewport.setScrollBarsShown (! on, false);   // no scrolling while clipped to the sensitivity card
    liveStrip.setVisible (on);
    liveKeysLabel.setVisible (on);
    backToSettingsBtn.setVisible (on);
    if (on) { liveStrip.clearTouches(); updateLiveStripRange(); }

    setTransient (on ? "Live keys: play the device to see where and how hard you press."
                     : "Back to the settings.", ! on);
    resized();
    repaint();
}

namespace
{
    // The bento top band: three tiles (device drawing | dashboard | controls). Shared by the BLOCKS
    // and RISE pages so they stay identical. splitTopBand removes the band (+ its gutter) from r.
    struct TopBand  { juce::Rectangle<int> band, draw, dash, ctrl; };
    struct CtrlSlots { juce::Rectangle<int> preset, reload, save, autosave, tools, conn, status, liveView, read; };

    TopBand splitTopBand (juce::Rectangle<int>& r)
    {
        const int gutter = grab::theme::space::gutter;
        TopBand tb;

        // Narrow (Fred's < 760 fold): the drawing goes full-width on its own row, then the dashboard
        // and controls sit side by side beneath it - three tiles across becomes one-over-two.
        if (r.getWidth() < 740)
        {
            const int drawH = 120;    // full-width drawing row (matches the full band)
            const int infoH = 120;    // dashboard / controls row
            tb.band = r.removeFromTop (drawH + gutter + infoH);
            r.removeFromTop (gutter);
            auto band = tb.band;
            band.removeFromRight (14);   // align with the scrolling cards (the viewport reserves the scrollbar)
            tb.draw = band.removeFromTop (drawH);
            band.removeFromTop (gutter);
            const int ctrlW = juce::jlimit (210, 300, band.getWidth() * 2 / 5);
            tb.ctrl = band.removeFromRight (ctrlW); band.removeFromRight (gutter);
            tb.dash = band;   // dashboard takes the rest of the info row
            return tb;
        }

        tb.band = r.removeFromTop (120);   // Fred's device zone height; the art centres at ~96px
        r.removeFromTop (gutter);
        auto band = tb.band;
        band.removeFromRight (14);   // align with the scrolling cards below (the viewport reserves the scrollbar)
        // Fred's toprow proportions: controls a fixed 240, the drawing the widest fixed tile, the
        // dashboard flexible in the middle (at 920 this gives 446 / 210 / 240).
        const int ctrlW = 240;
        tb.ctrl = band.removeFromRight (ctrlW); band.removeFromRight (gutter);
        const int drawW = juce::jlimit (280, 446, band.getWidth() - 200);   // keep >=200 for the dashboard
        tb.draw = band.removeFromLeft (drawW); band.removeFromLeft (gutter);
        tb.dash = band;   // the dashboard fills the flexible middle
        return tb;
    }

    CtrlSlots splitCtrlSlots (juce::Rectangle<int> ctrlTile)
    {
        const int padX = grab::theme::space::tilePadX;
        const int rowH = 30, gap = 5;
        auto c = ctrlTile.reduced (padX, 10);
        CtrlSlots s;
        s.preset = c.removeFromTop (rowH); c.removeFromTop (gap);
        auto rs = c.removeFromTop (rowH);
        s.reload = rs.removeFromLeft (juce::jmin (92, rs.getWidth() / 2)); rs.removeFromLeft (gap); s.save = rs;
        c.removeFromTop (gap);
        // Fred's dev-act: [live view][read] | Autosave switch | [tools], all 30px icons but Autosave.
        auto at = c.removeFromTop (rowH);
        s.liveView = at.removeFromLeft (30);
        s.read     = at.removeFromLeft (30);
        at.removeFromLeft (8);
        s.tools    = at.removeFromRight (30);
        s.autosave = at;
        s.conn   = {};   // connection type lives in the device menu now
        s.status = {};   // status is shown in the footer (Fred's layout), freeing the band to 3 rows
        return s;
    }
}

void MainComponent::resized()
{
    footer.setBounds (getLocalBounds().removeFromBottom (26));   // full-width strip at the very bottom
    auto r = getLocalBounds().withTrimmedBottom (26).reduced (grab::theme::space::gutter);
    drawTileR = dashTileR = ctrlTileR = {};   // cleared unless the three-tile band is built below

    // The RISE page owns its own reload/save/info/viewport, so when it's shown lay out
    // only the controls that still apply (Diagnose, Transport, Advanced) and hand it the
    // rest of the window. (The BLOCKS-only controls are hidden by setBlocksControlsVisible.)
    if (rise2Page != nullptr)
    {
        // Same three-tile bento as the BLOCKS page. The RISE page fills the whole content area (and
        // passes clicks through to this band); MainComponent owns the drawing / dashboard / Tools /
        // Connection / status, and hands Rise2 the slots for its own Preset / Read / Save / Autosave.
        deviceInfo.setStyle (DeviceInfoBar::Style::dashboard);
        toolsIconBtn.setVisible (true);   // re-shown here (setBlocksControlsVisible hid it for this page)
        advancedBtn.setBounds ({}); diagnoseBtn.setBounds ({}); contributeBtn.setBounds ({});
        transportLabel.setBounds ({}); blockLabel.setBounds ({});

        const auto full = r;            // the page covers the whole content area
        rise2Page->setBounds (full);

        auto work = full;               // compute the band within a copy; work -> below-band area
        const auto tb = splitTopBand (work);
        drawTileR = tb.draw; dashTileR = tb.dash; ctrlTileR = tb.ctrl;
        const int padX = grab::theme::space::tilePadX, padY = grab::theme::space::tilePadY;

        layoutDrawingTile (tb.draw);   // reserve the toggle's column so it clears the art here too
        {
            auto d = tb.dash.reduced (padX, padY);
            if (deviceMenuBtn.isVisible()) { deviceMenuBtn.setBounds (d.removeFromTop (24)); d.removeFromTop (4); }
            deviceInfo.setBounds (d);
        }
        const auto s = splitCtrlSlots (tb.ctrl);
        toolsIconBtn.setBounds (s.tools);
        transportBox.setBounds ({});   // connection type is in the DeviceMenu callout now
        statusLabel.setBounds (s.status);

        const auto off = full.getPosition();   // Rise2 children are in its local coords
        rise2Page->setBentoControls (s.preset - off, s.reload - off, s.save - off, s.autosave - off,
                                     work.getY() - full.getY());
        return;
    }

    // --- Bento top row: three tiles, device drawing | dashboard | controls ---------------------
    deviceInfo.setStyle (DeviceInfoBar::Style::dashboard);
    // These three live in the Tools menu now; keep them as hidden logic owners on this page.
    advancedBtn.setBounds ({}); diagnoseBtn.setBounds ({}); contributeBtn.setBounds ({});
    transportLabel.setBounds ({}); blockLabel.setBounds ({});

    const int padX = grab::theme::space::tilePadX, padY = grab::theme::space::tilePadY;
    const auto tb = splitTopBand (r);
    drawTileR = tb.draw; dashTileR = tb.dash; ctrlTileR = tb.ctrl;

    // Drawing tile: the device art centred by KeyboardView, with the Device|Keys view toggle in a
    // reserved column on the right so it sits beside the art rather than over it.
    layoutDrawingTile (tb.draw);

    // Dashboard tile: the device-name dropdown heading on top, then the labelled device facts.
    {
        auto d = tb.dash.reduced (padX, padY);
        if (deviceMenuBtn.isVisible()) { deviceMenuBtn.setBounds (d.removeFromTop (24)); d.removeFromTop (4); }
        deviceInfo.setBounds (d);
    }

    // Controls tile: preset; read + save; autosave + tools; transient status.
    // (Connection type moved into the DeviceMenu callout, per Fred.)
    {
        const auto s = splitCtrlSlots (tb.ctrl);
        presetBox.setBounds (s.preset);   // model: bounds anchor the popup; presetBar is drawn on top
        presetBar.setBounds (s.preset);
        reloadButton.setBounds (s.reload);
        saveButton.setBounds (s.save);
        liveViewBtn.setBounds (s.liveView);
        readIconBtn.setBounds (s.read);
        autosaveToggle.setBounds (s.autosave);
        toolsIconBtn.setBounds (s.tools);
        transportBox.setBounds ({});   // model only; menu drives it
        statusLabel.setBounds (s.status);
    }

    // Live keys: keep the sensitivity curves (viewport clipped to that card), dock the strip below.
    if (liveKeys)
    {
        viewport.setBounds (r);                               // full width so the grid lays out correctly
        updateSensitivityLayout();
        layoutCardGrid (viewport, rowHolder, cards, "Sensitivity");   // positions the sensitivity card at the top
        const int sensH = sensitivityCard != nullptr ? sensitivityCard->getBottom() : 240;

        auto area = r;
        viewport.setBounds (area.removeFromTop (juce::jmin (sensH, area.getHeight())));   // show just the sensitivity
        viewport.setViewPosition (0, 0);
        area.removeFromTop (grab::theme::space::gutter);

        auto head = area.removeFromTop (22);
        backToSettingsBtn.setBounds (head.removeFromRight (150));
        liveKeysLabel.setBounds (head);
        area.removeFromTop (8);
        liveStrip.setBounds (area);          // fills the rest of the window below the curves
        busyLabel.setBounds (area);
        return;
    }

    viewport.setBounds (r);
    busyLabel.setBounds (r);   // overlay centred over the content area (shown during a reset)
    updateSensitivityLayout();

    // Control-block page (has a "Buttons" card): give that card the width and keep MIDI Settings slim,
    // so its busy per-button rows fit without a very wide window. The Seaboard keyboard page lays its
    // settings cards in two 50% columns (MIDI output | Expression, then Keyboard | Play mode).
    // Everything else uses the responsive grid.
    bool controlPage = false, seaboardPage = false, hasExpr = false;
    for (auto& c : cards)
    {
        if (c->getTitle() == "Buttons")     controlPage  = true;
        if (c->getTitle() == "MIDI output") seaboardPage = true;
        if (c->getTitle() == "Expression")  hasExpr      = true;
    }
    if (controlPage)
        layoutControlCards (viewport, rowHolder, cards, "Buttons");
    else if (seaboardPage && hasExpr)
        layoutTwoColumnCards (viewport, rowHolder, cards, "Sensitivity");
    else
        layoutCardGrid (viewport, rowHolder, cards, "Sensitivity");
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));

    // The bento top-row tiles (BLOCKS page). Empty rects on the RISE page / when there's no art.
    g.setColour (grab::theme::panel);
    for (auto t : { drawTileR, dashTileR, ctrlTileR })
        if (! t.isEmpty())
            g.fillRoundedRectangle (t.toFloat(), grab::theme::radius::tile);

    // The controls (MPE) tile: Fred's row rules - a horizontal divider between each of the three
    // rows (preset / sync+save / actions) and a vertical one splitting the sync status from Save.
    if (! ctrlTileR.isEmpty())
    {
        const auto s = splitCtrlSlots (ctrlTileR);
        g.setColour (grab::theme::divider);
        const float lx = (float) s.preset.getX(), rx = (float) s.preset.getRight();
        auto hline = [&] (int yMid) { g.fillRect (juce::Rectangle<float> (lx, (float) yMid - 0.5f, rx - lx, 1.0f)); };
        hline ((s.preset.getBottom() + s.reload.getY()) / 2);
        hline ((s.save.getBottom()  + s.autosave.getY()) / 2);
        const float vx = (float) (s.reload.getRight() + s.save.getX()) * 0.5f;
        g.fillRect (juce::Rectangle<float> (vx - 0.5f, (float) s.reload.getY(), 1.0f, (float) s.reload.getHeight()));
    }
}
