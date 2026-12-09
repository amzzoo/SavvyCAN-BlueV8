// BlueV8 issue #4 7533130257; Claude Code. See bluev8settingsdialog.h.
#include "bluev8settingsdialog.h"

#include "afm/afmrunsettings.h"
#include "bus_protocols/diagnosticsettings.h"
#include "connections/capturelocation.h"
#include "connections/capturesettings.h"
#include "connections/pcansendsink.h"
#include "displaysettings.h"
#include "github/githubaccountdialog.h"
#include "r2dialogs.h"

#include <limits>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTabWidget>
#include <QVBoxLayout>

std::function<void()> BlueV8SettingsDialog::changeCaptureFolder;
std::function<void()> BlueV8SettingsDialog::displaySaved;

namespace {
QPointer<BlueV8SettingsDialog> gShared; // the window every entry opens

QLabel* heading(QWidget* parent, const QString& text)
{
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

int pageIndex(BlueV8SettingsDialog::Page page)
{
    switch (page) {
    case BlueV8SettingsDialog::Page::Accounts: return 0;
    case BlueV8SettingsDialog::Page::Capture: return 1;
    case BlueV8SettingsDialog::Page::Send: return 2;
    }
    return 0;
}
} // namespace

BlueV8SettingsDialog::BlueV8SettingsDialog(Page page, QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("BlueV8 Settings"));
    setObjectName(QStringLiteral("BlueV8SettingsDialog"));
    auto* layout = new QVBoxLayout(this);
    mPages = new QTabWidget(this);
    mPages->setObjectName(QStringLiteral("settingsPages"));
    layout->addWidget(mPages);

    // ---- Accounts and keys: the existing GitHub account and R2 key windows, shown here.
    auto* accounts = new QWidget;
    auto* accountsLayout = new QVBoxLayout(accounts);
    accountsLayout->addWidget(heading(accounts, tr("GitHub (AFM logic channel, logs and DBC files)")));
    mGitHub = new GitHubAccountDialog(accounts);
    embed(mGitHub);
    accountsLayout->addWidget(mGitHub);
    accountsLayout->addWidget(heading(accounts, tr("Cloudflare R2 (capture upload)")));
    mR2 = new R2SettingsDialog(accounts);
    embed(mR2);
    if (auto* own = mR2->findChild<QPushButton*>(QStringLiteral("r2Save"))) own->hide(); // this window's Save saves it
    accountsLayout->addWidget(mR2);
    accountsLayout->addStretch(1);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(accounts);
    mPages->addTab(scroll, tr("Accounts and keys"));

