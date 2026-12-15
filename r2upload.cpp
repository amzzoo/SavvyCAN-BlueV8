// BlueV8 issue #2; Claude Code. See r2upload.h.
#include "r2upload.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QThread>
#include <QUuid>
#include <QXmlStreamReader>
#include <cmath>
#include <memory>

namespace R2 {

// ---------------------------------------------------------------- state file

QString UploadState::pathFor(const QString& filePath) { return filePath + QStringLiteral(".r2upload.json"); }

QJsonObject UploadState::toJson() const
{
    QJsonArray partList;
    for (const Part& p : parts)
        partList.append(QJsonObject{{"n", p.number}, {"etag", QString::fromLatin1(p.etag)}, {"bytes", p.bytes}});
    return QJsonObject{{"format", kFormat}, {"file", fileName}, {"bytes", bytes}, {"modified_utc", modifiedUtc},
                       {"sha256", QString::fromLatin1(sha256)}, {"endpoint", endpoint}, {"bucket", bucket},
                       {"key", key}, {"part_size", partSize}, {"upload_id", uploadId}, {"parts", partList},
                       {"complete_sent", completeSent}, {"completed_utc", completedUtc}, {"verification", verification}};
}

UploadState UploadState::fromJson(const QJsonObject& o, bool* ok)
{
    UploadState s;
    const bool valid = o.value("format").toString() == QLatin1String(kFormat) && o.value("sha256").isString() &&
                       o.value("key").isString();
    if (ok) *ok = valid;
    if (!valid) return s;
    s.fileName = o.value("file").toString();
    s.bytes = qint64(o.value("bytes").toDouble());
    s.modifiedUtc = o.value("modified_utc").toString();
    s.sha256 = o.value("sha256").toString().toLatin1();
    s.endpoint = o.value("endpoint").toString();
    s.bucket = o.value("bucket").toString();
    s.key = o.value("key").toString();
    s.partSize = qint64(o.value("part_size").toDouble());
    s.uploadId = o.value("upload_id").toString();
    for (const QJsonValue& v : o.value("parts").toArray()) {
        const QJsonObject p = v.toObject();
        Part part{p.value("n").toInt(), p.value("etag").toString().toLatin1(), qint64(p.value("bytes").toDouble())};
        if (part.number > 0 && !part.etag.isEmpty()) s.parts.insert(part.number, part);
    }
    s.completeSent = o.value("complete_sent").toBool();
    s.completedUtc = o.value("completed_utc").toString();
    s.verification = o.value("verification").toObject();
    return s;
}

UploadState UploadState::load(const QString& filePath, bool* ok)
{
    if (ok) *ok = false;
    QFile f(pathFor(filePath));
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(f.read(1024 * 1024));
    if (!doc.isObject()) return {};
    return fromJson(doc.object(), ok);
}

bool UploadState::save(const QString& filePath, QString* error) const
{
    // Windows cannot replace a file another handle has open (the Capture Sessions list reading this
    // record at that moment): a few short retries before the upload is failed for it.
    const QByteArray json = QJsonDocument(toJson()).toJson(QJsonDocument::Indented);
    for (int attempt = 1;; ++attempt) {
        QSaveFile f(pathFor(filePath));
        if (f.open(QIODevice::WriteOnly) && f.write(json) == json.size() && f.commit()) return true;
        if (attempt >= 5) {
            if (error) *error = f.errorString();
            return false;
        }
        QThread::msleep(20);
    }
}

// Issue #16: the file's name as it is, Chinese and all, at any length; only spaces and what a
// Windows file name cannot hold (control characters, < > : " / \ | ? *, a lone surrogate) become _,
// as in the session names (capturenaming.h namePart), so a session's folder, ZIP and object share
// one name. Leading dots are dropped (no hidden or "." / ".." names).
static QString safeName(const QString& in, const QString& fallback)
{
    QString out = in;
    for (qsizetype i = 0; i < out.size(); ++i) {
        const QChar c = out.at(i);
        if (c.isHighSurrogate() && i + 1 < out.size() && out.at(i + 1).isLowSurrogate()) { ++i; continue; }
        if (c == QLatin1Char(' ') || c.unicode() < 32 || c.isSurrogate() || QStringLiteral("<>:\"/\\|?*").contains(c))
            out[i] = QLatin1Char('_');
    }
    while (out.startsWith(QLatin1Char('.'))) out.remove(0, 1);
    return out.isEmpty() ? fallback : out;
}

QString objectKeyFor(const Settings& s, const QString& fileName, int copy)
{
    const QFileInfo fi(fileName);
    const QString ext = fi.suffix().isEmpty() ? QString() : QLatin1Char('.') + safeName(fi.suffix(), QStringLiteral("bin"));
    return s.keyPrefix + safeName(fi.completeBaseName(), QStringLiteral("capture")) +
           (copy > 1 ? QLatin1Char('-') + QString::number(copy) : QString()) + ext;
}

// Which copy of fileName's name key is (objectKeyFor), 0 for a key named otherwise (an upload record
// written before issue #4 7540360218: <prefix><session>/<base>-<sha16>.zip, kept as it is).
static int keyCopy(const Settings& s, const QString& fileName, const QString& key)
{
    for (int copy = 1; copy <= kMaxKeyCopies; ++copy)
        if (objectKeyFor(s, fileName, copy) == key) return copy;
    return 0;
}

// ---------------------------------------------------------------- helpers

static QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

static QByteArray unquote(QByteArray etag)
{
    etag = etag.trimmed();
    if (etag.startsWith("W/")) etag = etag.mid(2);
    if (etag.size() >= 2 && etag.startsWith('"') && etag.endsWith('"')) etag = etag.mid(1, etag.size() - 2);
    return etag.toLower();
}



// ---------------------------------------------------------------- uploader

Uploader::Uploader(const Settings& settings, const Credentials& credentials, const Options& options, QObject* parent)
    : QObject(parent), mSettings(settings), mCredentials(credentials), mOptions(options)
{
    qRegisterMetaType<R2::Uploader::Progress>();
    qRegisterMetaType<R2::Uploader::Result>();
    qRegisterMetaType<R2::Credentials>();
    mOptions.parallel = qBound(1, mOptions.parallel, 8);
    mOptions.maxAttempts = qMax(1, mOptions.maxAttempts);
    mOptions.partSize = qMax<qint64>(1, mOptions.partSize);
    mTicker = new QTimer(this);
    mTicker->setInterval(500);
    connect(mTicker, &QTimer::timeout, this, [this] { sampleSpeed(); emitProgress(); });
}

Uploader::~Uploader()
{
    ++mGeneration;
    for (const auto& reply : std::exchange(mReplies, {}))
        if (reply) reply->abort();
}

QNetworkAccessManager* Uploader::net()
{
    if (!mNet) {
        mNet = new QNetworkAccessManager(this);
        mNet->setTransferTimeout(mOptions.transferTimeoutMs);
    }
    return mNet;
}

void Uploader::setCredentials(const Credentials& credentials) { mCredentials = credentials; }

void Uploader::requestCancel()
{
    // Only the operation running now is canceled: a later start() has a new generation.
    const int generation = mGeneration;
    mCancel = true;
    QMetaObject::invokeMethod(this, [this, generation] {
        if (mBusy && generation == mGeneration)
            failWith(Outcome::Canceled, tr("Upload canceled. Nothing was deleted; Upload again resumes it."));
    }, Qt::QueuedConnection);
}

void Uploader::reset()
{
    ++mGeneration;
    for (const auto& reply : std::exchange(mReplies, {}))
        if (reply) reply->abort();
    qDeleteAll(std::exchange(mBackoffTimers, {}));
    mPending.clear();
    mInFlight.clear();
    mSamples.clear();
    mBuffered = 0;
    mProgress = {};
    mResult = {};
}

void Uploader::begin(Mode mode)
{
    reset(); // new generation: replies, timers and cancel requests of earlier operations are void
    mMode = mode;
    mBusy = true;
    mCancel = false;
    mClock.start();
}

void Uploader::failWith(Outcome outcome, const QString& error)
{
    if (!mBusy) return;
    if (mMode != Mode::Upload) {
        endOperation(false, error);
        return;
    }
    mResult.outcome = outcome;
    mResult.error = error;
    if (!mState.key.isEmpty()) saveState(); // keep confirmed parts for the next start()
    mProgress.note = error;
    endOperation(false, error);
}

void Uploader::finishOk(Outcome outcome)
{
    mResult.outcome = outcome;
    endOperation(true, QString());
}

void Uploader::endOperation(bool ok, const QString& message)
{
    const Mode mode = mMode;
    ++mGeneration; // drop late replies and timers
    for (const auto& reply : std::exchange(mReplies, {}))
        if (reply) reply->abort();
    qDeleteAll(std::exchange(mBackoffTimers, {}));
    mTicker->stop();
    mBusy = false;
    mMode = Mode::None;
    mPending.clear();
    mInFlight.clear();
    mBuffered = 0;
    switch (mode) {
    case Mode::Upload:
        mResult.seconds = mClock.elapsed() / 1000.0;
        mProgress.phase = Phase::Finished;
        mProgress.inFlight = 0;
        emit progressChanged(mProgress);
        emit finished(mResult);
        break;
    case Mode::Test: emit connectionTested(ok, message); break;
    case Mode::Verify: emit downloadVerified(ok, message); break;
    case Mode::Abandon: emit abandoned(ok, message); break;
    case Mode::None: break;
    }
}

QString Uploader::describe(const Response& r) const
{
    if (r.status == 0) return r.networkError.isEmpty() ? tr("no response") : r.networkError;
    QString text = QStringLiteral("HTTP %1").arg(r.status);
    if (!r.errorCode.isEmpty()) text += QLatin1Char(' ') + r.errorCode;
    if (!r.errorMessage.isEmpty()) text += QStringLiteral(": ") + r.errorMessage;
    return text;
}

bool Uploader::isCredentialProblem(const Response& r) const
{
    if (r.errorCode == QLatin1String("RequestTimeTooSkewed")) return false;
    return r.status == 401 || r.status == 403;
}

bool Uploader::isRetryable(const Response& r) const
{
    if (r.status == 0) return true; // connection lost, DNS, timeout, …
    if (r.status == 429 || r.status >= 500) return true;
    static const QStringList transient{QStringLiteral("InternalError"), QStringLiteral("SlowDown"),
                                       QStringLiteral("RequestTimeout"), QStringLiteral("ServiceUnavailable"),
                                       QStringLiteral("XAmzContentSHA256Mismatch"), QStringLiteral("BadDigest"),
                                       QStringLiteral("IncompleteBody")};
    return transient.contains(r.errorCode);
}

void Uploader::send(std::shared_ptr<Call> call)
{
    attempt(std::move(call));
}

void Uploader::attempt(std::shared_ptr<Call> call)
{
    if (mCancel) return;
    const int generation = mGeneration;
    ++call->attempt;
    ++mRequests;
    QNetworkRequest request = SigV4::signedRequest(mSettings, mCredentials, call->method, call->key, call->query,
                                                   call->payloadHash, call->headers, call->unsignedHeaders);
    request.setTransferTimeout(mOptions.transferTimeoutMs);
    QNetworkReply* reply = nullptr;
    if (call->method == "HEAD") {
        reply = net()->head(request);
    } else if (call->method == "GET") {
        reply = net()->get(request);
    } else if (call->method == "DELETE") {
        reply = net()->deleteResource(request);
    } else {
        request.setHeader(QNetworkRequest::ContentLengthHeader, call->body.size());
        reply = net()->sendCustomRequest(request, call->method, call->body);
    }
    mReplies.append(reply);
    if (call->part > 0) {
        mInFlight[call->part] = 0;
        connect(reply, &QNetworkReply::uploadProgress, this, [this, generation, part = call->part](qint64 sent, qint64) {
            if (generation == mGeneration && mInFlight.contains(part)) mInFlight[part] = sent;
        });
    }
    connect(reply, &QNetworkReply::finished, this, [this, reply, call, generation] {
        reply->deleteLater();
        mReplies.removeAll(QPointer<QNetworkReply>(reply));
        if (generation != mGeneration || mCancel) return;
        Response r;
        r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->isOpen()) r.body = reply->readAll();
        for (const auto& [name, value] : reply->rawHeaderPairs()) r.headers.insert(name.toLower(), value);
        if (reply->error() != QNetworkReply::NoError && r.status == 0) r.networkError = reply->errorString();
        const bool errorBody = r.status >= 300 || (call->errorIn200 && r.body.contains("<Error>"));
        if (errorBody && !r.body.isEmpty()) {
            QXmlStreamReader xml(r.body);
            while (!xml.atEnd()) {
                if (xml.readNextStartElement()) {
                    if (xml.name() == QLatin1String("Code")) r.errorCode = xml.readElementText();
                    else if (xml.name() == QLatin1String("Message")) r.errorMessage = xml.readElementText();
                }
            }
        }
        const bool ok = (r.status >= 200 && r.status < 300 && !(call->errorIn200 && !r.errorCode.isEmpty())) ||
                        (r.status == 404 && call->okOn404) || (r.status == 412 && call->okOn412);
        if (call->part > 0 && mInFlight.contains(call->part)) mInFlight[call->part] = 0;
        if (ok) {
            call->done(r);
            return;
        }
        if (r.errorCode == QLatin1String("RequestTimeTooSkewed")) {
            failWith(Outcome::Failed, tr("R2 refused the request because this PC's clock is wrong. Set the date and time "
                                         "(automatic time) and try again."));
            return;
        }
        if (isCredentialProblem(r)) {
            failWith(Outcome::CredentialsRejected,
                     tr("R2 rejected the access key (%1). Enter a valid key in File > BlueV8 Settings; the upload then "
                        "continues where it stopped. Capturing is not affected.").arg(describe(r)));
            return;
        }
        if (isRetryable(r) && call->attempt < mOptions.maxAttempts) {
            const qint64 backoff = qMin<qint64>(mOptions.backoffMaxMs,
                                                qint64(mOptions.backoffBaseMs) << qMin(call->attempt - 1, 16));
            const int delay = int(backoff + QRandomGenerator::global()->bounded(qMax(1, mOptions.backoffBaseMs / 2)));
            ++mResult.retries;
            ++mProgress.retries;
            mProgress.note = tr("%1 failed (%2); retry %3 of %4 in %5 s")
                                 .arg(call->what, describe(r)).arg(call->attempt).arg(mOptions.maxAttempts - 1)
                                 .arg((delay + 999) / 1000);
            emitProgress();
            auto* timer = new QTimer(this);
            timer->setSingleShot(true);
            mBackoffTimers.append(timer);
            connect(timer, &QTimer::timeout, this, [this, timer, call, generation] {
                mBackoffTimers.removeAll(timer);
                timer->deleteLater();
                if (generation == mGeneration) attempt(call);
            });
            timer->start(delay);
            return;
        }
        failWith(Outcome::Failed, tr("%1 failed: %2").arg(call->what, describe(r)));
    });
}

