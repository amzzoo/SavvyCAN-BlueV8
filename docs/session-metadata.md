# Session metadata and time base (issue #2)

Every PCAN capture session folder has a `session.json` (written at Start, completed at Stop) and a
`health.jsonl` (one line per second while capturing). Besides the existing capture fields they now record:

| Field (session.json) | Meaning | When it cannot be read |
| --- | --- | --- |
| `software.build_sha` | Git commit the program was built from (CI: `GITHUB_SHA`; local: `git rev-parse HEAD` at configure time) | `UNKNOWN` |
| `software.app_version`, `qt_runtime`, `qt_build`, `executable` | Program version, Qt loaded at run time and at build time, executable name | `UNKNOWN` |
| `host_time` | Start instant as UTC and as Windows local time with offset, time zone id/abbreviation, daylight saving | — |
| `pcan_identity` | Read once after `CAN_Initialize`, GetValue only: `api_version`, `channel_version` (driver/channel), `hardware_name`, `firmware_version`, `device_part_number`, `device_guid`, `device_id`, `controller_number`, plus the path and file version of the loaded `PCANBasic.dll` | `UNKNOWN (status 0x…)` per value; the whole field is `UNKNOWN (not read…)` when the channel was never initialized |
| `bitrate`, `port` | As before | — |
| `app_started_utc` | When this program started (UTC; issue #4 7540360218) | — |
| `capture_sequence` | This session's number since the program started: 1, 2, ... (the `S01`, `S02` in the folder name); a restarted program counts from 1 again | — |
| `session_folder_at_start` | The folder's name at Start, `<local yyyyMMdd_HH-mm-ss>_<send\|listen\|ack>_S<nn>` (`ack`: a capture with Listen-Only unchecked, savvycan-cap#3 / #4 17:13; see `pcan_acknowledges`). Once nothing writes in it after Stop, the folder is renamed `<local time>_<Vehicle State>_disabler-<AFM disabler>_jsv<version>_grp-<groups>_<send\|listen\|ack>_S<nn>_<seconds>s` (issue #16; disabler and grp savvycan-cap#2), e.g. `20261209_11-44-25_DoorUnlock_KeyRun_Idle_disabler-Boost_jsv1.5_grp-Idle+Cylinders_send_S01_120s`; its ZIP is that name with `.zip` and the R2 object has the ZIP's name. In the Vehicle State spaces and what Windows does not take in a file name (`< > : " / \ \| ? *`, control characters) become `_`; Chinese stays. `jsv<version>` is the JS Logic version run in the session (a `.0` patch left out: 1.5.0 gives `jsv1.5`, 1.5.2 stays `jsv1.5.2`; two versions in one send session: `jsv1.5+1.6`); a session no JS Logic ran in has no `jsv` part, a live session without Trace no Vehicle State part and no `disabler` part. `disabler-<choice>` is `afm_disabler`; `grp-<group>+<group>` the Send Logic groups on at any time while the logic sent in the session (`send_logic_groups`; `grp-none`: the logic has groups and all were off; no `grp` part when no logic with groups sent in it). Where Windows' limits need it (255 characters per name with its ZIP's upload record beside it, 259 per path of its files), only the Vehicle State is shortened, at a character boundary, then the `grp` part; `session.json` keeps them whole. A folder left by a crash keeps its name at Start. `session_id` (UTC start and a UUID) is unchanged and names the TRC files | — |
| `capture_scenario`, `vehicle_state` | The Vehicle State box's text at Start (issue #4 7552123787; options checked in its Door, Key, Bus and Engine / Power dropdowns, or typed; any length since issue #16), the same text in both keys; older sessions have `capture_scenario` only. It is the `<Vehicle State>` in the folder, ZIP and R2 names | Not written for a live session without Trace |
| `capture_started_local`, `capture_ended_local` | Issue #16: the session's start and end as Windows local time with its offset, e.g. `2026-12-09T11:44:25.123+08:00` (the same instants as `started_utc`, `ended_utc`) | `capture_ended_local` not written before the session ends |
| `capture_duration_ms`, `capture_duration_s` | Issue #16: the session's length from Start to its end on the steady clock (`ended_mono_ms` − `started_mono_ms`); `capture_duration_s` is the rounded seconds in the folder name | Not written before the session ends |
| `js_logic_versions` | Issue #16: the JS Logic versions run in the session, as their packages give them (e.g. `["1.5.0"]`); `[]` when none ran. The `jsv` part of the name | — |
| `pcan_acknowledges` | savvycan-cap#3 12:49: `true` when the PCAN acknowledged the frames it received (listen-only OFF): a capture started with **Listen-Only** unchecked (beside Send frames, checked each time the program starts and greyed while Send frames is checked; savvycan-cap#4 17:13, it was an **ACK** box beside Start; `mode` then says "acknowledging … nothing sent", the folder name has `ack` for `listen`), or a send session. `false`: listen-only, nothing acknowledged. In listen-only a sender with no other node to acknowledge repeats its frames (hundreds a second, with error frames); acknowledging, that is never seen. The PCAN channel is opened (`CAN_Initialize`) only at Start and closed at Stop: before Start the PCAN takes no part on the bus | — |
| `afm_disabler` | savvycan-cap#2 (it replaced `trial_id`, the trial number): the AFM disabler (闭缸器) chosen below the Vehicle State box before Start: `Boost`, `MaxCylinder`, `Carbyte`, `BlueV8` or `None` (`None` the first time; BlueV8 then opens with the last choice, savvycan-cap#4 7814518588). Greyed from the Start click (the check before Start included) until the session has stopped. The `disabler-<choice>` part of the name | `UNKNOWN` (a live session without Trace) |
| `send_logic_groups` | savvycan-cap#2: the Send Logic groups on while the logic sent in the session (issue #23, the Groups menu beside Update AFM Logic): `[{"at": "<local time with offset>", "on": ["Idle", ...], "engaged": false}, ...]`, one entry at the logic's start and one at each change. `on` is the groups actually on; `engaged` is the manual switch, Send Logic > Engage (issue #23 7804476605): a group the logic lists in `engageGroups` is on only while it is pressed, so each press and release is an entry too. `[]` when no logic with `sendGroups` sent in it (a capture's passive JS sends nothing). Written when the session ends; a session left by a crash keeps what it had at Start. The `grp` part of the name | `[]` |
| `video_name` | Optional, typed by the operator below the Vehicle State box before Start. Saved as typed; the video itself is not copied or uploaded | `UNKNOWN` |
| `clock_first_frame`, `clock_last_frame` | `{pcan_us, host_mono_ms}`: a frame's PCAN-Basic receive timestamp and this program's steady clock read right after `CAN_Read` returned | `null` when no frame was received |
| `clock_domains` | Plain-language meaning of every clock used in the files | — |
| `ack_error_stop` | Issue #17, send session only: written when *ACK error stop threshold* transmit ACK errors in a row stopped the session (`end_reason` is then `ack_error_stop`): `consecutive_ack_errors`, `threshold`, `first_pcan_us`, `last_pcan_us`, `ack_errors_total`, `utc`, `cause`, `result` (`docs/pcan-send-session.md`, *ACK error stop*) | Absent when the session did not stop this way |

