# D2 PCAN lifetime review

Baseline: `49ff523a6d32e9e5a2d02d7b172a4a6789629dad`.
Independent native reviewer role: project Sol/xhigh, read-only.

The V2 production diff had no blocking finding in the scoped callback, worker
handoff, Remove/Reset and window-shutdown ownership paths. Review confirmed:

- release retains stopped timer/notifier objects and detaches the HANDLE;
  drain only re-enables a notifier while both initialization and Trace remain active.
- An old continuation checks its generation before touching the new pending flag.
- Actual owners prepare before delete, move inactive children with the object,
  join the worker, and only then destroy members on the owner thread.
- UNKNOWN retains the original model/manager reference, API, HANDLE and worker;
  explicit Remove/Reset retries run in that worker.
- A prepared object is permanently retired, including Reset factory-null paths.

The V1 dynamic run exposed lost GUI selection after a rejected action. V2 restores
the selected row in both rejected Remove/Reset branches, making the next explicit
retry reachable; the reviewer checked those two lines.

Two P2 findings were identified in the V2 new continuation test:

1. Its queued lambda referenced c/api locals whose lifetime could end before its
   cleanup guard unblocked the worker on early return.
2. Its old pending snapshot did not prove a continuation remained pending during
   the actual GUI removal/stop.

V3 captures c/api by value. Continuous Fake input keeps subsequent batches queued;
the monitor is disabled in that fixture and a read hook proves the actual Stop
final drain sees a pending successor. Uninitialize clears the Fake source/hook.
The reviewer independently checked the V3 test delta and frozen hash and found
both P2 findings resolved. Production hashes remain identical to V2.

Limits: static review, not a test result. The destructor fallback is not a
guarantee for arbitrary unprepared cross-thread raw delete; project owner paths
must call prepareForDestruction before delete. Hardware/real SDK capture is not
verified by this review.