// ---------------------------------------------------------------- upload flow

void Uploader::start(const QString& filePath, const QString& sessionId)
{
    if (mBusy) return; // a second click while running changes nothing
    begin(Mode::Upload);
    mState = {}; // hashFile() takes it from the file's record: an earlier one may have been discarded since
    mFilePath = filePath;
    mSessionId = sessionId;
    mTicker->start();
    if (!mCredentials.isComplete()) {
        failWith(Outcome::CredentialsRejected, tr("No R2 access key is saved. Open File > BlueV8 Settings and enter it once."));
        return;
    }
    if (const QString bad = mSettings.validate(); !bad.isEmpty()) {
        failWith(Outcome::Failed, tr("R2 settings (File > BlueV8 Settings): %1").arg(bad));
        return;
    }
    mProgress.phase = Phase::Hashing;
    emitProgress();
    if (!hashFile()) return;
    checkRemote();
}

bool Uploader::hashFile()
{
    const QFileInfo fi(mFilePath);
    QFile f(mFilePath);
    if (!fi.isFile() || !f.open(QIODevice::ReadOnly)) {
        failWith(Outcome::Failed, tr("Cannot read %1: %2").arg(fi.fileName(), f.errorString()));
        return false;
    }
    const qint64 bytes = f.size();
    mProgress.total = bytes;
    mHashedModified = fi.lastModified();
    // The part size is fixed before reading so the parts' SHA-256 come from this same read.
    bool haveState = false;
    UploadState old = UploadState::load(mFilePath, &haveState);
    const bool sameTarget = haveState && old.bytes == bytes && old.endpoint == mSettings.endpoint &&
                            old.bucket == mSettings.bucket && old.partSize > 0;
    const qint64 partSize = sameTarget ? old.partSize : mOptions.partSize;
    mPartSha.clear();
    QCryptographicHash hash(QCryptographicHash::Sha256), partHash(QCryptographicHash::Sha256);
    qint64 partFill = 0;
    const bool multipart = bytes > mOptions.singleRequestMax; // a single PUT is checked whole instead
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    qint64 done = 0, lastEmit = 0;
    while (done < bytes) {
        if (mCancel) {
            failWith(Outcome::Canceled, tr("Upload canceled before anything was sent."));
            return false;
        }
        const qint64 n = f.read(buffer.data(), buffer.size());
        if (n <= 0) {
            failWith(Outcome::Failed, tr("Reading %1 failed: %2").arg(fi.fileName(), f.errorString()));
            return false;
        }
        hash.addData(QByteArrayView(buffer.constData(), n));
        for (qint64 at = 0; multipart && at < n;) {
            const qint64 take = qMin(n - at, partSize - partFill);
            partHash.addData(QByteArrayView(buffer.constData() + at, take));
            at += take; partFill += take;
            if (partFill == partSize) { mPartSha.append(partHash.result()); partHash.reset(); partFill = 0; }
        }
        done += n;
        mProgress.hashed = done;
        if (done - lastEmit >= 64ll * 1024 * 1024) {
            lastEmit = done;
            emitProgress();
        }
    }
    if (multipart && partFill > 0) mPartSha.append(partHash.result());
    if (QFileInfo(mFilePath).size() != bytes || QFileInfo(mFilePath).lastModified() != mHashedModified) {
        failWith(Outcome::Failed, tr("%1 changed while it was being read; not uploaded.").arg(fi.fileName()));
        return false;
    }
    const QByteArray sha = hash.result().toHex();

    if (sameTarget && old.sha256 == sha) {
        mState = old; // resume or re-check
    } else {
        // A state for other content or another bucket is replaced. An unfinished multipart upload it
        // named is left to R2's automatic cleanup of incomplete uploads (7 days by default).
        mState = {};
        mState.fileName = fi.fileName();
        mState.bytes = bytes;
        mState.sha256 = sha;
        mState.endpoint = mSettings.endpoint;
        mState.bucket = mSettings.bucket;
        mState.key = objectKeyFor(mSettings, fi.fileName()); // issue #4 7540360218: the ZIP's own name
        mState.partSize = partSize; // the parts hashed above
    }
    mState.modifiedUtc = fi.lastModified().toUTC().toString(Qt::ISODateWithMs);
    mResult.key = mState.key;
    mResult.bytes = bytes;
    mResult.sha256 = sha;
    return saveState();
}

