// ConfigOverrides — app-level metadata fixes for config items that the library
// exposes as plain integers but which are really enumerations. roli_blocks_basics
// itself notes "Should be options" for some of these but ships them as integers,
// so we override the ConfigMetaData here rather than patching the vendored library.
//
// Add more entries as the option names are confirmed from ROLI Dashboard.

#pragma once

#include <roli_blocks_basics/roli_blocks_basics.h>

namespace seaprobe
{

/** If `meta` is a config item we have better metadata for, rewrite it in place
    (e.g. integer -> options with named choices). No-op otherwise. */
inline void applyConfigOverrides (roli::Block::ConfigMetaData& meta)
{
    using CT = roli::Block::ConfigMetaData::ConfigType;

    // Control Block (Live / Loop / Touch) config - the device leaves ids 64-95 unnamed. Decoded from
    // ROLI's "Control Block Default Program.littlefoot": mode, reset, 10 packed button configs, and
    // 10 On + 10 Off button colours. These ids are control-block-exclusive (standard BLOCKS config is
    // < 64 or >= 100). The packed button data gets a split CC/mode editor in rebuildRows; here we at
    // least name it, and the colours become editable colour wells.
    {
        const int id = (int) meta.item;
        static const char* const ctlMode[] = { "Internal", "MIDI CC", "SysEx" };
        if (id == 64)
        {
            meta.name  = "Button Mode";
            meta.type  = CT::options;
            meta.range = { 0, 2 };
            for (int i = 0; i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                meta.optionNames[i] = (i < 3) ? juce::String (ctlMode[i]) : juce::String();
            return;
        }
        if (id == 65)             { meta.name = "Reset configs (set 0)"; return; }
        // Button data + its on/off colours all live in one "Buttons" card; rebuildRows interleaves
        // each button with its two colour rows, so the colour labels read as sub-rows of the button above.
        if (id >= 66 && id <= 75) { meta.name = "Button " + juce::String (id - 66 + 1); meta.group = "Buttons"; return; }  // shown as CC + mode
        if (id >= 76 && id <= 85) { meta.name = "On colour";  meta.type = CT::colour; meta.group = "Buttons"; return; }
        if (id >= 86 && id <= 95) { meta.name = "Off colour"; meta.type = CT::colour; meta.group = "Buttons"; return; }
    }

    // Chord (id 24): confirmed from ROLI Dashboard. Value 0 = Off.
    static const char* const chordNames[] = {
        "Off", "Octave", "Fifth", "Major", "minor", "Sus4", "Sus2", "7th",
        "Major7", "minor7", "9th", "minor9", "Diminished", "Augmented", "m7b5"
    };

    // Glide/Slide Tracking (ids 30/31): the vendored SDK lists these as
    // { Multi-Channel, Last Played, Highest, Lowest } with min 1, so value 1 wrongly
    // read as "Multi-Channel". The device actually encodes value 1 = Last Played —
    // confirmed against ROLI Dashboard and a Piano-mode read (raw 1 shown as "Last
    // Played"), and matching our RISE note (1 Last Played, 2 Highest, 3 Lowest). The
    // Block adds Multi-Channel as the 4th value. Range (1..4) is kept as the device
    // reports it; combo index = value - range.start, so names are listed for values 1..4.
    static const char* const trackNames[] = { "Last Played", "Highest", "Lowest", "Multi-Channel" };

    // Scale (id 22): the library ships this as a plain integer 0..18 ("Should be options").
    // Names are in device order from ROLI Dashboard's LittleFoot library (Scale.littlefoot),
    // contributed and tested on a ROLI Piano 49 (fw 1.5.0) by Legitimate_Horror_72. Value 0 =
    // Major. With the active
    // mode's Color Scheme set to User, the Piano lights only the in-scale keys natively — see
    // PIANO.md. (19 names need numOptionNames >= 19; raised to 20 in the vendored lib, see P3.)
    static const char* const scaleNames[] = {
        "Major", "Minor", "Harmonic Minor", "Pentatonic Neutral", "Pentatonic Major",
        "Pentatonic Minor", "Blues", "Dorian", "Phrygian", "Lydian", "Mixolydian", "Locrian",
        "Whole Tone", "Arabic (A)", "Arabic (B)", "Japanese", "Ryukyu", "8-Tone Spanish", "Chromatic"
    };

    // Color Scheme, per mode slot (ids 100/107/114/121 = mode 0..3). The library ships these as
    // plain integers; the names and order are from ROLI Dashboard and PIANO.md, and value 2 = Piano
    // was confirmed from lluisgerard's full Piano M Dashboard capture (issue #11). With a mode's
    // scheme set to User (1) the Piano/LUMI lights only the in-scale keys natively - see PIANO.md.
    static const char* const schemeNames[] = { "Pro", "User", "Piano", "Stage", "Rainbow" };

    switch ((roli::BlocksProtocol::BlockConfigId) meta.item)
    {
        case roli::BlocksProtocol::chord:
        {
            const int count = (int) (sizeof (chordNames) / sizeof (chordNames[0]));
            meta.type  = CT::options;
            meta.range = { 0, count - 1 };
            for (int i = 0; i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                meta.optionNames[i] = (i < count) ? juce::String (chordNames[i]) : juce::String();
            return;
        }

        case roli::BlocksProtocol::xTrackingMode:   // Glide Tracking
        case roli::BlocksProtocol::yTrackingMode:   // Slide Tracking
        {
            meta.type = CT::options;   // keep the device-reported range (1..4)
            const int span = meta.range.getEnd() - meta.range.getStart() + 1;
            const int have = (int) (sizeof (trackNames) / sizeof (trackNames[0]));
            for (int i = 0; i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                meta.optionNames[i] = (i < span && i < have) ? juce::String (trackNames[i]) : juce::String();
            return;
        }

        case roli::BlocksProtocol::scale:
        {
            const int count = (int) (sizeof (scaleNames) / sizeof (scaleNames[0]));
            meta.type  = CT::options;
            meta.range = { 0, count - 1 };
            for (int i = 0; i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                meta.optionNames[i] = (i < count) ? juce::String (scaleNames[i]) : juce::String();
            return;
        }

        case roli::BlocksProtocol::mode:
        {
            // Lightpad Note Grid "Mode" (id 20) is the grid SIZE: value N lays out an N x N pad grid
            // (ROLI's Note app and the third-party Block Dashboard both list 5x5 / 4x4 / 3x3 / 2x2; value 1
            // is a single pad - matching issue #48's "single-note play" patch, whose mode = 1). The library
            // ships it as a bare integer 1..5, so show the named grid size instead of a lone number.
            static const char* const gridNames[] = { "1x1", "2x2", "3x3", "4x4", "5x5" };
            const int count = (int) (sizeof (gridNames) / sizeof (gridNames[0]));
            meta.type  = CT::options;
            meta.range = { 1, count };   // value N -> index N-1 -> "NxN"
            for (int i = 0; i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                meta.optionNames[i] = (i < count) ? juce::String (gridNames[i]) : juce::String();
            return;
        }

        case roli::BlocksProtocol::mode0_colorType:
        case roli::BlocksProtocol::mode1_colorType:
        case roli::BlocksProtocol::mode2_colorType:
        case roli::BlocksProtocol::mode3_colorType:
        {
            const int count = (int) (sizeof (schemeNames) / sizeof (schemeNames[0]));
            meta.type  = CT::options;
            meta.range = { 0, count - 1 };
            for (int i = 0; i < roli::Block::ConfigMetaData::numOptionNames; ++i)
                meta.optionNames[i] = (i < count) ? juce::String (schemeNames[i]) : juce::String();
            return;
        }

        default:
            return;
    }
}

} // namespace seaprobe