    // ---- Capture: the folder is changed by the readiness panel's own check (its lock, the folder check).
    auto* capture = new QWidget;
    auto* captureLayout = new QVBoxLayout(capture);
    auto* folderRow = new QHBoxLayout;
    mFolder = new QLabel(capture);
    mFolder->setObjectName(QStringLiteral("captureFolder"));
    mFolder->setWordWrap(true);
    mFolder->setTextInteractionFlags(Qt::TextSelectableByMouse);
    mChangeFolder = new QPushButton(tr("Change…"), capture);
    mChangeFolder->setObjectName(QStringLiteral("changeCaptureFolder"));
    mChangeFolder->setToolTip(tr("Choose the folder new capture sessions are written to. Not while a capture is being "
                                 "checked, running or finalized; a folder that cannot be used is refused with the reason."));
    mChangeFolder->setEnabled(bool(changeCaptureFolder));
    folderRow->addWidget(mFolder, 1);
    folderRow->addWidget(mChangeFolder);
    captureLayout->addLayout(folderRow);
    // Issue #4 7535146172 part 2: former fixed values of the capture and its session tools.
    const CaptureSettings c;
    using C = CaptureSettings;
    auto* captureForm = new QFormLayout;
    captureLayout->addLayout(captureForm);
    captureForm->addRow(heading(capture, tr("Capture and session tools")));
    addNumber(capture, captureForm, "displayQueue", QStringLiteral("Capture/DisplayQueue"), tr("Display queue"),
              C::MinDisplayQueue, C::MaxDisplayQueue, c.displayQueue, tr("frames"),
              tr("Received frames waiting for the display and the JS input; more are counted as dropped (the TRC file "
                 "is written by the driver and keeps them). Default %1, %2 to %3. Used when the PCAN "
                 "connection is created (start BlueV8 again).").arg(c.displayQueue).arg(C::MinDisplayQueue).arg(C::MaxDisplayQueue),
              [] { return C::load().displayQueue; }, Page::Capture);
    addNumber(capture, captureForm, "readsPerBatch", QStringLiteral("Capture/ReadsPerBatch"), tr("Reads per batch"),
              C::MinReadsPerBatch, C::MaxReadsPerBatch, c.readsPerBatch, tr("reads"),
              tr("CAN_Read calls in one batch before the reader serves Stop and the health checks again. Default %1, "
                 "%2 to %3. Used when the PCAN connection is created (start BlueV8 again).")
                  .arg(c.readsPerBatch).arg(C::MinReadsPerBatch).arg(C::MaxReadsPerBatch),
              [] { return C::load().readsPerBatch; }, Page::Capture);
    addNumber(capture, captureForm, "acceptanceIssues", QStringLiteral("Capture/AcceptanceIssuesPerVolume"),
              tr("Problems listed per TRC volume"), C::MinAcceptanceIssues, C::MaxAcceptanceIssues, c.acceptanceIssues,
              tr("problems"),
              tr("The acceptance report lists this many problems of each TRC volume; all are counted. Default %1, "
                 "at least %2, no upper limit. From the next check.").arg(c.acceptanceIssues).arg(C::MinAcceptanceIssues),
              [] { return C::load().acceptanceIssues; }, Page::Capture);
    addNumber(capture, captureForm, "traceSegmentMb", QStringLiteral("Capture/TraceSegmentMb"), tr("TRC file size"),
              C::MinTraceSegmentMb, C::MaxTraceSegmentMb, c.traceSegmentMb, tr("MB"),
              tr("The PCAN driver starts a new TRC file after this many MB. Default %1 MB, %2 to %3 MB (the driver's "
                 "range). From the next capture (issue #4 7537201658).")
                  .arg(c.traceSegmentMb).arg(C::MinTraceSegmentMb).arg(C::MaxTraceSegmentMb),
              [] { return C::load().traceSegmentMb; }, Page::Capture);
    auto* zipNote = new QLabel(tr("Always on: before a ZIP, the volume must have the files' size plus max(64 MiB, 2 %) free."),
                               capture);
    zipNote->setWordWrap(true);
    captureForm->addRow(zipNote);
    // Issue #15 item 7: the main window's display, defaults unchanged. Only what the main window
    // keeps and shows and how often: not the TRC files, sending or diagnostics.
    const DisplaySettings v;
    using V = DisplaySettings;
    captureForm->addRow(heading(capture, tr("Main window display (not the TRC files, sending or diagnostics)")));
    addNumber(capture, captureForm, "maximumFrames", QStringLiteral("Main/MaximumFrames"), tr("Maximum Frames"),
              V::MinMaximumFrames, V::MaxMaximumFrames, v.maximumFrames, tr("frames"),
              tr("Frames the main window's frame list keeps; when it is full the oldest go first. Room for this "
                 "many is reserved when BlueV8 starts; when the PC cannot reserve that much, BlueV8 still starts "
                 "and keeps at most the default (a warning is logged). SavvyCAN's Preferences show the same value "
                 "as \"CAN Frame Pre-allocation Size\". Default %1, %2 to %3. Used when BlueV8 starts (start "
                 "BlueV8 again).")
                  .arg(v.maximumFrames).arg(V::MinMaximumFrames).arg(V::MaxMaximumFrames),
              [] { return V::load().maximumFrames; }, Page::Capture);
    addNumber(capture, captureForm, "liveRows", QStringLiteral("Display/LiveRows"), tr("Live Display Frames"),
              V::MinLiveRows, V::MaxLiveRows, v.liveRows, tr("frames"),
              tr("The newest frames the frame table shows while frames come in; the frame list keeps every frame "
                 "(up to Maximum Frames), and a loaded file shows every row. Default %1, at least %2, no upper "
                 "limit. From Save.").arg(v.liveRows).arg(V::MinLiveRows),
              [] { return V::load().liveRows; }, Page::Capture);
    addNumber(capture, captureForm, "statisticsRefreshMs", QStringLiteral("Display/StatisticsRefreshMs"),
              tr("UI Statistics Refresh"), V::MinStatisticsRefreshMs, V::MaxStatisticsRefreshMs, v.statisticsRefreshMs,
              tr("ms"),
              tr("How often the numbers on the left change: the PCAN counts and f/s, and the Send Logic counters "
                 "below the table (JS Received, Filtered, Dropped; a run that starts or ends is shown at once). "
                 "They are read every 250 ms, so not more often. Default %1 ms, %2 to %3 ms. From Save.")
                  .arg(v.statisticsRefreshMs).arg(V::MinStatisticsRefreshMs).arg(V::MaxStatisticsRefreshMs),
              [] { return V::load().statisticsRefreshMs; }, Page::Capture);
    addNumber(capture, captureForm, "frameRefreshMs", QStringLiteral("Display/FrameRefreshMs"), tr("UI Frame Refresh"),
              V::MinFrameRefreshMs, V::MaxFrameRefreshMs, v.frameRefreshMs, tr("ms"),
              tr("How often the frame table, its frame count and f/s are refreshed. Only the table: the other "
                 "windows (Frame Sender, graphs, scripts, ...) still hear of new frames every 250 ms. Default %1 ms, "
                 "%2 to %3 ms. From Save.").arg(v.frameRefreshMs).arg(V::MinFrameRefreshMs).arg(V::MaxFrameRefreshMs),
              [] { return V::load().frameRefreshMs; }, Page::Capture);
    captureLayout->addStretch(1);
    mPages->addTab(capture, tr("Capture"));