bool Uploader::saveState()
{
    QString error;
    if (mState.save(mFilePath, &error)) return true;
    if (mBusy && mMode == Mode::Upload) {
        mState.key.clear(); // don't loop back into saveState() from failWith()
        failWith(Outcome::Failed, tr("Cannot write the upload record %1: %2")
                                      .arg(QFileInfo(UploadState::pathFor(mFilePath)).fileName(), error));
    }
    return false;
}

qint64 Uploader::partBytes(int number) const
{
    const qint64 offset = qint64(number - 1) * mState.partSize;
    return qBound<qint64>(0, mState.bytes - offset, mState.partSize);
}

int Uploader::partCount() const
{
    return int((mState.bytes + mState.partSize - 1) / mState.partSize);
}

bool Uploader::partMatchesHashed(int number, const QByteArray& data, QByteArray* sha) const
{
    const QByteArray digest = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    if (sha) *sha = digest.toHex();
    return number >= 1 && number <= mPartSha.size() && mPartSha.at(number - 1) == digest;
}

QByteArray Uploader::readPart(int number, QString* error)
{
    QFile f(mFilePath);
    const qint64 size = partBytes(number);
    if (!f.open(QIODevice::ReadOnly) || f.size() != mState.bytes || !f.seek(qint64(number - 1) * mState.partSize)) {
        if (error) *error = f.isOpen() && f.size() != mState.bytes ? tr("the file changed size") : f.errorString();
        return {};
    }
    QByteArray data = f.read(size);
    if (data.size() != size) {
        if (error) *error = f.errorString();
        return {};
    }
    return data;
}

