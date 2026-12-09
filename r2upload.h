// BlueV8 issue #2; Claude Code. Upload of a session ZIP to the private R2 bucket.
//
// - Object key: <prefix><session id>/<zip base>-<first 16 hex of SHA-256>.zip. The same file
//   always maps to the same key, and an existing object is never overwritten: a key that is
//   already there with the same size and SHA-256 metadata counts as uploaded, anything else
//   there is a conflict.
// - Files up to Options::singleRequestMax go up in one PUT (If-None-Match: *). Larger files use
//   S3 multipart: Options::partSize parts, Options::parallel at a time; at most parallel parts are
//   held in memory. Every request carries the SHA-256 of its body (x-amz-content-sha256), which R2
//   checks before accepting it.
// - State <zip>.r2upload.json (file identity and SHA-256, key, uploadId, part numbers/ETags/sizes)
//   is saved after every confirmed part. Start again after cancel, a network loss, rejected
//   credentials or a restart: the remote parts are listed (ListParts) and only parts that are
//   missing or differ are sent again. A completed upload is checked, not sent again.
// - Network errors, timeouts, 5xx and 429 are retried with backoff; rejected credentials stop the
//   upload (state kept) until new ones are saved.
// - After completion the object is checked with HEAD: size and the SHA-256 metadata written at
//   creation. R2 does not compute a whole-object SHA-256 for multipart uploads; verifyByDownload()
//   reads the object back and hashes it when a full independent check is wanted.
// - The local ZIP and session files are only read; nothing is deleted locally or remotely except
//   our own unfinished multipart upload (abandon()) and the connection-test object.
//
// Lives on a worker thread in the app (the network and file reads never run on the GUI thread);
// requestCancel() may be called from any thread.
#ifndef R2UPLOAD_H
#define R2UPLOAD_H
#include "r2client.h"
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <atomic>
#include <deque>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

namespace R2 {

struct UploadState {
    static constexpr const char* kFormat = "bluev8-r2-upload/1";
    QString fileName;
    qint64 bytes = 0;
    QString modifiedUtc;
    QByteArray sha256;
    QString endpoint, bucket, key;
    qint64 partSize = 0;
    QString uploadId;
    struct Part { int number = 0; QByteArray etag; qint64 bytes = 0; };
    QMap<int, Part> parts;
    bool completeSent = false;
    QString completedUtc;
    QJsonObject verification;

    static QString pathFor(const QString& filePath); // <file>.r2upload.json
    QJsonObject toJson() const;
    static UploadState fromJson(const QJsonObject& o, bool* ok = nullptr);
    static UploadState load(const QString& filePath, bool* ok = nullptr);
    bool save(const QString& filePath, QString* error = nullptr) const;
};

// Issue #4 7540360218: the object has the file's name, <prefix><base>.<ext>. Issue #16: the name as
// it is (Chinese included, no length cut); only spaces and what a Windows file name cannot hold
// become _, as in the session names, so a session's object has its folder's and ZIP's name. When R2
// already has a different object of that name, the next copy is <prefix><base>-2.<ext>, then -3,
// ... up to kMaxKeyCopies; nothing is overwritten. Upload records written before keep the key they name.
constexpr int kMaxKeyCopies = 99;
QString objectKeyFor(const Settings& settings, const QString& fileName, int copy = 1);

class Uploader : public QObject
{
    Q_OBJECT
public:
    struct Options {
        qint64 partSize = 16ll * 1024 * 1024;         // R2: every part but the last has this size (min 5 MiB)
        int parallel = 2;
        qint64 singleRequestMax = 16ll * 1024 * 1024; // up to this many bytes: one PUT
        int maxAttempts = 8;                         // per request
        int transferTimeoutMs = 60000;               // no bytes moving for this long = timeout
        int backoffBaseMs = 1000, backoffMaxMs = 60000;
        int listPartsPageSize = 1000;
    };
    enum class Outcome { None, Uploaded, AlreadyUploaded, Canceled, CredentialsRejected, Conflict, Failed };
    Q_ENUM(Outcome)
    enum class Phase { Idle, Hashing, Checking, Uploading, Completing, Verifying, Finished };
    Q_ENUM(Phase)

    struct Progress {
        Phase phase = Phase::Idle;
        qint64 total = 0;       // file bytes
        qint64 confirmed = 0;   // bytes in parts R2 has accepted (each counted once)
        qint64 inFlight = 0;    // bytes of current attempts already sent, not yet confirmed
        qint64 hashed = 0;      // during Hashing
        double bytesPerSecond = 0; // over the last ~10 s
        qint64 etaSeconds = -1;
        int partsDone = 0, partsTotal = 0, retries = 0;
        QString note;           // e.g. "retry 2 of part 7 in 4 s: timeout"
    };
    struct Result {
        Outcome outcome = Outcome::None;
        QString key;
        QString error;          // plain text for the operator; never contains the secret
        qint64 bytes = 0;
        QByteArray sha256;
        bool multipart = false;
        int partsSent = 0, partsReused = 0, retries = 0;
        bool sizeVerified = false, sha256MetadataVerified = false;
        double seconds = 0;
        QString verification;   // what was checked, in words
    };

