// BlueV8 issue #2; Claude Code. See r2dialogs.h.
#include "r2dialogs.h"
#include "sessionzip.h"
#include "systemloadstate.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QSettings>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QPointer>
#include <QVBoxLayout>
#include <memory>
#include <utility>

namespace {
QString mib(qint64 bytes) { return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1); }

QString duration(qint64 seconds)
{
    if (seconds < 0) return QObject::tr("estimating…");
    if (seconds < 60) return QObject::tr("about %1 s left").arg(seconds);
    if (seconds < 3600) return QObject::tr("about %1 min %2 s left").arg(seconds / 60).arg(seconds % 60);
    return QObject::tr("about %1 h %2 min left").arg(seconds / 3600).arg((seconds % 3600) / 60);
}

QString speed(double bytesPerSecond)
{
    if (bytesPerSecond <= 0) return QStringLiteral("–");
    if (bytesPerSecond >= 1024.0 * 1024.0) return QObject::tr("%1 MiB/s").arg(bytesPerSecond / (1024.0 * 1024.0), 0, 'f', 2);
    return QObject::tr("%1 KiB/s").arg(bytesPerSecond / 1024.0, 0, 'f', 0);
}

// Issue #4 7552123787: a field with what is wrong with its text beside it, in red, shown only while
// something is wrong (bluev8settingsdialog.cpp does the same for its numbers).
QWidget* withProblemLabel(QWidget* parent, QLineEdit* edit, QLabel** problem)
{
    auto* row = new QWidget(parent);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(edit, 3);
    auto* label = new QLabel(row);
    label->setObjectName(edit->objectName() + QStringLiteral("Problem"));
    label->setStyleSheet(QStringLiteral("color: #b00020;"));
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->hide();
    layout->addWidget(label, 2);
    *problem = label;
    return row;
}

// The text of an R2 field as it would be saved (the endpoint without a trailing slash).
QString typedText(const QLineEdit* edit, bool endpoint = false)
{
    QString text = edit->text().trimmed();
    if (endpoint)
        while (text.endsWith(QLatin1Char('/'))) text.chop(1);
    return text;
}
} // namespace

// ================================================================ settings

R2SettingsDialog::R2SettingsDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("R2 Upload Settings"));
    setObjectName(QStringLiteral("R2SettingsDialog"));
    const R2::Settings s = R2::Settings::load();
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Captures are uploaded to the private Cloudflare R2 bucket below. Enter the <b>S3 Access Key ID</b> "
                                "and <b>Secret Access Key</b> of an R2 API token limited to this bucket (Object Read &amp; "
                                "Write) once; they are kept in the Windows Credential Manager for this Windows user and used "
                                "automatically, also after updates. This is not the Cloudflare token value. Whoever holds this "
                                "key can read, write and delete objects in this bucket."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* form = new QFormLayout;
    // Issue #4 7533130257: the fields start empty and show the value in use; one left empty keeps it.
    // Issue #4 7552123787: what is wrong with a typed value shows beside its field while typing.
    const auto line = [this, form](const QString& label, const QString& name, const QString& inUse) {
        auto* edit = new QLineEdit(this);
        edit->setObjectName(name);
        edit->setPlaceholderText(inUse);
        QLabel* problem = nullptr;
        form->addRow(label, withProblemLabel(this, edit, &problem));
        mProblems.insert(edit, problem);
        connect(edit, &QLineEdit::textChanged, this, &R2SettingsDialog::showProblems);
        return edit;
    };
    mEndpoint = line(tr("S3 endpoint"), QStringLiteral("r2Endpoint"), s.endpoint);
    mBucket = line(tr("Bucket"), QStringLiteral("r2Bucket"), s.bucket);
    mRegion = line(tr("Region"), QStringLiteral("r2Region"), s.region);
    mPrefix = line(tr("Object key prefix"), QStringLiteral("r2Prefix"), s.keyPrefix);
    mKeyId = line(tr("Access Key ID"), QStringLiteral("r2KeyId"), QString());
    mSecret = line(tr("Secret Access Key"), QStringLiteral("r2Secret"), QString());
    mSecret->setEchoMode(QLineEdit::Password);
    mSecret->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    mShowSecret = new QCheckBox(tr("Show secret while typing"), this);
    mShowSecret->setObjectName(QStringLiteral("r2ShowSecret"));
    form->addRow(QString(), mShowSecret);
    layout->addLayout(form);
    mKeyState = new QLabel(this);
    mKeyState->setObjectName(QStringLiteral("r2KeyState"));
    mKeyState->setWordWrap(true);
    layout->addWidget(mKeyState);
    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("r2SettingsStatus"));
    mStatus->setWordWrap(true);
    mStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mStatus);
    auto* buttons = new QHBoxLayout;
    mTest = new QPushButton(tr("Test Connection"), this);
    mTest->setObjectName(QStringLiteral("r2Test"));
    mTest->setToolTip(tr("Writes, reads back and deletes a small test object under <prefix>_connection-test/. "
                         "Capture objects are not touched."));
    mSave = new QPushButton(tr("Save"), this);
    mSave->setObjectName(QStringLiteral("r2Save"));
    mClear = new QPushButton(tr("Clear saved key"), this);
    mClear->setObjectName(QStringLiteral("r2Clear"));
    auto* close = new QPushButton(tr("Close"), this);
    close->setObjectName(QStringLiteral("r2SettingsClose"));
    buttons->addWidget(mTest);
    buttons->addStretch(1);
    buttons->addWidget(mClear);
    buttons->addWidget(mSave);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(mShowSecret, &QCheckBox::toggled, this,
            [this](bool on) { mSecret->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password); });
    connect(mTest, &QPushButton::clicked, this, &R2SettingsDialog::testConnection);
    connect(mSave, &QPushButton::clicked, this, &R2SettingsDialog::saveAll);
    connect(mClear, &QPushButton::clicked, this, &R2SettingsDialog::clearKey);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    refreshKeyState();
    resize(620, sizeHint().height());
}

