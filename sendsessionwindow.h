#pragma once
// Issue #4 7511654223: the operator's control for an active PCAN send session. It chooses the
// mode (passive capture stays the default; isolated bench; authorized read-only vehicle
// diagnostics), shows the risks and conditions, starts and stops the session, watches CAN_Write
// for UNKNOWN, and shows/saves the write results. The frames come from the signed JS logic (and
// SavvyCAN's own sending windows, from their menus). Issue #4 7533130257: the send settings are in
// File > BlueV8 Settings (openSettings); a session uses the saved ones from its Start.
// Issue #4 7516969432: the session also keeps diagnostics.jsonl, its own record of the diagnostic
// requests and answers (connections/jsonllog.h), fed by the handlers and not by any window.
// Issue #4 7536403933: the frame results are appended to send-session.jsonl the same way (the
// sink's record). diagnostics.jsonl is closed once the session has ended, then send-session.jsonl
// with the send counters and the diagnostics summary; then sessionRecorded says the folder can be
// checked and packed like a Trace session.
#include <QDialog>
#include <QElapsedTimer>
#include <QPointer>
#include <memory>

class CANConnection;
class JsonlLog;
class PcanSendSink;
class QCheckBox;
class QTimer;

class SendSessionWindow : public QDialog
{
    Q_OBJECT
public:
    explicit SendSessionWindow(QWidget* parent = nullptr);
    ~SendSessionWindow() override;

    // The one write-capable PCAN connection, or null with the reason.
    static CANConnection* sendConnection(QString* why = nullptr);
    std::shared_ptr<PcanSendSink> session() const { return mSink; }
    // The running or last session's diagnostics record (null before the first session).
    std::shared_ptr<JsonlLog> diagnostics() const { return mLog; }
    bool running() const;
    // Issue #4 7534909702 (maintainer): the main window's Start starts the capture and, with "Send
    // frames" checked (the default), this send session (Trace ON, the capture's scenario): the
    // signed JS logic's frames go to the bus through it. Unchecked: Start only captures. There are
    // no sending modes or confirmations; Stop ends the logic and the session.
    bool sendingChosen() const;
    // Starts a session once the last session's records are closed. False: not started,
    // message() says why.
    bool startSession(const QString& scenario);
    // Whether startSession would start now; the reason when not.
    bool readyToStart(QString* why = nullptr) const;
    void reject() override;
    QString message() const { return mMessage; }
    // savvycan-cap#7: the session's counts, last result and records (shown in the main window's capture
    // status tool tip; the labels above Start were removed). Empty until a session has started.
    QString statusText() const { return mStatusText; }
    // A send or diagnostics record that lost entries or could not be written.
    bool recordProblem() const { return mRecordProblem; }
    // Issue #18 7586310248: X and a Windows shutdown or sign-out end the session as Stop does and wait
    // while it runs, its records are being closed and its folder renamed: after it ended, at most three
    // record close waits (BlueV8 Settings; the default 5000 ms if set shorter).
    bool exitWaits() const;
    bool runsOn(const CANConnection* connection) const { return running() && mConnectionUsed.data() == connection; }

    // Widgets are reachable by objectName for tests: sendFrames, openSettings.

signals:
    void openSettings(); // File > BlueV8 Settings, Send and diagnostics
    // The session has ended and its records in this folder are final: when the folder was known
    // in time, diagnostics.jsonl and send-session.jsonl, each with its final line.
    void sessionRecorded(const QString& folder);

public slots:
    void stop();

private:
    void tick();
    void refresh();
    void endRecord(const QString& reason);
    void openRecords(const QString& directory);
    void finishSendRecord(); // after diagnostics.jsonl: its summary goes on send-session.jsonl's final line

    QCheckBox* mSendFrames = nullptr;
    QTimer* mTimer = nullptr;
    QPointer<CANConnection> mConnectionUsed;
    std::shared_ptr<PcanSendSink> mSink;
    std::shared_ptr<JsonlLog> mLog; // diagnostics.jsonl
    QString mEndReason;
    QString mSessionDirectory, mMessage, mStatusText;
    bool mRecordProblem = false;
    bool mRecordOpenFailed = false; // a record could not be opened (openRecords); review L9: not read from the text
    bool mSessionEnded = false, mStopRequested = false;
    bool mRecordFinal = true; // false from Start until the ended session's records are final
    QElapsedTimer mEnded;     // since the session ended (exitWaits)
    int mTicks = 0;
};