    Uploader(const Settings& settings, const Credentials& credentials, const Options& options, QObject* parent = nullptr);
    ~Uploader() override;

    // Asynchronous; results arrive as finished(). One operation at a time.
    Q_INVOKABLE void start(const QString& filePath, const QString& sessionId);
    Q_INVOKABLE void testConnection();
    Q_INVOKABLE void verifyByDownload(const QString& filePath);
    // Aborts this file's unfinished multipart upload on R2 (if any) and deletes the local state file.
    Q_INVOKABLE void abandon(const QString& filePath);
    // Any thread; a running upload keeps its state for a later start(). Cancels only the operation
    // running when called: to also cancel a start() still queued for this thread, queue this too.
    Q_INVOKABLE void requestCancel();
    Q_INVOKABLE void setCredentials(const R2::Credentials& credentials);

    bool busy() const { return mBusy; }
    const Progress& progress() const { return mProgress; }
    const Result& result() const { return mResult; }

    // Test hooks
    qint64 peakBufferedBytes() const { return mPeakBuffered; }
    int requestCount() const { return mRequests; }

signals:
    void progressChanged(const R2::Uploader::Progress& progress);
    void finished(const R2::Uploader::Result& result);
    void connectionTested(bool ok, const QString& message);
    void downloadVerified(bool ok, const QString& message);
    void abandoned(bool ok, const QString& message);

private:
    struct Response {
        int status = 0;                 // HTTP status; 0 when no response
        QByteArray body;
        QHash<QByteArray, QByteArray> headers; // lower-case names
        QString errorCode, errorMessage;  // S3 <Error> fields
        QString networkError;
    };
    using Callback = std::function<void(const Response&)>;
    struct Call {
        QByteArray method;
        QString key;
        ByteList query;
        QByteArray body;
        QByteArray payloadHash;
        ByteList headers, unsignedHeaders;
        int attempt = 0;
        int part = 0;          // multipart part number, for progress
        Callback done;
        bool okOn404 = false;  // 404 is an answer, not a failure (HEAD, ListParts)
        bool okOn412 = false;
        bool errorIn200 = false; // CompleteMultipartUpload may answer 200 with an <Error> body
        QString what;          // for messages
    };

    void send(std::shared_ptr<Call> call);
    void attempt(std::shared_ptr<Call> call);
    bool isRetryable(const Response& r) const;
    bool isCredentialProblem(const Response& r) const;
    enum class Mode { None, Upload, Test, Verify, Abandon };
    Mode mMode = Mode::None;
    void begin(Mode mode);
    void failWith(Outcome outcome, const QString& error);
    void endOperation(bool ok, const QString& message);
    void applyHead(const Response& r, Outcome outcomeIfMatch, bool conflictIfDifferent);
    void lostUpload();
    void finishOk(Outcome outcome);
    QString describe(const Response& r) const;

    bool hashFile();
    void checkRemote();
    void putSingle();
    void beginMultipart();
    void listParts(const QString& marker, QMap<int, UploadState::Part> remote);
    void reconcile(const QMap<int, UploadState::Part>& remote);
    void createMultipart();
    void pumpParts();
    void uploadPart(int number);
    void completeMultipart();
    void verifyRemote(Outcome outcomeIfOk);
    bool saveState();
    qint64 partBytes(int number) const;
    int partCount() const;
    QByteArray readPart(int number, QString* error);
    void emitProgress();
    void sampleSpeed();
    void reset();

    QNetworkAccessManager* net();
    QNetworkAccessManager* mNet = nullptr;
    Settings mSettings;
    Credentials mCredentials;
    Options mOptions;
    QString mFilePath, mSessionId;
    UploadState mState;
    // Issue #2 audit (7488363509 item 2): the file as hashed. SHA-256 of every part, taken in the same
    // read as the whole-file SHA-256; each part read again for sending must match it.
    QVector<QByteArray> mPartSha;
    QDateTime mHashedModified;
    bool partMatchesHashed(int number, const QByteArray& data, QByteArray* sha = nullptr) const;
    Progress mProgress;
    Result mResult;
    bool mBusy = false;
    std::atomic_bool mCancel{false};
    QElapsedTimer mClock;
    QTimer* mTicker = nullptr; // child, so it moves to the worker thread with us
    std::deque<QPair<qint64, qint64>> mSamples; // ms, bytes
    std::deque<int> mPending;    // parts still to send
    QHash<int, qint64> mInFlight; // part -> bytes sent in current attempt
    QList<QPointer<QNetworkReply>> mReplies;
    QList<QTimer*> mBackoffTimers;
    qint64 mBuffered = 0, mPeakBuffered = 0;
    int mRequests = 0;
    std::atomic_int mGeneration{0}; // bumps on every new operation and end; stale callbacks compare and drop
};

} // namespace R2
Q_DECLARE_METATYPE(R2::Uploader::Progress)
Q_DECLARE_METATYPE(R2::Uploader::Result)
Q_DECLARE_METATYPE(R2::Credentials)
#endif