namespace {
QPointer<R2SettingsDialog> gTesting; // the settings window whose connection test is running
int gRetiring = 0;                    // upload threads still ending a step; nothing waits for them

// Issue #2 audit (7488363509 item 1): a thread is never deleted while it runs. Its window lets go of
// it; it ends after its current step (a cancelled request, a SHA-256 read) and then deletes itself
// and its uploader. Until then no new R2 operation starts.
// Never waits on the GUI thread: Qt's last clean-up after finished() (deferred deletes, the
// uploader included, thread-local data) has no upper bound (review 7489133028). Until it is over
// the thread stays owned here and counted, so no new R2 operation starts; checked again shortly.
void reapWhenDone(QThread* thread, const std::shared_ptr<bool>& reaped)
{
    if (*reaped) return;
    if (!thread->wait(0ul)) {
        QTimer::singleShot(20, thread, [thread, reaped] { reapWhenDone(thread, reaped); });
        return;
    }
    *reaped = true;
    --gRetiring;
    thread->deleteLater();
}

void retireThread(QThread* thread)
{
    thread->setParent(nullptr);
    ++gRetiring;
    // One idempotent reaper for both ways it can end: finished() after this point, or already
    // finished before the connection existed (review 7488908618 item 1).
    auto reaped = std::make_shared<bool>(false);
    const auto reap = [thread, reaped] { reapWhenDone(thread, reaped); };
    QObject::connect(thread, &QThread::finished, thread, reap, Qt::QueuedConnection);
    thread->quit();
    if (thread->isFinished()) QMetaObject::invokeMethod(thread, reap, Qt::QueuedConnection);
}
// An idle upload thread ends within milliseconds; a busy one is retired instead of waited for.
void endThread(QThread* thread)
{
    thread->quit();
    if (thread->wait(300)) delete thread; // its finished() already deleted the uploader
    else retireThread(thread);
}
}

QPointer<BuiltInUnlockDialog> BuiltInUnlockDialog::sOpen;

BuiltInUnlockDialog::BuiltInUnlockDialog(QWidget* parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("builtInUnlock"));
    setWindowTitle(tr("BlueV8 Password"));
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowModality(Qt::ApplicationModal);
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("The built-in access for the AFM logic download and the R2 upload is encrypted. Enter the "
                                "BlueV8 password once on this PC; it is asked again only when the password changes.\n\n"
                                "Cancel: capture works as usual, without the AFM logic download and the built-in R2 key."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    mPassword = new QLineEdit(this);
    mPassword->setObjectName(QStringLiteral("builtInPassword"));
    mPassword->setEchoMode(QLineEdit::Password);
    mPassword->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    layout->addWidget(mPassword);
    auto* show = new QCheckBox(tr("Show password while typing"), this);
    connect(show, &QCheckBox::toggled, this, [this](bool on) { mPassword->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password); });
    layout->addWidget(show);
    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("builtInUnlockStatus"));
    mStatus->setWordWrap(true);
    layout->addWidget(mStatus);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    mUnlock = buttons->addButton(tr("Unlock"), QDialogButtonBox::ActionRole);
    mUnlock->setObjectName(QStringLiteral("builtInUnlockButton"));
    mUnlock->setDefault(true);
    mUnlock->setEnabled(false);
    layout->addWidget(buttons);
    connect(mPassword, &QLineEdit::textChanged, this, [this](const QString& text) { mUnlock->setEnabled(!text.trimmed().isEmpty()); });
    connect(mUnlock, &QPushButton::clicked, this, &BuiltInUnlockDialog::tryUnlock);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::finished, this, [this](int result) {
        mPassword->clear();
        sOpen = nullptr;
        const auto done = std::exchange(mDone, {});
        for (const auto& answer : done) answer(result == QDialog::Accepted);
    });
    resize(460, sizeHint().height());
}

void BuiltInUnlockDialog::request(QWidget* parent, std::function<void(bool)> done)
{
    if (!sOpen) {
        sOpen = new BuiltInUnlockDialog(parent);
        sOpen->show();
    }
    sOpen->mDone << std::move(done);
    sOpen->raise();
    sOpen->activateWindow();
}

void BuiltInUnlockDialog::tryUnlock()
{
    QString warning;
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = BuiltInCredentials::unlock(mPassword->text(), &warning);
    QGuiApplication::restoreOverrideCursor();
    if (!ok) {
        mStatus->setText(tr("Wrong password. Nothing was changed; try again."));
        mPassword->selectAll();
        mPassword->setFocus();
        return;
    }
    if (!warning.isEmpty())
        QMessageBox::warning(this, windowTitle(), tr("Unlocked until BlueV8 is closed. The password will be asked again at the next start: %1").arg(warning));
    accept();
}

R2SettingsDialog::~R2SettingsDialog()
{
    mSecret->clear();
    if (mTester && gTesting == this) BlueV8Load::networkEnded();
    if (gTesting == this) gTesting = nullptr;
}

void R2SettingsDialog::cancelForCapture()
{
    if (!mTester) return;
    mTestCanceledForCapture = true;
    mTester->requestCancel();
}

R2::Settings R2SettingsDialog::currentSettings() const
{
    // Issue #4 7533130257: a field left empty keeps the saved value.
    const R2::Settings saved = R2::Settings::load();
    const auto typed = [](const QLineEdit* edit, const QString& kept) {
        const QString text = edit->text().trimmed();
        return text.isEmpty() ? kept : text;
    };
    R2::Settings s{typed(mEndpoint, saved.endpoint), typed(mBucket, saved.bucket), typed(mRegion, saved.region),
                   typed(mPrefix, saved.keyPrefix)};
    while (s.endpoint.endsWith(QLatin1Char('/'))) s.endpoint.chop(1);
    return s;
}

QString R2SettingsDialog::statusText() const { return mStatus->text(); }

void R2SettingsDialog::refreshKeyState()
{
    if (!R2::CredentialStore::available()) {
        mKeyState->setText(tr("This system has no secure credential store, so the key cannot be saved here. "
                              "Uploads need the Windows version."));
        mClear->setEnabled(false);
        return;
    }
    QString error;
    const auto saved = R2::CredentialStore::load(currentSettings().credentialTarget(), &error);
    if (saved) {
        mKeyState->setText(tr("Saved key: %1 (in Windows Credential Manager). Enter both fields only to replace it.")
                               .arg(R2::maskedKeyId(saved->accessKeyId)));
    } else if (BuiltInCredentials::locked()) {
        mKeyState->setText(tr("No key of your own saved: this build's default key is used once the BlueV8 password is entered "
                              "(Test Connection or an upload asks for it). Enter both fields to use your own."));
    } else if (BuiltInCredentials::current().r2.isComplete()) {
        mKeyState->setText(tr("No key of your own saved: this build's default key (%1) is used. Enter both fields to use your own.")
                               .arg(R2::maskedKeyId(BuiltInCredentials::current().r2.accessKeyId)));
    } else {
        mKeyState->setText(error.isEmpty() ? tr("No key saved yet.") : tr("The saved key could not be read: %1").arg(error));
    }
    mClear->setEnabled(bool(saved));
}