    // ---- Send and diagnostics: the parameters that were in the send window's "Advanced send
    // settings" (issue #4 7526447639, 7530183624), with their QSettings keys and ranges.
    auto* send = new QWidget;
    auto* sendLayout = new QVBoxLayout(send);
    auto* intro = new QLabel(tr("Leave a field empty to keep its value. Each field shows the value in use, its default "
                                "and its range."), send);
    intro->setWordWrap(true);
    sendLayout->addWidget(intro);
    // Issue #4 7534491302: two columns (send session and AFM logic | diagnostics), so each field is
    // wide enough for the value in use, its default and its range without a very wide window.
    auto* columns = new QHBoxLayout;
    sendLayout->addLayout(columns);
    auto* left = new QVBoxLayout;
    columns->addLayout(left);

    auto* form = new QFormLayout;
    left->addLayout(form);
    form->addRow(heading(send, tr("Send session (next Start)")));
    const PcanSendSink::Settings d;
    using S = PcanSendSink::Settings;
    addNumber(send, form, "retries", QStringLiteral("ActiveSend/Retries"), tr("Retries (transmit full only)"),
              S::MinRetries, S::MaxRetries, d.retries, QString(),
              tr("Extra CAN_Write calls, only when the driver reports its transmit queue or buffer full (the frame "
                 "was not taken). Default %1, at least %2, no upper limit. Any other error stops the session; a call that does "
                 "not return is UNKNOWN and is never resent.").arg(d.retries).arg(S::MinRetries),
              [] { return S::load().retries; });
    addNumber(send, form, "backoffMs", QStringLiteral("ActiveSend/BackoffMs"), tr("Retry wait"), S::MinBackoffMs,
              S::MaxBackoffMs, d.backoffMs, tr("ms"),
              tr("Wait before each retry. Default %1 ms, at least %2 ms, no upper limit.").arg(d.backoffMs).arg(S::MinBackoffMs),
              [] { return S::load().backoffMs; });
    addNumber(send, form, "writeTimeoutMs", QStringLiteral("ActiveSend/WriteTimeoutMs"), tr("CAN_Write timeout"),
              S::MinWriteTimeoutMs, S::MaxWriteTimeoutMs, d.writeTimeoutMs, tr("ms"),
              tr("A CAN_Write call running longer is UNKNOWN: sending closes and the session stops; the frame is "
                 "never resent. Default %1 ms, at least %2 ms, no upper limit.").arg(d.writeTimeoutMs).arg(S::MinWriteTimeoutMs),
              [] { return S::load().writeTimeoutMs; });
    addNumber(send, form, "queueCapacity", QStringLiteral("ActiveSend/QueueCapacity"), tr("Queue"), S::MinQueue,
              S::MaxQueue, d.queueCapacity, tr("frames"),
              tr("Frames waiting to be written; more are refused. Default %1, %2 to %3.").arg(d.queueCapacity).arg(S::MinQueue).arg(S::MaxQueue),
              [] { return S::load().queueCapacity; });
    addNumber(send, form, "maxFramesPerSecond", QStringLiteral("ActiveSend/MaxFramesPerSecond"), tr("Send rate limit"),
              S::MinRate, S::MaxRate, d.maxFramesPerSecond, tr("frames/s"),
              tr("Frames admitted and written per second (1 s burst); more are refused. 0 = unlimited (the "
                 "default), at most %1 (issue #4 7536403933).").arg(S::MaxRate),
              [] { return S::load().maxFramesPerSecond; });
    addToggle(send, form, "stopOnUnknown", QStringLiteral("ActiveSend/StopOnUnknown"), tr("Stop sending after UNKNOWN"),
              d.stopOnUnknown,
              tr("Checked (default): a CAN_Write call that does not return within the CAN_Write timeout (UNKNOWN) "
                 "closes sending and stops the session. Unchecked: the session goes on and later frames are sent once "
                 "the call returns. Either way the UNKNOWN frame is never resent and is recorded."),
              [] { return S::load().stopOnUnknown; });
    addNumber(send, form, "sendRecordQueue", QStringLiteral("ActiveSend/RecordQueue"), tr("send-session.jsonl queue"),
              S::MinRecordQueue, S::MaxRecordQueue, d.recordQueue, tr("entries"),
              tr("Noteworthy frame results (refused, retried, failed, not sent, UNKNOWN) waiting to be appended to "
                 "send-session.jsonl. When the disk is too slow and the queue is full, more are dropped so the "
                 "capture keeps the disk; the file says how many and is marked incomplete. Default %1, at least %2, "
                 "no upper limit. From the next send session (issue #4 7536403933).").arg(d.recordQueue).arg(S::MinRecordQueue),
              [] { return S::load().recordQueue; });
    addNumber(send, form, "deliveryBuffer", QStringLiteral("ActiveSend/DeliveryBuffer"), tr("Diagnostic delivery buffer"),
              S::MinDeliveryBuffer, S::MaxDeliveryBuffer, d.deliveryBuffer, tr("frames"),
              tr("Received frames and send results waiting for the ISO-TP / UDS handlers and diagnostic windows; more "
                 "are counted as receiveDropped. Default %1, %2 to %3.")
                  .arg(d.deliveryBuffer).arg(S::MinDeliveryBuffer).arg(S::MaxDeliveryBuffer),
              [] { return S::load().deliveryBuffer; });
    // Issue #17
    addNumber(send, form, "ackErrorStop", QStringLiteral("ActiveSend/AckErrorStop"), tr("ACK error stop threshold"),
              S::MinAckErrorStop, S::MaxAckErrorStop, d.ackErrorStop, tr("errors"),
              tr("This many transmit ACK errors in a row (no node acknowledged the frame being sent, no echo of a sent "
                 "frame between them) stop the send session: sending closes and the channel is released, which ends "
                 "the controller's resending; the TRC files so far are kept and the reason is recorded. Default %1, "
                 "%2 to %3. From the next send session.").arg(d.ackErrorStop).arg(S::MinAckErrorStop).arg(S::MaxAckErrorStop),
              [] { return S::load().ackErrorStop; });
    auto* fixed = new QLabel(tr("Always on: stop on any driver error."), send);
    fixed->setWordWrap(true);
    form->addRow(fixed);