static QByteArray metaValue(const QString& text)
{
    QByteArray out;
    for (const QChar c : text) out += (c.unicode() >= 0x20 && c.unicode() < 0x7f) ? char(c.unicode()) : '_';
    return out.left(200);
}

void Uploader::checkRemote()
{
    mProgress.phase = Phase::Checking;
    emitProgress();
    if (!mState.completedUtc.isEmpty() || (mState.uploadId.isEmpty() && mState.completeSent)) {
        verifyRemote(Outcome::AlreadyUploaded);
        return;
    }
    if (!mState.uploadId.isEmpty()) {
        mResult.multipart = true;
        mProgress.partsTotal = partCount();
        listParts(QString(), {});
        return;
    }
    auto call = std::make_shared<Call>();
    call->method = "HEAD";
    call->key = mState.key;
    call->payloadHash = SigV4::emptyPayloadHash();
    call->okOn404 = true;
    call->what = tr("Checking R2 for an existing object");
    call->done = [this](const Response& r) {
        if (r.status == 404) {
            if (mState.bytes <= mOptions.singleRequestMax) putSingle();
            else beginMultipart();
            return;
        }
        // Issue #4 7540360218: R2 has another file of this name: the next name (-2, -3, ...) is
        // checked the same way and recorded before anything is sent. Nothing is overwritten.
        bool sizeKnown = false;
        const qint64 size = r.headers.value("content-length").toLongLong(&sizeKnown);
        const bool same = sizeKnown && size == mState.bytes &&
                          r.headers.value("x-amz-meta-sha256").trimmed().toLower() == mState.sha256;
        const int copy = same ? 0 : keyCopy(mSettings, mState.fileName, mState.key);
        if (copy > 0 && copy < kMaxKeyCopies) {
            mState.key = objectKeyFor(mSettings, mState.fileName, copy + 1);
            mResult.key = mState.key;
            if (saveState()) checkRemote();
            return;
        }
        applyHead(r, Outcome::AlreadyUploaded, true);
    };
    send(call);
}