QString R2SettingsDialog::keyPairProblem(bool forSecret) const
{
    const bool id = !mKeyId->text().trimmed().isEmpty(), secret = !mSecret->text().isEmpty();
    if (forSecret && id && !secret) return tr("Enter the Secret Access Key too: the key is saved only as a pair.");
    if (!forSecret && secret && !id) return tr("Enter the Access Key ID too: the key is saved only as a pair.");
    return {};
}

void R2SettingsDialog::showProblems()
{
    if (!mEndpoint || !mBucket || !mRegion || !mPrefix || !mKeyId || !mSecret) return; // still being built
    const auto show = [this](QLineEdit* edit, const QString& problem) {
        QLabel* label = mProblems.value(edit);
        if (!label) return;
        label->setText(problem);
        label->setVisible(!problem.isEmpty());
    };
    const auto check = [](const QString& text, QString (*problem)(const QString&)) {
        return text.isEmpty() ? QString() : problem(text); // empty keeps the value in use
    };
    show(mEndpoint, check(typedText(mEndpoint, true), &R2::Settings::endpointProblem));
    show(mBucket, check(typedText(mBucket), &R2::Settings::bucketProblem));
    show(mRegion, check(typedText(mRegion), &R2::Settings::regionProblem));
    show(mPrefix, check(typedText(mPrefix), &R2::Settings::keyPrefixProblem));
    show(mKeyId, keyPairProblem(false));
    show(mSecret, keyPairProblem(true));
}

bool R2SettingsDialog::saveAll()
{
    // Issue #4 7552123787: each typed field is checked on its own. A usable one is saved; one that is
    // not keeps the value in use (its text stays, the problem beside it) and does not stop the others.
    // Only typed fields are written: one left empty keeps what is saved, or the built-in value while
    // nothing is saved (issue #4 7533130257).
    R2::Settings s = R2::Settings::load();
    const struct Field { QLineEdit* edit; const char* key; QString* value; QString (*problem)(const QString&); } fields[] = {
        {mEndpoint, "R2/Endpoint", &s.endpoint, &R2::Settings::endpointProblem},
        {mBucket, "R2/Bucket", &s.bucket, &R2::Settings::bucketProblem},
        {mRegion, "R2/Region", &s.region, &R2::Settings::regionProblem},
        {mPrefix, "R2/KeyPrefix", &s.keyPrefix, &R2::Settings::keyPrefixProblem}};
    QStringList refused;
    QList<const Field*> accepted;
    bool targetRefused = false; // a typed endpoint or bucket was refused
    for (const Field& f : fields) {
        const QString text = typedText(f.edit, f.edit == mEndpoint);
        if (text.isEmpty()) continue;
        if (const QString problem = f.problem(text); !problem.isEmpty()) {
            refused << problem;
            targetRefused = targetRefused || f.edit == mEndpoint || f.edit == mBucket;
            continue;
        }
        *f.value = text;
        accepted << &f;
    }
    const R2::Credentials c{mKeyId->text().trimmed(), mSecret->text()};
    bool keySaved = false;
    if (!c.accessKeyId.isEmpty() || !c.secretAccessKey.isEmpty()) {
        QString error;
        if (!c.isComplete()) {
            refused << tr("enter both the Access Key ID and the Secret Access Key");
        } else if (targetRefused) {
            // The key is kept for an endpoint and bucket (its Credential Manager target): it is not
            // saved under the old ones while the typed endpoint or bucket is refused.
            refused << tr("key not saved: correct the endpoint or bucket it is for first");
        } else if (!R2::CredentialStore::save(s.credentialTarget(), c, &error)) {
            refused << tr("key not saved: %1").arg(error);
        } else {
            keySaved = true;
            mSecret->clear();
            mKeyId->clear();
            mShowSecret->setChecked(false);
        }
    }
    QSettings settings;
    for (const Field* f : accepted) {
        settings.setValue(QLatin1String(f->key), *f->value);
        f->edit->clear();
    }
    for (const Field& f : fields) f.edit->setPlaceholderText(*f.value);
    showProblems();
    refreshKeyState();
    if (!refused.isEmpty()) {
        mStatus->setText(accepted.isEmpty() && !keySaved
                             ? tr("Not saved: %1.").arg(refused.join(QStringLiteral("; ")))
                             : tr("Not saved: %1. The other R2 fields were saved.").arg(refused.join(QStringLiteral("; "))));
        if (!accepted.isEmpty() || keySaved) emit saved();
        return false;
    }
    mStatus->setText(keySaved ? tr("Saved. The key is used automatically from now on.") : tr("Settings saved."));
    emit saved();
    return true;
}

void R2SettingsDialog::clearKey()
{
    QString error;
    if (R2::CredentialStore::remove(currentSettings().credentialTarget(), &error))
        mStatus->setText(tr("The saved key was removed from this PC. Revoke the token in Cloudflare if it should no longer work anywhere."));
    else
        mStatus->setText(tr("Could not remove the key: %1").arg(error));
    refreshKeyState();
}

