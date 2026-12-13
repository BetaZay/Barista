# GamePad video recovery experiments, 2026-10-04

The retained Release baseline now uses zero-motion P prediction with explicit
residual coding. In the latest physical trial, the user reports essentially
zero observed corruption. All 45 tests in the current development workspace
pass; observed host cadence is 58.02 fps with no logged encoding overruns.
The working engine is saved with its hash in the zero-motion section below.
This is a demonstrated playback improvement in that session, while the exact
fault in the motion-compensated path remains unresolved.

The following sections preserve the evidence and outcomes of earlier trials.

The latest captures authenticate and reconstruct valid software-decodable
video, but the physical GamePad continues requesting recovery. A complete,
Block-ACKed frame is evidence of MAC receipt, not decoder acceptance. A request
shortly afterward does not identify which frame or internal firmware condition
caused it. The firmware also repeats requests while waiting for recovery.

## Evidence before the change

Baseline: `/var/lib/barista-captures/20261004-154447-fd67mngi`.
The radio handshake authenticates with the Nintendo-rotated PTK. All 58,122
pairwise encrypted observations examined authenticate. The host stream has
5,153 complete frames and one partial boundary frame. Reconstructing the host
stream with `scripts/reconstruct-media-capture.py` yields 53 IDRs and 5,100 P
frames; FFmpeg decodes them without warnings.

The independent radio analyzer sees 49 complete, fully Block-ACKed IDRs;
33 are followed by a recovery request within 5–50 ms after full ACK. Format
freshness is healthy at first radio observation: median 1,776 us, p99 2,832 us,
with one of 5,289 formats at least 8,000 us old. Format-to-video lead is 5,076 us.
These measurements do not support treating late formats as the dominant cause.

The preserved real-console reference was reauthenticated locally from
`../wiiu-real-fresh-165.pcap` using the existing EEPROM dump. All six reference
IDR episodes resume P video at a timestamp step of exactly 33,367 us. Baseline
Barista also emits an intervening format-only slot and resumes with P, but its
step ranges from 32,501 to 33,827 us (median 33,042 us).

## Change and verification

The radiotap clock previously anchored each hardware TSF to the time userspace
drained that packet. Socket queue delay consequently changed the extrapolated
clock anchor. The new path enables `SO_TIMESTAMPNS`, reads `SCM_TIMESTAMPNS`
with `recvmsg`, converts kernel receipt time into the steady-clock domain, and
uses that time for extrapolation. Hardware TSF remains the clock source.
Missing/future/stale/truncated and out-of-order samples are ignored. The
register-based AP clock path is unchanged.

New deterministic tests verify that delays of 0, 500, 2,500 and 20,000 us do not
move the sample anchor, and invalid timestamps are rejected. All 42 CTest
entries pass outside the sandbox, which permits their required local sockets.
The installed engine matches the tested build, and its live log confirms that
kernel receive timestamping is enabled.

The unprivileged experiment runner now emits BEL at `READY`, also writing to
an ancestor's interactive terminal when available. The default run starts no
Barista frontend. Cemu 2.8 is launched only after connection is confirmed.

## Physical result

Changed-engine capture: `/var/lib/barista-captures/20261004-155328-a1vbpa18`.
Both samples recorded for 90 seconds following GamePad traffic, launched the
same Cemu 2.8 AppImage and Wind Waker title, and authenticated successfully.
They were separate interactive runs, not identical rendered-frame replays.

| Measurement | Baseline | Kernel receive timestamp |
| --- | ---: | ---: |
| Unique over-air recovery requests | 168 | 300 |
| Complete observed radio video frames | 4,827 | 4,824 |
| Fully Block-ACKed video frames | 4,796 | 4,805 |
| Fully Block-ACKed IDRs | 49 | 90 |
| Fully ACKed IDRs followed by requests within 5–50 ms | 33 | 55 |
| Median format age | 1,776 us | 1,793 us |
| p99 format age | 2,832 us | 2,674 us |
| Formats at least 8,000 us old | 1 | 1 |
| Median format-to-video lead | 5,076 us | 5,061 us |
| Median host IDR-to-next-P timestamp step | 33,042 us | 33,088 us |

The changed host stream reconstructs 95 IDRs and 4,977 P frames, again with
zero FFmpeg warnings and one incomplete capture-boundary frame. No adjacent
IDR pairs occur. There is one additional format-only slot in an exceptional
slow-encode episode, giving a maximum IDR-to-P timestamp step of 49,987 us.

This is a clock-anchor correctness change, **not a demonstrated corruption
fix**. The user reports that the changed-engine run looked **much smoother**.
This is useful physical presentation evidence, and the correction is retained.
The generic request counter can repeat while the receiver waits for recovery;
it is not a direct count of visible corrupt frames. The hardware trial did not
reduce recovery requests, and the clock-age medians
are nearly unchanged. Queue delay was not established as the dominant timing
error. Different game interactions prevent assigning the increase in requests
to this change alone. Decoder assumptions, per-chunk consumption and display
restart state remain open; changing another timing constant without isolating
one of these conditions would not settle the cause.

Detailed timing, delivery, PHY/drop counters and sanitized service reports are
retained beside both captures. Radio coverage gaps remain observation gaps,
not proven GamePad packet loss.

## Next trial: fast encoder search

The user abandoned the packet replay trial after it failed to work on the
physical connection. The next live trial uses MiniH264 search preset 9 instead
of preset 5. This changes search effort; fixed QP 32, planar-prediction
restriction, packet payload size, clock correction and packet pacing remain
the same. The experimental default was preset 9; after the user reported
**worse / more corruption**, that default was reverted to preset 5.
`DRCD_FAST_ENCODE=1` still explicitly selects preset 9 for diagnostics.

The motivation is measured live encoding delay. One interval in the smoother
run averaged 13,982 us per frame, with IDRs averaging 33,139 us and 17 frames
over the 16,683 us budget. Independent format publication continues while
encoding is busy, so these delays can create additional format-only slots and
reduce video cadence. Whether they explain visible corruption is unproven.
Faster search can also change compressed size and picture quality, so compare
encoder timing, radio delivery and visual observations together.

Fast-search capture: `/var/lib/barista-captures/20261004-161257-49gw41n8`;
runner logs: `/tmp/barista-experiment-20261004-161237-pk9nnj7q`.
The live log confirms preset 9. All 57,336 encrypted observations examined
authenticate. The host stream reconstructs 61 IDRs and 5,011 P frames with
one incomplete capture-boundary frame; FFmpeg produces zero warnings.

Across 18 five-second timing intervals, the earlier preset-5 run averages
9,176 us per encoded frame versus 6,570 us for preset 9. Over-budget counts
are 241 versus 146, but mean IDR time is 26,441 versus 28,241 us. These were
different interactive scenes, so the measurements do not isolate search
effort. The fast trial has 202 over-air recovery requests, 4,485 fully
Block-ACKed frames and 548 incomplete observed radio frames, compared with
300 requests, 4,805 fully ACKed and 249 incomplete observations in the smoother
run. Observation gaps are not proven receiver loss. In particular, fewer
requests did **not** mean a better physical picture: the user reports more
corruption. The fast default is rejected and preset 5 restored in source and
the installed engine. The hardware clock correction remains enabled.

The failed replay left an unused `baristasniff` monitor without a capture
process. It was removed and wlan1 returned to NetworkManager before this
trial. Its presence also exposed a lifecycle fixture reading real interface
existence; the fixture now mocks that state and passes with a live monitor
present. Capture and engine privileges were not expanded for this trial.

## Video option order trial

The next candidate changes only the order of video header options to match
the real-console and Vanilla control captures. IDR options become
`80 82 00 83 85 06 00 00`; P options become `82 00 83 85 06 00 00 00`.
The option values and encoded payload bytes remain the same for a given
encoded picture. Native preset 5 and the retained clock correction are used.
General option parsers accept both orders; possible firmware side effects
are the hypothesis being tested, not a confirmed cause of corruption.
Existing protocol self-tests already check both byte layouts and require
identical non-option header bytes and compressed payloads.

Capture: `/var/lib/barista-captures/20261004-162913-oovfvghi`;
runner logs: `/tmp/barista-experiment-20261004-162852-0_7wizov`.
Installed engine SHA-256:
`fb6233cf8407584a6a9e695bb63bcdcc22e02375e5cc1d102e5fe11323a5f5d9`.
All 43 CTest entries passed before installation. The live log confirms preset
5 and reference option order. Host packets independently confirm the exact
reference IDR/P option bytes; 223 IDRs and 4,371 P frames reconstruct with one
partial capture-boundary frame, and FFmpeg produces no warnings.

All 59,258 encrypted observations examined authenticate. There are 4,361
complete observed radio frames, 233 incomplete observations, 4,340 fully
Block-ACKed frames and 782 unique over-air recovery requests. Format age has
median 1,846 us, p99 3,329 us and maximum 7,754 us; no observed format is at
least 8,000 us old. Median format-to-video lead is 5,081 us. Recovery requests
rose compared with the smoother run, but interactive scenes differed and
their count does not establish a visible regression. The user reports **less
corruption than the preceding fast-search trial**, with remaining corruption
around **fade transitions and slide-ins**, and **slight jitter**. This is not
a confirmed improvement over the earlier smoother preset-5 run: this trial
also restores preset 5 relative to the immediately preceding fast trial.
Disposition is **inconclusive** for option order; the change remains installed
for continued testing, not as a demonstrated fix.

The log contains a five-second interval with 220 encoded frames, 70 over-budget
frames and 26 IDRs, followed later by an interval with 299 frames and no
over-budget frames or IDRs. Variable encoding/recovery load is consistent
with a possible jitter mechanism. Without timestamped visual markers it does
not establish which interval contained the reported transitions, or whether
encoding load causes corruption rather than following recovery requests.
The next investigation should target transition content, reconstructed
reference pixels and per-chunk delivery before selecting another change.

Rollback binary: `/tmp/barista-engine-before-option-order-20261004`.
Rollback in source: restore opt-in behavior for `DRCD_REFERENCE_VIDEO_OPTIONS`
in `MediaStreamer::video_loop`, build/test and reinstall. The updated
`AGENTS.md` records this workflow, and `docs/video-experiment-checklist.md`
records trial outcomes for future work.

## Fixed chunk deadline trial

The user reports corruption mainly around fades and sliding graphics, with
slight jitter. The next timing hypothesis is that delayed video starts also
delay all later chunk deadlines: the sender previously slept relative to
`frame_send_started`, even though the matching format already committed the
frame's timestamp and timeline. The trial instead sleeps relative to the
original `frame_deadline` for every packet. It retains packet order and all
encoded reference frames. If a deadline is already past, that packet is sent
immediately; measure compressed spacing as well as completion delay. This
does not remove initial wakeup delay or shorten encoding itself.

`scripts/analyze-video-deadlines.py` measures host video against the first
matching format observation plus the 5,000-us lead. In the preceding
option-order capture, all 4,594 complete matched host frames have first-packet
lateness median 64 us, p99 892 us and maximum 4,040 us. There are 35 starts at
least 1,000 us late. For the 171 frames with at least 15,000 compressed bytes,
last-chunk completion relative to the inferred video deadline has median
13,117 us, p99 14,164 us and maximum 15,045 us. No observed second-chunk end
exceeds 9,750 us; these observations do not establish decoder starvation.
Large compressed frames are not automatically identified visual transitions.

All 43 CTest entries passed. Installed engine SHA-256:
`bb21908b54d4726d595c6ffb3c739fd4eeaafedbd792592238469a341b13ee6a`.

Rollback binary: `/tmp/barista-engine-before-fixed-chunk-deadlines-20261004`.
Source rollback changes packet sleeps back to `frame_send_started + offset`
and removes the fixed-deadline status message. Preset 5, real-console option
order, payload size and kernel-clock correction remain the same.

Capture: `/var/lib/barista-captures/20261004-163540-0u5t24r3`;
runner logs: `/tmp/barista-experiment-20261004-163519-19q23062`.
The GamePad needed a connection retry before Cemu launched (PID 91310).
Recording started on pad radio traffic before the successful protocol
connection, so the nominal 90-second window includes startup and provides
only 48.09 seconds between the first and last observed host video packets.
The live log confirms fixed chunk
deadlines and preset 5. Radio decryption authenticates 31,880 observations
with one verified rotated PTK; 1,015 encrypted observations fail authentication
under available key coverage and are excluded. This is not a fully covered
radio reference across every connection attempt.