void Uploader::applyHead(const Response& r, Outcome outcomeIfMatch, bool conflictIfDifferent)
{
    bool sizeKnown = false;
    const qint64 size = r.headers.value("content-length").toLongLong(&sizeKnown);
    const QByteArray sha = r.headers.value("x-amz-meta-sha256").trimmed().toLower();
    mResult.sizeVerified = sizeKnown && size == mState.bytes;
    mResult.sha256MetadataVerified = sha == mState.sha256;
    if (!mResult.sizeVerified || !mResult.sha256MetadataVerified) {
        const QString what = tr("R2 has %1 with %2 bytes and SHA-256 %3; the local file has %4 bytes and SHA-256 %5")
                                 .arg(mState.key).arg(sizeKnown ? QString::number(size) : tr("unknown"))
                                 .arg(sha.isEmpty() ? tr("(none recorded)") : QString::fromLatin1(sha.left(16)) + QStringLiteral("…"))
                                 .arg(mState.bytes).arg(QString::fromLatin1(mState.sha256.left(16)) + QStringLiteral("…"));
        failWith(conflictIfDifferent ? Outcome::Conflict : Outcome::Failed,
                 conflictIfDifferent ? tr("Not uploaded: an object with this name already exists and differs. %1. "
                                          "It was not overwritten.").arg(what)
                                     : tr("Check after upload failed: %1.").arg(what));
        return;
    }
    const bool single = !mResult.multipart && !r.headers.value("etag").contains('-');
    const bool sentNow = mResult.partsSent > 0 || outcomeIfMatch == Outcome::Uploaded;
    mResult.verification = !sentNow
        ? tr("Already on R2: the stored object has the same size (%1 bytes) and its recorded SHA-256 metadata matches the "
             "local file. That metadata is a label, not a hash R2 computed now; use Verify by download for a full "
             "read-back.").arg(mState.bytes)
        : single
        ? tr("Verified: R2 checked the SHA-256 of the whole file as it arrived, and the stored object has the same "
             "size (%1 bytes) and SHA-256.").arg(mState.bytes)
        : tr("Verified: R2 checked the SHA-256 of every part as it arrived; the stored object has the same size (%1 "
             "bytes) and the file's SHA-256 is recorded on it. R2 does not recompute a whole-object SHA-256 for "
             "multipart uploads; use Verify by download for a full read-back.").arg(mState.bytes);
    if (mState.completedUtc.isEmpty()) mState.completedUtc = nowUtc();
    mState.uploadId.clear();
    mState.parts.clear();
    mState.verification = QJsonObject{{"checked_utc", nowUtc()}, {"size_matches", true}, {"sha256_metadata_matches", true},
                                      {"etag", QString::fromLatin1(r.headers.value("etag"))},
                                      {"whole_object_sha256_checked_by_r2", single}};
    if (!mState.save(mFilePath)) mResult.verification += tr(" (The local upload record could not be updated.)");
    mProgress.confirmed = mState.bytes;
    mProgress.partsDone = mProgress.partsTotal;
    finishOk(outcomeIfMatch);
}

void Uploader::verifyRemote(Outcome outcomeIfOk)
{
    mProgress.phase = Phase::Verifying;
    emitProgress();
    auto call = std::make_shared<Call>();
    call->method = "HEAD";
    call->key = mState.key;
    call->payloadHash = SigV4::emptyPayloadHash();
    call->okOn404 = true;
    call->what = tr("Checking the uploaded object");
    call->done = [this, outcomeIfOk](const Response& r) {
        if (r.status == 404) {
            if (mState.completeSent || !mState.completedUtc.isEmpty()) {
                lostUpload();
                return;
            }
            failWith(Outcome::Failed, tr("R2 does not show %1 after the upload.").arg(mState.key));
            return;
        }
        applyHead(r, outcomeIfOk, outcomeIfOk == Outcome::AlreadyUploaded);
    };
    send(call);
}

void Uploader::lostUpload()
{
    // The record says the upload was completed (or completion was sent), but R2 has neither the
    // object nor the unfinished upload: start over from the beginning on the next start().
    mState.uploadId.clear();
    mState.parts.clear();
    mState.completeSent = false;
    mState.completedUtc.clear();
    mState.verification = {};
    saveState();
    failWith(Outcome::Failed, tr("R2 no longer has this upload (object or unfinished parts). Upload again to send it anew."));
}