void R2SettingsDialog::testConnection()
{
    if (mTester) return;
    // The connection test is a network operation like an upload: capture first, one at a time.
    if (const QString why = R2UploadDialog::networkBusyReason(this); !why.isEmpty()) {
        mStatus->setText(tr("Not tested now: %1").arg(why));
        emit connectionTested(false, mStatus->text());
        return;
    }
    const R2::Settings s = currentSettings();
    R2::Credentials c{mKeyId->text().trimmed(), mSecret->text()};
    if (!c.isComplete()) {
        if (const auto saved = BuiltInCredentials::r2(R2::CredentialStore::load(s.credentialTarget()))) c = *saved;
        else if (BuiltInCredentials::locked()) {
            BuiltInUnlockDialog::request(this, [self = QPointer<R2SettingsDialog>(this)](bool unlocked) {
                if (!self) return;
                self->refreshKeyState();
                if (unlocked) return self->testConnection();
                self->mStatus->setText(tr("Not tested: the BlueV8 password was not entered."));
                emit self->connectionTested(false, self->mStatus->text());
            });
            return;
        }
    }
    if (!c.isComplete()) {
        mStatus->setText(tr("Enter the Access Key ID and Secret Access Key (or save them) first."));
        emit connectionTested(false, mStatus->text());
        return;
    }
    R2::Uploader::Options options;
    options.maxAttempts = 2;
    options.transferTimeoutMs = 20000;
    if (R2UploadDialog::optionsForTest) options = R2UploadDialog::optionsForTest();
    mTester = new R2::Uploader(s, c, options, this);
    mTestCanceledForCapture = false;
    gTesting = this;
    BlueV8Load::networkStarted(false);
    mTest->setEnabled(false);
    mStatus->setText(tr("Testing the connection…"));
    connect(mTester, &R2::Uploader::connectionTested, this, [this](bool ok, QString message) {
        if (gTesting == this) { gTesting = nullptr; BlueV8Load::networkEnded(); }
        if (mTestCanceledForCapture && !ok)
            message = tr("Stopped: a capture has priority. Test again after Stop.");
        mStatus->setText(ok ? message : tr("Connection test failed: %1").arg(message));
        mTest->setEnabled(true);
        mTester->deleteLater();
        mTester = nullptr;
        emit connectionTested(ok, message);
    });
    mTester->testConnection();
}

// ================================================================ upload

std::function<R2::Uploader::Options()> R2UploadDialog::optionsForTest;
std::function<bool(const QString&, QString*)> R2UploadDialog::finalZipCheck;
std::function<void(QWidget*)> R2UploadDialog::openSettings;

namespace {
bool gCaptureBusy = false;
QPointer<R2UploadDialog> gActive;           // the window whose operation is running
QList<QPointer<R2UploadDialog>>& openDialogs()
{
    static QList<QPointer<R2UploadDialog>> dialogs;
    return dialogs;
}
}

bool R2UploadDialog::captureBusy() { return gCaptureBusy; }
R2UploadDialog* R2UploadDialog::activeDialog() { return gActive && gActive->running() ? gActive.data() : nullptr; }

int R2UploadDialog::retiringThreads() { return gRetiring; }
void R2UploadDialog::retireThreadForTest(QThread* thread) { retireThread(thread); }

QString R2UploadDialog::networkBusyReason(const QObject* asking)
{
    if (gCaptureBusy) return tr("A capture is being checked, running or stopped: uploads wait until it has stopped.");
    if (gActive && gActive != asking && gActive->running())
        return tr("Another upload window is busy (%1): one upload at a time.").arg(gActive->displayName());
    if (gTesting && gTesting != asking) return tr("A connection test is running: one upload at a time.");
    if (gRetiring > 0)
        return tr("An earlier R2 operation is still ending a step that cannot be interrupted; try again in a moment.");
    return {};
}

void R2UploadDialog::setCaptureBusy(bool busy)
{
    if (busy == gCaptureBusy) return;
    gCaptureBusy = busy;
    if (busy && gTesting) gTesting->cancelForCapture();
    const auto dialogs = openDialogs(); // copy: resuming may change the list
    for (const auto& d : dialogs) {
        if (!d) continue;
        if (busy) d->pauseForCapture();
        else d->resumeAfterCapture();
        d->refreshButtons();
    }
}

QString R2UploadDialog::displayName() const
{
    return mZipPath.isEmpty() ? QFileInfo(QDir::cleanPath(mFolder)).fileName() : QFileInfo(mZipPath).fileName();
}

void R2UploadDialog::pauseForCapture()
{
    if (!mRunning) return;
    if (mPackCancel) { // packing the folder (it reads the disk): stopped, packed again after Stop
        mPausedForCapture = true;
        mPackCancel->store(true);
        setStatus(tr("Paused: a capture has priority. The folder is packed and uploaded after Stop."));
        return;
    }
    if (!mUploader) return;
    // Verify-by-download stops too (it would read the disk and the network); only an upload resumes.
    mPausedForCapture = mUploading;
    mUploader->requestCancel();
    QMetaObject::invokeMethod(mUploader, "requestCancel", Qt::QueuedConnection);
    setStatus(mUploading ? tr("Paused: a capture has priority. Parts already confirmed are kept; the upload continues after Stop.")
                         : tr("Stopped: a capture has priority. Check again after Stop."));
}

void R2UploadDialog::resumeAfterCapture()
{
    if (!mPausedForCapture || mRunning) return; // still winding down: finished() resumes
    mPausedForCapture = false;
    if (mOwnerResumes) { emit resumeWanted(); return; }
    const R2::Settings s = R2::Settings::load();
    const auto credentials = BuiltInCredentials::r2(R2::CredentialStore::load(s.credentialTarget()));
    if (!credentials || (gActive && gActive != this && gActive->running())) {
        setStatus(needsPacking() ? tr("The capture has stopped. Press Upload to pack and send the folder.")
                                 : tr("The capture has stopped. Press Resume upload to send the rest."));
        refreshButtons();
        return;
    }
    if (!beginOperation()) return;
    if (needsPacking()) { startPacking(); return; }
    if (!ensureUploader(*credentials)) { operationEnded(); refreshButtons(); return; }
    markRunning(true);
    mResult = {};
    setStatus(tr("The capture has stopped: resuming the upload…"));
    refreshButtons();
    QMetaObject::invokeMethod(mUploader, "start", Qt::QueuedConnection, Q_ARG(QString, mZipPath), Q_ARG(QString, mSessionId));
}

bool R2UploadDialog::beginOperation()
{
    if (const QString why = networkBusyReason(this); !why.isEmpty()) {
        setStatus(why, true);
        return false;
    }
    gActive = this;
    return true;
}

void R2UploadDialog::markRunning(bool upload)
{
    mRunning = true;
    mUploading = upload;
    if (!mNetwork) BlueV8Load::networkStarted(upload); // upload state for System Load and health.jsonl
    mNetwork = true;
}

void R2UploadDialog::operationEnded()
{
    if (mNetwork) BlueV8Load::networkEnded(); // packing a folder alone is no network operation
    mNetwork = false;
    mRunning = false;
    mUploading = false;
    if (gActive == this) gActive = nullptr;
}