    const AfmRunSettings a;
    using A = AfmRunSettings;
    auto* afmForm = new QFormLayout;
    left->addSpacing(12);
    left->addLayout(afmForm);
    left->addStretch(1);
    afmForm->addRow(heading(send, tr("Send Logic (next run; downloads: next download)")));
    addNumber(send, afmForm, "afmTickUs", QStringLiteral("AFM/TickUs"), tr("onTick period"), A::MinTickUs,
              A::MaxTickUs, a.tickUs, QString(QChar(0x00B5)) + QLatin1Char('s'), // micro sign: the source stays ASCII
              tr("How often the logic's onTick runs, in microseconds (1000 = 1 ms). Default %1, at least %2 (1 ms), "
                 "no upper limit. The logic can set its own period with sim.setTickMs(ms), at least 1 ms. From the "
                 "next run (issue #4 7536403933, 7537201658).").arg(a.tickUs).arg(A::MinTickUs),
              [] { return A::load().tickUs; });
    addNumber(send, afmForm, "afmCallLimitMs", QStringLiteral("AFM/CallLimitMs"), tr("Call limit"), A::MinCallLimitMs,
              A::MaxCallLimitMs, a.callLimitMs, tr("ms"),
              tr("A logic call (onFrame, onTick, onStop, ...) running longer is interrupted and the run stops "
                 "as a fault; 0 = never interrupted. Default %1 ms, at least %2 ms, no upper limit. From the "
                 "next AFM run.").arg(a.callLimitMs).arg(A::MinCallLimitMs),
              [] { return A::load().callLimitMs; });
    addNumber(send, afmForm, "afmThreadEndMs", QStringLiteral("AFM/ThreadEndMs"), tr("Thread end wait"),
              A::MinThreadEndMs, A::MaxThreadEndMs, a.threadEndMs, tr("ms"),
              tr("After Stop, how long the simulation thread may take to end before it is shown as stuck "
                 "(still watched, Start stays disabled until it ends); a call that does not return after its "
                 "interrupt ends the run after 2 x call limit + this. Default %1 ms, at least %2 ms, no upper limit. From the "
                 "next AFM run.").arg(a.threadEndMs).arg(A::MinThreadEndMs),
              [] { return A::load().threadEndMs; });
    addNumber(send, afmForm, "afmInputQueue", QStringLiteral("AFM/InputQueue"), tr("Input queue"), A::MinInputQueue,
              A::MaxInputQueue, a.inputQueue, tr("frames"),
              tr("Frames waiting for the logic; more are dropped and counted (input.dropped, INCOMPLETE). "
                 "Default %1, %2 to %3. From the next AFM run.").arg(a.inputQueue).arg(A::MinInputQueue).arg(A::MaxInputQueue),
              [] { return A::load().inputQueue; });
    addNumber(send, afmForm, "afmOutputQueue", QStringLiteral("AFM/OutputQueue"), tr("Output queue"),
              A::MinOutputQueue, A::MaxOutputQueue, a.outputQueue, tr("frames"),
              tr("Logic outputs waiting to be sent (and diagnostic requests and results waiting); more are "
                 "dropped and counted (queueDropped). Default %1, %2 to %3. From the next "
                 "AFM run.").arg(a.outputQueue).arg(A::MinOutputQueue).arg(A::MaxOutputQueue),
              [] { return A::load().outputQueue; });
    addNumber(send, afmForm, "afmDownloadIdleS", QStringLiteral("AFM/DownloadIdleTimeoutS"), tr("Download idle timeout"),
              A::MinDownloadIdleS, A::MaxDownloadIdleS, a.downloadIdleS, tr("s"),
              tr("A logic download that receives nothing for this long fails; the logic in use is kept. "
                 "Default %1 s, at least %2 s, no upper limit. From the next download.").arg(a.downloadIdleS).arg(A::MinDownloadIdleS),
              [] { return A::load().downloadIdleS; });
    addNumber(send, afmForm, "afmDownloadDeadlineS", QStringLiteral("AFM/DownloadDeadlineS"), tr("Download deadline"),
              A::MinDownloadDeadlineS, A::MaxDownloadDeadlineS, a.downloadDeadlineS, tr("s"),
              tr("A logic download not finished after this long fails, even while data still arrives; the "
                 "logic in use is kept. Default %1 s, at least %2 s, no upper limit. From the next download.")
                  .arg(a.downloadDeadlineS).arg(A::MinDownloadDeadlineS),
              [] { return A::load().downloadDeadlineS; });
    // Issue #4 7535146172 part 2: former fixed values, defaults unchanged.
    addNumber(send, afmForm, "afmMaxNotes", QStringLiteral("AFM/MaxNotes"), tr("Notes kept"), A::MinNotes, A::MaxNotes,
              a.maxNotes, tr("notes"),
              tr("sim.note() messages kept per run and shown in the result; later ones are not kept. Default %1, "
                 "%2 to %3. From the next run.").arg(a.maxNotes).arg(A::MinNotes).arg(A::MaxNotes),
              [] { return A::load().maxNotes; });
    addNumber(send, afmForm, "afmMaxInsufficient", QStringLiteral("AFM/MaxInsufficient"), tr("Insufficient reasons kept"),
              A::MinInsufficient, A::MaxInsufficient, a.maxInsufficient, tr("reasons"),
              tr("Different sim.flagInsufficient() reasons kept per run; later ones are not kept. Default %1, "
                 "%2 to %3. From the next run.").arg(a.maxInsufficient).arg(A::MinInsufficient).arg(A::MaxInsufficient),
              [] { return A::load().maxInsufficient; });
    addNumber(send, afmForm, "afmMaxPackageKiB", QStringLiteral("AFM/MaxPackageKiB"), tr("Largest logic package"),
              A::MinPackageKiB, A::MaxPackageKiB, a.maxPackageKiB, tr("KiB"),
              tr("A larger logic package (download or file) is refused; the refusal and both sizes are written to the "
                 "Send Logic records (sessions.jsonl). Default %1 KiB (32 MiB), at least %2 KiB, no upper limit. From "
                 "the next download or file.").arg(a.maxPackageKiB).arg(A::MinPackageKiB),
              [] { return A::load().maxPackageKiB; });
    addNumber(send, afmForm, "afmMaxScriptKiB", QStringLiteral("AFM/MaxScriptKiB"), tr("Largest script"),
              A::MinScriptKiB, A::MaxScriptKiB, a.maxScriptKiB, tr("KiB"),
              tr("A package whose script is larger is refused and recorded like a large package. Default %1 KiB "
                 "(32 MiB), at least %2 KiB, no upper limit. From the next download or file.").arg(a.maxScriptKiB).arg(A::MinScriptKiB),
              [] { return A::load().maxScriptKiB; });