void Uploader::putSingle()
{
    mProgress.phase = Phase::Uploading;
    mProgress.partsTotal = 1;
    emitProgress();
    QString error;
    QFile f(mFilePath);
    QByteArray body;
    if (f.open(QIODevice::ReadOnly)) body = f.readAll();
    if (body.size() != mState.bytes) {
        failWith(Outcome::Failed, tr("Reading %1 failed or it changed size.").arg(mState.fileName));
        return;
    }
    if (SigV4::sha256Hex(body) != mState.sha256) { // the body is in memory: no extra file read
        failWith(Outcome::Failed, tr("%1 changed after it was read; not uploaded. Upload again to send the file as it is now.")
                                      .arg(mState.fileName));
        return;
    }
    mBuffered = body.size();
    mPeakBuffered = qMax(mPeakBuffered, mBuffered);
    auto call = std::make_shared<Call>();
    call->method = "PUT";
    call->key = mState.key;
    call->body = body;
    call->payloadHash = mState.sha256;
    call->part = 1;
    call->headers = {{"content-type", "application/zip"}, {"x-amz-meta-sha256", mState.sha256},
                     {"x-amz-meta-session", metaValue(mSessionId)}};
    call->unsignedHeaders = {{"If-None-Match", "*"}};
    call->okOn412 = true;
    call->what = tr("Upload");
    call->done = [this](const Response& r) {
        mInFlight.clear();
        mBuffered = 0;
        if (r.status == 412) { // created meanwhile: checked again (ours, or the next free name); never overwritten
            checkRemote();
            return;
        }
        mResult.partsSent = 1;
        mProgress.confirmed = mState.bytes;
        mProgress.partsDone = 1;
        mState.completeSent = true;
        saveState();
        verifyRemote(Outcome::Uploaded);
    };
    send(call);
}

void Uploader::beginMultipart()
{
    mResult.multipart = true;
    mProgress.partsTotal = partCount();
    if (mState.uploadId.isEmpty()) createMultipart();
    else listParts(QString(), {});
}

void Uploader::createMultipart()
{
    mProgress.phase = Phase::Uploading;
    emitProgress();
    auto call = std::make_shared<Call>();
    call->method = "POST";
    call->key = mState.key;
    call->query = {{"uploads", ""}};
    call->payloadHash = SigV4::emptyPayloadHash();
    call->headers = {{"content-type", "application/zip"}, {"x-amz-meta-sha256", mState.sha256},
                     {"x-amz-meta-session", metaValue(mSessionId)}};
    call->what = tr("Starting the multipart upload");
    call->done = [this](const Response& r) {
        QXmlStreamReader xml(r.body);
        QString id;
        while (!xml.atEnd())
            if (xml.readNextStartElement() && xml.name() == QLatin1String("UploadId")) id = xml.readElementText();
        if (id.isEmpty()) {
            failWith(Outcome::Failed, tr("R2 did not return an upload id."));
            return;
        }
        mState.uploadId = id;
        mState.parts.clear();
        mState.completeSent = false;
        if (!saveState()) return;
        for (int n = 1; n <= partCount(); ++n) mPending.push_back(n);
        pumpParts();
    };
    send(call);
}

void Uploader::listParts(const QString& marker, QMap<int, UploadState::Part> remote)
{
    auto call = std::make_shared<Call>();
    call->method = "GET";
    call->key = mState.key;
    call->query = {{"uploadId", mState.uploadId.toUtf8()},
                   {"max-parts", QByteArray::number(qBound(1, mOptions.listPartsPageSize, 1000))}};
    if (!marker.isEmpty()) call->query.append({"part-number-marker", marker.toUtf8()});
    call->payloadHash = SigV4::emptyPayloadHash();
    call->okOn404 = true;
    call->what = tr("Listing the parts already on R2");
    call->done = [this, remote, marker](const Response& r) mutable {
        if (r.status == 404) { // NoSuchUpload: completed already, aborted or expired
            if (mState.completeSent) {
                verifyRemote(Outcome::Uploaded);
                return;
            }
            mState.uploadId.clear();
            mState.parts.clear();
            if (!saveState()) return;
            createMultipart();
            return;
        }
        QXmlStreamReader xml(r.body);
        bool truncated = false;
        QString next;
        UploadState::Part part;
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement()) {
                const auto name = xml.name();
                if (name == QLatin1String("Part")) part = {};
                else if (name == QLatin1String("PartNumber")) part.number = xml.readElementText().toInt();
                else if (name == QLatin1String("ETag")) part.etag = xml.readElementText().toLatin1();
                else if (name == QLatin1String("Size")) part.bytes = xml.readElementText().toLongLong();
                else if (name == QLatin1String("IsTruncated")) truncated = xml.readElementText() == QLatin1String("true");
                else if (name == QLatin1String("NextPartNumberMarker")) next = xml.readElementText();
            } else if (xml.isEndElement() && xml.name() == QLatin1String("Part") && part.number > 0) {
                remote.insert(part.number, part);
            }
        }
        if (xml.hasError()) {
            failWith(Outcome::Failed, tr("R2 sent a part list that could not be read."));
            return;
        }
        if (truncated && next.toInt() > marker.toInt()) { // a marker that does not advance would loop
            listParts(next, remote);
            return;
        }
        reconcile(remote);
    };
    send(call);
}

void Uploader::reconcile(const QMap<int, UploadState::Part>& remote)
{
    QMap<int, UploadState::Part> kept;
    qint64 confirmed = 0;
    for (int n = 1; n <= partCount(); ++n) {
        const qint64 expected = partBytes(n);
        const auto r = remote.constFind(n);
        bool keep = false;
        if (r != remote.cend() && r->bytes == expected) {
            const auto local = mState.parts.constFind(n);
            if (local != mState.parts.cend()) {
                keep = unquote(local->etag) == unquote(r->etag);
            } else {
                // Sent but not recorded (e.g. the app stopped first): R2's part ETag is the MD5 of the
                // part, so compare it with the local bytes before trusting it.
                QString error;
                const QByteArray data = readPart(n, &error);
                keep = !data.isEmpty() && partMatchesHashed(n, data) &&
                       QCryptographicHash::hash(data, QCryptographicHash::Md5).toHex() == unquote(r->etag);
            }
        }
        if (keep) {
            kept.insert(n, {n, r->etag, r->bytes});
            confirmed += r->bytes;
        } else {
            mPending.push_back(n);
        }
    }
    mResult.partsReused = kept.size();
    mState.parts = kept;
    mProgress.confirmed = confirmed;
    mProgress.partsDone = kept.size();
    if (!saveState()) return;
    mSamples.clear(); // speed counts only what this run sends
    pumpParts();
}

