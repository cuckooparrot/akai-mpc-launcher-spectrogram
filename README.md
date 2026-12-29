# Spectrogram for MPC

![Spectrogram — a woman's hair flowing into a spectrogram](screenshots/hero-woman-hair-spectrogram.png)

A WAV file browser and spectrogram viewer for Akai MPC One
(MPC OS 3.11+) that opens over the MPC screen without stopping the
MPC. Your project stays loaded.

By **CuckooParrot & Musey** — https://cuckooparrot.com

Version 3.24.4.

## What's new in 3.24.4

- New launcher icon: a big psychedelic sun with wavy spectrogram
  stripes, readable at the 70×70 tile size (`button.png`).
- No behaviour, playback or control changes from 3.24.3.

![Spectrogram ABOUT screen](screenshots/about-v3.24.3.png)

> **IMPORTANT — SAVE FIRST**
> The first tap after powering on (and uninstalling) restarts the MPC
> once. Unsaved work is lost in that restart. Save your project before
> the first tap of each power session. Later launches in the same
> session open over the MPC screen and do not touch your project.

## Download

Download the release zip from the
[Releases](../../releases) page, or copy the `Launchers/Spectrogram`
folder from this repository.

## Install

1. Copy the `Spectrogram` folder into a `Launchers` folder at the root
   of your SD card or USB drive.
2. On the MPC: Preferences → Enhancements (Beta) → Enable
   Enhancements, and make sure "Launchers" is ticked.
3. Save your project, then tap the **SPECTROGRAM** tile on the last
   page of the mode menu. The first tap installs a small display
   add-in and restarts the MPC once (unsaved work is lost). The
   browser opens by itself after the restart.

After powering the MPC off and on, the first tap installs again in
the same way, so save before that first tap.

## Use

- Folders and WAV files are in one list. Folders show how many WAV
  files they contain. Tap a folder to go in, `.. (up)` / UP /
  jog long-press to go up.
- **SEARCH** filters by file name as you type. UP clears the search.
- Browser keys: **jog** moves the selection (SHIFT + jog: 10 at a
  time), **+ / −** pages up/down, **jog press** opens the selected
  folder/file, **jog long-press** goes up. PREV / NEXT / EXIT are
  also on screen.
- Tap a WAV file (or jog short-press) to see its spectrogram:
  time across, frequency 20 Hz – 20 kHz up (log scale),
  colour = level. Analysing shows progress; tap to cancel.

### Spectrogram screen

- **Jog**: move in time. **SHIFT + jog**: zoom in/out (time and
  frequency together, ×1–×16).
- **+ / −**: move in frequency (up / down).
- **PAD BANK A / B / C / D**: dB range direct (A=−60, B=−75, C=−90, D=−105 dB).
- **SHIFT + + / −**: dB range step (same 4 stages).
- Tap the spectrogram to zoom in centred there.
- Buttons: RANGE BANK (tap cycles dB range), ZOOM OUT, ZOOM IN, PLAY/STOP/LOOP, BACK.
- **PLAY** previews only what is on screen: the visible time range,
  band-limited to the visible frequency range (zoom in on a low
  band to hear just the rumble). At zoom ×1 the whole file plays
  (first 30 seconds). Mixed over whatever the MPC is playing.
  Tap PLAY to play the visible segment once; long-press PLAY
  (button shows **LOOP**) to loop it until you tap again. Zooming or
  panning while it plays updates the filter live: the new visible
  time range and frequency band take over seamlessly, without
  restarting playback or pressing PLAY again.
- Jog press: back to the list.
- **SHIFT + BROWSE**: save the current view as a PNG in
  `Launchers/Spectrogram/outbox` (debug feature).
  The PNG uses a plain business-like layout (no frame/buttons).

Physical controls used: jog, + / −, SHIFT, PAD BANK A–D (and SHIFT+BROWSE). While Spectrogram is open, BANK presses set the dB range and do not change the pad bank underneath.
While the app is open these are captured by the app and do not
affect the MPC underneath.

**EXIT** closes the app. It also closes after 5 minutes with no activity; for the last 30 seconds it shows "No activity - closing in Ns. Touch or press a key to stay." Touching or pressing a key then cancels the close (that input does nothing else) and restarts the 5 minutes. Loop playback does not count as activity.

## Uninstall

Open ABOUT in the app and tap UNINSTALL. The MPC restarts once
(save first). Then delete the `Launchers/Spectrogram` folder.

## Notes

- Scans WAV files on all drives except the factory content,
  up to 4000 files, newest first.
- Non-ASCII file names are shown as `?`.
- This app uses an unofficial display add-in (the same technique
  as the OpenMPC Plugin Manager). Akai does not support it.
  If anything goes wrong, power the MPC off and on: the add-in
  configuration is cleared.
- Preview playback is mono (loudest channel), follows the visible
  time/frequency window, and is limited to 30 seconds.
- Developed and tested on a first-generation MPC One (arm32).
  arm64 binaries are included but untested on Gen2 hardware.

## Building

Source is in [`src/`](src/); see [`src/BUILD.txt`](src/BUILD.txt)
for the zig cc commands.

## Licence

GPL-2.0-or-later. See [LICENSE](LICENSE).

Font: EmuTOS 8x16 system font, Copyright (C) 2001–2021 The
EmuTOS development team, GPL-2.0-or-later.

## Donation

If this is useful to you, a small donation is welcome (offering-box
style — no features are locked).

<!-- TODO: donation link (Ko-fi / PayPal) -->
Donation link: coming soon — see https://cuckooparrot.com

## How it was built

The dead ends included: [DISCOVERIES.md](DISCOVERIES.md).