    const DiagnosticSettings g;
    using G = DiagnosticSettings;
    auto* diagForm = new QFormLayout;
    columns->addLayout(diagForm);
    diagForm->addRow(heading(send, tr("Diagnostics (next OBD-II Poller or UDS Scanner Start, next Send Logic run)")));
    addNumber(send, diagForm, "isotpResponseWindowMs", QStringLiteral("Diagnostics/IsoTpResponseWindowMs"),
              tr("ISO-TP response window"), G::MinMs, G::MaxMs, g.isotpResponseWindowMs, tr("ms"),
              tr("How long after a diagnostic request (or after an ECU's \"response pending\") an answer is "
                 "still tied to it; later answers are unrelated, and an AFM request then times out. Default %1 ms, "
                 "at least %2 ms, no upper limit. From the next Start of the OBD-II Poller or "
                 "the UDS Scanner and the next AFM run; other windows when next opened.")
                  .arg(g.isotpResponseWindowMs).arg(G::MinMs),
              [] { return G::load().isotpResponseWindowMs; });
    // Issue #17
    addNumber(send, diagForm, "diagAttempts", QStringLiteral("Diagnostics/RequestAttempts"), tr("Diagnostic attempts"),
              G::MinAttempts, G::MaxAttempts, g.requestAttempts, tr("attempts"),
              tr("A Send Logic diagnostic request (isotp/uds) confirmed sent on the bus (the driver's echo) and not "
                 "answered within the ISO-TP response window is sent again at once, this many times in all, the first "
                 "included. Default %1, %2 to %3. From the next Send Logic run.")
                  .arg(g.requestAttempts).arg(G::MinAttempts).arg(G::MaxAttempts),
              [] { return G::load().requestAttempts; });
    addNumber(send, diagForm, "obdReplyTimeoutMs", QStringLiteral("Diagnostics/Obd2ReplyTimeoutMs"),
              tr("OBD-II P2 (answer wait)"), G::MinMs, G::MaxMs, g.obdReplyTimeoutMs, tr("ms"),
              tr("OBD-II Poller: how long it waits for an answer before the request counts as a timeout (P2). "
                 "Default %1 ms (ISO 15765-4), at least %2 ms, no upper limit. From the next Discover, Start polling or Read VIN.")
                  .arg(g.obdReplyTimeoutMs).arg(G::MinMs),
              [] { return G::load().obdReplyTimeoutMs; });
    addNumber(send, diagForm, "obdPendingTimeoutMs", QStringLiteral("Diagnostics/Obd2PendingTimeoutMs"),
              tr("OBD-II P2* (after pending)"), G::MinMs, G::MaxMs, g.obdPendingTimeoutMs, tr("ms"),
              tr("OBD-II Poller: how long it waits after an ECU's \"response pending\" (P2*). Default %1 ms, "
                 "at least %2 ms, no upper limit. From the next Discover, Start polling or Read VIN.")
                  .arg(g.obdPendingTimeoutMs).arg(G::MinMs),
              [] { return G::load().obdPendingTimeoutMs; });
    addNumber(send, diagForm, "obdSendTimeoutMs", QStringLiteral("Diagnostics/Obd2DriverResultMs"),
              tr("OBD-II driver result wait"), G::MinMs, G::MaxMs, g.obdSendTimeoutMs, tr("ms"),
              tr("OBD-II Poller: how long it waits for the driver to take a request (queue and CAN_Write); none "
                 "in time: not sent, outcome UNKNOWN, never resent. Default %1 ms, at least %2 ms, no upper limit. From the next "
                 "Discover, Start polling or Read VIN.").arg(g.obdSendTimeoutMs).arg(G::MinMs),
              [] { return G::load().obdSendTimeoutMs; });
    addNumber(send, diagForm, "udsSendTimeoutMs", QStringLiteral("Diagnostics/UdsScanDriverResultMs"),
              tr("UDS Scanner driver result wait"), G::MinMs, G::MaxMs, g.udsSendTimeoutMs, tr("ms"),
              tr("UDS Scanner: how long it waits for the driver to take a request; none in time: outcome UNKNOWN, "
                 "never resent. Default %1 ms, at least %2 ms, no upper limit. From the next scan.")
                  .arg(g.udsSendTimeoutMs).arg(G::MinMs),
              [] { return G::load().udsSendTimeoutMs; });
    // Issue #4 7535146172 part 2: former fixed values, defaults unchanged.
    addNumber(send, diagForm, "isotpFlowControlMs", QStringLiteral("Diagnostics/IsoTpFlowControlMs"),
              tr("ISO-TP flow control wait (N_Bs)"), G::MinMs, G::MaxMs, g.isotpFlowControlMs, tr("ms"),
              tr("After the first frame of a long request, how long the sender waits for the ECU's flow control; "
                 "none in time ends that request. Default %1 ms, at least %2 ms, no upper limit. From the next Start "
                 "of the OBD-II Poller or the UDS Scanner and the next AFM run.")
                  .arg(g.isotpFlowControlMs).arg(G::MinMs),
              [] { return G::load().isotpFlowControlMs; });
    addNumber(send, diagForm, "recordQueue", QStringLiteral("Diagnostics/RecordQueue"), tr("diagnostics.jsonl queue"),
              G::MinRecordQueue, std::numeric_limits<int>::max(), g.recordQueue, tr("entries"),
              tr("diagnostics.jsonl entries waiting to be appended. When the disk is too slow and the queue is full, "
                 "more are dropped so the capture keeps the disk; the file says how many and is marked incomplete. "
                 "Default %1, at least %2, no upper limit. From the next send session (issue #4 7536403933).")
                  .arg(g.recordQueue).arg(G::MinRecordQueue),
              [] { return G::load().recordQueue; });
    addNumber(send, diagForm, "recordCloseWaitMs", QStringLiteral("Diagnostics/RecordCloseWaitMs"),
              tr("Record close wait"), G::MinCloseWaitMs, G::MaxCloseWaitMs, g.recordCloseWaitMs,
              tr("ms"),
              tr("When the window closes during a send session, how long it waits for diagnostics.jsonl and then "
                 "send-session.jsonl to be written (the program waits meanwhile); what is not written by then is marked "
                 "incomplete. Default %1 ms, %2 to %3 ms. From the next send session (issue #4 7536403933).")
                  .arg(g.recordCloseWaitMs).arg(G::MinCloseWaitMs).arg(G::MaxCloseWaitMs),
              [] { return G::load().recordCloseWaitMs; });

