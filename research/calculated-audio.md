# Calculated voice data evidence

The exact retail XBE is SHA256
`559537117b6a05074c89b4ae519d2b3b5ea6aa2bad88adb3f2e9883afc2109db`.
Addresses below identify research observations only. The shared runtime uses
automatic library identity and verified argument conventions.

The original settings constructor allocates a zeroed 56-byte calculated record
for `flags & 0x400010`, enables its use by default, and selects headroom from
`flags & 0x382010`. A calculated record does not establish a spatial voice.
The original processing-class selector gives `flags & 0x182000` precedence over
`flags & 0x200010`. The observed failing voice has creation flags `0x00602000`:
it belongs to the multipass class. The initial guard that ignored this precedence
was corrected before accepting the update. Multipass pitch is fixed at zero,
meaning the 48 kHz bus rate, as the original pitch calculator confirms.

The native record owns the selected fields synchronously; no caller pointer is
retained. All eight dirty groups use the original copy layout. Source reuse is
tested after return. Gain and pitch consumers honor the separate use-data flag.
Bin attenuation uses the original signed gain clamps, unsigned arithmetic and
1/64 dB quantization. The original properties query's slot-seven middle-nibble
quirk is reproduced without changing that slot's playback gain.

Focused checks compare current production bodies with the XBE's lifted routines:

- 3,072 accepted cases cover ordinary/multipass classes, mono/stereo,
  buffer/stream adapters, use-data toggles, selected copies, eight bin gains,
  effective pitch, all 23 properties words, source reuse and HLE CPU preservation.
- Another 1,024 cases reject implicit filter activation before mutation: dirty
  group `0x80` on spatial/multipass flags `0x200010` selects filter mode3 in the
  SDK. Copying its coefficients without executing that filter would be incomplete.
- Eight constructor/class checks include mixed spatial and multipass flags.
- 256 cases verify absent-record behavior and ownership of the HRTF target.
- Existing spatial submissions still reject before publishing changed state.
- 512 play-region cases match the original bounds/settings behavior, with
  explicit and zero lengths; invalid bounds preserve playback.
- 64 immediate StopEx cases compare the actual SDK timestamp branch and driver
  forwarding with the native stop. The subsequent profile transition required
  flags 3 (envelope and waveform release), exposing the explicit refusal.
- Further actual SDK fixtures verify zeroed driver allocation, constructor
  defaults and the complete stop decision routine. The default amplitude
  envelope is off with a zero release rate. Twenty cases exercise the production
  PCM mixer with pending zero-rate releases, waveform restart, different callback
  splits, paused voices and data-less completion. Custom envelopes and scheduled
  stops still refuse; the earlier successful custom-stream-envelope stub was
  removed so it cannot silently retain these default settings.

Hardware registers, lock acquisition and driver commit are controlled fixtures.
These checks do not qualify spatial FIR processing, filters, reverb,
device audio content, or console audio fidelity. Routing is tested separately
in audio-routing.md. HRTF targets on
ordinary/multipass voices are retained as configuration; their hardware class
does not execute the spatial FIR. The positional path remains separate.

Default releases retire through the audio callback after a silent 32-output-frame
quantum. This is a software model, not a console-cycle timing measurement. The
original SDK establishes the defaults and release/restart decisions; the
[independent MCPX implementation](https://github.com/xemu-project/xemu/blob/master/hw/xbox/mcpx/apu/vp/vp.c)
provides reference for off/zero-rate release processing. No emulator source was
copied or connected to the runtime.

`voice-data-fixture.json` pins the original lifted sources and the XBE. After
regeneration, the complete original fixture bodies were compared before updating
partition hashes; earlier partition hashes remain recorded. The derived PE used
for Ghidra contains byte-identical DSOUND/.rdata sections at their original
addresses. Its provenance and closed analysis snapshot are under
`build/retail/checks/audio-analysis`. The retail XBE was never patched.

An 80-second ordinary-input run passed the former failure and displayed the
opening cinematic. A corrected-class 75-second replay run remained at the
title/Press Start screen without a guest fault. These are distinct from menu or
gameplay verification. Pressing Start later exposed a missing SetPlayRegion
binding, followed by StopEx. Their complete wrappers and two levels of callees
now identify the shared APIs automatically; four independent body mutations for
each refuse recognition. The resulting build reaches Story/Extras/Quick Rumble,
profile management and name entry, and survives a 150-second interactive probe
with no guest fault or forced termination. Level loading/gameplay remain separate.

The native Voice now occupies 1,432 bytes, including routing metadata. Calculated
storage adds 68 bytes plus shared allocation bookkeeping only for voices that
need it; raw volume/headroom belong to every voice. At the earlier title probe,
20/40/60-second process samples measured private commit 631,263,232 /
631,283,712 / 625,119,232 bytes and total working set 307,687,424 /
307,716,096 / 305,786,880 bytes. These are process observations, not a measured
memory improvement, leak qualification, GPU-memory total, or gameplay budget.