`health.jsonl` lines carry `clock_last_frame` (same pair, for the latest frame at that second), so a session
has about one host/PCAN pair per second. Issue #17 adds the send counts (0 in a capture): `tx_accepted`,
`tx_confirmed`, `diagnostic_responses`, `diagnostic_timeouts`, `tx_ack_errors` (`docs/pcan-send-session.md`,
*Send confirmation and diagnostic outcomes*).

## Clocks

* **Windows UTC** (`started_utc`, `ended_utc`, `utc`): the system clock; the user or time sync may adjust it.
* **Steady clock** (`*_mono_ms`, `host_mono_ms`): never adjusted; its zero means nothing outside this program run.
* **PCAN timestamp** (`pcan_us`): microseconds since Windows started, from the PCAN driver.
* **TRC `STARTTIME`**: written by the PCAN driver into each TRC volume; record offsets count from that volume's
  own `STARTTIME`. How this lines up across segmented volumes still has to be confirmed with real files.

The gap between a frame's `pcan_us` and the `host_mono_ms` read after it (driver queueing, scheduling) is
unknown and is not corrected. To place PCAN timestamps on the UTC line, use the pairs (pcan_us ↔ host_mono_ms)
together with `started_mono_ms` ↔ `started_utc`; the spread between pairs shows the uncertainty.
