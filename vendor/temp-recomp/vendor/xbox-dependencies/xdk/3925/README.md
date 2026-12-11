# Partial 3911/3925 library recognition

This set was derived from an exact retail executable carrying D3D8/DSOUND
3925 and XAPILIB/CRT/XGRAPHC 3911. The scanner selects 3925 from its D3D8
library record. It does not alias other library builds to this directory.

All populated rules require a unique complete masked body and its ordered
callee identities, including the second callee level. Constant similarity,
link-order selection and export-only fallback are disabled. Empty rules keep
the runtime symbol schema while explicitly leaving unreviewed APIs unresolved.
Anchors identify code for data recovery without installing native replacements.
Data locations come from instructions in those reviewed bodies.

Recognition is incomplete and does not establish a working native game. In
particular the older device embeds its back-buffer surface records and uses
different render-state indices, shader records and device fields. Missing
layout requirements still stop the native runtime explicitly. Do not fill them
with 5849 values or mark the old records as 5849.

Reviewed support includes the older shader CPU record and six-word source
fence protocol, with real native GPU completion. The 3911 utility-mount API
uses this runtime's existing private host cache volume. Ordinary mounts retain
files; a clean mount clears that volume and propagates actual failures through
the reviewed original NTSTATUS/TLS helper. Raw disk/FATX metadata is not faked.
This profile does not enable that changed adapter for other library versions.

The compiler also understands the Xbox INT2D/INT3 debugger-service envelope.
Supported counted debug output reaches the native log and resumes after the
marker. Direct breakpoint entries, malformed envelopes, unknown services and
unmapped message storage remain explicit traps. Older native device creation
now completes in the retail startup probe;boot and rendering remain unverified.

The older tile API retains its original CPU wrapper and verified driver argument
maps; native memory-region ownership replaces the hardware leaves. Its physical
address mask is 26 bits. Later libraries keep their existing strict tile layout.

Reviewed constructor components now include linear/swizzled pixel containers,
embedded color/depth records, allocation/failure ordering and viewport clipping,
adjusted projection, scissors and vector/bound publication. These are focused
original/native CPU contracts. The shared older constructor connects real native
allocation/tile/fence ownership with original CPU shader,target,viewport,transform
and display helpers. Split target declarations validate actual surface records,
format tables and backing before native publication. Presentation and rendered
state still need qualification;constructor completion does not prove boot.

The reviewed3911 input APIs now connect native keyboard/controller ports to the
original three-word connection records. GetDevices/GetDeviceChanges remain
original CPU code. Older GetState copies cached reports on disconnect;Open keeps
exclusive port ownership and uses the original TLS last-error helper. Feedback
retains its output envelope and returns real disconnected status without rumble
or event completion. The CPU harness controls pad/hardware/poller leaves;physical
controller hot-plug and game input still require actual runtime evidence.

Private source identities, virtual locations, original-code analysis and checks
belong to the caller's game project. This directory contains no game code,
assets or title-specific runtime hooks. Existing SDK licensing remains in force.


The older audio public creator,allocation,locks,constructor,reference helpers
and destructor stay original CPU code. Native hardware initialization uses the
existing mixer and its real XAudio2 readiness result. The original64-byte silent
startup loop is retained as a native voice with its source format/data and
parent reference. Its qualified buffer release calls the original device-drop
helper outside the mixer lock. Other old audio buffer/stream and DSP contracts
remain incomplete;device creation alone does not establish audio fidelity.


Non-spatial PCM8/PCM16 and Xbox ADPCM buffer initialization now attaches native
mixer state to the original CPU pool object. Original public creation,software
references,linked parent ownership and deleting destructor remain intact. Native
state/data retire at the last original destruction;the public base+1C interface
is never freed as a host allocation. Older masks,frequency pitch conversion and
storage's partial-failure publication keep their distinct source contracts.
Spatial/mix-input/effect classes and effect sends remain explicitly unqualified.

Older buffer SetMixBinVolumes uses three stack arguments:interface,send mask,
packed volume array. Null arrays set selected slots to zero. Packed slots stay
owned across SetMixBins changes;inactive request bits retain the original slot
alias behavior. Native gain consumes the original clamped1/64dB attenuation,
verified against the original CPU register calculator. Later profiles retain
their two-argument descriptor ABI and existing by-bin storage. Effect sends and
spatial classes remain unqualified;no Xbox audio MMIO is emulated.

Older buffer positions retain raw stopped byte offsets;active reads use the
24-bit sample cursor and a32-frame write lead of at least one codec block.
Source absolute loop-byte modulo and active seeks beyond loop end are retained.
Stop captures those bytes;Play converts retained bytes through the source codec
layout. Lock uses old bit0=from-write-cursor,bit1=entire-buffer,paired optional
second outputs,and original split/alias publication. Native cursor reads actual
mixer progress;no synthetic hardware completion or fixed success bypass.

