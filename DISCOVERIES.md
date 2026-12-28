# Spectrogram for MPC — release notes and discoveries

By CuckooParrot & Musey. GPL-2.0-or-later. Donations welcome.
Thanks to Claude for diagnostic guidance on the audio path, and to
ChatGPT and Claude for competing UI proposals (Claude's was adopted
as the base and finished here).

A WAV browser and spectrogram viewer that opens over the MPC screen
without stopping the MPC. Browse folders, search by name, zoom into
a spectrogram, and preview exactly what is on screen: the visible
time range, band-limited to the visible frequency range. Tap PLAY
to hear it once, long-press to loop it, and zoom or pan while it
plays — the filter follows the view seamlessly.

Confirmed facts and speculation are labelled as such below. Hardware
findings are from a first-generation MPC One (32-bit ARM). The
arm64 build is included but, at time of writing, untested on Gen2.

## Launcher registration and single-tile auto-install

Confirmed: MPC OS 3.11+ Launchers put a tile on the last page of the
mode menu from a `Launchers/<name>/` folder on SD/USB containing
`launcher.json`, a script, and a button image. There is no official
UI or API for launcher apps; a plain launcher that wants the screen
has to stop the MPC application (`acvs`), which loses unsaved work.

The distribution design is therefore a single SPECTROGRAM tile:

- If the display add-in is not loaded (first tap, after power-off,
  or the bundled add-in changed), a confirmation screen appears —
  "Launch Spectrogram? First launch: MPC restarts once. Save
  first." — then the add-in installs, the MPC restarts once, an
  INITIALIZING screen shows progress, and the browser opens by
  itself. One tap total.
- Second and later launches in the same power session are
  non-destructive: the overlay opens over the MPC UI, the project
  is untouched, and no confirmation is shown.
- Uninstall lives in the ABOUT screen (deliberately not in the main
  controls), behind a confirmation; it removes the add-in and
  restarts the MPC once. The folder is then deleted manually.

Investigated but not adopted: an "add-in restore" persistence patch
that reinstalls automatically at boot. It would still restart the
MPC once after power-on, just at a moment the user did not choose,
and was untested on Gen1. Manual first-tap timing was judged safer.

## Overlay display: painting over a live MPC

Confirmed: writing to `/dev/fb0` while the MPC UI runs is invisible;
the UI is composited through DRM/KMS. The add-in (an LD_PRELOAD
library in the MPC process, the same family of technique as other
community add-ins) hooks the DRM atomic commit ioctl, parses the
FB_ID property, and paints the app's frame into the framebuffer
*before* the commit goes through. Painting after the commit flickers
or never shows; painting before is stable.

Other confirmed details: `/etc` is read-only, so the add-in config
drop-in goes to `/run/.../acvs.service.d/`, preserving the existing
add-in list; that is also why a power cycle cleanly removes it.
The app hands frames to the add-in as a raw 1280x800 BGRA file plus
a trigger file, with inode/mtime caching so unchanged frames are
not re-blitted.

## Touch

Confirmed: the panel is 800x1280 portrait, touch is an ILI2117 on
evdev with absolute coordinates in a 2048x2048 space, needing a
rotation + scale calibration to landscape UI coordinates. Early
versions had a poorly responding EXIT button purely from
calibration error. While the overlay is open the app grabs the
touch device (EVIOCGRAB) so taps cannot leak into the MPC UI
underneath — with the side effect that if the app hangs, touch is
dead even though the MPC may still be alive (this mattered during
playback debugging; see below). Press feedback highlights the
tapped control, because a finger occludes its own target; one bug
there left an orange/yellow band on screen because the highlight
geometry still described an older 4-button layout after a fifth
button (PLAY) was added, and the restore path did not flush.

## Physical key input

Confirmed: jog, +/-, and SHIFT produce no evdev events. The MPC
reads its panel over an internal raw-MIDI device. Peeking at that
device from outside, and a plain `read` hook, both yielded nothing;
hooking ALSA `snd_rawmidi_read` worked. The internal messages are
Controller Mode codes: jog is a relative CC, jog push, Data+,
Data-, SHIFT, and BROWSE are note numbers, plus a periodic SysEx
heartbeat.

While the overlay is open, the add-in intercepts jog/+/-/SHIFT
(and SHIFT+BROWSE) and queues them to the app, replacing the
messages with a harmless byte so the MPC underneath does not react;
the project underneath is verified unharmed. No other panel
controls are touched — that restraint is deliberate. Jog long-press
needs millisecond timing (a whole-second check misread short
presses crossing a second boundary as long presses) and careful
down/up pair consumption so returning from the spectrogram view
does not immediately re-trigger in the list.

Mappings: in the list, jog moves, SHIFT+jog jumps ten, +/- pages,
jog short-press opens, jog long-press goes up/clears search. In the
spectrogram, jog pans time, SHIFT+jog zooms both axes, +/- switches
dB range, SHIFT+ +/- pans frequency, jog press goes back, and
SHIFT+BROWSE saves the current view as a PNG into an outbox folder
(a hidden debug feature, deliberately not a SAVE button).

## File browsing and analysis

Confirmed: startup scans all mounted drives except the factory
content, up to 4000 WAV files, newest first, with progress shown.
Two bugs worth recording:

- WAV files in a drive's root folder were missed: the scan recursed
  depth-first and hit the 4000 cap before reaching shallow files.
  Fixed with a two-pass scan (files before subfolders) plus
  collecting files directly under `/media`.
- Short files (e.g. a 0.31 s kick) rendered as sparse vertical
  columns because the FFT hop was fixed. The hop now scales with
  file length, capped at roughly screen-width columns.