    auto* defaults = new QPushButton(tr("Restore defaults"), send);
    defaults->setObjectName(QStringLiteral("restoreDefaults"));
    defaults->setToolTip(tr("Puts each default in its field; Save then uses them."));
    auto* defaultsRow = new QHBoxLayout;
    defaultsRow->addWidget(defaults);
    defaultsRow->addStretch(1);
    sendLayout->addLayout(defaultsRow);
    sendLayout->addStretch(1);
    mPages->addTab(send, tr("Send and diagnostics"));

    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("settingsStatus"));
    mStatus->setWordWrap(true);
    mStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mStatus);
    auto* buttons = new QHBoxLayout;
    auto* save = new QPushButton(tr("Save"), this);
    save->setObjectName(QStringLiteral("settingsSave"));
    save->setDefault(true);
    auto* close = new QPushButton(tr("Close"), this);
    close->setObjectName(QStringLiteral("settingsClose"));
    buttons->addStretch(1);
    buttons->addWidget(save);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(defaults, &QPushButton::clicked, this, &BlueV8SettingsDialog::restoreDefaults);
    connect(save, &QPushButton::clicked, this, &BlueV8SettingsDialog::saveAll);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(mChangeFolder, &QPushButton::clicked, this, [this] {
        if (changeCaptureFolder) changeCaptureFolder();
        refreshCurrent();
    });
    refreshCurrent();
    showPage(page);
    resize(980, 720);
}