R2UploadDialog::R2UploadDialog(const QString& zipPath, const QString& sessionId, QWidget* parent)
    : QDialog(parent), mZipPath(zipPath), mSessionId(sessionId)
{
    setWindowTitle(tr("Upload capture to R2"));
    setObjectName(QStringLiteral("R2UploadDialog"));
    auto* layout = new QVBoxLayout(this);
    const auto label = [this, layout](const QString& name) {
        auto* l = new QLabel(this);
        l->setObjectName(name);
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(l);
        return l;
    };
    mFile = label(QStringLiteral("r2File"));
    mDestination = label(QStringLiteral("r2Destination"));
    mNote = label(QStringLiteral("r2Note"));
    mNote->setText(tr("The ZIP holds only this session's TRC files, records, check result and SHA-256 list. Nothing is sent "
                      "until you press Upload. The local ZIP and session files are kept."));
    mBar = new QProgressBar(this);
    mBar->setObjectName(QStringLiteral("r2Progress"));
    mBar->setRange(0, 1000);
    mBar->setValue(0);
    mBar->setFormat(QStringLiteral("%p%"));
    layout->addWidget(mBar);
    mPhase = label(QStringLiteral("r2Phase"));
    mBytes = label(QStringLiteral("r2Bytes"));
    mSpeed = label(QStringLiteral("r2Speed"));
    mStatus = label(QStringLiteral("r2Status"));
    auto* buttons = new QHBoxLayout;
    const auto button = [this, buttons](const QString& text, const QString& name) {
        auto* b = new QPushButton(text, this);
        b->setObjectName(name);
        buttons->addWidget(b);
        return b;
    };
    mUpload = button(tr("Upload"), QStringLiteral("r2Upload"));
    mCancel = button(tr("Cancel"), QStringLiteral("r2Cancel"));
    mVerify = button(tr("Verify by download"), QStringLiteral("r2Verify"));
    mVerify->setToolTip(tr("Downloads the object from R2 and compares its SHA-256 with the local ZIP."));
    mDiscard = button(tr("Discard unfinished upload"), QStringLiteral("r2Discard"));
    mDiscard->setToolTip(tr("Removes the parts already sent for this ZIP from R2. The local ZIP is kept."));
    buttons->addStretch(1);
    mSettings = button(tr("R2 Settings…"), QStringLiteral("r2OpenSettings"));
    mClose = button(tr("Close"), QStringLiteral("r2Close"));
    layout->addLayout(buttons);
    connect(mUpload, &QPushButton::clicked, this, &R2UploadDialog::startUpload);
    connect(mCancel, &QPushButton::clicked, this, &R2UploadDialog::cancelUpload);
    connect(mVerify, &QPushButton::clicked, this, &R2UploadDialog::verifyByDownload);
    connect(mDiscard, &QPushButton::clicked, this, &R2UploadDialog::discardUnfinished);
    // Issue #4 7533130257: the key and the bucket are set in File > BlueV8 Settings.
    connect(mSettings, &QPushButton::clicked, this, [this] {
        if (openSettings) openSettings(this);
    });
    connect(mClose, &QPushButton::clicked, this, &QDialog::close);
    openDialogs().append(this);
    loadRecord();
    resize(680, sizeHint().height());
}

R2UploadDialog::R2UploadDialog(Manual kind, const QString& path, QWidget* parent)
    : R2UploadDialog(kind == Manual::Zip ? path : QString(),
                     kind == Manual::Zip ? QFileInfo(path).completeBaseName() : QFileInfo(QDir::cleanPath(path)).fileName(), parent)
{
    mManual = true;
    if (kind == Manual::Folder) mFolder = QDir::cleanPath(path);
    setWindowTitle(tr("Upload to R2"));
    mNote->setText(kind == Manual::Zip
                       ? tr("The ZIP is uploaded as it is. Nothing is sent until you press Upload. The local ZIP is kept.")
                       : tr("When you press Upload, the folder is packed into a ZIP next to it (its files are only read; "
                            "the ZIP is kept) and that ZIP is uploaded. Nothing is packed or sent before."));
    loadRecord();
}

R2UploadDialog::~R2UploadDialog()
{
    openDialogs().removeAll(QPointer<R2UploadDialog>(this));
    openDialogs().removeAll(QPointer<R2UploadDialog>());
    if (gActive == this) gActive = nullptr;
    if (mPackCancel) mPackCancel->store(true); // the packing thread ends by itself and removes its .partial
    if (mNetwork) BlueV8Load::networkEnded();
    if (mThread) {
        if (mUploader) {
            mUploader->requestCancel(); // the record keeps every confirmed part
            disconnect(mUploader, nullptr, this, nullptr);
        }
        QThread* thread = mThread;
        mThread = nullptr;
        mUploader = nullptr;
        endThread(thread); // never deleted while running, never waited for long
    }
}

