# PCAN send and diagnostics session (issue #4, 7511654223)

**Daily use (issue #4 7534909702, maintainer): one Start / Stop in the main window and one
"Send frames" checkbox, checked by default.** There are no sending modes and no confirmations.

- **Send frames checked:** Start starts the send session (PCAN active, Trace on, TRC saved
  continuously; the capture's scenario, trial and video labels, the folder checked before Start)
  and, once it runs, the signed JS logic on it (`send-session` mode, `afm/API.md`): every frame the
  logic sends (`sim.output`, `isotp`/`uds` requests) goes to the bus. Sending is done only by the
  JS logic package; SavvyCAN's own Frame Sender, OBD-II Poller, UDS Scanner and Playback are
  unchanged. Stop ends the logic first (no request after it), then the session. If the logic
  cannot start on the session, the session is stopped too.
- **Send frames unchecked:** Start only captures (listen-only, Trace on), with the signed logic
  passive on it: its frames are counted, not sent.

| Start with | PCAN | What is sent |
|---|---|---|
| Send frames checked (default) | active (listen-only off), Trace on | every valid Classic CAN frame the JS logic sends |
| Send frames unchecked | listen-only, Trace on | nothing |

The session sends every valid Classic CAN data frame (recorded as mode `send`). The read-only
vehicle mode, its list of allowed services and its own rate and burst were removed with the other
limits BlueV8 had added (issue #4 7535146172, below).

Sending modes share the existing PCAN session: the same Start/Stop, the same rule that one
session (capture or send) owns the PCAN at a time, the same device worker and
`CAN_Write` call, the same session folder (`session.json`, `events.txt`, `health.jsonl`).
A send session records TRC as a capture does (maintainer 2026-12-08: active diagnostics must
record TRC): Trace is enabled and verified at Start, checked while it runs, turned off and
verified at Stop, and the files are named `<start>_<scenario>_*.trc` in the session folder (the
Vehicle State of its Start, formerly the capture scenario; `SendSession` for a session started without one).
It holds the frames sent and received through the session. The AFM panel's own live input without
Trace (listen-only or isolated bench active) was removed (issue #4 7537201658). Uploads
and file checks pause while a send session runs, as for capture. There is no second transmit
path.

## Conditions before Start

- Exactly one PCAN connection that can transmit (official `PCANBasic.dll` with `CAN_Write`), with
  no capture or AFM run on it, and the last send session's records closed.
- Any active use of a vehicle bus still needs the risk assessment and approval required by
  AGENTS.md (法律、安全与来源) before it is done; the software does not ask for it.

"Send frames" cannot change while a session runs.

## What is sent

Every valid Classic CAN data frame (11-bit ID up to `0x7FF` or 29-bit, at most 8 bytes) the JS
logic sends; nothing else is checked (issue #4 7535146172: the read-only service list was
removed). A frame that is not valid Classic CAN is refused before it reaches the driver and
recorded with the reason.

The existing windows send through it while a session runs: **Frame Sender**, **OBD-II**, **UDS
Scanner** (SavvyCAN's own menus; the daily sending is done by the signed AFM logic, issue #4
7533210212).

### The AFM logic package on the session (maintainer 2026-12-08)

With a send session running, **Start Sending** in the AFM panel (shown in the daily view while the
session runs) runs the verified logic on that session, mode `send-session`: `onFrame` gets the frames
the session receives, and every `sim.output` goes to the session like a Frame Sender frame. The
session's rules above decide what is sent (valid Classic CAN, the send rate limit if one is set,
UNKNOWN closes the session and nothing is resent). Refused outputs are counted in the
AFM stop record (`output.sendFailed`, `output.lastRefusal`); the driver results are in this
session's `send-session.jsonl`. Stop Sending ends the logic run and leaves the session open; the
session's Stop, fault or UNKNOWN ends the run.

The logic can also send ISO-TP / UDS requests on the session with the SavvyCAN script calls
(`isotp.sendISOTP`, `uds.sendUDS`, answers to `gotISOTPMessage` / `gotUDSMessage`, results and
timeouts to `onDiagResult`; see `afm/API.md`). The existing ISO-TP and UDS handlers do the framing
and flow control, every frame goes to the session under the same rules, and the requests and
answers are in this session's diagnostics record.

## Send settings

Set in **File > BlueV8 Settings…**, *Send and diagnostics* (issue #4 7533130257). A field left
empty keeps the value in use (shown in grey with its default and lower bound); Save checks every
typed value first and saves nothing if one is not a whole number at or above its lower bound
(never cut to fit; an empty field is never 0). Saved in the application settings (`ActiveSend/…`),
used from the next Start, shown in the header line of `send-session.jsonl`.

Issue #4 7535146172 (maintainer 7535079919): no upper limits. Each value has only the lower bound
it needs to work (for example a queue of at least 16 frames); the upper ends BlueV8 had added
(they were the former fixed values) were removed, also the second clamp in the driver layer.
Issue #4 7536403933: the maintainer bounded two again: the send rate limit is at most 10000 frames/s
and the record close wait at most 30000 ms; a larger value is refused (nothing saved).
Issue #4 7537201658: also bounded: the frame queues (*Queue*, *Diagnostic delivery buffer*, the AFM
input and output queues, the *Display queue*) at most 1,000,000 frames, AFM notes and insufficient
reasons at most 10,000, *Reads per batch* at most 65,536, the *TRC file size* 1-100 MB. The record
close wait is 5000 ms by default, the AFM package and script limit 32 MiB.

| Setting | Default | Unit | Allowed | Meaning |
|---|---|---|---|---|
| Retries | 3 | calls | ≥ 0 | extra `CAN_Write` calls, **only** after `PCAN_ERROR_QXMTFULL` or `PCAN_ERROR_XMTFULL` |
| Retry wait | 10 | ms | ≥ 1 | wait before each retry (Stop ends the wait at once) |
| CAN_Write timeout | 500 | ms | ≥ 50 | a call running longer is UNKNOWN |
| Queue | 256 | frames | 16–1000000 | frames waiting for the device worker; more are refused |
| Send rate limit | 0 | frames/s | 0–10000 | 0 = unlimited (default); at most 10000. Otherwise frames admitted and `CAN_Write` calls per second, with a 1 s burst; more are refused |
| Stop sending after UNKNOWN | checked | on/off | — | checked: an UNKNOWN closes sending and stops the session; unchecked: it is recorded and counted and the session goes on (never resent either way) |
| send-session.jsonl queue | 10000 | entries | ≥ 16 | refused, retried, failed, not-sent and UNKNOWN frame records waiting to be appended to `send-session.jsonl`; when the disk does not keep up and it is full, more are dropped and counted, and the file is incomplete (replaces *Send records kept*, issue #4 7536403933) |
| Diagnostic delivery buffer | 8192 | frames | 16–1000000 | received frames and send results waiting for the ISO-TP / UDS / OBD-II handlers; more are counted as `receive_dropped` |
| ACK error stop threshold | 100 | errors | 1–10000 | transmit ACK errors in a row, with no echo of a sent frame between them, that close sending and stop the session (*ACK error stop* below; issue #17; next send session) |

The same page also holds the settings of runs started elsewhere (issue #4 7526447639), used from
the next Start of that run; upper limits only where the table gives one. *Restore defaults* puts all the defaults in the
fields, used after Save. An AFM run names the values it used in the `settings` field of its start
record (`afm/API.md`).

| Setting | Key | Default | Unit | Allowed | Meaning |
|---|---|---|---|---|---|
| AFM call limit | `AFM/CallLimitMs` | 250 | ms | ≥ 0 | a logic call running longer is interrupted; 0 = never interrupted (next AFM run) |
| AFM thread end wait | `AFM/ThreadEndMs` | 5000 | ms | ≥ 100 | after Stop or an interrupted call: how long the logic thread may take to end (next AFM run) |
| AFM input queue | `AFM/InputQueue` | 100000 | frames | 1000–1000000 | frames waiting for the logic; more are dropped and counted (next AFM run) |
| AFM output queue | `AFM/OutputQueue` | 4096 | frames | 16–1000000 | logic output waiting to be sent; more are dropped and counted (next AFM run) |
| AFM download idle timeout | `AFM/DownloadIdleTimeoutS` | 30 | s | ≥ 1 | a logic download receiving nothing this long fails (next download) |
| AFM download deadline | `AFM/DownloadDeadlineS` | 60 | s | ≥ 1 | a logic download not finished after this long fails (next download) |
| ISO-TP response window | `Diagnostics/IsoTpResponseWindowMs` | 5000 | ms | ≥ 50 | how long an answer is tied to its request, from the driver taking it (or its call going UNKNOWN), again after "response pending" (next OBD-II Poller or UDS Scanner Start, next AFM run; other windows when opened) |
| Diagnostic attempts | `Diagnostics/RequestAttempts` | 3 | attempts | 1–10 | Send Logic `isotp` / `uds`: a request confirmed sent on the bus and not answered within the ISO-TP response window is sent again at once, up to this many times in all, the first included (*Send confirmation* below; issue #17; next AFM run) |
| OBD-II P2 | `Diagnostics/Obd2ReplyTimeoutMs` | 50 | ms | ≥ 50 | OBD-II Poller: answer wait before a timeout (next Discover, Start polling or Read VIN) |
| OBD-II P2* | `Diagnostics/Obd2PendingTimeoutMs` | 5000 | ms | ≥ 50 | OBD-II Poller: wait after "response pending" (same) |
| OBD-II driver result wait | `Diagnostics/Obd2DriverResultMs` | 1000 | ms | ≥ 50 | OBD-II Poller: no driver result in time: not sent, UNKNOWN, never resent (same) |
| ISO-TP flow control wait (N_Bs) | `Diagnostics/IsoTpFlowControlMs` | 1000 | ms | ≥ 50 | after the first frame of a long request: wait for the flow control (next Start of the OBD-II Poller or UDS Scanner, next AFM run) |
| diagnostics.jsonl queue | `Diagnostics/RecordQueue` | 10000 | entries | ≥ 16 | entries waiting for the disk; more are dropped and counted, and the record is incomplete (next send session) |
| Record close wait | `Diagnostics/RecordCloseWaitMs` | 5000 | ms | 0–30000 | the window closed during a session: how long it waits for diagnostics.jsonl, then send-session.jsonl; what is not written is marked incomplete (next send session) |
| AFM notes kept | `AFM/MaxNotes` | 50 | notes | 0–10000 | `sim.note()` messages kept per run (next AFM run) |
| AFM insufficient reasons kept | `AFM/MaxInsufficient` | 20 | reasons | 0–10000 | different `sim.flagInsufficient()` reasons kept per run (next AFM run) |
| AFM largest logic package | `AFM/MaxPackageKiB` | 32768 (32 MiB) | KiB | ≥ 1 | a larger package (download or file) is refused; the `update` record in `afm-sim/sessions.jsonl` says so with both sizes (next download or file) |
| AFM largest script | `AFM/MaxScriptKiB` | 32768 (32 MiB) | KiB | ≥ 1 | a package with a larger script is refused (same) |
| AFM onTick period | `AFM/TickUs` | 1000 (1 ms) | µs | ≥ 1000 | how often the logic's `onTick` runs; the logic can change it for its run with `sim.setTickMs(ms)`, at least 1 ms (next AFM run) |
| Display queue (*Capture* page) | `Capture/DisplayQueue` | 4000 | frames | 16–1000000 | received frames waiting for the display and JS input; more are counted as dropped, the TRC keeps them (when the PCAN connection is created) |
| Reads per batch (*Capture* page) | `Capture/ReadsPerBatch` | 4096 | reads | 1–65536 | `CAN_Read` calls per batch before Stop and the health checks are served again (same) |
| TRC file size (*Capture* page) | `Capture/TraceSegmentMb` | 100 | MB | 1–100 | the size of each TRC file; the driver starts the next file at this size (next capture) |
| Problems listed per TRC volume (*Capture* page) | `Capture/AcceptanceIssuesPerVolume` | 100 | problems | ≥ 0 | listed in the acceptance report; all are counted (next check) |
| Maximum Frames (*Capture* page) | `Main/MaximumFrames` | 10000000 (32-bit build: 2000000) | frames | 100000–1000000000 | frames the main window's frame list keeps (the oldest go first) and reserves room for at start (when the PC cannot reserve that many, BlueV8 still starts and the list keeps at most the default, with room reserved for it when the PC can; a warning is logged; issue #15 7559491139); SavvyCAN's own setting (its Preferences: *CAN Frame Pre-allocation Size*, same key and range); the TRC files, sending and diagnostics do not read it (next start of BlueV8; issue #15 item 7) |
| UI Statistics Refresh (*Capture* page) | `Display/StatisticsRefreshMs` | 1000 | ms | 250–60000 | how often the left-side numbers change: the PCAN counts and f/s, and the Send Logic counters (JS Received, Filtered, Dropped; a run that starts or ends is shown at once; issue #15 7559491139); they are read every 250 ms (from Save; issue #15 item 7) |
| UI Frame Refresh (*Capture* page) | `Display/FrameRefreshMs` | 250 | ms | 50–60000 | how often the frame table, its frame count and f/s are refreshed; the other windows (Frame Sender, graphs, scripts) still hear of new frames every 250 ms (from Save; issue #15 item 7) |
| UDS Scanner driver result wait | `Diagnostics/UdsScanDriverResultMs` | 5000 | ms | ≥ 50 | UDS Scanner: no driver result in time: UNKNOWN, never resent (next scan) |

The OBD-II Poller's request rate stays in its own window (*Rate*, SavvyCAN's own setting).

Always on: stop on any driver error. A `CAN_Write` call that did not return (UNKNOWN) is never
resent; whether it also stops the session is the *Stop sending after UNKNOWN* setting (default on,
issue #4 7535146172 part 2). A send session always has the driver's echo of sent frames on, and
*ACK error stop threshold* transmit ACK errors in a row always stop it (issue #17).

### Send rate limit (issue #4 7535146172)

Default 0: no rate limit, only the queue bounds what is waiting. When a rate is set, it holds where
frames reach the driver, not only where they are admitted (issue #10): frames admitted while the
device worker was busy (a long `CAN_Write`, a large receive batch) wait in the queue and go to the
driver at the same rate and 1 s burst, never as one backlog burst; no allowance builds up while a
`CAN_Write` call runs. Each time a queued frame waits for its turn it is counted (`write_waits`);
Stop and UNKNOWN still drop a waiting frame as not sent. The rate in force is written to
the header line of `send-session.jsonl` (`max_frames_per_second`, `effective_frames_per_second`, `effective_burst`).

### Send confirmation and diagnostic outcomes (issue #17)

A send session turns on `PCAN_ALLOW_ECHO_FRAMES` at Start and reads it back; when it cannot be set,
Start fails. When the controller has put a frame on the bus, the driver hands a copy of it (an
echo, with the PCAN time stamp of that moment) to the receive queue. The echo is tied to the oldest
frame `CAN_Write` accepted with the same ID, format and data and no echo yet; it looks at most 16
frames ahead, and frames it passes over are counted as `echo_missing`. An echo is not a received
frame: it is not counted as received and not given to the JS logic, the ISO-TP / UDS / OBD-II
handlers or the frame list. The main window's live table shows it in blue as Tx (issue #22). Before issue #17 echoes were off; one arriving would have failed
the session as an unexpected message, and that still holds for a listen-only capture.

The four counts are shown with a count and f/s for each; the existing Clear resets them too. TX
Accepted and TX Confirmed are in the PCAN statistics box, Diagnostic Response and Diagnostic
Timeout in one row under Send Logic, after Diagnostic Tx (issue #18). They are also in each `health.jsonl` line, and the frame counts are
in `send-session.jsonl`:

| Row | `health.jsonl` | Counts |
|---|---|---|
| TX Accepted | `tx_accepted` | frames `CAN_Write` accepted (`PCAN_ERROR_OK`) |
| TX Confirmed | `tx_confirmed` | accepted frames whose echo came back, so they were actually sent on the bus |
| Diagnostic Response | `diagnostic_responses` | attempts of a Send Logic diagnostic request (`isotp` / `uds`) that got their first matched final answer. "Response pending" (`7F xx 78`) does not count |
| Diagnostic Timeout | `diagnostic_timeouts` | attempts confirmed sent on the bus (by their echo) with no matched final answer within the *ISO-TP response window* (default 5000 ms, from the driver taking the request, extended after "response pending") |

A capture sends nothing, so it shows 0 for these. A backend without them shows N/A.

**Resending (*Diagnostic attempts*).** The response window is checked every 50 ms. When it ends
with no answer to a request that was confirmed sent, the same request is sent again at once, up
to *Diagnostic attempts* in all (default 3, the first included).
- Every attempt is counted.
- The logic gets a `send` result for each attempt and its `timeout` only after the last one.
- An answer to any attempt ends the request.
- These requests are never resent and are not counted as a Diagnostic Timeout:
  - a request with no echo, because it was never shown to be on the bus. The logic gets its timeout as before.
  - a multi-frame request whose last frame has no echo (no echo came back, or its `CAN_Write` went
    UNKNOWN), even if its first frame has one: it may still be going out, and a second copy could
    reach the ECU twice (issue #19 item 2).
  - a request the logic replaced with its next one before an answer.
  - any request once the session no longer takes frames (Stop, or sending closed).

Only Send Logic requests are counted and resent. The OBD-II Poller and the UDS Scanner keep their
own timing; their frames are counted in TX Accepted and TX Confirmed.

**Times in `diagnostics.jsonl`.** These entries have source `send_logic`, plus `request`,
`protocol`, `attempt`, `attempts` and `ticket`:
- `sent`: `sent_pcan_us`, the echo of the request's first frame.
- `sent_whole` (multi-frame requests): `last_frame_pcan_us`, the echo of its last frame.
- `response`: `reply_pcan_us` (the answer's first frame) and `confirmed`. With an echo it also has
  `sent_pcan_us` and `response_ms`.
- `timeout`: `sent_pcan_us`, `window_ms` and `sent_again`.

PCAN µs is the clock of the TRC files and of the `clock_*` pairs.

### ACK error stop (issue #17)

When no node acknowledges a frame (for example, the bus has no other node or a wire is off), the
controller resends it by itself. Each time, the driver reports an error frame with direction
transmit and position the ACK slot (data bytes 0 and 1 = 0 and 25). These are counted as
`tx_ack_errors` in `health.jsonl`.

Any error frame already closes BlueV8's own sending: the existing rule marks the session failed
and refuses further `CAN_Write` calls. The capture and the TRC go on. The controller still resends
the frame it holds, and only releasing the channel (`CAN_Uninitialize`) ends that.

*ACK error stop threshold* transmit ACK errors in a row (default 100) stop the session. An echo
in between, meaning a frame was acknowledged, starts the count again. When the threshold is
reached:
- sending closes, and queued frames are recorded as not sent.
- `send-session.jsonl` gets a record with the reason.
- the session is released, which ends the controller's resending. Its Trace ends with it, and the
  TRC files written so far are kept.
- `session.json` gets `end_reason: "ack_error_stop"`, the reason as `first_end_evidence.last_failure`,
  and an `ack_error_stop` object: `consecutive_ack_errors`, `threshold`, `first_pcan_us`,
  `last_pcan_us`, `ack_errors_total`, `utc`, `cause` and `result`.
- `events.txt` and the error message name the cause and the result.

ACK errors below the threshold, and error frames received from the bus, do not stop the capture.

Seen in the field (savvycan-cap#4, 2026-12-17 20:09 UTC): the car was locked (KeyLock) and its
gateway had gone to sleep, and the disabler under test was to be plugged in only after Start. PCAN
was the only node on the bus, so the session stopped within a second with 100 ACK errors and not one
frame received from the car. Before Start, make sure another node is awake on the bus. Any node
will do, because the CAN controller acknowledges every frame by itself: plug the other device in
first. If the stop comes even then, that device does not acknowledge on its own, so wake the car
(for example open a door) until its frames show in the Monitor.

In the TRC of such a session the capture check may also report "time offset goes back" (seen
2026-12-17 21:15 UTC, savvycan-cap#5 7821392041). The TRC is written by the PCAN-Basic driver. Among
the error frames (`Error 0008 4 00 19 00 nn`, `nn` the transmit error counter, up 8 at each ACK
error) it writes its status record `Warng FFFFFFFF 4 00 00 00 08 BUSHEAVY` with a time about 1 ms
later than the error frames that follow it, so the next line steps back in time. No frame is lost
or out of order: it is how the driver stamps that status line. The check still reports it, and the
session has failed anyway (`ack_error_stop`).

Why such a session's check is FAIL (savvycan-cap#7): every CAN error frame, and an ACK error is one,
marks the capture failed (`final_state.capture_failure`), so the *Ended* row fails ("end reason
ack_error_stop; a capture failure was recorded"); the BUSHEAVY line above fails *Time offsets within
each volume*. Both are true: nothing acknowledged the frames sent, and the session did not end by
Stop. The check is not changed. Such a session can be uploaded from Capture Result like any other
(savvycan-cap#7); its ZIP holds the check with these rows.

## CAN_Write results

| Driver result | What BlueV8 does |
|---|---|
| `PCAN_ERROR_OK` | accepted (counted; recorded if it needed retries) |
| `QXMTFULL` / `XMTFULL` (the driver did not take the frame) | retried up to *Retries* times after *Retry wait*; never once sending is closed; when retries run out the session stops as a fault |
| any other status (bus-off, handle, illegal data, unknown, …) | no retry; the session stops as a fault |
| the call has not returned after *CAN_Write timeout* | **UNKNOWN**: sending closes, the session is stopped, nothing is resent, queued frames are dropped |
| the UNKNOWN call returns later | recorded as *late accepted* or *late failed* with its status; still nothing is resent |

Why UNKNOWN is never resent: a call that has not returned does not prove the frame was not sent
(the SDK call may still complete), so a resend could put the same request on the bus twice. Only
a status that proves the driver did not take the frame is retried. A diagnostic request whose
echo shows it was on the bus and that got no answer is a different case: it is sent again, up to
*Diagnostic attempts* (issue #17, above).

## Records

`send-session.jsonl` in the session folder (issue #4 7536403933; before, `send-session.json` was
rewritten whole about once a second). It is appended by its own writer thread, the same code as
`diagnostics.jsonl`: only new lines are written, the sending never waits for the disk. One JSON
object per line:

- the first line is a header: mode, session mode, settings (with `ack_error_stop`), the rate,
  retry and receive rules, and the confirmation rule (`confirm_rule`, issue #17);
- a `"type":"record"` line for each refused, retried, failed, not-sent or UNKNOWN frame, in `seq`
  order (UTC, ID, data, attempts, status, result); plain first-try acceptances are only counted;
- the last line is `"type":"final"`, written after `diagnostics.jsonl` is closed: the reason, the
  counters (submitted, queued, refused, queue full, rate limited, accepted, accepted after retry,
  retries, failed, not sent, UNKNOWN, late accepted, late failed, received, receive dropped, results
  dropped, write waits; issue #17: `confirmed`, `echo_missing`, `echo_unmatched` (an echo matching no
  frame waiting for one), `confirmations_dropped` (the delivery buffer was full)), last status and
  result, the summary of `diagnostics.jsonl` (`diagnostics`),
  and whether every record was written (`complete`).

Records wait in a queue (*send-session.jsonl queue*, default 10000). When the disk does not keep
up and the queue is full, a record is dropped rather than slowing the capture: it is counted, leaves
a gap in `seq` and an `overflow` line, the final line says how many (`dropped_queue_full`) and is
not complete, the main window's capture status line says so (*Send session record not complete*),
and the session check fails the row. `events.txt` names the session mode at its start. The same
counters are in the tool tip of the capture status line (left, under Capture Result; savvycan-cap#7:
they were a block above Start that pushed Start down when a session started).

`diagnostics.jsonl` (issue #4, 7516969432) in the same folder is the record of the diagnostic
exchange itself. It is written by the session, not by a window: it is complete with the display
suspended and with no OBD-II or UDS window open. One JSON object per line:

- the first line is a header (schema, mode, session folder, queue capacity, privacy note);
- an entry has `seq`, `utc`, `source` (`isotp`, `obd2`, `uds`, `send_logic`) and `event`:
  `send_logic/sent`, `send_logic/response`, `send_logic/timeout` (issue #17, *Send confirmation*
  above),
  `isotp/request` (ID, raw payload, ticket number, state of the first frame), `isotp/transmit` (final
  state of a ticket), `isotp/response` (ID, raw payload, announced and received length),
  `obd2/result` (service, PID, data, decoded values and units, or `parsed: false`), `obd2/negative`,
  `obd2/timeout`, `obd2/not_sent`, `uds/request`, `uds/result` (service, NRC and its text),
  `uds/timeout`, `uds/not_sent`. Entries of one exchange share the ticket number (`ticket`,
  `request_ticket`), which is also the ticket of `send-session.jsonl`; nothing is stored twice;
- the last line is `"type":"final"` with the reason and the counters, written once Stop is complete.

The record is bounded and asynchronous: handlers hand an entry to a queue (*diagnostics.jsonl queue*, default 10000) and never wait
for the disk. An entry that does not fit is counted, leaves a gap in `seq` and an `overflow` line;
a write failure stops the record, counts what was lost and leaves no final line. Both are named on
the capture status line (details in its tool tip), summarized under `diagnostics` in the final line of `send-session.jsonl`, and fail the session check. A
record without a final line (power loss, process killed) is kept as it is and reported as UNKNOWN.

Which answers are recorded (issue #4 7522133770): a handler records its own requests and the
answers it can tie to them. An answer is `"attribution":"matched"` (with `request_ticket`) when bus,
ID pair (0x7DF to 0x7E8-0x7EF, 0x7E0-0x7E7 to +8, 29-bit 0x18DB/0x18DA with source and target
swapped), service (positive +0x40 or 7F with the service), the request parameter a positive answer
repeats (OBD-II PID, TID, MID or InfoType; UDS sub-function, DID or routine identifier; issue #4
7533156359 item 1) and time (5 s from the driver taking the request, or its call going UNKNOWN, or
from the last "response pending"; waiting in the send queue does not count, and a request the
driver failed or that was not sent waits for nothing; 7533156359 item 2) all fit, and no earlier
request replaced before its answer and still inside its time fits as well; a physical request takes
one final answer, a functional one answers until its time ends. `"uncertain"` is an answer that may be
one of the handler's but cannot be tied to one: its ID pair is not a standard one, it is too short to
show the repeated parameter, or an earlier request still inside its time fits as well (the same
request twice, or a negative answer, which repeats only the service). It is recorded without a
ticket and its payload redacted. Anything else (other
service, another ECU, after the answer or the time, a request of an earlier record) is not in this
record; it stays in the raw capture. OBD-II and UDS parsed results follow the same rule. Matched is
"consistent with this request", not proof: an outside tester asking the same thing of the same
address at the same time cannot be told apart.

Vehicle identification (issue #4 7516969432, 7522363555 item 2): the payload is replaced by
`REDACTED`, the reason and its length when it is an OBD-II VIN or engine serial number reply (49 02,
49 0D), a UDS read answer or write request naming DID F190 (VIN), F18C (ECU serial number) or F198
anywhere (a read of several DIDs too), a KWP VIN answer (5A 90), any answer to a request that asked
for one of these (also when the answer is truncated), and any answer not matched to a request.
Negative answers (7F, service, code) carry no data and are kept. These are the forms recognized;
the record does not promise that nothing else in it can identify a vehicle.

Acceptance (issue #4 7522133770 item 2): the "Diagnostics record" row passes only when the record is
closed and complete and the final line of `send-session.jsonl` shows that no received frame (`receive_dropped`) and no
send result (`results_dropped`) was lost on the way to the handlers. Each loss is named apart from
entries that did not fit the record's queue and entries lost when writing failed; any of them fails
the row, and without those counters (no final line in `send-session.jsonl`) it is INCOMPLETE (UNKNOWN).
The "Send session record" row passes when `send-session.jsonl` is closed and complete, fails when it
cannot be read or is closed with records missing, and is UNKNOWN without its final line.

Closing (issue #4 7522133770 item 3): closing the window or a record waits for its writer at most
the *Record close wait* (default 5 s, at most 30 s): first `diagnostics.jsonl`, then
`send-session.jsonl`. A writer stuck in the disk is not killed: it keeps the record and ends the file when the disk
returns. Until then the file has no final line (UNKNOWN), and the summary written in between says
it is not finalized.

When the record is closed the acceptance panel checks the ended session by itself (its TRC files
as for a capture), and `send-session.jsonl` and `diagnostics.jsonl` are hashed by
the check and packed by Pack ZIP with the manifest and SHA256 list. Packing and uploading stay
operator actions; nothing is uploaded by itself. Pack ZIP always checks the free space first: the
volume must have the files' size plus max(64 MiB, 2 %) free, or the ZIP is not started (issue #4
7537201658 removed the switch that turned this off).

## Answers and send results (issue #4 audit 7514603428)

- **Answers do not depend on the display.** Every frame the send session receives goes, on the
  reader's thread, into the session's bounded delivery (*Diagnostic delivery buffer*, default 8192 frames) and from there to the ISO-TP,
  UDS and OBD-II handlers (`CANConManager::protocolFramesReceived`). Pausing the display or a full
  display queue no longer drops a diagnostic answer. For a connection in a send session the
  handlers get frames only this way, never also from the display path, so no frame is handled
  twice; other sessions (capture, AFM) keep the display path. If the GUI falls that many frames behind,
  the rest are counted as `receive_dropped` (and recorded once), never passed off as received.
- **Queued is not sent.** `CANConManager::submitFrame` returns a ticket: *refused* (with the reason:
  no send session, not a valid Classic CAN frame, queue full, rate limit, sending closed), *queued* (admitted
  only), or a final state. A queued ticket's final state follows with the same id through
  `CANConManager::frameTransmitResult`: *accepted* (the driver took it), *failed*, *not sent*
  (sending closed first), *UNKNOWN*, then *late accepted* / *late failed* for that same call. Other
  connection types answer *accepted* for what their `sendFrame` took (they give no driver
  confirmation) and *refused* otherwise.
- `ISOTP_HANDLER::sendISOTPFrame` and `UDS_HANDLER::sendUDSFrame` return the ticket of the
  request's first frame; a refused first frame sends nothing else of the message, and a refused
  later frame aborts the transfer. Final states come through their `sendResult` signal.
- **OBD-II:** a request is submitted, then the reply timeout (P2, default 50 ms) starts only when
  the driver has taken it. Until then the send timeout applies (default 1000 ms: queue wait and
  driver call). Refused, failed, not sent, UNKNOWN or no driver result in time ends the request
  with `requestNotSent` (shown as *Not sent* in the OBD-II window); it is never resent.
- **UDS Scanner:** the reply wait starts when the driver has taken the request. A refused request
  is listed as *Not sent* and the scan goes on with the next one; failed, not sent or UNKNOWN (or
  no driver result within 5 s) is listed and ends the scan. The firmware uploader logs every
  request that was not sent. Script `sendISOTP`/`sendUDS` return the state (`queued`, `accepted`
  or `refused: …`).

## API

- `CANConnection::sendFrame(s)` on a PCAN connection hands frames to the armed send session without
  blocking, and returns false when there is none or it refused them. (`CANConManager::sendFrame`
  reaches it the same way, so existing senders need no change.)
- `CANConnection::startSendSession(std::shared_ptr<PcanSendSink>)` starts the session;
  `requestCaptureStop()` ends it, as for capture.
- `PcanSendSink` (`connections/pcansendsink.h`): mode, settings, `submit`, `close`,
  `markUnknownIfOverdue` (the watchdog), counters, records, `writeReport`.
- `CANConnection::ActiveLiveInputSink::writePolicy()/writeFinished()`: the retry bound and the
  per-frame outcome for any active sink. The AFM simulation's own active bench (no retries, its
  own write timeout) was removed (issue #4 7537201658).

## Verified, and not

Verified in software with the Fake PCAN API (D2 `bluev8_d2_fake`, Windows CI): settings lower
bounds and persistence with no upper limits, the rate limit 0 = unlimited and a set rate (admission,
and the driver calls after a backlog, issue #10), no sending without a session or in
passive live input, sending through the session, retry only on transmit-full with exactly one
frame on the bus, retry limit and no retry on other errors, UNKNOWN never resent with late
accepted / not taken / error, Stop during the retry wait,
and the window's mode gating, watchdog stop and report. Issue #4 audit 7514603428 (D2 Fake): answers reach the handlers with the
display paused and exactly once with it on, bounded delivery and its count, ticket states for
refused / failed / UNKNOWN with its late result / not sent, the OBD-II reply timeout starting only
when the driver took the request (send timeout, failure and refusal never resent), and an OBD-II
request/answer loop through a send session with the display paused.

Not verified: a real PCAN-USB transmitting on a bench, the real driver's `QXMTFULL`/`XMTFULL`
behaviour under load, and any use on a vehicle (needs the hardware, a bench, and for a vehicle
the authorization and risk assessment above).

**Which answer belongs to which request (issue #19).** An ISO-TP answer is taken for a request's
answer only once that request is known to be on the bus. Sent through the send session: once its
echo came (for a multi-frame request, of its last frame), and only an answer read after that echo
(by PCAN timestamp: one delivery to the GUI holds results, echoes and frames together, so their
order there does not tell; round 2). If no echo comes, its driver result counts from the next
delivery on: an answer in the same delivery stays `uncertain`, a later one is its answer. On a
connection without echoes: once its driver result came.
One that fits a request not yet known to be on the bus is recorded as `uncertain`. A request waits
for its result as long as it takes (it is never given up after a fixed time: a queue may hold it
long, by the *retry wait*), and a driver result is never dropped (`results_dropped` stays 0 since
round 2; only received frames are bounded by the delivery buffer). Flow control is sent only for
an answer to the handler's own request still waiting (its bus, not another ECU's answer ID, the
same diagnostics record): none with no request, after a refused one, or after Stop/Start. A
multi-frame request takes flow control only from the ECU it is sent to, and nothing more of it is
sent once its send session ended (Stop, or a new Start); a transfer on another connection (not the
send session) goes on. Removing a script stops the transfers of its ISO-TP/UDS handlers.