BlueV8SettingsDialog* BlueV8SettingsDialog::showShared(QWidget* parent, Page page)
{
    if (!gShared) {
        gShared = new BlueV8SettingsDialog(page, parent);
        gShared->setAttribute(Qt::WA_DeleteOnClose);
    }
    gShared->showPage(page);
    gShared->show();
    gShared->raise();
    gShared->activateWindow();
    return gShared;
}

void BlueV8SettingsDialog::showPage(Page page) { mPages->setCurrentIndex(pageIndex(page)); }

QString BlueV8SettingsDialog::statusText() const { return mStatus->text(); }

void BlueV8SettingsDialog::embed(QDialog* dialog)
{
    // Shown as a part of this window: its own Close would only hide the part, and so would Escape.
    dialog->setWindowFlags(Qt::Widget);
    for (auto* box : dialog->findChildren<QDialogButtonBox*>())
        if (auto* own = box->button(QDialogButtonBox::Close)) own->hide();
    if (auto* own = dialog->findChild<QPushButton*>(QStringLiteral("r2SettingsClose"))) own->hide();
    dialog->installEventFilter(this);
}

bool BlueV8SettingsDialog::eventFilter(QObject* watched, QEvent* event)
{
    if ((watched == mGitHub || watched == mR2) && event->type() == QEvent::KeyPress
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        reject(); // closes this window, as Escape anywhere else in it does
        return true;
    }
    return QDialog::eventFilter(watched, event);
}

void BlueV8SettingsDialog::addNumber(QWidget* page, QFormLayout* form, const char* name, const QString& key,
                                     const QString& label, int minimum, int maximum, int defaultValue,
                                     const QString& unit, const QString& help, std::function<int()> current, Page tab)
{
    auto* edit = new QLineEdit(page);
    edit->setObjectName(QLatin1String(name));
    edit->setToolTip(help);
    // Issue #4 7552123787: while the typed text is not allowed, red text beside the field gives the range.
    auto* row = new QWidget(page);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->addWidget(edit, 1);
    auto* problemLabel = new QLabel(row);
    problemLabel->setObjectName(QLatin1String(name) + QStringLiteral("Problem"));
    problemLabel->setStyleSheet(QStringLiteral("color: #b00020;"));
    problemLabel->hide();
    rowLayout->addWidget(problemLabel);
    form->addRow(label + QLatin1Char(':'), row);
    mNumbers.append({key, label, minimum, maximum, defaultValue, unit, edit, std::move(current), tab, problemLabel});
    const int index = int(mNumbers.size()) - 1;
    connect(edit, &QLineEdit::textChanged, this, [this, index](const QString& text) {
        const Number& n = mNumbers.at(index);
        int value = 0;
        const QString why = problem(n, text.trimmed(), &value);
        n.problem->setText(why);
        n.problem->setVisible(!why.isEmpty());
    });
}

void BlueV8SettingsDialog::addToggle(QWidget* page, QFormLayout* form, const char* name, const QString& key,
                                     const QString& label, bool defaultValue, const QString& help,
                                     std::function<bool()> current)
{
    auto* box = new QCheckBox(page);
    box->setObjectName(QLatin1String(name));
    box->setToolTip(help);
    box->setChecked(current());
    box->setText(defaultValue ? tr("(default: checked)") : tr("(default: unchecked)"));
    form->addRow(label + QLatin1Char(':'), box);
    mToggles.append({key, label, defaultValue, box, std::move(current)});
}