void R2UploadDialog::loadRecord()
{
    if (mZipPath.isEmpty()) { // a folder not packed yet
        const R2::Settings s = R2::Settings::load();
        const QFileInfo folder(mFolder);
        const QString zipName = mFolder.isEmpty() ? QString() : QFileInfo(SessionZip::targetPath(mFolder)).fileName();
        mFile->setText(tr("Folder: <b>%1</b> in %2, packed into <b>%3</b> next to it when you press Upload")
                           .arg(folder.fileName().toHtmlEscaped(), QDir::toNativeSeparators(folder.absolutePath()).toHtmlEscaped(),
                                zipName.toHtmlEscaped()));
        mDestination->setText(tr("To bucket <b>%1</b> as <b>%2</b> (if R2 already has a different file of that name, "
                                 "-2, -3, ... is added; nothing is overwritten)")
                                  .arg(s.bucket.toHtmlEscaped(), R2::objectKeyFor(s, zipName).toHtmlEscaped()));
        mUpload->setText(tr("Upload"));
        setStatus(tr("Ready. Press Upload to pack this folder and send the ZIP."));
        mBar->setValue(0);
        refreshButtons();
        return;
    }
    const QFileInfo fi(mZipPath);
    mFile->setText(tr("ZIP: <b>%1</b> (%2 MiB) in %3").arg(fi.fileName().toHtmlEscaped(), mib(fi.size()),
                                                            QDir::toNativeSeparators(fi.absolutePath()).toHtmlEscaped()));
    const R2::Settings s = R2::Settings::load();
    bool ok = false;
    const R2::UploadState state = R2::UploadState::load(mZipPath, &ok);
    const bool sameTarget = ok && state.bucket == s.bucket && state.endpoint == s.endpoint;
    if (sameTarget) {
        mDestination->setText(tr("To bucket <b>%1</b> as <b>%2</b>").arg(s.bucket.toHtmlEscaped(), state.key.toHtmlEscaped()));
    } else {
        // Issue #4 7540360218: the object has the ZIP's name.
        mDestination->setText(tr("To bucket <b>%1</b> as <b>%2</b> (if R2 already has a different file of that name, "
                                 "-2, -3, ... is added; nothing is overwritten)")
                                  .arg(s.bucket.toHtmlEscaped(), R2::objectKeyFor(s, fi.fileName()).toHtmlEscaped()));
    }
    if (sameTarget && !state.completedUtc.isEmpty()) {
        mUpload->setText(tr("Check again"));
        setStatus(tr("Uploaded and verified on %1 (UTC).").arg(state.completedUtc.left(19).replace(QLatin1Char('T'), QLatin1Char(' '))));
        mBar->setValue(1000);
    } else if (sameTarget && (!state.uploadId.isEmpty() || !state.parts.isEmpty())) {
        mUpload->setText(tr("Resume upload"));
        qint64 sent = 0;
        for (const auto& p : state.parts) sent += p.bytes;
        setStatus(tr("An unfinished upload exists: %1 of %2 MiB already on R2. Resume upload sends only the rest.")
                      .arg(mib(sent), mib(state.bytes)));
        mBar->setValue(state.bytes > 0 ? int(sent * 1000 / state.bytes) : 0);
    } else {
        mUpload->setText(tr("Upload"));
        setStatus(tr("Ready. Press Upload to send this ZIP."));
    }
    refreshButtons();
}

void R2UploadDialog::refreshButtons()
{
    bool ok = false;
    const R2::UploadState state = mZipPath.isEmpty() ? R2::UploadState() : R2::UploadState::load(mZipPath, &ok);
    mUpload->setEnabled(!mRunning && !gCaptureBusy);
    // Cancel also withdraws a pause: the upload then waits for Resume upload.
    mCancel->setEnabled((mRunning && mResult.outcome == R2::Uploader::Outcome::None) || (!mRunning && mPausedForCapture));
    mVerify->setEnabled(!mRunning && !gCaptureBusy && ok && !state.completedUtc.isEmpty());
    mDiscard->setEnabled(!mRunning && !gCaptureBusy && ok && state.completedUtc.isEmpty() &&
                         (!state.uploadId.isEmpty() || !state.parts.isEmpty()));
    mSettings->setEnabled(!mRunning);
}

void R2UploadDialog::setStatus(const QString& text, bool error)
{
    mStatus->setText(error ? QStringLiteral("<b style='color:#b00020'>%1</b>").arg(text.toHtmlEscaped()) : text.toHtmlEscaped());
    mStatus->setTextFormat(Qt::RichText);
    mStatus->setProperty("plainStatus", text);
}

QString R2UploadDialog::statusText() const { return mStatus->property("plainStatus").toString(); }

bool R2UploadDialog::confirm(const QString& question)
{
    if (confirmForTest) return confirmForTest(question);
    return QMessageBox::question(this, windowTitle(), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) ==
           QMessageBox::Yes;
}

bool R2UploadDialog::unlockFirst(void (R2UploadDialog::*again)())
{
    const auto saved = R2::CredentialStore::load(R2::Settings::load().credentialTarget());
    if ((saved && saved->isComplete()) || !BuiltInCredentials::locked()) return false;
    mAsksPassword = true;
    // The Capture sessions panel never shows its upload window: the question belongs to the panel then.
    BuiltInUnlockDialog::request(isVisible() ? this : parentWidget(), [self = QPointer<R2UploadDialog>(this), again](bool unlocked) {
        if (!self) return;
        self->mAsksPassword = false;
        if (unlocked) (self->*again)();
        else self->setStatus(tr("Not done: the BlueV8 password was not entered. Press the button again to enter it, or save your "
                                "own R2 key in BlueV8 Settings (R2 Settings…)."), true);
        if (self) emit self->passwordAnswered();
    });
    return true;
}

std::optional<R2::Credentials> R2UploadDialog::credentialsOrAsk()
{
    const R2::Settings s = R2::Settings::load();
    QString error;
    if (auto c = BuiltInCredentials::r2(R2::CredentialStore::load(s.credentialTarget(), &error))) return c;
    setStatus(error.isEmpty() ? tr("No R2 key is saved yet. Enter it once in BlueV8 Settings (R2 Settings…), then press Upload again.")
                              : tr("The saved R2 key could not be read: %1").arg(error), true);
    if (!optionsForTest) mSettings->click();
    return std::nullopt;
}

bool R2UploadDialog::ensureUploader(const R2::Credentials& credentials)
{
    const R2::Settings s = R2::Settings::load();
    if (mThread && (s.endpoint != mUploaderSettings.endpoint || s.bucket != mUploaderSettings.bucket ||
                    s.region != mUploaderSettings.region || s.keyPrefix != mUploaderSettings.keyPrefix)) {
        if (mUploader) {
            mUploader->requestCancel();
            disconnect(mUploader, nullptr, this, nullptr);
        }
        QThread* thread = mThread;
        mThread = nullptr;
        mUploader = nullptr;
        endThread(thread);
    }
    if (gRetiring > 0) { // the old thread is still in a slow step: the new one waits for it
        setStatus(networkBusyReason(this), true);
        return false;
    }
    if (!mThread) {
        mUploaderSettings = s;
        mThread = new QThread(this);
        mThread->setObjectName(QStringLiteral("R2 upload"));
        mUploader = new R2::Uploader(s, credentials, optionsForTest ? optionsForTest() : R2::Uploader::Options());
        mUploader->moveToThread(mThread);
        connect(mThread, &QThread::finished, mUploader, &QObject::deleteLater);
        connect(mUploader, &R2::Uploader::progressChanged, this, &R2UploadDialog::showProgress);
        connect(mUploader, &R2::Uploader::finished, this, &R2UploadDialog::finished);
        connect(mUploader, &R2::Uploader::downloadVerified, this, [this](bool ok, const QString& message) {
            operationEnded();
            setStatus(message, !ok);
            refreshButtons();
            emit operationFinished(ok, message);
        });
        connect(mUploader, &R2::Uploader::abandoned, this, [this](bool ok, const QString& message) {
            operationEnded();
            loadRecord();
            setStatus(message, !ok);
            mBar->setValue(0);
            refreshButtons();
            emit operationFinished(ok, message);
        });
        mThread->start();
    } else {
        QMetaObject::invokeMethod(mUploader, "setCredentials", Qt::QueuedConnection, Q_ARG(R2::Credentials, credentials));
    }
    return true;
}