The host stream has 2,646 complete frames (75 IDRs, 2,571 P), plus one partial
capture-boundary frame. FFmpeg produces no warnings. The same host timing
analyzer gives:

| Host observation relative to format + 5,000 us | Previous option-order run | Fixed deadlines |
| --- | ---: | ---: |
| Complete matched frames | 4,594 | 2,646 |
| First-packet lateness p99 | 892 us | 94 us |
| First-packet lateness maximum | 4,040 us | 1,235 us |
| Last-chunk completion p99 | 13,124 us | 13,060 us |
| Last-chunk completion maximum | 15,045 us | 13,063 us |
| Large compressed frames (at least 15,000 bytes) | 171 | 33 |
| Large-frame last-chunk completion p99 | 14,164 us | 13,063 us |

One frame starts 1,235 us late but its second chunk ends at 3,064 us and final
chunk at 11,155 us, consistent with retaining later original deadlines rather
than adding first-packet lateness to every chunk. Only later packet deadlines
were changed; any difference in first-packet lateness itself cannot be
attributed to this mechanism. Both samples have no second-chunk end beyond
9,750 us. The shorter sample and different interactive content prevent a
controlled causal claim from these distributions.

Radio analysis reports 2,546 complete observations, 87 incomplete, 2,537 fully
Block-ACKed and 238 unique over-air recovery requests. Format age median is
1,787 us, p99 2,667 us and maximum 10,708 us, with one at least 8,000 us old.
Median format-to-video lead is 5,061 us. Raw request totals cannot be compared
as equal-duration active-video tests. The user reports **about the same
corruption, seemingly fewer lag spikes**. The change is retained provisionally
for pacing: this visual report is consistent with tighter later deadlines,
but the shortened trial limits confidence. It is not a demonstrated corruption
fix. Fade/slide-in corruption remains open, and another timing-only change
should not be assumed to solve it.

## Colored transition verification and recovery interval trial

The reconstruction test now includes 48 frames of colored textured fades and
a sliding panel crossing logical chunk rows. The normal preset-5 encoder's
production bytes match its reconstruction probe, and every FFmpeg-decoded
YUV pixel matches the encoder's internal reference. This catches reference
drift for these synthetic inputs; it does not establish physical GamePad
acceptance or cover every game transition. Existing motion and grayscale
fade checks remain in place.

The next live hypothesis concerns repeated requested IDRs during transitions.
Previous dense intervals contain as many as 26 IDRs in five seconds. Encoding
those full pictures is expensive, and the generic request does not establish
a distinct failure each time. Historical Vanilla recovery controls were
sensitive to restart policy, but do not establish an appropriate interval for
this native encoder.

The experiment uses a 250-ms minimum interval between **decisions** to start
requested recovery IDRs. A request outside the existing recovery lifecycle is
kept pending and serviced when eligible, even if no new request arrives.
Requests within IDR / format-only / first-P delivery remain coalesced as before.
Startup, source changes, encode failures and the explicit all-IDR diagnostic
mode retain their forced-IDR behavior. The interval is measured from the IDR
encode decision, not successful receipt, and does not imply an exact minimum
wire interval if encoding/scheduling delays vary. It can delay another valid
recovery request; reject it if that makes visible corruption worse.

New deterministic gate tests cover the interval boundary, pending requests,
coalescing, and source-change satisfaction. The live comparison retains
preset 5, option order, 1694-byte payloads, receive-clock correction and fixed
chunk deadlines. Rollback binary:
`/tmp/barista-engine-before-recovery-interval-20261004`.

All 44 CTest entries passed before installation, including the expanded
colored transition reconstruction and the new recovery gate tests.
Installed engine SHA-256:
`e0cb2be08689e560d9cf2bce50c4547b9e4ab673a3a5935df23045a71a4f9a71`.
Runner logs: `/tmp/barista-experiment-20261004-164359-yo9vna73`.

Capture: `/var/lib/barista-captures/20261004-164420-vmxwn__x`.
The observed host video span is 90.17 seconds. The log confirms the interval
experiment. All 58,505 encrypted observations examined authenticate using
two verified rotated PTKs. The host stream reconstructs 68 IDRs and 4,998 P
frames, plus one partial boundary frame; FFmpeg produces zero warnings.
IDR start spacing has minimum 233,568 us and median 266,929 us; two intervals
are below 250 ms and none below 200 ms, consistent with limiting encode
decisions while actual encoding/sending durations vary.

Radio analysis reports 4,752 complete observations, 308 incomplete, 4,712
fully Block-ACKed frames and 554 unique recovery requests. Format age median
is 1,813 us, p99 3,327 us and maximum 6,437 us, with none at least 8,000 us
old; median format-to-video lead is 5,078 us. These delivery and software
decoding results do not establish decoder acceptance.

The user reports **both more lag and more corruption**, tentatively. The
interval is **rejected**. The previously tested fixed-deadline engine was
restored immediately, and the interval gate and its production integration
were removed from source. The extra synthetic colored-transition coverage is
retained. This is evidence against retaining this particular cooldown, not
proof of why individual recovery messages occur.

After rollback, all 43 remaining CTest entries pass, including the expanded
colored-transition reconstruction. The rebuilt engine, installed engine and
pre-trial backup all match SHA-256
`bb21908b54d4726d595c6ffb3c739fd4eeaafedbd792592238469a341b13ee6a`.

## Packet-count-aware chunk spacing trial

The next hypothesis is that small multi-packet chunks should finish sooner,
so the decoder can consume them earlier. The authenticated real reference
has a median first multi-packet chunk duration of 642 us; the preceding
Barista run has 2,497 us. These are different scenes, and radio observations
include transmission delays, so this does not establish decoder starvation.
Large real-console IDRs can take longer than Barista's current windows.

Keep chunk starts at 0/3/6/9/11 ms. For each multi-packet chunk, use a span of
600 us per packet gap, capped at its existing completion window. A two-packet
first chunk now completes at 600 us instead of 2,500 us. Larger chunks retain
their previous schedule. Single-packet chunks, fixed frame deadlines,
encoder settings and recovery behavior remain unchanged. Focused schedule
tests cover small chunks and unchanged 44-packet transition frames.

Rollback binary: `/tmp/barista-engine-before-size-aware-spacing-20261004`.

All 43 CTest entries passed before installation. Built and installed engine
SHA-256: `b237386b2f5e5602a6f2e724b49a93e4a49546e4b460819f422c7774b0071c95`.
Runner logs: `/tmp/barista-experiment-20261004-165244-4gtbd19_`.

Capture: `/var/lib/barista-captures/20261004-165305-wlpq8_na`.
Support log: `run-20261004-225244-f068139f.log`, confirming the trial setting.
A connection retry left 48.78 seconds of active video. Host reconstruction
contains 91 IDRs and 2,552 P frames, plus one incomplete boundary frame;
FFmpeg produces zero warnings. Two-packet first chunks finish at median
596 us (30 samples); three-packet chunks at 1,197 us (12 samples).
The pacing change therefore took effect. There are 34 large frames; their
last-chunk maximum relative to the inferred deadline is 13,064 us.

Radio decryption authenticates 31,659 observations using one verified
rotated PTK; one observation fails authentication. Delivery analysis reports
2,457 complete radio frames, 165 incomplete, 2,430 fully Block-ACKed and
285 unique recovery requests. Format age median is 1,803 us, p99 3,320 us,
maximum 5,339 us, with none at least 8,000 us old. Median format-to-video
lead is 5,066 us. Duration and scene differences preclude comparing raw
recovery counts as equivalent trials.

The user reports **about the same** corruption and jitter. This change has
**no demonstrated visual benefit** and is reverted in source and the
installed engine. This tests earlier completion of small multi-packet
chunks; it does not eliminate all packet-timing hypotheses. Previous pacing,
fixed chunk deadlines and immediate recovery behavior remain the baseline.

After rollback, all 43 CTest entries pass. Rebuilt and installed engines
match the pre-trial backup SHA-256
`bb21908b54d4726d595c6ffb3c739fd4eeaafedbd792592238469a341b13ee6a`.

## Reopen recovery requests at resumed P start

The next trial shortens the recovery coalescing lifecycle to the start of
the first resumed P. Previously the sender cleared pending requests at that
frame's end, potentially discarding a request caused by that P. In the latest
capture, one of 288 decrypted request observations falls 10,758 us into one
of 91 resumed-P windows. Radio observation does not prove host arrival during
the gate or identify the decoder reason, but supplies a specific edge case.

Clear settling requests and reopen under the existing recovery mutex just
before first-P transmission. Retain the generation check so an older sender
cannot reopen a newer recovery. Requests during the resumed P remain pending
for the producer; no cooldown is introduced. Encoder, packet pacing and the
IDR / format-only / P sequence remain unchanged. A local mock-radio integration
test injects a request 5 ms into a resumed P and requires another IDR within
100 ms, before the next periodic request can account for it.

Rollback binary: `/tmp/barista-engine-before-resumed-p-start-20261004`.

All 44 CTest entries passed before installation, including the new request
injection test. Built and installed engine SHA-256:
`0ccc8fd6f5b8496aac21906da9b65e6c7163fa00e56ae5ca3a00d39912275eb3`.
Runner logs: `/tmp/barista-experiment-20261004-170055-jr3e0lf7`.

Capture: `/var/lib/barista-captures/20261004-170115-xk4fvqc0`.
Support log: `run-20261004-230055-edbf712b.log`, confirming the changed policy.
The bounded capture completed; observed host video spans 88.55 seconds.
The runner returned status 1 because Cemu exited normally (status 0) during
analysis. The saved session marks capture complete and its core reports were
already written. The missing Wi-Fi-rate summary was generated from the saved
radio capture, and the sanitized support log was saved as service diagnostics.
This was an analysis-stage runner interruption, not a truncated recording.

Host reconstruction yields 125 IDRs and 4,729 P frames, plus one incomplete
boundary frame. FFmpeg produces zero warnings. Radio delivery analysis
reports 57,537 authenticated observations using two verified rotated PTKs;
30 encrypted observations cannot be authenticated and are excluded. There
are 4,672 complete radio frames, 183 incomplete, 4,649 fully Block-ACKed and
448 unique recovery requests. Format age median is 1,810 us, p99 3,206 us,
maximum 4,978 us, with none at least 8,000 us old. Median format-to-video
lead is 5,060 us.

Of 124 resumed-P windows, 15 contain a request observation, each roughly
10.35–10.82 ms into the frame. The next IDR is observed 39.35–89.65 ms later.
Other requests can also account for those IDRs; capture ordering does not
establish the producer's exact event-consumption order. The local injection
test independently verifies the intended policy. There are 34 large host
frames; their last-chunk maximum relative to the inferred deadline is
13,068 us. All-frame first-packet lateness p99 is 795 us, maximum 3,056 us.
These are observations, not receiver execution measurements.

The user reports **“Seemed a bit better for both, still corruption but less
so?”** The change is **retained provisionally** for further comparison.
Different interactive scenes and a tentative visual report prevent claiming
a root-cause fix. Encoder settings, fixed chunk deadlines and previous packet
spacing remain intact. All 44 pre-install tests pass; rebuilt and installed
engine hashes still match the trial hash above.


## Scheduled format timestamp phase trial

The real reference's 3,282 unique formats have adjacent timestamp steps whose
error relative to the nearest 16,683.333-us frame-period multiple is at most
7.33 us, p99 6.33 us and median 0.33 us. The last Barista capture's 5,311
formats have median error 264.67 us, p99 1,057.67 us and maximum 2,552.33 us;
73 steps differ by at least 1 ms. Captured wall-clock steps themselves have
median error 3.33 us. Differences between timestamp steps and wall-clock
steps have median 278 us and p99 1,239 us, consistent with sampled clock
anchor changes contributing alongside scheduler delays. None of these
statistics is a measurement of the firmware display phase or a proven reset.

The trial uses intended format slot deadlines to advance a timestamp clock.
Project each observed TSF back by scheduler wakeup lateness, then correct the
clock's phase by at most 4 us per format. Elapsed time retains fractional
frame microseconds and missing-slot advancement. The 4-us bound is an
experimental tracking choice, not a recovered firmware requirement. Gradual
tracking can lag a genuine clock correction; inspect format age as well as
step consistency. First timestamp uses observed TSF; no new TSF epoch is
invented. Packet deadlines, format/video identity, PCM, native encoder and
resumed-P-start recovery are retained.