namespace {
// No upper limit (int maximum, or seconds held as int milliseconds). Issue #15 item 7: exactly
// these, so a large bound (Maximum Frames, 1000000000) is shown and checked as one.
template <typename N> bool openEnded(const N& n)
{
    constexpr int noMax = std::numeric_limits<int>::max();
    return n.maximum == noMax || n.maximum == noMax / 1000;
}
} // namespace

void BlueV8SettingsDialog::refreshCurrent()
{
    for (const Number& n : mNumbers) {
        const QString unit = n.unit.isEmpty() ? QString() : QLatin1Char(' ') + n.unit;
        // Issue #4 7535146172: most values have no upper limit (shown as "at least").
        n.edit->setPlaceholderText(openEnded(n) ? tr("%1%2 (default %3, at least %4)").arg(n.current()).arg(unit)
                                                      .arg(n.defaultValue).arg(n.minimum)
                                                : tr("%1%2 (default %3, %4-%5)").arg(n.current()).arg(unit).arg(n.defaultValue)
                                                      .arg(n.minimum).arg(n.maximum));
        // The whole text is shown (issue #4 7534491302: it was cut off in narrow fields).
        n.edit->setMinimumWidth(n.edit->fontMetrics().horizontalAdvance(n.edit->placeholderText()) + 32);
    }
    const QString root = CaptureLocation::root();
    mFolder->setText(root == CaptureLocation::defaultRoot()
                         ? tr("Capture folder: %1 (default: captures beside the program)").arg(QDir::toNativeSeparators(root))
                         : tr("Capture folder: %1").arg(QDir::toNativeSeparators(root)));
}

QString BlueV8SettingsDialog::allowed(const Number& n) const
{
    return openEnded(n) ? tr("at least %1").arg(n.minimum) : tr("%1 to %2").arg(n.minimum).arg(n.maximum);
}

QString BlueV8SettingsDialog::problem(const Number& n, const QString& text, int* value) const
{
    if (text.isEmpty()) return {}; // keeps the value in use
    bool ok = false;
    *value = text.toInt(&ok);
    if (!ok) return tr("Allowed: whole number, %1").arg(allowed(n)); // also beyond what an int holds
    if (*value < n.minimum || *value > n.maximum) return tr("Allowed: %1").arg(allowed(n));
    return {};
}

void BlueV8SettingsDialog::restoreDefaults()
{
    for (const Number& n : mNumbers) n.edit->setText(QString::number(n.defaultValue));
    for (const Toggle& t : mToggles) t.box->setChecked(t.defaultValue);
    mStatus->setText(tr("The defaults are in the fields. Press Save to use them."));
}

bool BlueV8SettingsDialog::saveAll()
{
    // Issue #4 7552123787: each typed value on its own. An allowed one is saved; one that is not
    // keeps the value in use (never cut to fit; its text stays, the range beside it) and does not
    // stop the other parameters, the R2 fields or the on/off settings from being saved.
    QSettings settings;
    QStringList changed, refused;
    const Number* firstRefused = nullptr;
    for (const Number& n : mNumbers) {
        const QString text = n.edit->text().trimmed();
        if (text.isEmpty()) continue; // kept
        int value = 0;
        if (!problem(n, text, &value).isEmpty()) {
            refused << tr("%1 \"%2\" (allowed: %3)").arg(n.label, text, allowed(n));
            if (!firstRefused) firstRefused = &n;
            continue;
        }
        settings.setValue(n.key, value); // the key the settings' own load() reads and clamps
        changed << n.label;
        n.edit->clear();
    }
    // R2: its own check and save, field by field (the key only as a complete pair).
    const bool r2Saved = mR2->saveAll();
    for (const Toggle& t : mToggles) {
        if (t.box->isChecked() == t.current()) continue; // kept
        settings.setValue(t.key, t.box->isChecked());
        changed << t.label;
    }
    refreshCurrent();
    if (displaySaved) displaySaved(); // issue #15 item 7: the main window takes the display values now
    const QString r2 = r2Saved ? mR2->statusText() : tr("R2: %1").arg(mR2->statusText());
    QString text = changed.isEmpty() ? (refused.isEmpty() && r2Saved ? tr("Saved.") : QString())
                                     : tr("Saved: %1.").arg(changed.join(QStringLiteral(", ")));
    if (!refused.isEmpty())
        text += (text.isEmpty() ? QString() : QStringLiteral(" "))
                + tr("Not saved, the value in use is kept: %1.").arg(refused.join(QStringLiteral("; ")));
    mStatus->setText(text.isEmpty() ? r2 : text + QLatin1Char(' ') + r2);
    if (firstRefused) {
        showPage(firstRefused->page);
        firstRefused->edit->setFocus();
    } else if (!r2Saved) {
        showPage(Page::Accounts);
    }
    emit saved();
    return refused.isEmpty() && r2Saved;
}