void R2UploadDialog::startUpload()
{
    if (mRunning || unlockFirst(&R2UploadDialog::startUpload)) return;
    if (finalZipCheck && !mManual) { // session ZIPs only; File > Upload to R2 takes any ZIP (7552123787)
        QString why;
        if (!finalZipCheck(mZipPath, &why)) { setStatus(tr("Not uploaded: %1.").arg(why), true); return; }
    }
    if (!beginOperation()) return;
    const auto credentials = credentialsOrAsk(); // asked before a folder is packed, not after
    if (!credentials) { operationEnded(); return; }
    mPausedForCapture = false;
    if (needsPacking()) { startPacking(); return; }
    if (!ensureUploader(*credentials)) { operationEnded(); refreshButtons(); return; }
    markRunning(true);
    mResult = {};
    setStatus(tr("Reading the ZIP…"));
    refreshButtons();
    QMetaObject::invokeMethod(mUploader, "start", Qt::QueuedConnection, Q_ARG(QString, mZipPath), Q_ARG(QString, mSessionId));
}

void R2UploadDialog::cancelUpload()
{
    if (!mRunning && mPausedForCapture) { // the operator withdraws the automatic resume
        mPausedForCapture = false;
        setStatus(needsPacking() ? tr("Canceled: it will not continue by itself. Press Upload to pack and send the folder later.")
                                 : tr("Canceled: it will not continue by itself. Press Resume upload to send the rest later."));
        refreshButtons();
        return;
    }
    mPausedForCapture = false; // an operator's cancel is never undone by the end of a capture
    if (mRunning && mPackCancel) {
        mPackCancel->store(true); // packing stops at once; its .partial file is removed
        setStatus(tr("Canceling…"));
        mCancel->setEnabled(false);
        return;
    }
    if (mRunning && mUploader) {
        mUploader->requestCancel(); // now: stops a running SHA-256 read at once
        // and after anything already queued for the upload thread (a start() not begun yet).
        QMetaObject::invokeMethod(mUploader, "requestCancel", Qt::QueuedConnection);
        setStatus(tr("Canceling…"));
        mCancel->setEnabled(false);
    }
}