Deterministic tests cover alternating 1.5-ms observation jitter, slow clock
drift, missing slots and wire timestamp wrap. The runner also now permits
Cemu to close after ANALYZING starts without terminating capture analysis;
this changes workflow supervision only. Python syntax validation passes.
Rollback binary: `/tmp/barista-engine-before-format-phase-20261004`.
Visual outcome: roughly the same; reverted.

All 44 CTest entries passed before installation. Built and installed engine
SHA-256: `7cc2cc3ee3dd3f672bd9effacbf98339f094f06e69c789908b134b1b3d09945b`.
Runner logs: `/tmp/barista-experiment-20261004-170900-cli5jc7v`.

Capture: `/var/lib/barista-captures/20261004-170921-_fvtpoux`.
Support log confirms scheduled-slot phase, preset 5 and resumed-P-start
recovery. The runner completed normally with RESULT after recording and
analysis. Active host video spans 87.58 seconds. All 56,755 encrypted
observations examined authenticate with two verified rotated PTKs. Host
reconstruction contains 252 IDRs and 4,072 P frames, no incomplete frames;
FFmpeg produces zero warnings.

The 5,254 observed format timestamps have frame-step error median 3.67 us,
p99 and maximum 4.67 us, with no error at least 1 ms. The previous run's
maximum was 2,552.33 us and it had 73 errors at least 1 ms. The intended
cadence effect therefore occurred. Format age median is 1,828 us, p99
3,019 us and maximum 9,524 us, with two at least 8,000 us old. Median
format-to-video lead is 5,073 us. Smooth timestamp steps do not prove that
firmware phase checks passed or that all formats arrived on time.

Radio analysis reports 3,860 complete observations, 464 incomplete, 3,823
fully Block-ACKed and 918 unique recovery requests. The preceding run had
448 requests, but this run also has 174 large compressed frames versus 34
previously, and 252 IDRs versus 125. Content and encoding load differ;
these counters alone cannot establish a harmful or beneficial visual effect.
All-frame first-packet lateness p99 is 982 us and maximum 3,234 us. Large-frame
last-chunk maximum relative to inferred deadline is 14,449 us.

The user reports roughly the same video. The timestamp phase experiment is
reverted in source and the installed engine: smoothing the timestamp steps
did not demonstrate a visible benefit. The pre-trial resumed-P-start engine
is restored, and the phase clock and deadline callback changes are removed.
The separate runner analysis fix is retained.


## Skip discarded CAVLC residual serialization

The native encoder emits production CABAC through its macroblock callback,
then also runs the CAVLC residual writer for an output buffer that the adapter
discards. That extra entropy coding scales with nonzero coefficients, which
can increase during fades/slide-ins. The trial bypasses just that residual
serialization with an active CABAC context, retaining nonzero counts used by
neighbor and deblocking state. Ordinary CAVLC encoding is unchanged. The
remaining diagnostic scaffolding in CABAC mode is not a decodable stream.
Preset 5, QP32, prediction choices, recovery and packet pacing stay intact.
This is an encoding-headroom hypothesis, not a known decoder fix.

The prior engine with resumed-P-start recovery is backed up at
`/tmp/barista-engine-before-cavlc-residual-20261004`. The old reconstruction
probe is retained for direct old/new byte and pixel comparisons.

Direct old/new reconstruction comparison:
`/tmp/compare-cavlc-residual-trial.py`, results in
`/tmp/cavlc-residual-comparison.txt`. All CABAC bytes and reference pixels
match for 48 colored fade/slide frames with IDRs at 0/12/13/32, for both
preset 5 and offline fast-search coverage. Preset-5 combined output hash is
`47e4c5d877d5faed5364b5075c368ffc252b2bec4c6e1b12bd804acf9aac45e4`.
Fast-search coverage does not reintroduce that rejected setting for hardware.

The 600-frame benchmark before/after reports mean 30.8744/29.5740 ms,
p99 36.1678/33.5414 ms and output bytes 15,773,330 in both cases.
Both exceed the 16.6834-ms budget on this textured workload; a roughly 4.2%
mean reduction in a single sequential sample is not sufficient to guarantee
frame-budget compliance or physical improvement. Timing logs:
`/tmp/cavlc-residual-benchmark-before.txt` and
`/tmp/cavlc-residual-benchmark-after.txt`.

The first full suite passed 41/44 tests; three diagnostic reconstruction tests
failed because they deliberately decode CAVLC output alongside CABAC. No
experimental engine was installed at that point. The optimization now requires
an explicit run flag set by NativeEncoder; diagnostic callers retain complete
CAVLC by default. The corrected build is being rechecked before installation.

After the explicit native-only flag fix, the old/new byte and pixel comparison
passes again and all 44 CTest entries pass. Built and installed engine SHA-256:
`016e0d0715ce4b9bb41fb503e78dea24a974ecd861fc3d00d217c692d090888f`.
Runner logs: `/tmp/barista-experiment-20261004-171800-4j9pe34x`.

Capture: `/var/lib/barista-captures/20261004-171821-38ft2_xv`.
Support log: `run-20261004-231800-8a5d72da.log`, confirming the optimization,
preset 5, restored unsmoothed timestamps and resumed-P-start recovery.
The runner completes normally. Active host video spans 89.43 seconds.
All 58,487 encrypted observations examined authenticate with one verified
rotated PTK. Host reconstruction yields 90 IDRs and 4,993 P frames, plus one
incomplete boundary frame; FFmpeg produces zero warnings.

Radio analysis reports 4,672 complete frame observations, 412 incomplete,
4,641 fully Block-ACKed and 278 unique recovery requests. Format age median
is 1,803 us, p99 3,255 us and maximum 6,048 us, with none at least 8,000 us
old. Median format-to-video lead is 5,060 us. There are 28 large host frames;
last-chunk maximum relative to inferred deadline is 13,231 us. All-frame
first-packet lateness p99 is 692 us and maximum 2,177 us. Eighteen logged
encoding intervals have weighted mean about 10,902 us, 228 over-budget
frames and maximum 42,410 us. These figures describe this interactive run,
not a controlled comparison with the previous scene load.

The user reports **“Seemed like slightly less”** corruption. The change is
**retained provisionally**, supported by preserved encoded bytes/reference
pixels and a modest standalone timing improvement, without claiming the
root cause is fixed. Rebuilt and installed engine hashes still match the
trial hash above. The timestamp phase experiment remains reverted; the
separate runner analysis fix remains retained.


## Release build trial

All recent installed engines came from `build/`, whose cache explicitly sets
CMAKE_BUILD_TYPE=Debug. The retained native encoder's textured benchmark
remained around 30 ms/frame, over the 16.6834-ms frame budget. Test a Release
build of the same source before further codec or protocol changes. Use the
isolated Ninja directory `build-gamepad-release/`, retaining the Debug tree.
The existing patched hostapd build source is copied into this tree to avoid
network cloning; only the tested engine is installed for hardware playback.
The installed hostapd and service remain as before.

Verify Debug/Release CABAC bytes and reference pixels on the existing colored
transition workload, benchmark Release, and run its full CTest suite. The
runner now accepts --build-dir so its build step uses the selected tree.
The optional frontend path also follows that tree; this trial stays headless.
Rollback engine: `/tmp/barista-engine-before-release-build-20261004`.
Live result: Release retained for improved framerate; corruption remains.

The isolated Release build completes. `/tmp/compare-release-trial.py` confirms
identical CABAC bytes and every reference pixel on 48 colored transition
frames with consecutive IDRs, for default and offline fast-search coverage.
The preset-5 combined output hash remains
`47e4c5d877d5faed5364b5075c368ffc252b2bec4c6e1b12bd804acf9aac45e4`.
Results: `/tmp/barista-release-comparison.txt`.

The same 600-frame textured benchmark in Release reports mean 4.27773 ms,
p95 5.85654 ms, p99 7.62767 ms, maximum 8.77787 ms and zero frames over
16.6834 ms. Output bytes remain 15,773,330, matching the preceding Debug
benchmark, whose mean was 29.5740 ms. This is substantially more headroom for
this workload; it does not guarantee worst-case timing on every game frame.
Benchmark: `/tmp/barista-release-benchmark.txt`.

All 44 CTest entries pass in `build-gamepad-release` before installation.
Release build and installed engine SHA-256:
`f145adcb39c06044230410995010361b6d7982cbd9a72d4c1aab3cb21245d9c7`.
Runner logs: `/tmp/barista-experiment-20261004-172530-v5gfwprz`.
Command uses `--build-dir build-gamepad-release` with the same Cemu AppImage,
Wind Waker file, radio interfaces and 90-second window as prior trials.

Capture: `/var/lib/barista-captures/20261004-172550-rqa5b99w`.
Support log: `run-20261004-232530-0709526b.log`.
Active host video spans 88.57 seconds; observed frame cadence is 59.86 fps.
Host reconstruction yields 7 IDRs and 5,295 P frames, plus one incomplete
boundary frame; FFmpeg produces zero warnings. Eighteen logged timing
intervals contain 5,388 encoded frames with weighted average about 1,658 us,
maximum 6,978 us and zero frames over the 16.6834-ms budget. The log's frame
count includes periods outside the bounded host capture and is not the same
measurement as captured complete frames.

All 58,763 encrypted observations examined authenticate with one verified
rotated PTK. Radio analysis reports 4,966 complete observations, 337
incomplete, 4,933 fully Block-ACKed and 14 unique recovery requests.
Format age median is 1,798 us, p99 3,263 us, maximum 6,667 us, with none
at least 8,000 us old. Median format-to-video lead is 5,066 us. There are
9 large host frames; last-chunk maximum relative to inferred deadline is
13,478 us. All-frame first-packet lateness p99 is 801 us, maximum 3,052 us.

The user reports **“Corruption lingers and smears but framerate is much
better.”** Release is **retained for framerate and encoding headroom**.
The reduction from 278 to 14 recovery requests accompanies fewer IDRs and
a different interactive run; it is not a controlled causal comparison or a
count of visible corrupt frames. Lingering corruption/smearing remains
unresolved despite the faster encoder and software decode success.

All 44 Release tests pass, and Release/installed engine hashes match the
trial hash above. Further hardware changes must build, test and install from
`build-gamepad-release/`; keep the Debug tree for development. The runner's
explicit --build-dir selection and workflow documentation record this to
avoid accidentally restoring unoptimized hardware playback.


## Proactive reference reset after 60 frames (2026-10-04)

Status: retained for clearing lingering smear. Release remains the build baseline.
The user reports much better framerate but lingering corruption/smearing.
The last capture contained only 14 unique generic recovery requests despite
those visible artifacts. Hypothesis: a regular clean reference may bound
corruption that continues through P frames without requesting a reset.

The media producer forces an IDR at a frame-index distance of 60 from the
last successfully encoded IDR. Startup, source changes and requested IDRs
reset that distance; recovery requests retain their existing immediate
eligibility. Keep the format-only slot after each IDR and all packet/codec
settings. This adds IDR bandwidth and approximately one format-only slot
per second; it does not repair the underlying source of corruption.

The new mock-radio integration profile disables injected recovery requests
and requires at least two unsolicited IDRs exactly 60 frames apart after
startup, plus existing sequence, format-only-slot and chunk pacing checks.
The existing resumed-P request test continues checking prompt recovery.
Rollback engine: `/tmp/barista-engine-before-periodic-idr-20261004`,
SHA-256 `f145adcb39c06044230410995010361b6d7982cbd9a72d4c1aab3cb21245d9c7`.

Initial full suite: 44/45 passed; the new test incorrectly classified a
source-handoff IDR at frame 5 as periodic (observed IDRs: 0, 1, 5, 65, 125).
Restrict its exact-distance check to post-startup IDRs at frame 10 onward;
keep requiring at least two 60-frame resets and all packet/slot checks.

Corrected full Release suite: **45/45 passed**, 39.64 seconds. Installed
engine SHA-256: `612b7f13f8ace154adfd01d2e760363f56ef40772be4d620a5db2e34ba66e2f6`,
matching `build-gamepad-release/app/drcd`.
Runner: `/tmp/barista-experiment-20261004-173337-muvo42rf`.
Support log: `/var/log/barista/support/run-20261004-233337-e1edb2fb.log`.
The capture-ready bell rang, connection was confirmed, and the runner
launched Cemu 2.8 AppImage / Wind Waker unprivileged (PID 124108).

