# PCAN send and diagnostics session (issue #4, 7511654223)

**Daily use (issue #4 7534588370): one Start Capture / Stop Capture in the main window, and it
only listens.** Start Capture starts the passive capture (listen-only, Trace on, TRC) with the
signed JS on it; Stop Capture stops both. The main window has no sending mode and nothing in the
daily UI arms a send session, so nothing is sent: the logic's `sim.output` frames are only counted
(SHADOW ONLY), and its `isotp`/`uds` requests are refused with the reason recorded ("no PCAN send
session (not authorized: ...)"). A signature is not a send authorization.

The send session described below (isolated bench, authorized read-only vehicle diagnostics) is
still in the program and is verified with the Fake PCAN API; it has no entry in the daily UI. Where
a send session is authorized from now on is the maintainer's decision (#4 7534629331).

## Three separate checks

Every frame the PCAN is asked to send passes three separate checks; a refusal names the check
(the authorization is checked first, then the format and the policy):

1. **Frame format** (every mode): a valid Classic CAN data frame, at most 8 bytes, an 11- or
   29-bit ID. `PcanSendSink::submitLocked`: "not a valid Classic CAN data frame".
2. **Diagnostic service policy** (vehicle diagnostics only): diagnostic request IDs, single-frame
   read-only services and flow control (list below). `PcanSendSink::vehicleRejection`.
3. **Send authorization**: the PCAN writes only through a send session armed for this session
   with its conditions confirmed (below). `PCANBasicConnection::submitFrame` refuses anything else:
   "not authorized: PCAN sends only through an armed send session, and none is armed". A signed
   logic, a plain Start or a capture never arms one.

The sending modes:

| Mode | PCAN | What is sent | For |
|---|---|---|---|
| Passive capture (default) | listen-only, Trace on | nothing | recording a vehicle (main window capture controls) |
| Isolated bench | active (listen-only off), Trace on | any valid Classic CAN frame, diagnostic reads and writes | ECUs or simulators **not connected to a vehicle** |
| Vehicle diagnostics | active (listen-only off), Trace on | read-only diagnostic requests only (below) | an authorized, stationary vehicle |

Sending modes share the existing PCAN session: the same Start/Stop, the same rule that one
session (capture, AFM simulation or send) owns the PCAN at a time, the same device worker and
`CAN_Write` call, the same session folder (`session.json`, `events.txt`, `health.jsonl`).
A send session records TRC as a capture does (maintainer 2026-12-08: active diagnostics must
record TRC): Trace is enabled and verified at Start, checked while it runs, turned off and
verified at Stop, and the files are named `<start>_SendSession_*.trc` in the session folder.
It holds the frames sent and received through the session. Only the AFM live input (listen-only
or isolated bench active, started from the AFM panel) runs without Trace. Uploads
and file checks pause while a send session runs, as for capture. There is no second transmit
path.

## Conditions before Start

- **Isolated bench:** confirm the PCAN is on an isolated bench, not a vehicle, and that the PCAN
  now transmits and acknowledges frames.
- **Vehicle diagnostics:** confirm you are authorized by the vehicle's owner, the vehicle is
  stationary and secured (parked, parking brake on, not being driven), and that the PCAN now
  transmits and acknowledges frames. Any active use of a vehicle bus still needs the risk
  assessment and approval required by AGENTS.md (法律、安全与来源) before it is done; this
  software does not replace that.
- Exactly one PCAN connection that can transmit (official `PCANBasic.dll` with `CAN_Write`), with
  no capture or AFM run on it.

Closing the window stops a running session. The mode and settings cannot change while it runs. When a session ends (Stop, fault or UNKNOWN) the confirmations are cleared: every new session is confirmed again.

## Vehicle diagnostics: what is sent

Only ISO-TP **single frames** to diagnostic request IDs — 11-bit `0x7DF`, `0x7E0`–`0x7E7`; 29-bit
`0x18DB33F1`, `0x18DAxxF1` — carrying:

- OBD-II services `01`, `02`, `03`, `06`, `07`, `09`, `0A` (current data, freeze frame, DTCs, test
  results, pending DTCs, vehicle information, permanent DTCs);
- UDS `22` ReadDataByIdentifier, `19` ReadDTCInformation, `3E 00`/`3E 80` TesterPresent,
  `10 01`/`10 81` default session;
- ISO-TP flow control (`3x`) from the tester, needed to read multi-frame answers.

Everything else is refused before it reaches the driver and recorded with the reason: raw frames,
other IDs, multi-frame requests, OBD `04` and UDS `14` (clearing codes), writes (`2E`, `3D`),
routines (`31`), security access (`27`), communication control (`28`), I/O control (`2F`),
reset (`11`), non-default sessions, and any engine or emission control. Unreviewed control logic
is not part of this batch.

The existing windows send through it: **Frame Sender** (bench only; a vehicle session refuses
raw frames), **OBD-II**, **UDS Scanner** (SavvyCAN's own menus; the daily sending is done by the
signed AFM logic, so the session window has no shortcuts to them, issue #4 7533210212).

### The AFM logic package on the session (maintainer 2026-12-08)

With a send session running, **Start Sending** in the AFM panel (shown in the daily view while the
session runs) runs the verified logic on that session, mode `send-session`: `onFrame` gets the frames
the session receives, and every `sim.output` goes to the session like a Frame Sender frame. The
session's rules above decide what is sent (vehicle: read-only diagnostic requests only, the vehicle
rate limit, UNKNOWN closes the session and nothing is resent). Refused outputs are counted in the
AFM stop record (`output.sendFailed`, `output.lastRefusal`); the driver results are in this
session's `send-session.json`. Stop Sending ends the logic run and leaves the session open; the
session's Stop, fault or UNKNOWN ends the run.

The logic can also send ISO-TP / UDS requests on the session with the SavvyCAN script calls
(`isotp.sendISOTP`, `uds.sendUDS`, answers to `gotISOTPMessage` / `gotUDSMessage`, results and
timeouts to `onDiagResult`; see `afm/API.md`). The existing ISO-TP and UDS handlers do the framing
and flow control, every frame goes to the session under the same rules, and the requests and
answers are in this session's diagnostics record.

## Send settings

Set in **File > BlueV8 Settings…**, *Send and diagnostics* (issue #4 7533130257; *Send settings
(BlueV8 Settings)…* in this window opens that page). A field left empty keeps the value in use
(shown in grey with its default and range); Save checks every typed value first and saves nothing
if one is not a whole number in its range (never cut to fit; an empty field is never 0). Saved in
the application settings (`ActiveSend/…`), used from the next Start, shown in `send-session.json`.

| Setting | Default | Unit | Range | Meaning |
|---|---|---|---|---|
| Retries | 3 | calls | 0–5 | extra `CAN_Write` calls, **only** after `PCAN_ERROR_QXMTFULL` or `PCAN_ERROR_XMTFULL` |
| Retry wait | 10 | ms | 1–100 | wait before each retry (Stop ends the wait at once) |
| CAN_Write timeout | 500 | ms | 50–5000 | a call running longer is UNKNOWN |
| Queue | 256 | frames | 16–4096 | frames waiting for the device worker; more are refused |
| Bench rate limit | 200 | frames/s | 1–2000 | isolated bench only: rate of admission and of `CAN_Write` calls, with a 1 s burst; more are refused |
| Vehicle rate limit | 50 | frames/s | 1–50 | vehicle read-only session only: rate of admission and of `CAN_Write` calls; more are refused (below) |
| Vehicle burst | 10 | frames | 1–10 | vehicle read-only session only: most frames sent at once (below) |

The same page also holds the settings of runs started elsewhere (issue #4 7526447639). They are
used from the next Start of that run; their upper ends are the values fixed before, so none can
loosen a protection. *Restore defaults* puts all the defaults in the fields, used after Save. An AFM
run names the values it used in the `settings` field of its start record (`afm/API.md`).

| Setting | Key | Default | Unit | Range | Meaning |
|---|---|---|---|---|---|
| AFM call limit | `AFM/CallLimitMs` | 250 | ms | 10–250 | a logic call running longer is interrupted (next AFM run) |
| AFM thread end wait | `AFM/ThreadEndMs` | 5000 | ms | 100–5000 | after Stop or an interrupted call: how long the logic thread may take to end (next AFM run) |
| AFM input queue | `AFM/InputQueue` | 100000 | frames | 1000–100000 | frames waiting for the logic; more are dropped and counted (next AFM run) |
| AFM output queue | `AFM/OutputQueue` | 4096 | frames | 16–4096 | logic output waiting to be sent; more are dropped and counted (next AFM run) |
| AFM download idle timeout | `AFM/DownloadIdleTimeoutS` | 30 | s | 1–30 | a logic download receiving nothing this long fails (next download) |
| AFM download deadline | `AFM/DownloadDeadlineS` | 60 | s | 1–60 | a logic download not finished after this long fails (next download) |
| ISO-TP response window | `Diagnostics/IsoTpResponseWindowMs` | 5000 | ms | 50–5000 | how long an answer is tied to its request, from the driver taking it (or its call going UNKNOWN), again after "response pending" (next OBD-II Poller or UDS Scanner Start, next AFM run; other windows when opened) |
| OBD-II P2 | `Diagnostics/Obd2ReplyTimeoutMs` | 50 | ms | 50–5000 | OBD-II Poller: answer wait before a timeout (next Discover, Start polling or Read VIN) |
| OBD-II P2* | `Diagnostics/Obd2PendingTimeoutMs` | 5000 | ms | 50–5000 | OBD-II Poller: wait after "response pending" (same) |
| OBD-II driver result wait | `Diagnostics/Obd2DriverResultMs` | 1000 | ms | 50–5000 | OBD-II Poller: no driver result in time: not sent, UNKNOWN, never resent (same) |
| UDS Scanner driver result wait | `Diagnostics/UdsScanDriverResultMs` | 5000 | ms | 50–5000 | UDS Scanner: no driver result in time: UNKNOWN, never resent (next scan) |

The OBD-II Poller's request rate stays in its own window (*Rate*, 1–100 requests/s, default 20).

Always on and not configurable: stop on any driver error, the UNKNOWN stop, the bounded queue and
the rate limit.

### Vehicle rate limit (issue #4 7522363555 item 5, 7530183624)

A vehicle diagnostics session uses its own two settings, **Vehicle rate limit** (default 50 frames a
second, range 1–50) and **Vehicle burst** (default 10 frames, range 1–10), exactly as set: the bench
rate limit does not reach a vehicle session, and nothing lowers or caps the vehicle values behind
the window's back. The isolated bench uses the bench rate limit with a 1 s burst; passive capture
sends nothing and is not affected. The limit in force is shown in the window and written to
`send-session.json` (`vehicle_frames_per_second`, `vehicle_burst`, `effective_frames_per_second`,
`effective_burst`); a value outside the range cannot be entered (the field stops at its ends) and a
stored one is brought into range when the settings are read.

The limit holds where frames reach the driver, not only where they are admitted (issue #10). Frames
admitted while the device worker was busy (a long `CAN_Write`, a large receive batch) wait in the
queue and go to the driver at the same rate and burst, never as one backlog burst; no allowance
builds up while a `CAN_Write` call runs. Each time a queued frame waits for its turn it is counted
(`write_waits`); Stop and UNKNOWN still drop a waiting frame as not sent.

Why these defaults, and why the ranges end at 50 and 10 (a higher vehicle range needs its own bus
load and diagnostic safety basis, which these sources do not give):

- **What read-only diagnostics need.** The OBD-II poller keeps one request outstanding and sends at
  most 20 requests a second by default (`Obd2Poller::DEFAULT_MAX_REQUEST_RATE`); each request is one
  frame, plus one flow-control frame when the answer spans several frames: at most about 40 frames a
  second. 50 leaves room for a script or the UDS Scanner beside it, nothing more.
- **What vehicles take.** Many vehicles answer diagnostics only through a gateway that passes about
  10–30 answers a second in all (`docs/obd2-roadmap.md`, Risks); asking faster only adds load and
  timeouts, and some ECUs log a fault or slow down when polled hard.
- **Bus load.** 50 Classic CAN frames of at most 8 bytes (about 135 bits each with stuffing) are about
  6.8 kbit/s, under 1.5 % of a 500 kbit/s bus. A burst of 10 occupies the bus for under 3 ms.
- **Requests that span frames.** Read-only requests are short; 10 frames at once carry a first frame
  and 9 consecutive frames (up to 69 bytes), more than any read-only request needs.

These are engineering bounds from the sources above, not a manufacturer specification; a slower
vehicle or gateway is handled by the reply timeouts, never by sending faster.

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
a status that proves the driver did not take the frame is retried. (The maintainer asked for
three resends after a timeout as well; this conflicts with avoiding duplicate requests, so it was
not done — see issue #4.)

## Records

`send-session.json` in the session folder, written about once a second while sending and at the
end: mode, settings, counters (submitted, queued, refused, queue full, rate limited, accepted,
accepted after retry, retries, failed, not sent, UNKNOWN, late accepted, late failed; the file also has
write waits), last status
and result, and up to 1000 records per session of every refused, retried, failed, not-sent or UNKNOWN frame
(UTC, ID, data, attempts, status, result). `events.txt` names the session mode at its start. The
window shows the same counters.

`diagnostics.jsonl` (issue #4, 7516969432) in the same folder is the record of the diagnostic
exchange itself. It is written by the session, not by a window: it is complete with the display
suspended and with no OBD-II or UDS window open. One JSON object per line:

- the first line is a header (schema, mode, session folder, queue capacity, privacy note);
- an entry has `seq`, `utc`, `source` (`isotp`, `obd2`, `uds`) and `event`:
  `isotp/request` (ID, raw payload, ticket number, state of the first frame), `isotp/transmit` (final
  state of a ticket), `isotp/response` (ID, raw payload, announced and received length),
  `obd2/result` (service, PID, data, decoded values and units, or `parsed: false`), `obd2/negative`,
  `obd2/timeout`, `obd2/not_sent`, `uds/request`, `uds/result` (service, NRC and its text),
  `uds/timeout`, `uds/not_sent`. Entries of one exchange share the ticket number (`ticket`,
  `request_ticket`), which is also the ticket of `send-session.json`; nothing is stored twice;
- the last line is `"type":"final"` with the reason and the counters, written once Stop is complete.

The record is bounded and asynchronous: handlers hand an entry to a queue of 4096 and never wait
for the disk. An entry that does not fit is counted, leaves a gap in `seq` and an `overflow` line;
a write failure stops the record, counts what was lost and leaves no final line. Both are shown in
the window, summarized under `diagnostics` in `send-session.json`, and fail the session check. A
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
closed and complete and `send-session.json` shows that no received frame (`receive_dropped`) and no
send result (`results_dropped`) was lost on the way to the handlers. Each loss is named apart from
entries that did not fit the record's queue and entries lost when writing failed; any of them fails
the row, and a report without those counters leaves it INCOMPLETE (UNKNOWN).

Closing (issue #4 7522133770 item 3): closing the window or the record waits at most 2 s for the
writer. A writer stuck in the disk is not killed: it keeps the record and ends the file when the disk
returns. Until then the file has no final line (UNKNOWN), and the summary written in between says
it is not finalized.

When the record is closed the acceptance panel checks the ended session by itself (its TRC files
as for a capture), and `send-session.json` and `diagnostics.jsonl` are hashed by
the check and packed by Pack ZIP with the manifest and SHA256 list. Packing and uploading stay
operator actions; nothing is uploaded by itself.

## Answers and send results (issue #4 audit 7514603428)

- **Answers do not depend on the display.** Every frame the send session receives goes, on the
  reader's thread, into the session's bounded delivery (8192 frames) and from there to the ISO-TP,
  UDS and OBD-II handlers (`CANConManager::protocolFramesReceived`). Pausing the display or a full
  display queue no longer drops a diagnostic answer. For a connection in a send session the
  handlers get frames only this way, never also from the display path, so no frame is handled
  twice; other sessions (capture, AFM) keep the display path. If the GUI falls 8192 frames behind,
  the rest are counted as `receive_dropped` (and recorded once), never passed off as received.
- **Queued is not sent.** `CANConManager::submitFrame` returns a ticket: *refused* (with the reason:
  no send session, the read-only policy, queue full, rate limit, sending closed), *queued* (admitted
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
  per-frame outcome for any active sink. The AFM simulation keeps its previous behaviour (no
  retries, its own write timeout).

## Verified, and not

Verified in software with the Fake PCAN API (D2 `bluev8_d2_fake`, Windows CI): read-only policy
table, settings ranges and persistence, queue and rate bounds (admission, and the driver calls after a
backlog, issue #10), no sending without a session or in
passive live input, sending through the session, retry only on transmit-full with exactly one
frame on the bus, retry limit and no retry on other errors, UNKNOWN never resent with late
accepted / not taken / error, Stop during the retry wait, vehicle mode refusing write services,
and the window's mode gating, watchdog stop and report. Issue #4 audit 7514603428 (D2 Fake): answers reach the handlers with the
display paused and exactly once with it on, bounded delivery and its count, ticket states for
refused / failed / UNKNOWN with its late result / not sent, the OBD-II reply timeout starting only
when the driver took the request (send timeout, failure and refusal never resent), and an OBD-II
request/answer loop through a vehicle read-only session with the display paused.

Not verified: a real PCAN-USB transmitting on a bench, the real driver's `QXMTFULL`/`XMTFULL`
behaviour under load, and any use on a vehicle (needs the hardware, a bench, and for a vehicle
the authorization and risk assessment above).