void R2UploadDialog::startPacking()
{
    // Issue #4 7552123787: the folder is packed off the GUI thread; the window shows its progress.
    auto cancel = std::make_shared<std::atomic_bool>(false);
    auto done = std::make_shared<std::atomic<qint64>>(0);
    auto total = std::make_shared<std::atomic<qint64>>(0);
    auto result = std::make_shared<SessionZip::Result>();
    mPackCancel = cancel;
    mRunning = true; // the upload has begun: packing is its first step (one at a time, capture first)
    mUploading = true;
    mResult = {};
    mBar->setValue(0);
    mPhase->setText(tr("Packing the folder into a ZIP…"));
    mBytes->clear();
    mSpeed->clear();
    setStatus(tr("Packing the folder into a ZIP…"));
    refreshButtons();
    auto* ticker = new QTimer(this);
    ticker->setInterval(200);
    connect(ticker, &QTimer::timeout, this, [this, done, total] {
        const qint64 d = done->load(), t = total->load();
        mBar->setValue(t > 0 ? int(d * 1000 / t) : 0);
        mBytes->setText(tr("%1 of %2 MiB packed").arg(mib(d), mib(t)));
    });
    ticker->start();
    const QString folder = mFolder;
    QThread* thread = QThread::create([folder, cancel, done, total, result] {
        *result = SessionZip::packFolder(folder, [done, total](qint64 d, qint64 t) { done->store(d); total->store(t); },
                                         cancel.get());
    });
    thread->setObjectName(QStringLiteral("R2 folder ZIP"));
    connect(thread, &QThread::finished, this, [this, ticker, cancel, result] {
        ticker->deleteLater();
        if (mPackCancel == cancel) mPackCancel.reset();
        // Canceled also when the ZIP was finished just as Cancel (or a capture) came: nothing is sent then.
        packed(result->ok, result->canceled || cancel->load(), result->zipPath, result->error);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void R2UploadDialog::packed(bool ok, bool canceled, const QString& zipPath, const QString& error)
{
    using O = R2::Uploader::Outcome;
    mBytes->clear();
    if (ok) {
        mZipPath = zipPath; // kept next to the folder; Upload, Resume upload and Verify use it from now on
        loadRecord();
    }
    const auto stop = [this](O outcome, const QString& text, bool isError) {
        operationEnded();
        R2::Uploader::Result r;
        r.outcome = outcome;
        r.error = text;
        mResult = r;
        mPhase->setText(mPausedForCapture ? tr("Paused for the capture.") : tr("Stopped."));
        setStatus(text, isError);
        refreshButtons();
        emit uploadFinished(r);
        // A capture that ended before packing had stopped: continue now.
        if (mPausedForCapture && !gCaptureBusy) QTimer::singleShot(0, this, &R2UploadDialog::resumeAfterCapture);
    };
    if (mPausedForCapture || (!canceled && gCaptureBusy)) { // a capture began while packing: the rest after Stop
        mPausedForCapture = true;
        return stop(O::Canceled, ok ? tr("Paused: a capture has priority. The ZIP is made; it is uploaded after Stop.")
                                    : tr("Paused: a capture has priority. The folder is packed and uploaded after Stop."), false);
    }
    if (canceled)
        return stop(O::Canceled, ok ? tr("Canceled: nothing was sent. The ZIP is kept; Upload sends it.")
                                    : tr("Canceled: nothing was sent. Press Upload to pack the folder again."), false);
    if (!ok) return stop(O::Failed, tr("Not uploaded: the folder could not be packed: %1.").arg(error), true);
    const auto credentials = credentialsOrAsk(); // the saved key may have been cleared meanwhile
    if (!credentials) { operationEnded(); refreshButtons(); return; }
    if (!ensureUploader(*credentials)) { operationEnded(); refreshButtons(); return; }
    markRunning(true);
    mResult = {};
    setStatus(tr("Packed into %1. Reading the ZIP…").arg(QDir::toNativeSeparators(mZipPath)));
    refreshButtons();
    QMetaObject::invokeMethod(mUploader, "start", Qt::QueuedConnection, Q_ARG(QString, mZipPath), Q_ARG(QString, mSessionId));
}

void R2UploadDialog::verifyByDownload()
{
    if (mRunning || unlockFirst(&R2UploadDialog::verifyByDownload)) return;
    if (!beginOperation()) return;
    const auto credentials = credentialsOrAsk();
    if (!credentials) { operationEnded(); return; }
    if (!ensureUploader(*credentials)) { operationEnded(); refreshButtons(); return; }
    markRunning(false);
    mResult = {};
    setStatus(tr("Downloading the object from R2 to compare it…"));
    refreshButtons();
    mCancel->setEnabled(false);
    QMetaObject::invokeMethod(mUploader, "verifyByDownload", Qt::QueuedConnection, Q_ARG(QString, mZipPath));
}

void R2UploadDialog::discardUnfinished()
{
    if (mRunning || unlockFirst(&R2UploadDialog::discardUnfinished)) return;
    if (!confirm(tr("Remove the parts of this ZIP already sent to R2? The local ZIP is kept and can be uploaded again later.")))
        return;
    if (!beginOperation()) return;
    const auto credentials = credentialsOrAsk();
    if (!credentials) { operationEnded(); return; }
    if (!ensureUploader(*credentials)) { operationEnded(); refreshButtons(); return; }
    markRunning(false);
    mResult = {};
    setStatus(tr("Discarding the unfinished upload…"));
    refreshButtons();
    mCancel->setEnabled(false);
    QMetaObject::invokeMethod(mUploader, "abandon", Qt::QueuedConnection, Q_ARG(QString, mZipPath));
}

void R2UploadDialog::showProgress(const R2::Uploader::Progress& p)
{
    emit progressChanged(p);
    using Phase = R2::Uploader::Phase;
    if (p.phase == Phase::Finished) return;
    const qint64 total = qMax<qint64>(1, p.total);
    if (p.phase == Phase::Hashing) {
        mBar->setValue(int(p.hashed * 1000 / total));
        mPhase->setText(tr("Reading the ZIP to compute its SHA-256…"));
        mBytes->setText(tr("%1 of %2 MiB read").arg(mib(p.hashed), mib(p.total)));
        mSpeed->clear();
        return;
    }
    const qint64 moved = qMin(p.total, p.confirmed + p.inFlight);
    mBar->setValue(int(moved * 1000 / total));
    switch (p.phase) {
    case Phase::Checking: mPhase->setText(tr("Checking what R2 already has…")); break;
    case Phase::Uploading:
        mPhase->setText(p.partsTotal > 1 ? tr("Uploading: %1 of %2 parts confirmed by R2").arg(p.partsDone).arg(p.partsTotal)
                                         : tr("Uploading…"));
        break;
    case Phase::Completing: mPhase->setText(tr("All bytes sent. R2 is assembling the parts — not finished yet…")); break;
    case Phase::Verifying: mPhase->setText(tr("All bytes sent. Checking the object on R2 — not finished yet…")); break;
    default: break;
    }
    mBytes->setText(tr("%1 of %2 MiB (%3%) confirmed or in transit")
                        .arg(mib(moved), mib(p.total)).arg(moved * 100 / total));
    mSpeed->setText(p.phase == Phase::Uploading ? tr("%1, %2").arg(speed(p.bytesPerSecond), duration(p.etaSeconds)) : QString());
    if (!p.note.isEmpty()) setStatus(p.note);
}

void R2UploadDialog::finished(const R2::Uploader::Result& r)
{
    using O = R2::Uploader::Outcome;
    operationEnded();
    mResult = r;
    const double avg = r.seconds > 0 ? double(r.bytes) / r.seconds : 0;
    switch (r.outcome) {
    case O::Uploaded:
        mBar->setValue(1000);
        mPhase->setText(tr("Done."));
        setStatus(tr("Uploaded and verified: %1 (%2 MiB in %3 s, %4; %5 sent, %6 already there, %7 retries). %8")
                      .arg(r.key, mib(r.bytes)).arg(r.seconds, 0, 'f', 1).arg(speed(avg))
                      .arg(r.partsSent).arg(r.partsReused).arg(r.retries).arg(r.verification));
        break;
    case O::AlreadyUploaded:
        mBar->setValue(1000);
        mPhase->setText(tr("Done."));
        setStatus(tr("Already on R2 and verified: %1. Nothing was sent again. %2").arg(r.key, r.verification));
        break;
    case O::Canceled:
        mPhase->setText(mPausedForCapture ? tr("Paused for the capture.") : tr("Stopped."));
        if (mPausedForCapture)
            setStatus(tr("Paused: a capture has priority. Parts already confirmed are kept; the upload continues after Stop."));
        else
            setStatus(r.error);
        break;
    default:
        mPhase->setText(tr("Stopped."));
        setStatus(r.error, true);
        break;
    }
    mUpload->setText(r.outcome == O::Uploaded || r.outcome == O::AlreadyUploaded ? tr("Check again") : tr("Resume upload"));
    mSpeed->clear();
    if (r.outcome != O::Canceled) mPausedForCapture = false;
    refreshButtons();
    emit uploadFinished(r);
    // A capture that ended before this upload had finished pausing: continue now.
    if (mPausedForCapture && !gCaptureBusy) QTimer::singleShot(0, this, &R2UploadDialog::resumeAfterCapture);
}

void R2UploadDialog::closeEvent(QCloseEvent* event)
{
    if (mRunning && !confirm(packing() ? tr("Stop packing the folder? Nothing has been sent; Upload packs it again later.")
                                       : tr("Stop the upload? Parts already confirmed are kept; Resume upload continues later."))) {
        event->ignore();
        return;
    }
    if (mRunning) cancelUpload();
    QDialog::closeEvent(event);
}

void R2UploadDialog::reject()
{
    if (mRunning && !confirm(packing() ? tr("Stop packing the folder? Nothing has been sent; Upload packs it again later.")
                                       : tr("Stop the upload? Parts already confirmed are kept; Resume upload continues later."))) return;
    if (mRunning) cancelUpload();
    QDialog::reject();
}