Capture: `/var/lib/barista-captures/20261004-173358-j7vgjwzm`.
Active video spans 85.563702 seconds. Host reconstruction: **4,969 complete
frames (160 IDR, 4,809 P)**, plus one boundary-incomplete frame. FFmpeg
reports zero warnings. Observed host cadence is **58.07 fps**, compared
with 59.86 in the previous Release run; the mandatory format-only slots
and more IDRs account for additional gaps. Frame-distance distribution
between observed IDRs: 3 (79 intervals), 9 (1), 20 (1), 24 (1), 59 (1),
60 (77). None exceed 60. Sixty-frame spacing establishes that proactive
resets reached the host stream; three-frame intervals show additional
recoveries, whose underlying reasons are not exposed by the generic request.

17 logged encode intervals cover 4,936 frames (different bounds from the
capture): weighted mean 1,562 us, maximum 8,483 us, **zero over-budget**
frames. Authenticated radio observations: 58,131, with one failed CCMP
observation excluded and two verified rotated PTKs. Radio reconstruction:
4,812 complete, 158 incomplete, 4,789 fully Block ACKed, **242 unique
recovery requests**. Previous Release had 14 requests; different interactive
content and added resets prevent assigning a single cause to this increase.
Block ACK is receipt evidence, not decoder acceptance.

Format age median 1,804 us, p99 3,270 us, maximum 19,817 us; two observations
reach 8 ms. Format-to-video lead median 5,069 us. Host first-packet lateness
p99 788 us, maximum 2,230 us. 50 large host frames (at least 15,000 payload
bytes), with last-chunk maximum 14,455 us relative to the inferred deadline.
These measurements do not identify the initiating corruption.

User result: **“Corruption still occers but does not linger and gets cleared.”**
Retain the periodic IDR as a recovery mitigation; corruption remains unresolved.
The user did not separately rate framerate. Keep the measured cadence and
extra requests visible as costs, and preserve the prior Release rollback.
Analysis artifacts: `/tmp/barista-periodic-idr.h264`,
`/tmp/barista-periodic-idr-decode.log` (empty),
`/tmp/barista-periodic-idr-deadlines.json`,
`/tmp/barista-periodic-idr-metrics.json`.


## Disable fractional motion search (2026-10-04)

Status: retained provisionally after tentative visual improvement. Preserve Release and the retained 60-frame proactive reset.
Hypothesis: a motion-prediction compatibility difference may initiate artifacts
in moving transitions, while IDRs clear the divergent reference chain. The
software reference tests passed earlier; this is not evidence of a known
hardware interpolation bug.

Add an opt-in MiniH264 create parameter to bypass fractional-pixel refinement
only. NativeEncoder selects it; zero-initialized diagnostic callers retain
normal behavior. Keep preset 5 integer search, skip prediction, QP32,
deblocking, packet timing and all recovery behavior. Starting from IDR zero
motion, integer search and median skip prediction retain integer luma vectors;
4:2:0 chroma can still have fractional predictions. Larger residuals and
quality changes are potential costs, to check alongside physical playback.

Rollback engine: `/tmp/barista-engine-before-integer-motion-20261004`,
SHA-256 `612b7f13f8ace154adfd01d2e760363f56ef40772be4d620a5db2e34ba66e2f6`.

Initial suite exposes an expected configuration mismatch in the default and
planar CABAC diagnostic probes: those compare bytes with NativeEncoder but
still selected fractional search. Set their diagnostic create parameter to
the same integer-motion policy, retaining full CAVLC and independent decoding
of both CAVLC and CABAC against every reference pixel. The separate production
worker/reconstruction comparison passes with the new policy.

Corrected full Release suite: **45/45 passed**, 38.83 seconds; initial
suite 43/45 passed before aligning the diagnostic motion configuration.
Installed engine SHA-256: `2951626814e899239c37a6fca70cf31b12ccd28fc85ed6c3421d4ef9ebe0f789`,
matching the Release build. Runner:
`/tmp/barista-experiment-20261004-174240-wa43p1ew`.
The ready bell rang, GamePad connected, and Cemu 2.8 / Wind Waker launched
unprivileged (PID 130160). Capture analysis and user result follow.

Support log: `/var/log/barista/support/run-20261004-234240-53ce2506.log`;
its live status confirms the selected integer-motion policy.
Capture: `/var/lib/barista-captures/20261004-174301-d0oitm4b`.
88.599474 seconds active video. Host reconstruction: **5,145 complete frames
(166 IDR, 4,979 P)** plus one boundary-incomplete frame; FFmpeg zero warnings.
Host cadence **58.07 fps**, essentially unchanged from the previous trial.
79 IDR intervals are exactly 60 frames; none exceed 60. Another 83 intervals
are three frames, continuing the additional-recovery pattern seen previously.

18 logged intervals cover 5,226 frames: weighted encoding mean **1,160 us**,
maximum 8,832 us, **zero over-budget** frames. Radio: all 59,050 encrypted
observations authenticated, two verified rotated PTKs, 5,078 complete frames,
68 incomplete, 5,064 fully Block ACKed, **249 unique recovery requests**
versus 242 previously. These counts alone do not indicate a visual improvement.

Format age median 1,794 us, p99 2,661 us, maximum 10,870 us, one observation
at least 8 ms; format-to-video lead median 5,061 us. Host first-packet lateness
p99 144 us, maximum 799 us, none at least 1 ms. Last chunk maximum 13,190 us.
24 large frames versus 50 previously; different scene content limits timing
and bitrate comparisons. Software validity does not establish physical
compatibility or isolate the source of corruption.

User: **“Hard to tell, seemed like an improvment tho, still corrupting.”**
Keep the integer-motion trial provisionally. This is a tentative visual benefit,
not proof that fractional prediction caused corruption. Corruption remains.
Preserve the rollback engine and avoid attributing scene-dependent timing
improvements to the motion policy alone.
Analysis artifacts: `/tmp/barista-integer-motion.h264`,
`/tmp/barista-integer-motion-decode.log` (empty),
`/tmp/barista-integer-motion-deadlines.json`,
`/tmp/barista-integer-motion-metrics.json`.


## Disable P-skip macroblocks (2026-10-04)

Status: retained provisionally. Keep all retained baseline behavior, including integer luma
motion and the 60-frame reset. The previous trial tentatively improved video,
but fades and sliding transitions still corrupt.

Hypothesis: approximate early skip omits small corrections during fades, or
skip prediction on the physical decoder differs from our reference. Neither
is established as the initiating fault. Add an opt-in create parameter that
prevents early skip selection and post-quantization zero-residual conversion
to skip. Preserve skip motion as a regular explicit inter candidate, other
search/quantization, deblocking and protocol settings. NativeEncoder and its
byte-comparison diagnostic select the flag; normal diagnostics leave it zero.
Independent CAVLC and CABAC decoding must still match reference pixels.
Expect extra residual analysis, explicit macroblock bits and potential changes
in reconstruction/source fidelity; measure encoder load and packet sizes.

Rollback engine: `/tmp/barista-engine-before-no-pskip-20261004`, SHA-256
`2951626814e899239c37a6fca70cf31b12ccd28fc85ed6c3421d4ef9ebe0f789`.

Full Release suite: **45/45 passed**, 38.68 seconds. Independent 48 moving
frames and 120 fade frames match every reference pixel for both presets.
The synthetic fade sampled luma MSE is unchanged at 19.9083; this does not
improve that software source-fidelity result. Installed engine SHA-256:
`1042fbc0ebc2d444927303d6126dbf0af506c385612e6bf4912981d05e66db99`,
matching the Release build. Runner:
`/tmp/barista-experiment-20261004-175856-exlvzuvg`.
Capture-ready bell rang, connection confirmed, and Cemu 2.8 / Wind Waker
launched unprivileged (PID 139149). Results follow.

Support log: `/var/log/barista/support/run-20261004-235856-6b63ef2c.log`;
live status confirms P-skip is disabled. Capture:
`/var/lib/barista-captures/20261004-175917-8xmqn001`.
87.598477 seconds active video, **5,088 complete host frames (163 IDR,
4,925 P)** plus one boundary-incomplete frame. FFmpeg reports zero warnings.
Host cadence **58.08 fps** versus 58.07 previously. 79 IDR intervals have
exactly 60 frames, none exceed 60; 81 additional intervals are three frames.
The recurrent additional-recovery pattern remains.

18 logged encode intervals cover 5,228 frames, with weighted encoding mean
**1,349 us**, maximum 8,505 us, **zero over-budget** frames. Previous mean
was 1,160 us with different game content; extra explicit coding is a possible
cost but this is not a controlled workload comparison. All 57,805 encrypted
radio observations authenticate; two verified rotated PTKs. Radio has 4,839
complete frames, 249 incomplete, 4,801 fully Block ACKed and **243 unique
recovery requests**, compared with 249 previously. Sniffer incompleteness
is not proof of receiver loss; request counts are not visual failure counts.

Format age median 1,792 us, p99 2,645 us, maximum 17,866 us; one observation
reaches 8 ms. Format-to-video lead median 5,059 us. Host first-packet lateness
p99 75 us, max 417 us, none at least 1 ms; last-chunk maximum 13,062 us.
16 large host frames versus 24 previously; scene differences prevent assigning
the packet-size/timing change to P-skip policy. Host/software success does
not establish GamePad compatibility.

User: **“Seems like an improvement but still corrupting in the same spots.”**
Retain no-P-skip provisionally. This is a tentative visual improvement, not a
root-cause fix; the synthetic fade source error and recurring artifact spots
remain. Preserve the prior integer-motion Release engine for rollback.
Analysis artifacts: `/tmp/barista-no-pskip.h264`,
`/tmp/barista-no-pskip-decode.log` (empty),
`/tmp/barista-no-pskip-deadlines.json`, `/tmp/barista-no-pskip-metrics.json`.


## Zero-motion inter prediction (2026-10-04)

Status: retained after strong visual improvement. Retain Release, no-P-skip, restricted planar prediction,
fixed QP32, 60-frame resets and all protocol settings.
Hypothesis: residual motion/chroma interpolation exposes a physical decoder
reference difference. Integer luma motion can still imply fractional chroma
prediction. This is not a demonstrated firmware or encoder defect.

NativeEncoder selects `zero_motion_flag`; diagnostic comparison selects the
same setting, and ordinary callers default to normal motion search. The
inter candidate uses absolute zero motion, an MVD cancelling its predictor,
and the same-position reference pixels. Preserve intra selection, residual
quantization, deblocking and reference reconstruction. IDRs are unchanged.
This removes useful motion compensation and can increase moving-scene
residuals, radio load or source error. Exact CAVLC/CABAC reference comparisons
and the full Release suite precede hardware testing.

Rollback engine: `/tmp/barista-engine-before-zero-motion-20261004`, SHA-256
`1042fbc0ebc2d444927303d6126dbf0af506c385612e6bf4912981d05e66db99`.

Full Release suite: **45/45 passed**, 38.28 seconds. Installed engine
SHA-256 `d9a00f67397d2ee020e67f9a1e874c0d2caa852b3e04154c8901416031a91de8`,
matching the Release build. Runner:
`/tmp/barista-experiment-20261004-180541-nqdg6iws`.
Ready bell rang, connection confirmed, and Cemu 2.8 / Wind Waker launched
unprivileged (PID 143662). Results follow.

Support log: `/var/log/barista/support/run-20261005-000541-9e449f47.log`;
live status confirms zero-motion same-position prediction. Capture:
`/var/lib/barista-captures/20261004-180602-jo9dg6o_`.
Active video **88.716266 seconds**, host reconstruction **5,148 complete
frames (170 IDR, 4,978 P)** plus one boundary-incomplete frame. FFmpeg zero
warnings. Cadence **58.02 fps**, compared with 58.08 previously. Seventy-five
IDR intervals are 60 frames, none exceed 60; 83 additional intervals are
three frames, so the repeated additional-recovery pattern persists.

18 logged intervals cover 5,223 frames: weighted encoding mean **1,271 us**,
maximum 9,089 us, **zero over-budget** frames. All 59,339 encrypted radio
observations authenticate, one verified rotated PTK. Radio reconstruction:
4,948 complete frames, 200 incomplete, 4,926 fully Block ACKed, **256 unique
recovery requests** versus 243 previously. These counts did not track the
large visual improvement. Missing sniffer packets are not proven pad loss;
Block ACK is MAC receipt, not decoder acceptance.