The older void/no-argument DirectSoundDoWork entry connects to the existing
native mixer completion service. Completed callbacks are delivered once,in
order,on the caller thread and outside the mixer lock. Native objects use the
host mixer/completion queue instead of the original512-entry driver work table.
Unqualified old stream/task/DSP classes are not inferred from this binding.

Older vertical-blank service preserves the source notification event and cdecl
callback receiving the incremented count by value. It starts once through the
common native refresh worker after older device initialization. The recognized
zero-argument wait uses the real kernel fresh-event service. Newer callbacks
retain their pointer-to-info contract. Blank ticks alone never advance consumed
swaps or claim a displayed frame.

The original four-argument Present and software handler remain CPU code.
Complete recognized flip/interlock envelopes enter a separate owned completion
service: real native GPU fence retirement, eligible refresh field, exact gamma,
actual native presentation, then source CPU publication and acknowledgement.
The constructor fills both768-byte identity ramps. All-zero source gamma is
valid. This path does not enable experimental generic callback presentation or
GPU retirement globally. The native field is a host refresh phase,not a physical
monitor scanline. Five-slot queues,gamma ownership and publication ordering are
checked against original CPU records and real threaded GPU completion.

Non-indexed source user vertices now capture raw texture bindings through the
existing immutable geometry admission,including pixel/palette ownership. Native
API draws without raw overrides retain their existing path. Both bounded
physical-memory DMA selectors are supported;zero/reserved selectors reject.
Original ARGB/XRGB32 scanout formats retain their declared format and pitch.
Declaration-only indexed draws now use the existing native fixed pipeline with
all declared/raw inputs retained and required current values qualified. No
program is invented. Uncompiled source programs and missing inputs still reject.
The older SetStreamSource binding runs its complete original CPU setter before
publishing the reviewed12-byte record(stride0,opaque4,buffer8). Reference order,
destruction,dirty fields,CPU ABI and FP state remain original. Empty index packets
in either incrementing mode consume no payload or backing lease and retain
pending indices.
Older audio streams now retain their original CPU pool allocation,constructors,
reference counts,parent ownership and final destructor. Recognized initialization
and base-voice controls connect the verified PCM/ADPCM mono/stereo subset to the
native mixer. XMO flags/lookahead,exact packet capacity,24-byte packet layout,
old pause values,full-size completion publication and ordered unlocked callbacks
follow the original CPU bodies. Timestamp scheduling,header/status aliases,
immediate notification and spatial/effect classes explicitly reject.
Original factory/lifetime/control/packet checks and actual mixer pulls pass;
the existing newer audio regression also passes. No fake driver objects or MMIO.
Published pixel texture modes now retain the original library's adjustment
choice. Definition bit0x100 is captured in immutable native shader metadata;
raw hardware publications stay exact. Reflection intermediates survive unbound
images. Original selector/publisher checks and native/source full-image GPU
checks pass. Draw-state and pixel-key sizes are unchanged. Frame archives v7
carry explicit modes;older encodings and default interpretation remain valid.
Typed shutdown cancellation drains owned GPU work and stops retirement on the
renderer thread before the window thread returns;unrelated failures propagate.
Held/ready actual-GPU checks and two current game closes pass without inventing
completion or displaying canceled work.
The current game loads Kirra Point,shows water/shoreline/surfer and responds to
brief keyboard stick input and pause. A20s opening sample measured20.4presented
source frames/s at640x480,238MiB working set and650MiB private commit. This is
one scene baseline,not a speedup or full-game/physical-audio fidelity claim.

Reviewed older lighting now retains the original SetMaterial,SetLight and
LightEnable CPU bodies,including allocation failure,table growth,default light
creation and enabled-list relinking. Their ordinary stack ABIs are recognized
by complete body/callee identities. Native snapshots read the original68-byte
material and first eight enabled-list records in publication order,including
sparse API indices above seven. Source records,derived math,allocation ownership
and query-visible CPU state remain original. Staged capture refuses malformed
or unmapped graphs before native publication;queued states own copied values.
Focused original CPU/math comparisons and direct/threaded full-target GPU
comparisons qualify this boundary. They do not prove every older fixed-function
state,two-sided back materials,or full game visual fidelity.

Libraries one step away are read with this table where the bodies match: a title
with D3D8 3925 and DSOUND 3936 reaches gameplay. The rows for the CRI ADX lock
functions, SwitchToFiber and DeleteFiber came from it.