void Uploader::pumpParts()
{
    if (!mBusy || mCancel) return;
    mProgress.phase = Phase::Uploading;
    while (mInFlight.size() < mOptions.parallel && !mPending.empty()) {
        const int n = mPending.front();
        mPending.pop_front();
        uploadPart(n);
        if (!mBusy) return;
    }
    emitProgress();
    if (mInFlight.isEmpty() && mPending.empty()) completeMultipart();
}

void Uploader::uploadPart(int number)
{
    QString error;
    const QByteArray data = readPart(number, &error);
    if (data.isEmpty()) {
        failWith(Outcome::Failed, tr("Reading part %1 of %2 failed: %3").arg(number).arg(mState.fileName, error));
        return;
    }
    QByteArray partSha;
    if (!partMatchesHashed(number, data, &partSha)) {
        // Same size, other bytes: the object would not match the SHA-256 it is named and tagged with.
        failWith(Outcome::Failed, tr("%1 changed after it was read (part %2 differs); not uploaded. Upload again to send "
                                     "the file as it is now.").arg(mState.fileName).arg(number));
        return;
    }
    mBuffered += data.size();
    mPeakBuffered = qMax(mPeakBuffered, mBuffered);
    auto call = std::make_shared<Call>();
    call->method = "PUT";
    call->key = mState.key;
    call->query = {{"partNumber", QByteArray::number(number)}, {"uploadId", mState.uploadId.toUtf8()}};
    call->body = data;
    call->payloadHash = partSha; // the same digest, hex
    call->part = number;
    call->what = tr("Part %1 of %2").arg(number).arg(partCount());
    const qint64 size = data.size();
    call->done = [this, number, size](const Response& r) {
        mInFlight.remove(number);
        mBuffered -= size;
        const QByteArray etag = r.headers.value("etag");
        if (etag.isEmpty()) {
            failWith(Outcome::Failed, tr("R2 accepted part %1 without an ETag.").arg(number));
            return;
        }
        mState.parts.insert(number, {number, etag, size});
        mProgress.confirmed += size;
        mProgress.partsDone = mState.parts.size();
        ++mResult.partsSent;
        if (!saveState()) return;
        pumpParts();
    };
    mInFlight.insert(number, 0);
    send(call);
}

void Uploader::completeMultipart()
{
    mProgress.phase = Phase::Completing;
    emitProgress();
    QByteArray xml = "<CompleteMultipartUpload>";
    for (const auto& p : mState.parts)
        xml += "<Part><PartNumber>" + QByteArray::number(p.number) + "</PartNumber><ETag>" + QString::fromLatin1(p.etag).toHtmlEscaped().toLatin1() +
               "</ETag></Part>";
    xml += "</CompleteMultipartUpload>";
    mState.completeSent = true;
    if (!saveState()) return;
    auto call = std::make_shared<Call>();
    call->method = "POST";
    call->key = mState.key;
    call->query = {{"uploadId", mState.uploadId.toUtf8()}};
    call->body = xml;
    call->payloadHash = SigV4::sha256Hex(xml);
    call->headers = {{"content-type", "application/xml"}};
    // Issue #19 item 3: the HEAD before the upload began is minutes old by now. R2 evaluates
    // If-None-Match atomically on CompleteMultipartUpload, as on a single PUT: an object another
    // computer stored under this name meanwhile is never overwritten.
    call->unsignedHeaders = {{"If-None-Match", "*"}};
    call->okOn404 = true; // NoSuchUpload: an earlier attempt may have completed it; check the object
    call->okOn412 = true;
    call->errorIn200 = true;
    call->what = tr("Completing the upload");
    call->done = [this](const Response& r) {
        if (r.status == 412) {
            // An object of this name exists (R2 aborted this upload). It is ours when an earlier
            // completion of this upload went through unanswered; otherwise the next free name is
            // taken as before the upload (checkRemote), and the parts are sent again there.
            mState.uploadId.clear();
            mState.parts.clear();
            mState.completeSent = false;
            mProgress.confirmed = 0;
            mProgress.partsDone = 0;
            if (saveState()) checkRemote();
            return;
        }
        verifyRemote(Outcome::Uploaded);
    };
    send(call);
}

// ---------------------------------------------------------------- progress

void Uploader::sampleSpeed()
{
    if (!mClock.isValid()) return;
    const qint64 now = mClock.elapsed();
    qint64 inFlight = 0;
    for (const qint64 v : std::as_const(mInFlight)) inFlight += v;
    const qint64 moved = mProgress.confirmed + inFlight;
    mSamples.emplace_back(now, moved);
    while (mSamples.size() > 2 && now - mSamples.front().first > 10000) mSamples.pop_front();
    const qint64 dt = mSamples.back().first - mSamples.front().first;
    const qint64 db = mSamples.back().second - mSamples.front().second;
    mProgress.bytesPerSecond = dt >= 1000 && db >= 0 ? double(db) * 1000.0 / double(dt) : mProgress.bytesPerSecond;
    mProgress.etaSeconds = mProgress.bytesPerSecond > 1
        ? qint64(std::ceil(double(qMax<qint64>(0, mProgress.total - moved)) / mProgress.bytesPerSecond)) : -1;
}