Format age median 1,794 us, p99 2,657 us, max 18,791 us; two observations
at least 8 ms. Format-to-video lead median 5,060 us, with extreme observed
values 2 and 34,277 us; nearby beacon/matching outliers do not establish
actual decoder deadlines. Host first-packet lateness p99 92 us, max 774 us,
none at least 1 ms. Last-chunk max 14,034 us; 22 large frames versus 16
previously. Encoded host video payload is 5,195,629 bytes, approximately
0.469 Mbit/s over the observed span, excluding protocol overhead. Different
interactive content prevents a controlled bitrate or source-quality comparison.

User: **“Omg, its pretty much all gone.”** Retain zero-motion prediction as
the new physical comparison baseline; this is the strongest visual result
so far, not a claim that every artifact is eliminated. The result points
toward motion-compensated prediction, but simultaneously avoids nonzero vector
coding, spatial predictor interactions and interpolation. It does not isolate
which of those paths is responsible. Future tests should preserve this working
engine and vary one of those paths with deterministic reference checks.

Saved working engine: `/tmp/barista-engine-zero-motion-retained-20261004`,
SHA-256 `d9a00f67397d2ee020e67f9a1e874c0d2caa852b3e04154c8901416031a91de8`.
Previous no-P-skip engine remains available for rollback.
Analysis: `/tmp/barista-zero-motion.h264`,
`/tmp/barista-zero-motion-decode.log` (empty),
`/tmp/barista-zero-motion-deadlines.json`, `/tmp/barista-zero-motion-metrics.json`.


User follow-up for the same zero-motion trial: **“I saw basically 0 corruption
that time.”** This strengthens the recorded physical result from “pretty much
all gone” to essentially zero observed corruption in that run. Keep the saved
zero-motion engine as the comparison baseline. This is a playback observation
for this bounded session, not proof of the exact underlying defect or a claim
that all future content will be artifact-free.

## RTL8822BU partial-video investigation (2026-10-24 UTC)

Status: **inconclusive for the reported partial/blank video**. No new hardware
trial, engine installation, encoder change, pacing change or driver change.
The remote user reports working audio/input after resolving a firewall issue,
but only a quarter/half of the picture or a blank screen. The local user
reports that both their USB and onboard adapters work.

Remote evidence: `barista-wifi-info (1).txt` and
`run-20261024-034526-a6461224.log` in Downloads. Realtek RTL8822BU
(`rtw88_8822bu`, in-tree, firmware 30.20.0) on CachyOS 7.3.0-4-cachyos,
USB 480 Mbps, AP channel 36/HT20, monitor-derived media clock. The independent
Intel AX201 uses `iwlwifi`/`iwlmvm`, firmware 77.563a6e92.0, and is connected
to home Wi-Fi on channel 100. Country is US; channel 36 is no longer marked
NO-IR in this snapshot. That does not prove Intel AP startup will succeed.
WARP/Tailscale interfaces exist and the saved pairing MAC is also still in
use by Intel. Neither observation establishes the video fault. The filtered
kernel log contains no Realtek firmware crash. `Power save: on` alone is not
proof of AP sleep. Realtek uses the existing global RTS fallback and requests
fixed HT20 MCS6 long GI; command success does not verify over-air behavior.

Remote host capture: `/home/isaiah/Downloads/barista-video-check.pcap`, SHA-256
`8d5dc53d2512d321ae6fcdba3e4ad8b4925eb87d384d983a8818d3ec1d5c1f48`.
It starts at 2026-10-24 04:07:23.631162 UTC and spans 19.806586 seconds,
so it is not the same session as the earlier supplied run log.

- 4,453 video packets: 890 complete five-chunk frames plus one final
  three-chunk frame at the recording boundary. No video sequence gaps,
  payload-length errors or observed IP fragmentation. Maximum video UDP
  payload is 1,399 bytes in this idle-image sample.
- All 891 observed frame timestamps have a matching format. First video
  follows its format by median 5,093 us, maximum 5,270 us. Final video follows
  by median 16,084 us, maximum 16,203 us. No frame crosses the next format
  transmission. These are host observations, not radio arrival deadlines.
- All 4,453 video and 3,473 audio/format packets have valid IPv4 and UDP
  checksums. The 891 recovery requests have valid IPv4 checksums and omitted
  UDP checksums, which IPv4 permits.
- Offline reconstruction skips two initial P frames before its first IDR,
  then decodes 296 complete IDRs and 592 P frames with no FFmpeg errors. The
  extracted first image shows the complete Barista idle logo. This does not
  prove physical GamePad decoder acceptance.
- 891 recovery requests in 19.81 seconds, approximately 45 per second.
  The observed I/P/P pattern plus format-only recovery slots produces about
  45 encoded frames and 15 IDRs per second. Requests are not visible-error
  counts. Do not restore the rejected requested-IDR cooldown.

Analysis artifacts: `/tmp/barista-video-check-analysis/` contains
`packet-summary.json`, `analyze.py`, `reconstructed.h264`, `reconstruction.txt`,
the empty `decode-stderr.txt`, and `first-frame.png`.

Working USB reference: `/var/lib/barista-captures/20261004-180602-jo9dg6o_`.
Its service report identifies `rtw_8821au`. The existing radio analysis measures
format age relative to nearby AP beacons: median 1,794 us, p99 2,657 us,
maximum 18,791 us, two of 5,306 observations at least 8 ms. The user reported
essentially no corruption. This reference contains interactive game content,
not the remote idle logo; do not treat packet counts/bitrate as a controlled
comparison. The local onboard `rtw89_8852be` has a separate direct AP-register
clock path. No equivalent clock-age measurement is possible from the remote
host-only capture.

The remaining concrete hypotheses are a monitor-to-AP clock offset/USB receive
delay, or changed delivery after the host capture point. Barista corrects for
monitor socket queue delay using kernel receipt timestamps; that cannot measure
earlier device/USB buffering. A simultaneous independent-radio/host capture is
needed to estimate format age, transmission delay and authenticated delivery.
Missing sniffer observations do not prove loss; Block ACK does not prove decode.
The transport binds its sockets to the selected adapter with `SO_BINDTODEVICE`,
so simple default-route diversion by another interface is less compelling than
an unmeasured timing/delivery issue; firewall and policy interactions remain
unverified. No VPN changes were made during this investigation.

### Separate monitor counter rollover correction

