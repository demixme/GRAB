// GrandRecoveryPanel - "Recover Seaboard GRAND (microSD)" (Advanced >).
//
// A first-gen Seaboard GRAND is an onboard-Linux device (Voipac i.MX6 "REX" module, Equator onboard),
// NOT a MIDI-reflashable MCU. When its engine won't come up (sound-dial LED spins forever, not seen by
// Dashboard/Equator, still works as a USB-MIDI controller) the fix is ROLI/Luminary's official one:
// re-image its two microSD cards (Blue = sound/data, Yellow = bootloader+OS). See RISE-GRAND.md.
//
// This panel guides the owner through it: verify GRAND ownership (a serial unlock), download + checksum
// the official images from demix.me, then HAND OFF the actual card write to a trusted imager (it never
// writes a raw disk itself - picking the wrong device would wipe the user's own drive). It also walks the
// teardown/reassembly. BLOCKS/RISE firmware flashing is the separate FlashPanel; this is GRAND-only.
//
// Phase 1: ownership = a format-valid GRAND serial typed from the unit's plate. Phase 2 adds signed URLs,
// a serial-plate photo path for fully-dead units, and maintainer approval.

#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include <thread>
#include <atomic>
#include <vector>
#include <set>

#include "Theme.h"

class GrandRecoveryPanel  : public juce::Component
{
public:
    explicit GrandRecoveryPanel (juce::String connectedProduct = {})
        : product (std::move (connectedProduct))
    {
        addAndMakeVisible (title);
        title.setFont (grab::theme::type::fontAt (20.0f, 2));
        title.setColour (juce::Label::textColourId, grab::theme::accent);

        addAndMakeVisible (info);
        info.setJustificationType (juce::Justification::topLeft);
        info.setMinimumHorizontalScale (1.0f);
        info.setFont (grab::theme::type::fontAt (15.0f));

        addChildComponent (serialEntry);
        serialEntry.setTextToShowWhenEmpty ("GRAND serial (SBG-...), from the plate on the unit",
                                            grab::theme::textPrimary.withAlpha (0.45f));
        serialEntry.setFont (grab::theme::type::fontAt (15.0f));
        serialEntry.setInputRestrictions (24, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-");
        serialEntry.onTextChange = [this] { refreshButtons(); };

        addChildComponent (commands);
        commands.setMultiLine (true);
        commands.setReadOnly (true);
        commands.setFont (juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
        commands.setColour (juce::TextEditor::backgroundColourId, grab::theme::windowBg.darker (0.3f));
        commands.setColour (juce::TextEditor::textColourId,       grab::theme::textPrimary);

        addAndMakeVisible (status);
        status.setJustificationType (juce::Justification::centredLeft);
        status.setFont (grab::theme::type::fontAt (14.0f));
        status.setColour (juce::Label::textColourId, grab::theme::textPrimary.withAlpha (0.8f));

        addChildComponent (copyBtn);
        copyBtn.setButtonText ("Copy commands");
        copyBtn.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (commands.getText()); setStatusText ("Copied to clipboard."); };

        addChildComponent (openFolderBtn);
        openFolderBtn.setButtonText ("Show downloaded files");
        openFolderBtn.onClick = [this] { if (downloadDir.isDirectory()) downloadDir.revealToUser(); };

        addAndMakeVisible (backBtn);
        backBtn.setButtonText ("Back");
        backBtn.onClick = [this] { if (step > Step::Intro) { step = (Step) ((int) step - 1); applyStep(); } };

        addAndMakeVisible (primaryBtn);
        primaryBtn.onClick = [this] { onPrimary(); };

        addAndMakeVisible (closeBtn);
        closeBtn.setButtonText ("Close");
        closeBtn.onClick = [this]
        {
            cancel = true;
            if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
                juce::MessageManager::callAsync ([dw] { delete dw; });
        };

        fetchManifest();          // async: pull file names / sizes / sha256 up front
        applyStep();
        setSize (660, 560);
    }

    ~GrandRecoveryPanel() override { cancel = true; if (worker.joinable()) worker.join(); }

    void paint (juce::Graphics& g) override { g.fillAll (grab::theme::windowBg); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (16);
        title.setBounds (r.removeFromTop (28));
        r.removeFromTop (6);

        auto bottom = r.removeFromBottom (34);
        closeBtn.setBounds (bottom.removeFromRight (90));
        bottom.removeFromRight (8);
        primaryBtn.setBounds (bottom.removeFromRight (190));
        bottom.removeFromRight (8);
        backBtn.setBounds (bottom.removeFromRight (80));
        r.removeFromBottom (6);
        status.setBounds (r.removeFromBottom (24));
        r.removeFromBottom (6);

        // Step-specific controls occupy the band under the info text.
        if (serialEntry.isVisible())
            serialEntry.setBounds (r.removeFromBottom (30));
        if (copyBtn.isVisible() || openFolderBtn.isVisible())
        {
            auto row = r.removeFromBottom (30);
            if (copyBtn.isVisible())       copyBtn.setBounds (row.removeFromLeft (150));
            row.removeFromLeft (8);
            if (openFolderBtn.isVisible()) openFolderBtn.setBounds (row.removeFromLeft (180));
            r.removeFromBottom (6);
        }
        if (commands.isVisible())
            commands.setBounds (r.removeFromBottom (juce::jmin (150, r.getHeight() / 2)));
        r.removeFromBottom (6);

        info.setBounds (r);
    }

private:
    enum class Step { Intro, Download, Write, Hardware, Done };

    struct FileEntry { juce::String id, name, role, slot, sha256, downloadUrl; juce::int64 bytes = 0; };

    static constexpr const char* kEndpoint = "https://demix.me/grab/v1/grand";

    //==============================================================================
    void applyStep()
    {
        serialEntry.setVisible (false);
        commands.setVisible (false);
        copyBtn.setVisible (false);
        openFolderBtn.setVisible (false);
        backBtn.setEnabled (step != Step::Intro && ! busy);

        switch (step)
        {
            case Step::Intro:
                title.setText ("Recover Seaboard GRAND - before you start", juce::dontSendNotification);
                info.setText (introText(), juce::dontSendNotification);
                serialEntry.setVisible (true);
                primaryBtn.setButtonText ("Verify & continue");
                break;

            case Step::Download:
                title.setText ("Download the recovery images", juce::dontSendNotification);
                info.setText (downloadText(), juce::dontSendNotification);
                openFolderBtn.setVisible (downloadDir.isDirectory());
                primaryBtn.setButtonText (downloadsVerified() ? "Continue" : "Choose folder & download...");
                break;

            case Step::Write:
                title.setText ("Write the two microSD cards", juce::dontSendNotification);
                info.setText (writeText(), juce::dontSendNotification);
                commands.setText (buildCommands(), juce::dontSendNotification);
                commands.setVisible (true);
                copyBtn.setVisible (true);
                openFolderBtn.setVisible (downloadDir.isDirectory());
                primaryBtn.setButtonText ("I've written both cards");
                break;

            case Step::Hardware:
                title.setText ("Fit the cards & reassemble", juce::dontSendNotification);
                info.setText (hardwareText(), juce::dontSendNotification);
                primaryBtn.setButtonText ("Done");
                break;

            case Step::Done:
                title.setText ("Recovery complete", juce::dontSendNotification);
                info.setText (doneText(), juce::dontSendNotification);
                primaryBtn.setButtonText ("Close");
                break;
        }
        refreshButtons();
        resized();
    }

    void onPrimary()
    {
        if (busy) return;
        switch (step)
        {
            case Step::Intro:
                serial = normaliseSerial (serialEntry.getText());
                if (serial.isEmpty()) { setStatusText ("That doesn't look like a GRAND serial (expected SBG-...)."); return; }
                unlockAndAdvance();
                break;

            case Step::Download:
                if (downloadsVerified()) { step = Step::Write; applyStep(); }
                else chooseFolderAndDownload();
                break;

            case Step::Write:    step = Step::Hardware; applyStep(); break;
            case Step::Hardware: step = Step::Done;     applyStep(); break;
            case Step::Done:     closeBtn.triggerClick(); break;
        }
    }

    void refreshButtons()
    {
        if (step == Step::Intro)
            primaryBtn.setEnabled (! busy && normaliseSerial (serialEntry.getText()).isNotEmpty());
        else if (step == Step::Download)
            primaryBtn.setEnabled (! busy);
        else
            primaryBtn.setEnabled (! busy);
    }

    //==============================================================================
    // Serial check mirrors the server's grand_norm_serial(): SBG + 4..24 of [A-Z0-9-].
    static juce::String normaliseSerial (const juce::String& raw)
    {
        auto s = raw.removeCharacters (" \t").toUpperCase();
        if (! s.startsWith ("SBG")) return {};
        if (s.length() < 7 || s.length() > 27) return {};
        for (auto c : s)
            if (! (juce::CharacterFunctions::isLetterOrDigit (c) || c == '-')) return {};
        return s;
    }

    //==============================================================================
    void fetchManifest()
    {
        juce::Component::SafePointer<GrandRecoveryPanel> safe (this);
        std::thread ([safe]
        {
            juce::WebInputStream web (juce::URL (kEndpoint), false);
            web.withExtraHeaders ("User-Agent: GRAB\r\nAccept: application/json");
            web.withConnectionTimeout (15000);
            web.withNumRedirectsToFollow (6);
            juce::String bodyStr;
            if (web.connect (nullptr) && web.getStatusCode() == 200)
                bodyStr = web.readEntireStreamAsString();
            auto body = std::make_shared<juce::var> (juce::JSON::parse (bodyStr));
            juce::MessageManager::callAsync ([safe, body] { if (auto* p = safe.getComponent()) p->applyManifest (*body); });
        }).detach();
    }

    void applyManifest (const juce::var& v)
    {
        files.clear();
        if (auto* arr = v.getProperty ("files", {}).getArray())
            for (auto& f : *arr)
            {
                FileEntry e;
                e.id     = f.getProperty ("id", {}).toString();
                e.name   = f.getProperty ("name", {}).toString();
                e.role   = f.getProperty ("role", {}).toString();
                e.slot   = f.getProperty ("slot", {}).toString();
                e.sha256 = f.getProperty ("sha256", {}).toString().toLowerCase();
                e.bytes  = (juce::int64) (double) f.getProperty ("bytes", 0);
                if (e.id.isNotEmpty() && e.name.isNotEmpty()) files.push_back (e);
            }
        osVersion  = v.getProperty ("osVersion", "2.0.0").toString();
        disclaimer = v.getProperty ("disclaimer", {}).toString();
        if (step == Step::Intro) info.setText (introText(), juce::dontSendNotification);
    }

    //==============================================================================
    void unlockAndAdvance()
    {
        setBusy (true, "Verifying serial...");
        const auto s = serial;
        juce::Component::SafePointer<GrandRecoveryPanel> safe (this);
        std::thread ([safe, s]
        {
            // Build the JSON POST body { "action":"unlock", "serial":"..." }.
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("action", "unlock");
            o->setProperty ("serial", s);
            const juce::String body = juce::JSON::toString (juce::var (o.get()));

            juce::URL url = juce::URL (kEndpoint).withPOSTData (body);
            juce::WebInputStream web (url, true);
            web.withExtraHeaders ("User-Agent: GRAB\r\nContent-Type: application/json\r\nAccept: application/json");
            web.withConnectionTimeout (15000);
            web.withNumRedirectsToFollow (6);
            const bool ok = web.connect (nullptr);
            const int code = ok ? web.getStatusCode() : 0;
            auto resp = std::make_shared<juce::var> (ok ? juce::JSON::parse (web.readEntireStreamAsString()) : juce::var());
            juce::MessageManager::callAsync ([safe, code, resp]
            {
                if (auto* p = safe.getComponent()) p->onUnlockResult (code, *resp);
            });
        }).detach();
    }

    void onUnlockResult (int code, const juce::var& resp)
    {
        setBusy (false, {});
        if (code != 200 || ! (bool) resp.getProperty ("ok", false))
        {
            const auto err = resp.getProperty ("error", {}).toString();
            setStatusText (code == 0 ? "Couldn't reach the recovery server. Check your connection and retry."
                                     : ("Server declined: " + (err.isNotEmpty() ? err : juce::String ("HTTP ") + juce::String (code))));
            return;
        }
        // Rebuild the file list from the unlock response - it carries every field (name/role/slot/
        // bytes/sha256/downloadUrl), so this works even if the earlier public-manifest GET failed.
        if (auto* arr = resp.getProperty ("files", {}).getArray())
        {
            std::vector<FileEntry> next;
            for (auto& fv : *arr)
            {
                FileEntry e;
                e.id          = fv.getProperty ("id", {}).toString();
                e.name        = fv.getProperty ("name", {}).toString();
                e.role        = fv.getProperty ("role", {}).toString();
                e.slot        = fv.getProperty ("slot", {}).toString();
                e.sha256      = fv.getProperty ("sha256", {}).toString().toLowerCase();
                e.bytes       = (juce::int64) (double) fv.getProperty ("bytes", 0);
                e.downloadUrl = fv.getProperty ("downloadUrl", {}).toString();
                if (e.id.isNotEmpty() && e.name.isNotEmpty() && e.downloadUrl.isNotEmpty()) next.push_back (e);
            }
            if (! next.empty()) files = std::move (next);
        }
        if (files.empty()) { setStatusText ("Server unlocked but returned no files - please retry."); return; }
        setStatusText ("Serial accepted. Choose a folder and download the two recovery images.");
        step = Step::Download;
        applyStep();
    }

    //==============================================================================
    bool downloadsVerified() const
    {
        if (files.empty()) return false;
        for (auto& e : files) if (! verified.count (e.id)) return false;
        return true;
    }

    void chooseFolderAndDownload()
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a folder to download the GRAND recovery images into",
                                                       juce::File::getSpecialLocation (juce::File::userDesktopDirectory));
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [this] (const juce::FileChooser& fc)
            {
                const auto dir = fc.getResult();
                if (dir.isDirectory()) startDownload (dir);
            });
    }

    void startDownload (juce::File dir)
    {
        if (worker.joinable()) { cancel = true; worker.join(); }
        cancel = false;
        downloadDir = dir;
        setBusy (true, "Starting download...");

        auto jobs = std::make_shared<std::vector<FileEntry>> (files);
        const auto outDir = dir;
        juce::Component::SafePointer<GrandRecoveryPanel> safe (this);
        worker = std::thread ([safe, jobs, outDir]
        {
            int okCount = 0;
            for (auto& e : *jobs)
            {
                auto* self = safe.getComponent();
                if (self == nullptr || self->cancel) break;
                if (e.downloadUrl.isEmpty()) { setStatus (safe, "Missing download URL for " + e.name); continue; }

                const auto dest = outDir.getChildFile (e.name);
                setStatus (safe, "Downloading " + e.name + " ...");
                if (! httpDownload (e.downloadUrl, dest, e.bytes, safe)) { setStatus (safe, "Download failed: " + e.name); continue; }

                setStatus (safe, "Verifying " + e.name + " ...");
                const auto got = sha256Of (dest);
                if (got.equalsIgnoreCase (e.sha256))
                {
                    markVerified (safe, e.id);
                    ++okCount;
                }
                else
                {
                    dest.deleteFile();
                    setStatus (safe, "Checksum mismatch on " + e.name + " - deleted. Please retry.");
                }
            }
            const int total = (int) jobs->size();
            juce::MessageManager::callAsync ([safe, okCount, total]
            {
                if (auto* p = safe.getComponent())
                {
                    p->setBusy (false, {});
                    p->setStatusText (okCount == total
                        ? "All " + juce::String (total) + " images downloaded and checksum-verified."
                        : "Verified " + juce::String (okCount) + " of " + juce::String (total) + " - retry to finish.");
                    p->applyStep();
                }
            });
        });
    }

    // Chunked HTTP Range download. demix.me's shared hosting caps a single response body at
    // ~1 GB, so a whole-file GET silently truncates a multi-GB image; fetching in bounded Range
    // slices keeps every response small (and gives natural resume). grand.php answers single-range
    // requests with 206 + Content-Range, including offsets past the cap (verified on the live host).
    static bool httpDownload (const juce::String& url, const juce::File& dest, juce::int64 expected,
                              juce::Component::SafePointer<GrandRecoveryPanel> safe)
    {
        if (expected <= 0) return false;                 // the GRAND manifest always supplies the size
        const juce::int64 chunk = 256LL * 1024 * 1024;   // 256 MiB - well under the host's ~1 GB cap

        dest.deleteFile();
        juce::FileOutputStream out (dest);
        if (! out.openedOk()) return false;

        juce::HeapBlock<char> buf (1 << 16);
        juce::int64 done = 0;
        while (done < expected)
        {
            const juce::int64 start = done;
            const juce::int64 end   = juce::jmin (start + chunk, expected) - 1; // inclusive
            const juce::int64 want  = end - start + 1;
            const juce::String range = "bytes=" + juce::String (start) + "-" + juce::String (end);

            bool chunkOk = false;
            for (int attempt = 0; attempt < 3 && ! chunkOk; ++attempt)
            {
                auto* self = safe.getComponent();
                if (self == nullptr || self->cancel) { out.flush(); dest.deleteFile(); return false; }

                out.setPosition (start);               // (re)write this slice from its start
                out.truncate();

                juce::WebInputStream web (juce::URL (url), false);
                web.withExtraHeaders ("User-Agent: GRAB\r\nRange: " + range);
                web.withConnectionTimeout (20000);
                web.withNumRedirectsToFollow (6);
                if (! web.connect (nullptr)) continue;  // transient - retry this slice

                const int code = web.getStatusCode();
                // Require the server to honour the Range (206). A 200 is only safe when this one
                // slice is the whole file; otherwise the host would send capped full content.
                const bool wholeFile = (start == 0 && want == expected);
                if (! (code == 206 || (code == 200 && wholeFile)))
                {
                    if (code >= 400) return false;      // hard error - give up
                    continue;                           // unexpected - retry
                }

                juce::int64 got = 0;
                bool readErr = false;
                while (got < want)
                {
                    auto* s2 = safe.getComponent();
                    if (s2 == nullptr || s2->cancel) { out.flush(); dest.deleteFile(); return false; }
                    const int n = web.read (buf, (int) juce::jmin ((juce::int64) (1 << 16), want - got));
                    if (n <= 0) { readErr = true; break; }
                    out.write (buf, (size_t) n);
                    got += n;
                    setStatusPct (safe, dest.getFileName(), (int) (100.0 * (double) (start + got) / (double) expected));
                }
                if (! readErr && got == want) { done = start + want; chunkOk = true; }
            }
            if (! chunkOk) { out.flush(); dest.deleteFile(); return false; }
        }
        out.flush();
        return done == expected;
    }

    static juce::String sha256Of (const juce::File& f)
    {
        juce::FileInputStream in (f);
        if (! in.openedOk()) return {};
        juce::SHA256 hash (in);
        return hash.toHexString().toLowerCase();
    }

    //==============================================================================
    // Platform-appropriate write commands (GRAB never writes the card itself).
    juce::String buildCommands() const
    {
        juce::File blue, yellow;
        for (auto& e : files)
        {
            const auto p = downloadDir.getChildFile (e.name);
            if (e.id == "blue")   blue   = p;
            if (e.id == "yellow") yellow = p;
        }

       #if JUCE_WINDOWS
        juce::String s;
        s << "Use balenaEtcher (recommended) or Win32 Disk Imager - GRAB does not write the card itself.\r\n"
          << "In Etcher: Flash from file -> select the image -> select your card-reader drive -> Flash.\r\n"
          << "In Win32 Disk Imager: set the file filter to *.* to see the .data/.img, pick the card's drive\r\n"
          << "letter (NOT your system drive!), then Write. Afterwards Windows may offer to 'format' the\r\n"
          << "card - always click Cancel, never format.\r\n\r\n"
          << "  Blue  -> " << blue.getFullPathName()   << "\r\n"
          << "  Yellow-> " << yellow.getFullPathName() << "\r\n";
        if (auto hints = removableHints(); hints.isNotEmpty())
            s << "\r\nRemovable drives detected (likely your card reader): " << hints << "\r\n";
        return s;
       #elif JUCE_MAC
        return juce::String (
            "Run `diskutil list` to find your card's /dev/diskN, then (replacing diskN):\r\n\r\n")
          + "  diskutil unmountDisk /dev/diskN\r\n"
          + "  sudo dd if=\"" + blue.getFullPathName()   + "\" of=/dev/rdiskN bs=131072\r\n\r\n"
          + "Then insert the OTHER card and repeat with the Yellow image:\r\n\r\n"
          + "  diskutil unmountDisk /dev/diskN\r\n"
          + "  sudo dd if=\"" + yellow.getFullPathName() + "\" of=/dev/rdiskN bs=131072\r\n\r\n"
          + "Double-check diskN each time - dd to the wrong disk will wipe it. (rdiskN is faster than diskN.)";
       #else
        return juce::String (
            "Run `lsblk` to find your card's /dev/sdX, then (replacing sdX):\r\n\r\n")
          + "  sudo dd if=\"" + blue.getFullPathName()   + "\" of=/dev/sdX bs=131072 status=progress conv=fsync\r\n\r\n"
          + "Then insert the OTHER card and repeat with the Yellow image:\r\n\r\n"
          + "  sudo dd if=\"" + yellow.getFullPathName() + "\" of=/dev/sdX bs=131072 status=progress conv=fsync\r\n\r\n"
          + "Double-check sdX each time - dd to the wrong disk will wipe it.";
       #endif
    }

    static juce::String removableHints()
    {
        juce::Array<juce::File> roots;
        juce::File::findFileSystemRoots (roots);
        juce::StringArray out;
        for (auto& root : roots)
            if (root.isOnRemovableDrive())
                out.add (root.getFullPathName());
        return out.joinIntoString (", ");
    }

    //==============================================================================
    juce::String introText() const
    {
        juce::String s;
        s << "This recovers a first-generation Seaboard GRAND whose sound engine won't start "
          << "(sound-dial LED spinning forever, not seen by Dashboard/Equator, but still works as a "
          << "USB-MIDI controller). The GRAND is a small onboard-Linux computer, so this is not a MIDI "
          << "fix - you'll re-image its two internal microSD cards with ROLI's official images, then GRAB "
          << "walks you through fitting them.\n\n";
        if (disclaimer.isNotEmpty())
            s << disclaimer << "\n\n";
        s << "You'll need: a Torx M4 screwdriver, a microSD card reader, and the two cards from the unit "
          << "(or two spare cards, each 4 GB or larger).\n\n"
          << "To unlock the official images, enter your GRAND's serial (the SBG-... number on the unit's "
          << "plate) below.";
        if (! product.isEmpty() && product.containsIgnoreCase ("grand"))
            s << "\n\n(Connected device: " << product << ".)";
        return s;
    }

    juce::String downloadText() const
    {
        juce::String s;
        s << "GRAB will download ROLI's two recovery images (seaboard-os-" << osVersion << ") and verify "
          << "each against its SHA-256 before you write anything:\n\n";
        for (auto& e : files)
        {
            const bool ok = verified.count (e.id) > 0;
            s << "  - " << e.name << "  (" << e.role << " -> " << e.slot << ", "
              << juce::File::descriptionOfSizeInBytes (e.bytes) << ")"
              << (ok ? "   verified" : "") << "\n";
        }
        s << "\nTotal ~5.4 GB - a large download; pick a folder with room. These images are ROLI/Luminary "
          << "property, for your own GRAND's recovery; please don't redistribute them.";
        return s;
    }

    juce::String writeText() const
    {
        return juce::String (
            "Images verified. Now write each image to a microSD card with a trusted imager - GRAB does NOT "
            "write the card itself, because selecting the wrong disk would erase it.\n\n"
            "Write the Blue image to one card and the Yellow image to the other. Either card can be 4 GB or "
            "larger. Keep track of which is which - Blue goes in the top slot, Yellow in the bottom.");
    }

    juce::String hardwareText() const
    {
        return juce::String (
            "Fitting the cards (full steps are in ROLI's repair PDF):\n\n"
            "1. Unplug everything. With a Torx M4, remove the 13 countersunk screws (and brass feet) from "
            "the underside and lift the chassis carefully, keywave side up.\n"
            "2. Lift the top chassis near the sound dial and DISCONNECT the blue sound-dial wire first - "
            "then the top lifts off, exposing the PCB.\n"
            "3. Remove the REX module (keep its blue foam heat-sink pad). Cards may be taped down.\n"
            "4. Fit the written cards: BLUE in the top slot (SD1), YELLOW in the bottom slot (SD2).\n"
            "5. Refit the REX module (2 mm gap, wire tucked under), reconnect the sound-dial wire, reassemble.\n"
            "6. Power on: the sound-dial LED cycles for about a minute (a first-boot update pass), then "
            "settles at the 12 o'clock position = success.");
    }

    juce::String doneText() const
    {
        return juce::String (
            "That's it. Reconnect the GRAND over USB and open ROLI Dashboard (or GRAB) to confirm it's "
            "recognised - if GRAB reads its settings, the engine is back.\n\n"
            "If the sound dial still spins after the ~1-minute update cycle, re-check that both cards were "
            "written to completion (Blue in top / Yellow in bottom) and seated fully, and that the sound-dial "
            "wire is reconnected.");
    }

    //==============================================================================
    void setStatusText (const juce::String& s) { status.setText (s, juce::dontSendNotification); }

    void setBusy (bool b, const juce::String& msg)
    {
        busy = b;
        if (msg.isNotEmpty()) setStatusText (msg);
        refreshButtons();
        backBtn.setEnabled (step != Step::Intro && ! busy);
        closeBtn.setEnabled (! busy);
    }

    static void setStatus (juce::Component::SafePointer<GrandRecoveryPanel> safe, const juce::String& s)
    { juce::MessageManager::callAsync ([safe, s] { if (auto* p = safe.getComponent()) p->setStatusText (s); }); }

    static void setStatusPct (juce::Component::SafePointer<GrandRecoveryPanel> safe, const juce::String& name, int pct)
    { juce::MessageManager::callAsync ([safe, name, pct] { if (auto* p = safe.getComponent()) p->setStatusText ("Downloading " + name + "  [" + juce::String (pct) + "%]"); }); }

    static void markVerified (juce::Component::SafePointer<GrandRecoveryPanel> safe, const juce::String& id)
    { juce::MessageManager::callAsync ([safe, id] { if (auto* p = safe.getComponent()) p->verified.insert (id); }); }

    //==============================================================================
    juce::String product, serial, osVersion { "2.0.0" }, disclaimer;
    std::vector<FileEntry> files;
    std::set<juce::String> verified;
    juce::File downloadDir;

    Step step = Step::Intro;
    bool busy = false;

    juce::Label      title, info, status;
    juce::TextEditor serialEntry, commands;
    juce::TextButton backBtn, primaryBtn, closeBtn, copyBtn, openFolderBtn;

    std::unique_ptr<juce::FileChooser> chooser;
    std::thread       worker;
    std::atomic<bool> cancel { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GrandRecoveryPanel)
};