Folders and files share one list (folders show contained WAV
counts); search is a filename substring match with live count.
Non-ASCII filenames display as `?` — a known limitation.

## Audio output: the long way to PLAY

This was the hardest part, and the part where separating fact from
speculation mattered most.

Confirmed: while the MPC runs, opening ALSA devices directly fails
— every candidate device reports busy. Preview audio therefore has
to be mixed into the MPC's own output stream, by hooking
`snd_pcm_writei` in the add-in and adding samples into a copy of
each buffer. No allocation, locking, file I/O, or logging happens
inside that hook; the app passes audio through fixed-size shared
memory with generation/busy atomics, first 30 seconds only.

The failures, in order:

1. A first mix-in test tone was inaudible. Claude's hypothesis
   (speculation at the time, later confirmed): the stream is S32,
   so the test amplitude was around -111 dBFS — simply too quiet.
   Raising the gain made the level meter move.
2. Playback then froze touch repeatedly. Causes found in our code:
   file I/O in the audio thread, and an out-of-bounds index (the
   WAV loader returns a mono array; playback indexed it as
   interleaved stereo). A redesign to fixed shared memory with no
   loader thread and no malloc/free in the playback path (Claude's
   proposal) stopped the freezes.
3. Playback was then silent despite mix counters rising. A
   diagnostic build recording every output handle found two
   streams: `hw:1` with fixed 128-frame writes, and `hw:2,0` (USB)
   with irregular 20-256 frame writes. Mixing only into 128-frame
   writes — the original filter — mostly missed the audible USB
   stream. Selecting the `hw:2,0` slot produced clean playback.
   Re-running a previously audible build was silent, confirming the
   routing, not the code, had changed between tests.
4. Format was then verified rather than assumed: hooks on
   `snd_pcm_hw_params` and `snd_pcm_set_params` record format and
   channels per handle. Confirmed on hardware: `hw:1` is S32_LE
   2ch, `hw:2,0` is S32_LE 4ch. Mixing is gated to known S32_LE
   streams with at least 2 channels, with a fallback for streams
   whose format was never observed. A `snd_pcm_close` hook frees
   slots so USB replugging cannot exhaust the handle table;
   overflow passes through unmixed.

Still unexplained (speculation only): per-channel peak readings on
`hw:2,0` show the pad/sequence residue on channels 2/3 at only
about 2x10^4 raw S32 magnitude (roughly -99 dBFS) while clearly
audible over USB, and channels 0/1 essentially silent — yet preview
mixed into channels 0/1 sounds clean and normal. A downstream-gain
explanation does not fit the numbers. The leading guess is that the
audible sequence travels a path this hook does not measure (another
write API, another process, or routing outside this PCM stream),
and the ch2/3 residue is unrelated. Preview works and sounds
right, so this is documented, not blocking. Channel routing may
differ on other USB hosts or monitoring setups.

Production playback mixes into all output handles regardless of
frame count, with per-handle position, into channels 0/1. PLAY
state auto-reverts at the end of the segment and stops on any
screen transition.

## Filter processing: hearing what you see

PLAY previews the visible window: the on-screen time range,
band-limited to the on-screen frequency range. Zoom into the low
band of a kick and you hear just the body; zoom to the top and you
hear just the click. Implementation: RBJ biquads, highpass at the
lower edge and lowpass at the upper edge, with a short warm-up
before the window so low bands are not truncated, 5 ms fades at
both ends against clicks, and makeup gain (capped at +12 dB)
restoring the segment's original peak. The first version used
24 dB/octave cascades and sounded crushed; 12 dB/octave per edge
plus makeup fixed that. At zoom x1 there is no filtering.

Tap PLAY for once, long-press for loop. While playing, zooming or
panning updates the filter live. The first implementation restarted
playback on every view change, which kills the groove; it also had
a loop bug (the retrigger restored the same generation value, so
the add-in never reset its position). The current design is
double-buffered shared memory: the app renders the new window into
the inactive buffer and swaps atomically; the add-in keeps its
playback position (rescaled if the segment length changed) and
crossfades about 10 ms. Loop wrap happens inside the add-in.
Position is preserved across updates, so you can ride the zoom
like a filter while a loop plays.

## Font, licence, UI

Typography was a saga. A personal-use Atari ST font was rejected on
copyright grounds; several OFL terminal/pixel fonts were rejected
because the MPC screen crushes thin glyphs. The settled choice is
the EmuTOS 8x16 system font (GPL-2.0-or-later), and the app itself
is GPL-2.0-or-later with source bundled, donation-supported rather
than sold. Minimum text size is enforced everywhere except
spectrogram axis labels. The look is a retro LCD palette; the icon
went from 1920s Art Deco (too elaborate at tile size) to a 1960s
flower-power spectrum flower.

The UI brush-up was outsourced competitively to ChatGPT and Claude
with strict constraints (UI only, no new features, no external
assets, uninstall stays in ABOUT). ChatGPT's proposal was safe;
Claude's was deeper (press highlight on all screens, middle-elision
of long names, empty states, label overlap suppression) and became
the base, integrated and hardware-tested here rather than imported
wholesale. One behaviour change came with it: tapping the
spectrogram margin no longer goes back; BACK or jog press does.

## Known limits

- First tap after power-on restarts the MPC once; save first.
- Preview is mono (loudest channel), maximum 30 seconds.
- Scan cap 4000 WAV files; factory content excluded.
- Non-ASCII filenames show as `?`.
- The add-in is unofficial; Akai does not support it. A power cycle
  clears its configuration. An add-in crash can crash the MPC.
- Gen2 (arm64) build included, hardware-unverified at writing.
- Analog MAIN OUT preview follows from mixing into all handles but
  was not separately confirmed; USB monitoring was.