Status: **corrected with deterministic coverage; not established as the remote
video cause**. Upstream `rtw88` copies the 32-bit RX descriptor `tsf_low` into
the 64-bit radiotap timestamp
([upstream RX implementation](https://github.com/torvalds/linux/blob/master/drivers/net/wireless/realtek/rtw88/rx.c)).
The prior Barista comparison rejected every lower timestamp, so fresh samples
after the 2^32-us rollover (about 71.6 minutes) were rejected while the old
anchor continued to extrapolate. The short failing run does not demonstrate
this rollover, and the captured timestamps continue to vary with new anchors.

`MonitorTsfClock` now handles serial ordering for zero-extended 32-bit samples,
retains strict forward ordering for full-width samples, and represents a valid
zero sample independently of initialization. Kernel receive-time anchoring and
the existing clock mutex remain intact. Tests cover wrap through zero, updates
after wrap, late pre-wrap/duplicate/backward samples, reordered receipt times,
full-width counters, ambiguous half-range gaps and session reset. Rebuilding
the test with the old comparison fails with `32-bit RX counter wrap rejected`.
No smoothing, clock offset, media settings or recovery policy was changed.

Rollback is the prior monitor sample comparison/storage in
`runtime_transport.cpp`. The installed engine remains SHA-256
`9b9be386625eff5ecff175fc31b93aaba5e46f2f8c795e34c653dfaaf80cfba2`.
Validation: `cmake --build build --parallel 4` succeeded (Debug development
build); `ctest --test-dir build --output-on-failure` with host socket access
passed **59/59**, including GUI smoke tests, in 104.48 seconds.
`git diff --check` passed. No physical playback result is claimed.


## Monitor receive-delay estimator compatibility trial (2026-10-27 UTC)

Status: **local USB trial passed without reported regression; failing-adapter
compatibility remains unproven**. The user
explicitly requested a timing experiment to improve adapter compatibility,
even though the earlier scheduled-format phase-smoothing trial did not improve
playback. First physical comparison is on the locally working RTL8821AU USB
adapter, at the user's request, before trying the failing RTL8851BE homelab.

The homelab's `pair-20261027-232623-4c9285ed.log` shows WPS success on channel
44 at 23:27:48.902 and protocol connection at 23:27:53.708. WPA, DHCP, HID input
and UVC/UAC replies work, but `pad_streaming=waiting` persists. At 23:29:03.949
it reports 3,055 recovery requests, zero send errors and zero command timeouts.
The 14 encoder timing reports have zero overruns and maximum encode time
5,300 us. Observed incoming management frames have RSSI -77 to -82 dBm.
The user confirms pairing succeeded but there was no video. This establishes
the symptom, not its cause: loss, clock offset and receive buffering remain
possible. The first pairing attempt stopped normally before completing its
channel sweep; the earlier runtime attempt had no saved credentials.

Hypothesis: treating each RX TSF/kernel receipt pair as the latest clock anchor
makes variable device/driver buffering appear as changes in the AP clock. The
new `MonitorTsfEstimator` selects the greatest TSF-minus-host-time offset from
ten 100-ms buckets (roughly 0.9–1.0 seconds of history). With equal clock rates,
this is the least-delayed observed anchor. Host monotonic time advances between
samples; bucket expiry follows drift instead of keeping an all-time maximum.
Downward offset adjustment is limited to 1000 ppm of accepted-sample host time;
a publication floor prevents backward steps (a correction can briefly hold
time still). Better samples correct forward immediately. A sample advancing
more than 10 ms beyond host elapsed time is rejected, along with duplicates,
reordering, ambiguous half-range intervals and invalid receipt timestamps.
Both zero-extended 32-bit and full-width counter rollover are covered.

These are experimental limits, not measured GamePad tolerance. A fixed driver
latency or wrong clock domain remains unobservable from these samples alone.
A persistent latency increase eventually enters the estimate after old buckets
expire. Clock reset/large jumps are rejected, not automatically rebased;
restart the session to acquire a new epoch. Missing samples extrapolate the
last estimate and report `holdover` after one second; this experiment does not
add a new media-stop gate. No claim of accurate absolute AP time is made from
`tracking` status. Logs expose accepted/rejected sample counts, last sample age
and correction relative to the latest raw sample every five seconds.

Enable with `-DBARISTA_EXPERIMENTAL_MONITOR_CLOCK=ON` in the Release CMake
configuration. Default is OFF. This compile-time selection survives the
service's explicit environment construction; verify the live support line
`Media clock experiment: least-delay monitor estimator`. OFF logs
`Media clock: latest monitor sample (baseline)`. Direct AP-register and sysfs
clock paths are unchanged. Preserve the retained zero-motion encoder, preset 5,
QP32, 1694-byte payloads, kernel RX timestamps, pacing, format/video timestamp
relationship, immediate recovery and periodic IDRs. The separate existing
32-bit monitor-counter fix remains present in both configurations.

Before building, saved the installed engine to
`/tmp/barista-monitor-clock-trial-20261027T233549Z/installed-engine`, SHA-256
`35da1439d036238cf70c664464f4b917428999f734ce9493d7cf767f57952c1f`.
The existing Release output is also saved there as `release-engine-before`,
SHA-256 `fe68fa26a479118163f278d8e2effdc5ccf2b74e90bb2b14695348983560cc93`.
Rollback is to restore the backed-up installed engine and verify that hash;
configure the trial build with the option OFF for source-level behavior rollback.
The old Release cache pointed at an obsolete hostapd pin; it has been updated
to the documented Vanilla pin `a2f705daa143791180754100194c91714f7e8801`, using
the existing local dependency checkout as an offline source. Only the engine
is intended for installation; installed hostapd is not changed by this trial.

Validation so far: standalone estimator tests compile with C++20 and
`-Wall -Wextra -Werror` and pass. The experiment-enabled Release build and the
baseline-disabled Debug `drc_host` target both build. First full Release CTest
run: 59 passed, two X11 capture tests **Not Run**, so the suite failed. The
cached `BARISTA_XVFB_RUN` pointed to deleted
`/tmp/barista-xvfb/usr/bin/xvfb-run`; corrected it to installed
`/usr/bin/xvfb-run` and reran the full suite. No engine was installed before
resolving this validation failure.

Corrected full Release CTest run: **61/61 passed**, 66.43 seconds, including
X11 capture and GUI smoke tests. `git diff --check` passes. Installed only
`build-gamepad-release/app/drcd` through Polkit and verified both hashes:
`e63065ef333d58f1fc2e229eabfac385e3f3a46206b361d52fa7ab7676a5275b`.
Logs and trial settings are retained alongside the rollback engine.

First physical attempt: runner logs
`/tmp/barista-experiment-20261027-173954-uci74h7n`; partial capture
`/var/lib/barista-captures/20261027-174014-o9aqwr6v`; support log
`/var/log/barista/support/run-20261027-233954-c1494f93.log`. Confirmed
`rtw_8821au` on wlan0, channel 149, and the live experimental clock mode line.
The capture reached READY but the service was stopped at 23:40:19 UTC and
restarted at 23:40:32, causing the runner's status call to fail before Cemu
launched. The journal records an orderly stop/restart, not a crash. A separate
pairing session subsequently started on wlan1. Capture metadata says
`capture_complete=false`; helper/tcpdump processes exited and its monitor was
removed. **Inconclusive: no playback comparison from this interrupted attempt.**
The separate pairing session was left untouched pending user coordination.

The user confirmed the interruption was necessary to re-pair, completed pairing,
and authorized retrying the USB trial. The re-pairing workflow had replaced the
installed engine (SHA-256
`a14ce4bf16502621236961420de7ba352d8362cbf194176275babb23267f7d7d`);
saved that version as `installed-engine-after-repair` in the same backup folder.
The Release tree reported no pending build work. Reinstalled the tested trial
engine and verified SHA-256 `e63065ef333d58f1fc2e229eabfac385e3f3a46206b361d52fa7ab7676a5275b`.
Second runner log directory: `/tmp/barista-experiment-20261027-174229-v9l25f2_`.

Second capture completed:
`/var/lib/barista-captures/20261027-174256-abunvvgk`, support log
`/var/log/barista/support/run-20261027-234229-11f777a4.log`. The first runtime
startup retried before protocol connection at 23:43:38.302; Cemu launched only
after that connection. The nominal 90-second capture includes about 67.5 seconds
of video. Host analysis: 3,922 complete frames plus one boundary frame,
58.07 fps. All 14 encode timing reports have zero overruns, maximum 8,870 us.
Last service counters after capture: video=21,184, audio=12,275, UVC replies=69,
command timeouts=0, send errors=0, streaming=active, recovery requests=194.
The radio capture contains 182 unique recovery requests; different observation
intervals mean these are not interchangeable counters.

Authenticated handshake MIC and one rotated PTK verified; 43,712 encrypted
observations authenticated. Decrypt summary has 972 CCMP authentication failures;
delivery analysis counts 984 unauthenticated encrypted observations in total.
Do not use unauthenticated observations as decoded packet evidence. Radio/host
matching found 3,401 complete video frames, 522 incomplete observed frames and
3,364 fully Block-ACKed frames. Capture gaps do not establish GamePad loss, and
Block ACK does not establish decoder acceptance.

Using 691 nearby AP beacons, estimated format age: median 1,695 us, p99 2,032 us,
maximum 5,591 us, zero negative and zero >=8,000 us among 3,896 formats.
Format-to-first-video lead: median 5,062 us, p99 5,540 us, maximum 6,017 us.
Median first/last packet ages were 6,768/17,765 us for IDRs and
6,761/17,759 us for P frames. Compare the earlier retained USB reference's
median/p99 format age 1,794/2,657 us cautiously: these are different sessions
and scene content, not a controlled before/after proof.

The final estimator report has 78,295 accepted samples, 7,378 rejected samples,
last-sample age 2,432 us and correction 123 us, state=tracking. Rejections include
duplicates/reordering as well as jump limits; this aggregate does not identify
their cause. The live experiment-mode line was verified. User comparison:
**"Video works about the same."** Retain the opt-in experiment for a failing
adapter comparison; do not claim this fixes RTL8851BE or RTL8822BU video.
Capture processes and monitors were cleaned up, and the Cemu test instance had
already exited when checked. The experimental engine remains installed on the
local machine, with both pre-trial and post-re-pairing backups available.

Preview publication: the user authorized enabling the experiment in DEB, RPM
and Arch Preview packages and pushing it to main with an `experiment:` subject.
Rebased onto `e88555c` (camera/microphone support) without conflicts, rebuilt with
Release and `BARISTA_EXPERIMENTAL_MONITOR_CLOCK=ON`, and reran the full suite:
**62/62 passed**, 67.25 seconds. Logs:
`/tmp/barista-monitor-clock-rebase-build.log` and
`/tmp/barista-monitor-clock-rebase-ctest.log`. This integrated build was not
installed locally or physically retested; the installed USB trial remains the
previously recorded binary. Packaging script checks passed (50 tests, one
expected skip), as did documentation links and PKGBUILD shell syntax.

## 2026-12-01 · Windows guest at QP28

The installed Windows guest reconnected the TP-Link Nano and the existing
Wind Waker HD process. The player reported much cleaner video with occasional
judder and lingering fades. The eight encoder samples covered 2,319 frames.
The longest encode took 8.54 ms, and zero frames exceeded 16.7 ms. The guest
reported 165 refresh requests and zero socket send errors by the last sample.
Each IDR still has its format-only recovery slot. These counters cannot
identify which frames looked wrong on the physical display.

Later the pad picture and controls froze. The last completed Cemu capture
report was at 22:46:26 local time. Wind Waker continued at 30 FPS. The
Windows service and QEMU process were running and usbipd still listed the
Nano as attached. Both guest status and media diagnostics stopped replying.
Restarting the Barista service restored the saved pad and the same Cemu
process at QP28. The cause of this guest or control-path stall remains open.

The follow-up installer retained QP28 and corrected weak, coherent luma
changes during a fade. The decoded gray test now advanced on all 96 source
steps and reached black on the first black frame. The player accepted fades
and menu transitions on the physical GamePad for this trial. Wind Waker
stayed open through the upgrade. Across six live timing samples, all 1,735
frames encoded within 7.93 ms. The independent guest heartbeat advanced at
five-second intervals through the first 65 seconds of observed playback.
This short trial leaves long-session freeze reliability open.

## December 2026 Windows guest video socket backpressure

The frozen guest logged `Video send failed; stopping media to preserve
reference order: Resource temporarily unavailable` at 06:47:54.998 UTC on
December 6. The Linux sender stopped media when its nonblocking UDP socket
returned `EAGAIN`.

The local sender retries the same datagram, sleeping 250 µs between attempts.
All packets in a frame share a retry deadline one frame period (16.683 ms)
after the sender starts that frame. If the socket stays blocked, the sender
abandons the remaining packets and suppresses dependent frames until it
transmits a complete IDR. Other socket errors still stop media.

The loopback test `drcd_video_backpressure_tests` passed ten consecutive runs.
It checks a byte-for-byte retry, then blocks a predicted frame and the first
recovery IDR mid-frame. It observes a complete replacement IDR, resumed
predicted video and a fatal diagnostic on injected `EIO`. The local Release
engine SHA-256 is `fc8420e891e267d47df526886ba038d461cc34a3069cf97d112c74a4fdbb241d`.
Physical GamePad validation is pending.

## 2026-12-06 · Media restart after leaving radio range

Accepted after the contributor left and re-entered GamePad radio range on a
Valve Steam Machine running SteamOS/KDE Wayland with a TP-Link USB adapter
(USB ID 2357:011e, rtw88_8821au). Previously the mirrored image stayed frozen.
After the fix the contributor confirmed automatic reconnection and resumed
video without restarting sharing. This is a local functional observation,
not a long-duration reliability claim or a fix for the separate Windows guest
control-path stall reported above.

The Linux backend retries stopped media while the protocol is ready, at most
once per two seconds. A stopped media worker is joined before restarting.
The frontend retains its owned sharing session across temporary GamePad loss
and releases desktop input until reconnection. Encoder settings, packet
pacing, adapter choice, firewall and privilege policy are unchanged.

A deterministic loopback test injects ENETUNREACH into one format datagram,
checks stopped health, restarts media, and verifies a new IDR and continued
frames with the same AppHook client. The desktop input fixture checks release
and resumption while retaining capture. Full Release CTest: 70/70;
engine-disabled frontend/core: 21/21, built with Qt 6.8 on Debian. An initial
X11 fixture failure came from leaving the fixture in game-mirroring mode;
resetting desktop controls before the new trial corrected the fixture. The
final full suite passes. Radio behavior on other adapters and Windows guest
recovery are not physically verified. Rollback is the parent revision;
no installed binary was replaced during PR preparation.


## 2026-12-06 · Optional Wayland touch mouse and monitor selection

Accepted after a physical SteamOS/KDE Wayland trial on a Valve Steam Machine
with a TP-Link USB adapter (USB ID 2357:011e, rtw88_8821au) and a Wii U GamePad.
The contributor confirmed screen mirroring, touch clicks and dragging, then
confirmed that selecting one monitor excluded the other. The initial selection
attempt stopped at the coffee screen; parsing portal `(ii)` stream metadata
and matching monitor geometry corrected the selection. This is input/capture
work, with no encoder, radio timing, firewall or privilege-policy change.

The implementation discovers screens through Qt and requests pointer access
through the desktop portal. It contains no adapter, interface, connector-name,
GPU or SteamOS-specific production selection. Tests cover permission denial,
multiple streams, missing metadata, negative monitor origins, logical sizes
under scaling, portrait sources, black bars and input release. Full Release
CTest: 70/70; engine-disabled frontend/core: 22/22. Builds use Qt 6.8 on Debian;
the working installed hardware baseline uses Qt 6.11 on SteamOS. These builds
do not establish other compositor or adapter compatibility. Physical testing
of other GamePads, calibrated touch accuracy, other portal implementations and
non-Linux platforms remains open. Disable the checkbox for the original
ScreenCast-only behavior. No production binary was replaced during PR prep.


## 2026-12-06 · System audio with desktop sharing

Accepted after a local SteamOS/KDE Wayland trial on a Valve Steam Machine,
a TP-Link USB adapter (2357:011e, rtw88_8821au) and a Wii U GamePad. The
contributor confirmed audible PC sound and mirrored video on the GamePad.
This observation used the working local build with the separately proposed
touch and reconnect changes; the audio implementation is submitted separately
on current upstream and preserves its motion forwarding. No claim of measured
A/V sync, other sound-device coverage or Windows/macOS capture is made.

The Linux frontend monitors the default PipeWire audio output and sends
48 kHz S16LE stereo through the existing AppHook connection. The checkbox
defaults to enabled in normal runs and disabled in smoke tests. It captures
the entire output mix, even for window-only video, and does not capture the
microphone or mute local output. Capture starts after the first video frame,
stops with sharing, and can be toggled independently. Format/connection
failures leave video running with a status message. While waiting for the
first audio samples, capture stays open so a late output can start. No encoder, packet
pacing, radio, firewall, service or privilege policy changes are included.

The capture queue retains at most 100 ms of stereo, in addition to the
existing bounded AppHook queues. Fixtures cover signed PCM, wrapped chunks,
invalid stride, incomplete frames, bounded overflow/newest-sample retention,
stereo alignment, clearing and absent-server cleanup. The host graph linked
both channels to an Audio/Sink, not a microphone source. A five-second silence
probe received 479,744 stereo samples; a quiet one-second stereo test tone
produced 95,800 nonzero samples among 479,232 captured samples. Captured audio
was never saved. The installed local build passed 66/66 Release CTest tests.
Rollback restores the previous frontend; no engine replacement is needed.
Upstream submission validation is recorded in the pull request.

## December 6, 2026 — Smash keyframe CPU profile

The earlier physical Smash session recovered after three reported incomplete
frames, but the player saw stutter and tearing. Its timing report measured
elapsed encode time only. For the follow-up trial, `DRCD_PROFILE_IDR=1` samples
the encoder thread's Linux CPU clock around the same Encode call as the wall
clock. Each five-second report includes paired totals for actual IDRs, the
subset exceeding 16.683 ms, and the wall/CPU pair for the slowest IDR in the
window. The profile fields use microseconds. A failed CPU clock read is
excluded from both members of a pair. The default leaves profiling disabled.

An isolated two-vCPU WHPX run encoded four saved Smash GamePad frames (two
distinct images) at QP28 and preset 5. Each thirteenth frame requested an IDR;
the first 52 frames were warm-up. Across 188 measured IDRs, mean wall/CPU was
3.710/3.706 ms, wall p95 was 4.260 ms, and the maximum was 4.698 ms.
An intentional 25 ms sleep used 0.067 ms of thread CPU. This baseline ran
without the radio, using the Ubuntu maintenance kernel and the installed guest
userspace. Raw pairs are in `build-win-offline/guest/idr-profile-stage.log`.
The boot-tested trial engine SHA-256 is
`2684ab272ca9e2170900f2a019a996b459879199e972fa8857aa54c88acb0a16`.

In the installed Barista 0.1.93 guest on the physical Nano and GamePad, the
Smash AppHook connection supplied 25 distinct five-second reports at QP28.
Every IDR had a valid paired measurement. The 225 IDRs averaged 10.795 ms wall
and 10.048 ms guest thread CPU. Four exceeded 16.683 ms, averaging 18.485 ms
wall and 16.358 ms CPU. The single slowest measured IDR took 19.690 ms wall
and 16.263 ms CPU. The transport send-error count stayed at zero. The earlier
all-frame 118 ms maximum did not recur among the measured IDRs.

The 2.127 ms mean difference on over-budget IDRs is elapsed time outside the
guest's accounting for this thread. Guest-local scheduling, blocking and
hypervisor time accounting can affect that difference. The available Windows
dispatch counters did not isolate this two-vCPU guest. Host scheduling time
per frame remains unmeasured. Raw live intervals:
`build-win-offline/guest/smash-live-idr-20261206-130900.jsonl`.

### Smash keyframe stage profile, December 6

The local measurement engine samples one macroblock in each consecutive group
of 20, varying its position across groups and frames. This covers 81 of the
1,620 blocks in every measured keyframe. Stage estimates use encoder-thread CPU
time, subtract a calibrated clock-read cost and scale the samples by 20.
Separate whole-frame timers measure elapsed time, thread CPU and CPU inside
`H264E_encode`. The 4×4 prediction measurement includes the trial transforms
and reconstruction used to choose a mode. The final transform measurement
covers work after mode selection.

In a two-vCPU guest, four alternating-control runs (off, on, on, off) encoded
the same 520-frame sequence from saved Smash images at QP28 and preset 5.
All four output streams matched SHA-256
`c1f2eea5a93b7c19775c503eeb2a0bd9c24c6d41a64a830cc80a21dfe4c382ae`.
Across 36 warmed keyframes per run, the probe added about 0.15 ms of thread CPU
on average. Live stage values are estimates and retain their sampling error.
The local trial engine SHA-256 is
`a9f52b58e5646b7094eb5f42bb74e34ccc31211b1a48cbde687e86c472661d60`.

In the first 31 complete live Smash intervals (289 keyframes), the mean was
7.525 ms elapsed and 7.165 ms thread CPU. Of that CPU, 7.104 ms was inside
`H264E_encode`. The sampled stages averaged 3.304 ms encoding residual
coefficients with CABAC, 1.533 ms evaluating 4×4 prediction, 0.658 ms encoding
CABAC headers, 0.480 ms in final transform/quantization/reconstruction, 0.463 ms
deblocking, 0.224 ms packing coefficients, and 0.091 ms evaluating 16×16
prediction. The sampled miscellaneous block work was 0.934 ms; extrapolating
all eight buckets overshot measured codec CPU by 0.582 ms. Use whole-frame
timers for totals.

Ranking five-second intervals by mean keyframe CPU, the busiest seven averaged
8.664 ms and the lightest seven averaged 6.368 ms. Residual coding accounted
for approximately 1.789 ms of the 2.296 ms difference. The peak keyframe took
14.078 ms elapsed and 11.804 ms CPU. None of these keyframes crossed the
16.683 ms deadline. Status calls then timed out. A read-only scan of the active
guest snapshot recovered overlapping reports but no over-budget sample.
Local capture: `build-win-offline/guest/smash-live-stages-20261206-132223.jsonl`.

## December 7, 2026 — Format send backpressure during Smash

The frozen Windows guest logged video backpressure at 17:52:42 Mountain time
and a fatal format-scheduler error four seconds later. The format packet uses
the audio UDP socket. The old scheduler discarded the exception, so the record
does not identify the error on that socket. The saved log is
`build-win-offline/guest/smash-install/frozen-clock-20261207-185139.log`.

The local sender retries a format after `EAGAIN` or `EWOULDBLOCK` at the
next 59.94 Hz tick. Video waits for a successful format send. The same rule
applies to the format-only slot after a keyframe. A fatal transport error
reaches the engine log with its original text and, for a socket failure, its
Linux errno. Explicit shutdown also releases a producer waiting for a slot.
The guest stayed on its original engine to preserve the frozen session.

All 66 Linux Release tests passed. The format scheduler, video backpressure
and media recovery tests also passed five consecutive runs each. With repeated
startup `EAGAIN`, the loopback receiver saw its first keyframe after the socket
cleared. A midstream `EAGAIN` preserved the AppHook connection. Injected
`ENETUNREACH` produced `Network is unreachable (errno=101)` in the fatal
event. Physical playback remains untested for this build. The local
`build-win-offline/linux/app/drcd` SHA-256 is
`d795be8709c0fc88edcf30121f689133bfa5a3784f00199e62882827b10715e4`.

The subsequent local Windows install passed all 34 Windows tests and reused
the installed Ubuntu base. A read-only hash of the guest's
`/usr/libexec/barista/barista-engine.guest` matched the tested engine above.
After the service restarted, the saved GamePad and the original Smash process
reconnected through AppHook. An initial transport report showed active
streaming, 7,031 video packets, 3,509 audio packets and zero send errors.
Recovery from a format `EAGAIN` on the physical pad remains unverified.

## December 11, 2026 — Separating a USB stall from the Smash freeze

The later December 7 freeze occurred after installing the format retry.
The saved guest snapshot yielded 230 consecutive five-second reports from
19:28:19 through 19:47:24 Mountain time. The last reported 663,345 video
packets, 201,608 audio packets, zero command timeouts and zero send errors.
Subsequent Windows status calls timed out. The serial capture marker was
absent. The stored heartbeat predated this run. Windows recorded the USB/IP
client disconnect at 20:18:09 when the session ended. This does not rule out
an earlier stall in an open connection. The busy QEMU thread spent 6.09 CPU
seconds in 6.12 seconds. Host stacks showed virtual CPU execution and I/O,
without identifying the Linux instruction.

Local probes used the installed Ubuntu kernel, two WHPX vCPUs, a disposable
disk and blank state. The real guest control service, USB relay and AppHook
bridge ran with a loopback echo in place of the USB/IP device and a synthetic
media sink in place of the encoder. No game, wireless traffic or physical pad
was involved. Local evidence is under `build-win-offline/guest/smash-install/`.

| Probe | Observation |
| --- | --- |
| `probe-20261211-192027` | 13,187 synthetic frames, 108,596 echo replies and 587 successful status queries in approximately 155 seconds. Maximum status latency was 11.54 ms. |
| `probe-20261211-192507` | Pausing the Windows reader for 15 seconds filled the Linux USB output queue. All 32 MiB returned in order after resuming. The media path kept moving and all 113 status calls completed within 9.18 ms. |
| `probe-20261211-192626` | Two eight-second injections used zero-length system calls to simulate writes returning zero. The original loop retried 16,755,412 times. Waiting 1 to 50 ms between retries reduced this to 165. Both recovered. |
| `probe-20261211-192940` | Repeated the fault with the actual patched relay. It retried 165 times, resumed in order and completed all 98 status calls within 9.47 ms. |

The [Linux virtio console driver](https://github.com/torvalds/linux/blob/v7.0/drivers/char/virtio_console.c#L577-L585)
can return zero on a failed queue submission. No spontaneous zero return was
observed. An earlier Python-only simulation in `probe-20261211-192349` omitted
the system call and interfered with other Python threads. Its much larger
slowdown did not repeat with zero-length system calls.

The local change retains pending bytes across a zero return and resets the
delay as soon as a write progresses. A persistent stall can still block USB.
Opt-in diagnostics now sample the three virtio ports over the independent
serial connection. For the next physical session enable
[kernel capture](windows-experiment.md#investigating-a-guest-freeze) before
connecting and confirm fresh counters. This trial did not establish the
cause of the whole-session freeze.

All 35 Windows and 66 Linux Release tests passed. The previous engine hash,
QP28 and Ubuntu base are unchanged. The verified local `BaristaSetup.exe`
has SHA-256 `9ff42a024cfc86904a0db404532fe597f01b81300ee7dd9b8e6e0d70372574bb`.
Its seed passed an offline update and cold boot on a new overlay, including
GetStatus, ListAdapters and Shutdown. The installed system was left unchanged.
For comparison the preceding local installer remains in `windows/BaristaSetup.exe`
under the same evidence directory.

## December 11, 2026 — Encoder and keyboard performance

The native encoder now reuses neighboring macroblock state, skips unused
coefficient copies, and reads aligned input directly. Unaligned frames keep
the copy path. The keyboard measures the visible suffix in one pass with
kerning, avoiding repeated layout of the text while input waits on the
same lock. The Windows guest keeps QP28, preset 5, zero motion, existing
recovery timing and packet sizes. The packaged launcher leaves IDR profiling
off by default.

In the earlier isolated WSL comparison, median predicted-frame CPU time
across six run means fell from 1.486 to 1.324 ms for Smash and from 2.517
to 2.374 ms for Wind Waker. A forced keyboard redraw at 1,024 characters
fell from 136.27 to 4.85 ms (median of nine). These measurements exclude
GamePad delivery.

The Release suites passed all 66 Linux and 35 Windows tests. CABAC bytes,
diagnostic CAVLC bytes and reconstructed pixels matched the saved probe in
default, QP28, QP30, planar and fast modes. Regression tests cover aligned
and unaligned input, input immutability, long UTF-8 entries, masking and
submission. Cemu received one submission in the Linux loopback. The Windows
form test also covered cancellation, local fallback and dismissal.

The Windows 0.1.93 installer passed package verification and an offline
guest update and cold boot on a disposable overlay. The installed service
then initialized the updated backend on the existing Ubuntu environment.
A read-only check of the installed engine matched the Release binary.
The installed offline check returned API 3, service 0.1.93 and idle, then
shut down cleanly. WHPX logged interrupt injection warnings during the
disposable boots. Both completed their checks.

- Engine SHA-256 `93e441cff69805e98ff34b6d8be72cce9e715a962fd79415a756288c94492c3c`
- Setup SHA-256 `7c947548731281f531660f6bdfee2d1ab8988471cce43ed10bdf4437abc19cbe`
- Local evidence in `build-win-offline/guest/optimized/` and
  `build-win-offline/keyboard-optimized/`. The former contains the previous
  installer, guest overlay and matching provisioning files in `backup/`.

Accepted for local testing. No radio session or physical GamePad trial ran.

## December 11, 2026 — GamePad keyboard redraws

The user saw lag and tearing on Barista's own keyboard during a physical
AppHook submission test. Each edit or highlight change invalidated the
picture cache and requested an IDR, which also reserved a format-only
slot. A mock GamePad reproduced an extra IDR on a single letter with the
previous engine. That test now checks actual packet headers for transitions
and predicted updates.

Opening and closing the keyboard still request an IDR. Input edits now
invalidate only the cached picture. The renderer copies the current menu
state before drawing so the input worker can accept taps during rasterization.
It reuses key layouts and copies opaque I420 frames directly. The quick
settings keyframe policy, requested recovery, 60-frame refresh, guest QP28,
preset 5, zero motion and 1,694-byte payloads are unchanged.

The local Release probe used 56 pictures, including 12 edits and both
transitions. It counted packets from actual encoded chunk sizes with a
16-byte VSTRM header per packet. Both runs rendered the same pixels
(checksum `5857feedffdc1bca`).

| Measure | Previous | Updated |
| --- | ---: | ---: |
| IDRs and corresponding format-only slots | 14 | 2 |
| Video packets | 364 | 289 |
| Video bytes including headers | 209,970 | 42,495 |
| Median redraw CPU time | 4.12 ms | 3.29 ms |
| Median cached draw CPU time | 614 µs | 13 µs |

The probe excluded radio loss and guest scheduling. All 66 Linux and 35
Windows tests passed. The offline guest accepted the update and cold boot.
Local logs are in `build-win-offline/guest/typing/`, with the previous
installer, engine and overlay in its `backup/` directory. The two benchmark
logs and probe are in `build-win-offline/keyboard-optimized/`.

- Engine SHA-256 `dfc6bb67b0744cfa1c57986034cb7da7c4e527b4713d2e771e878d281d57e3d9`
- Installer SHA-256 `e10a728f4adfa8b9aac37c66df66393b54ebfcbd42cdedb206a0b61eb982d14d`

The engine inside the installed guest matched the Release build. Both the
mock packet check and the keyboard input suite passed five consecutive runs.

**Retained after a physical comparison.** The user reported that both
typing lag and tearing improved on the GamePad. The temporary Cemu client
opened the native keyboard through the installed Windows session and
confirmed the submitted text matched its in-memory UTF-16BE receiver.
No game was running during the comparison. The client disconnected after
submission, leaving the GamePad session available.

The four guest samples around the test reported no over-budget encodes
and 10 to 21 resync events per interval. These counters do not measure
visible tears or end-to-end latency. Timing samples are in
`build-win-offline/guest/typing/typing-timing.log`. The Cemu test source
and outcome are in its local `build/keyboard-live.cpp` and
`build/typing-live-result.log`.

## December 13, 2026 — Sampling the live source at the recovery gap

**Physical follow-up below.** The four December 11 guest intervals above
had 290, 289, 289 and 284 encode attempts, including 10, 11, 10 and 16 IDRs.
Adding one mandatory format-only tick per IDR gives 300, 300, 299 and 300
ticks, consistent with the 60,000/1,001 Hz clock over five seconds. Even
with only the periodic IDR every 60 pictures, 60 pictures in 61 ticks
allow about 58.96 pictures/s. The old counters cannot establish how many
frames reached the screen. All six recorded console recoveries used
33,367 µs between the IDR and resumed P timestamps.

Previously the producer could sample the first P immediately after submitting
the IDR, two ticks before the P format. A live source now gets the intervening
tick to advance. The producer waits for successful publication of the gap
before reading the latest frame, leaving the normal one-tick encode budget.
This could cost an extra tick if the next encode or redraw runs long.
The 5 ms format lead, kernel receive clock, packet spacing, 1,694-byte
payloads, preset 5, zero motion, Linux QP32 and Windows guest QP28 stay
unchanged. A request during the resumed P remains immediately eligible.

The `Media UDP` line adds interval counts after the cumulative `resync` field.

- Divide `video_slots + gap_slots + empty_slots` by `interval_us` in seconds
  for accepted formats per second. Empty slots had no video reservation.
  `blocked_formats` counts refused sends and `skipped_ticks` counts deadlines
  already expired when the clock restarted after a stall.
- `sent_frames` counts complete frames accepted by the local socket.
  `dropped_frames` includes partial sends abandoned under backpressure
  and dependent frames suppressed until a keyframe. `late_starts` counts
  starts at least 1 ms late. An in-flight frame can cross a sample boundary.
- `resync_settling`, `resync_resumed` and `resync_other` count raw requests
  between video send starts following an IDR, the first resumed P and
  other frames respectively. Each window ends at the next send start.
  Several requests can produce one encoder event. Arrival time alone
  cannot distinguish repeated requests from a new decoder failure.
- `resume_sample_avg_us` averages the time from beginning the live source
  read until publishing the resumed P format over `resume_samples` frames.
  The expected reduction is about 16.7 ms when the source advances.
  Capture age, radio delivery and display latency require separate checks.

The format scheduler regression checks the source revision at the gap,
the next P slot, elapsed time, backpressure retries, skipped deadlines
and request attribution across intervals. Before deployment save the
working engine and run both test suites. Compare the same idle, keyboard
and moving scenes with the default and with `DRCD_SAMPLE_AFTER_GAP=0`
in the engine environment. The latter restores immediate sampling after
the IDR. Compare on-screen responsiveness and corruption alongside the
counters, and revert if additional empty slots or visual regressions appear.

## December 13, 2026 — Nano idle and motion comparison

The installed Windows service reported guest version 0.2.103, QP28, a
TP-Link 2357:011e and a physical GamePad paired on the saved US configuration.
The first run with HTButtonTester showed 289–291 pictures per five seconds.
The GamePad displayed the tester and the user confirmed input. After Cemu
closed, requests persisted on the Barista logo. Without any app connected
the stream later entered a sustained recovery cycle.

| Five-second sample | Encodes | IDRs | Change in pad requests |
| --- | ---: | ---: | ---: |
| Logo, no client | 225 | 75 | 225 |
| Stationary bar, libbarista client | 225 | 75 | 225 |
| Moving bar, temporary recovery | 291 | 8 | 12 |
| Moving bar, relapse | 224 | 75 | 224 |
| Moving bar after a session restart | 289–292 | 8–11 | 12–17 |

The SDK sent 1,559 stationary frames without replacements in 26 seconds.
The restarted session sent all 2,758 moving frames in 46 seconds, with no
replacements. The user reported stutter and tearing before and after the
restart. No sampled interval recorded an encode over budget, a local send
error or a command timeout. UDP send success cannot establish reception at
the pad. The pattern also occurred without an app, ruling out a dependency
on Cemu, its graphics backend or app frame replacement.

About 300 format ticks fit in five seconds. With one format-only tick
after each IDR, 75 IDRs leave 225 pictures, or 45 fps. The raw counter
counts GamePad requests, including repeats. The encoder consumes a pending
flag and can coalesce multiple requests during an ongoing recovery.
The initiating failure is still unknown.

The updated engine adds four more timing fields to the same diagnostics.
`clock_steps` counts changes in the media timestamp that differ from the
host publication interval by at least 1 ms. `max_clock_step_us` reports the
largest difference. `late_tails` counts final sends at least 1 ms behind their
scheduled offset. `crossed_period` counts frames finishing more than one
nominal format period after their own format. Multi-packet tails can cross
that boundary by design. These are measurements on the sending side.

With `DRCD_PERIODIC_IDR=0` the clean Linux test measured 59.94 pictures/s
after startup. This switch removes only scheduled refreshes. A separate
request-injection test checks immediate recovery with this setting.
The default remains one refresh after 60 pictures without a keyframe.
Keep it enabled for normal use while the physical trigger is unresolved.
The physical runs above used the installed engine and do not validate
the new timing changes or the diagnostic switch.

## December 13, 2026 — Physical Nano timing comparison

The Linux package used Barista `4f42be1` with libbarista `4ae3edb`.
The SHA-256 digest of the packaged engine was
`9fbf8605fa1d005ce61ddf8371769db761f7237bf7419f33f94932fe25abe33a`.
The development package reports 0.1.0-1. Both tests use the same Windows
service, layered Ubuntu environment, saved GamePad, TP-Link Nano and QP28.
The service starts each guest with a disposable OS snapshot. The local
comparison uses the installed service's existing session controls. No
re-pairing, custom hardware or second radio is involved.

### A. Scheduled keyframes and a later source read

A temporary offline-checked guest with backend ID starting `6e9f20f1`
ran the default configuration. The 92-second 864 × 480 moving bar submitted
5,514 pictures through the SDK. The client missed one source deadline and
replaced two frames. The user still saw stuttering and tearing.

The first distinct sample at least five seconds after motion began served
as a baseline. Across the next 16 complete intervals (79.997 seconds),
the guest accepted 4,795 formats at 59.940 Hz. There were 4,646 pictures
sent to the local socket (58.078/s), 148 mandatory recovery gaps and one
empty slot. No blocked format, skipped tick, dropped send or over-budget
encode was recorded. The worst encode took 8.797 ms. Two starts and five
final sends were at least 1 ms late. The largest deviation between clock
and publication intervals was 10.447 ms.

Video traffic was 23,230 datagrams, exactly five per picture, the minimum
for the five logical chunks. Even if all 1,694 bytes per video payload
were filled, this is at most 3.94 Mbit/s of video payload. Audio, headers,
retries and radio airtime are separate. Local acceptance cannot establish
radio delivery, display timing or the absence of a driver queue.

Of 230 raw requests, 146 arrived between the first resumed P send start
and the next frame start. One arrived in the preceding IDR/gap window and
83 elsewhere. These counts associate arrival times with transmission
windows. They cannot identify which frame prompted each request. The
resumed sample read preceded its format by 16.68 ms on average. The later
read alone did not resolve the user's complaint.

The original guest and recipe digests matched after restoration. The
local measurements are under `build-win-offline/sdk-validation/` in
`nano-trial-6e9f.log`, `offline-validation.json` and `compare.py`. The
probe was `build-win-offline/nano-trial-6e9f.py`.

### B. Immediate recovery without scheduled refreshes

A second temporary guest (backend ID starting `d2792d93`) set
`DRCD_PERIODIC_IDR=0` in the launcher. The encoder package was identical
to A. The guest also exposed read-only station and interface counters
through the existing diagnostic request. This comparison used a fresh
session. The first trial after restarting the original guest still showed
tearing. The Windows service, pad and adapter stayed the same throughout.

| Scene | Complete intervals | Socket pictures/s | Raw requests | IDRs | Interface Mbit/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| A, plain bar | 80 s | 58.078 | 230 | 148 | unavailable |
| B, plain bar | 60 s | 59.890 | 7 | 2 | 1.94 |
| B, scrolling texture | 30 s | 59.907 | 3 | 1 | 6.38 |
| B, plain bar again | 20 s | 59.490 | 14 | 9 | 1.94 |
| B, Cemu HTButtonTester | 40 s | 59.815 | 8 | 4 | unrecorded |

The GamePad user reported smooth motion without visible tears in the
initial plain pass, a few tears over the scrolling texture and greater
overall stability. During the comparable plain intervals, requests fell
from 2.875/s to 0.117/s. The first 25 measured seconds of B had zero
requests and 59.94 sends/s. A single 20.096 ms encode and one empty slot
appeared later in that pass. The last five seconds sampled after returning
to plain motion included a burst of 14 requests. A requested recovery can
still produce further requests. The test did not isolate the firmware
condition that triggers them.

Network rates use deltas of the guest interface byte counter and its own
monotonic clock, excluding duplicate reads. Its boundaries can differ from
the five-second engine samples. Video traffic rose from 299 to 590 packets/s
during the textured pass. The Nano reported a 65 Mbit/s transmit rate,
received signal between −32 and −28 dBm, and zero counted retries, failed
transmissions, interface drops or interface errors in the pattern samples.
These results weaken the sustained bandwidth saturation hypothesis.
The counters cannot exclude short USB or radio stalls, unreported retries
or a missed decoder deadline. The link rate measures PHY signaling.

The last packet crossed the following format boundary on 1,744 of 1,797
textured frames versus five of 3,594 plain ones. The current 5 ms lead
plus the last multi-packet chunk's 13 ms offset permits this by design.
Only one textured tail was at least 1 ms behind its scheduled send. The
crossing count alone cannot establish missed display deadlines or explain
the isolated tears. Visual markers synchronized to final-chunk timing
would help distinguish packet timing from decoder effects.

**Initial decision, superseded below.** Use requested-only recovery for normal sessions with the
tested TP-Link 2357:011e on the Windows guest's virtual USB bus and
`rtw88_8821au` driver. The launcher preserves explicit overrides.
Pairing, native Linux and other adapters retain their previous policies.
The temporary test launcher set the flag directly. The final automatic
adapter selection is covered by simulated sysfs launcher tests. Longer
gameplay and fading scenes still need comparison because scheduled
refreshes previously limited visible corruption on other configurations.

The original installed guest and selection were restored and verified.
The private test workspace contains `nano-trial-requested.log`,
`radio-intervals.py`, `nano-cemu-requested.jsonl` and
`periodic-off/telemetry/offline-validation.json` alongside the A results.
The source probe was `build-win-offline/nano-trial-requested.py`.

### Follow-up — shared default and optional periodic refresh

The same default now applies on native Linux and in the Windows guest,
regardless of adapter. The Nano-specific check in the guest launcher
only selects pairing behavior. The session owner can restore the 60-frame
refresh through **Settings → General → GamePad video → Periodic keyframes**
or the `--periodic-keyframes` option with `--start` or `--pair`. A fresh CLI
session defaults to off. The GUI remembers its preference across sessions.

The service passes the selected boolean to the worker as
`DRCD_PERIODIC_IDR=0` or `1`. The standalone engine also defaults to off
when this variable is absent. Startup, source transitions, requested
recovery and format-only slots are unchanged. The comparison above
remains specific to one Nano and GamePad. Adapter coverage beyond it is
based on shared code and automated tests.
