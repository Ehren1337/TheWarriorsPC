# Native output routing evidence

The original retail SDK retains the destination, stops an active source when
changing its output, replaces/appends its mix bins and normalizes a stereo send
to the mono mix input at -602 millibels. Reset removes the destination's bin and
releases its reference. Repeating the same association preserves playback.
The fixture in voice-data-fixture.json pins the exact XBE and lifted bodies.

The shared native mixer processes sources before their destinations, sums real
PCM/ADPCM or stream samples into mono buses, and then applies destination gain.
Bin31 sends have a real consumer and do not leak directly into the stereo output.
Nested buses preserve dependencies; cycles reject before mutation. Destination
references survive caller release and cascade through teardown. Partial stream
progress and flush completion use the production packet/callback path.

The focused harness compares 192,002 frequency conversions, four factory/default
formats/bin sets and 1,024 original/native route cases. Cases cover retention,
idempotence, stopping, class priority, own/parent pitch and Doppler, use-data flags,
Q6 gain, all23 queried words, reset and release. Another10 bin selections per
case compare actual original append/truncation/default/volume behavior. Actual
production mixing checks mono/stereo downmix, destination gain, nested order,
direct-output isolation, cycles, reference cascades and stream flush callbacks.

Locks, reference dispatch, allocation and DSP FIFO/register backing are controlled
in original-body comparisons. The native PCM mixer is real; physical output and
console audio fidelity are not qualified. Spatial FIR, custom filters/effects,
FX-input destinations and active-stream output reassociation remain explicit
unsupported operations. Mix-input format changes and routed channel changes
reject before changing owners or queued packets. Source-local addresses remain
research fixture data, with no manual runtime bindings or generated C++ edits.

The single current executable was rebuilt after these checks. Live resume and
gameplay observations are recorded in STATUS.md separately from component tests.