void Uploader::emitProgress()
{
    qint64 inFlight = 0;
    for (const qint64 v : std::as_const(mInFlight)) inFlight += v;
    mProgress.inFlight = inFlight;
    if (mMode == Mode::Upload) emit progressChanged(mProgress);
}

// ---------------------------------------------------------------- connection test, read-back, abandon

void Uploader::testConnection()
{
    if (mBusy) return;
    begin(Mode::Test);
    if (!mCredentials.isComplete()) {
        endOperation(false, tr("Enter the Access Key ID and Secret Access Key first."));
        return;
    }
    if (const QString bad = mSettings.validate(); !bad.isEmpty()) {
        endOperation(false, bad);
        return;
    }
    // Only a new object under <prefix>_connection-test/ is written, read and deleted; capture objects
    // are never touched.
    const QString key = mSettings.keyPrefix + QStringLiteral("_connection-test/") +
                        QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".txt");
    const QByteArray body = "BlueV8 SavvyCAN connection test " + nowUtc().toLatin1() + '\n';
    auto put = std::make_shared<Call>();
    put->method = "PUT";
    put->key = key;
    put->body = body;
    put->payloadHash = SigV4::sha256Hex(body);
    put->headers = {{"content-type", "text/plain"}};
    put->unsignedHeaders = {{"If-None-Match", "*"}};
    put->what = tr("Writing a test object");
    put->done = [this, key, body](const Response&) {
        auto get = std::make_shared<Call>();
        get->method = "GET";
        get->key = key;
        get->payloadHash = SigV4::emptyPayloadHash();
        get->what = tr("Reading the test object back");
        get->done = [this, key, body](const Response& r) {
            if (r.body != body) {
                endOperation(false, tr("The test object read back differs from what was written."));
                return;
            }
            auto del = std::make_shared<Call>();
            del->method = "DELETE";
            del->key = key;
            del->payloadHash = SigV4::emptyPayloadHash();
            del->what = tr("Deleting the test object");
            del->done = [this](const Response&) {
                endOperation(true, tr("Connected to bucket %1: a test object was written, read back and deleted.")
                                       .arg(mSettings.bucket));
            };
            send(del);
        };
        send(get);
    };
    send(put);
}

void Uploader::verifyByDownload(const QString& filePath)
{
    if (mBusy) return;
    begin(Mode::Verify);
    mFilePath = filePath;
    bool ok = false;
    mState = UploadState::load(filePath, &ok);
    if (!ok || mState.completedUtc.isEmpty()) {
        endOperation(false, tr("This file has no completed upload to check."));
        return;
    }
    const QNetworkRequest request = SigV4::signedRequest(mSettings, mCredentials, "GET", mState.key, {},
                                                         SigV4::emptyPayloadHash());
    QNetworkReply* reply = net()->get(request);
    mReplies.append(reply);
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto bytes = std::make_shared<qint64>(0);
    const int generation = mGeneration;
    connect(reply, &QNetworkReply::readyRead, this, [reply, hash, bytes] {
        const QByteArray chunk = reply->readAll();
        *bytes += chunk.size();
        hash->addData(chunk);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, hash, bytes, generation] {
        reply->deleteLater();
        mReplies.removeAll(QPointer<QNetworkReply>(reply));
        if (generation != mGeneration) return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 200) {
            endOperation(false, tr("Download check failed: %1").arg(status ? QStringLiteral("HTTP %1").arg(status)
                                                                            : reply->errorString()));
            return;
        }
        const QByteArray rest = reply->isOpen() ? reply->readAll() : QByteArray();
        *bytes += rest.size();
        hash->addData(rest);
        const QByteArray sha = hash->result().toHex();
        const bool match = sha == mState.sha256 && *bytes == mState.bytes;
        mState.verification.insert("download_checked_utc", nowUtc());
        mState.verification.insert("download_sha256_matches", match);
        mState.save(mFilePath);
        endOperation(match, match ? tr("Download check passed: R2 returned all %1 bytes and their SHA-256 matches the "
                                       "local ZIP.").arg(*bytes)
                                  : tr("Download check FAILED: R2 returned %1 bytes with SHA-256 %2…; the local ZIP "
                                       "has %3 bytes, SHA-256 %4….").arg(*bytes).arg(QString::fromLatin1(sha.left(16)))
                                       .arg(mState.bytes).arg(QString::fromLatin1(mState.sha256.left(16))));
    });
}

void Uploader::abandon(const QString& filePath)
{
    if (mBusy) return;
    begin(Mode::Abandon);
    mFilePath = filePath;
    bool ok = false;
    mState = UploadState::load(filePath, &ok);
    if (!ok) {
        endOperation(true, tr("There is no upload record for this file."));
        return;
    }
    if (!mState.completedUtc.isEmpty()) {
        endOperation(false, tr("This upload is complete; nothing was removed."));
        return;
    }
    const auto removeRecord = [this] {
        const bool removed = QFile::remove(UploadState::pathFor(mFilePath));
        endOperation(removed, removed ? tr("The unfinished upload was discarded; the local ZIP is unchanged.")
                                      : tr("Could not delete the local upload record."));
    };
    if (mState.uploadId.isEmpty()) {
        removeRecord();
        return;
    }
    auto call = std::make_shared<Call>();
    call->method = "DELETE";
    call->key = mState.key;
    call->query = {{"uploadId", mState.uploadId.toUtf8()}};
    call->payloadHash = SigV4::emptyPayloadHash();
    call->okOn404 = true;
    call->what = tr("Discarding the unfinished upload on R2");
    call->done = [removeRecord](const Response&) { removeRecord(); };
    send(call);
}

} // namespace R2
