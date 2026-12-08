// BlueV8 issue #2; Claude Code.
#include "pcanruntime.h"
#include "pcanbasicconnection.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonObject>
#include <QMutex>
#include <QtEndian>
#include <cstring>
#include <iterator>
#include <vector>

namespace PcanRuntime {
namespace {
using Readiness::Item;
using Readiness::Level;

QString hex(quint32 value) { return QStringLiteral("0x%1").arg(value, 0, 16); }

QString getText(PCANBasicApi* api, TPCANHandle handle, TPCANParameter parameter, TPCANStatus* result = nullptr)
{
    char buffer[MAX_LENGTH_VERSION_STRING] = {};
    const TPCANStatus status = api->get(handle, parameter, buffer, sizeof(buffer));
    if (result) *result = status;
    if (status != PCAN_ERROR_OK) return {};
    buffer[sizeof(buffer) - 1] = 0;
    return QString::fromLocal8Bit(buffer).simplified();
}

QString installAction()
{
    return QStringLiteral("Install the official PEAK \"Device Driver Setup\" (it installs the PCAN-USB driver and the PCAN-Basic API), then click Recheck: %1 . "
                          "Do not copy DLL files from other computers or folders.").arg(QLatin1String(driverSetupUrl()));
}
}

QStringList requiredExports()
{
    // The six entry points the passive backend resolves.
    return {QStringLiteral("CAN_Initialize"), QStringLiteral("CAN_Uninitialize"), QStringLiteral("CAN_Read"),
            QStringLiteral("CAN_GetStatus"), QStringLiteral("CAN_GetValue"), QStringLiteral("CAN_SetValue")};
}

quint16 peMachine(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return 0;
    }
    const QByteArray dos = file.read(64);
    if (dos.size() < 64 || dos[0] != 'M' || dos[1] != 'Z') {
        if (error) *error = QStringLiteral("not a Windows DLL (no MZ header)");
        return 0;
    }
    const quint32 offset = qFromLittleEndian<quint32>(dos.constData() + 0x3C);
    if (offset > 64 * 1024 * 1024 || !file.seek(offset)) {
        if (error) *error = QStringLiteral("PE header offset out of range");
        return 0;
    }
    const QByteArray pe = file.read(6);
    if (pe.size() < 6 || std::memcmp(pe.constData(), "PE\0\0", 4) != 0) {
        if (error) *error = QStringLiteral("not a Windows DLL (no PE header)");
        return 0;
    }
    return qFromLittleEndian<quint16>(pe.constData() + 4);
}

QString machineName(quint16 machine)
{
    switch (machine) {
    case 0x8664: return QStringLiteral("x64");
    case 0x014c: return QStringLiteral("32-bit x86");
    case 0xAA64: return QStringLiteral("ARM64");
    case 0: return QStringLiteral("not a DLL");
    default: return QStringLiteral("machine %1").arg(hex(machine));
    }
}

QStringList candidatePaths(const QString& applicationDir, const QString& systemDir)
{
    QStringList paths;
    if (!systemDir.isEmpty()) paths << QDir::cleanPath(QDir(systemDir).filePath(QStringLiteral("PCANBasic.dll")));
    if (!applicationDir.isEmpty()) {
        const QString local = QDir::cleanPath(QDir(applicationDir).filePath(QStringLiteral("PCANBasic.dll")));
        if (!paths.contains(local, Qt::CaseInsensitive)) paths << local;
    }
    return paths;
}

bool isPeakSigner(const QString& signer)
{
    // The certificate subject name exactly. PEAK's code-signing certificate reads
    // "PEAK - System Technik GmbH" (seen on the SDK's x64 PCANBasic.dll in Windows CI run
    // 48107407796); the company's usual spelling is accepted too. Nothing that only starts so.
    const QString name = signer.trimmed();
    return name == QLatin1String("PEAK - System Technik GmbH") || name == QLatin1String("PEAK-System Technik GmbH");
}

Problem classifyLoadError(quint32 windowsError)
{
    switch (windowsError) {
    case 2: case 3: return Problem::NotFound;             // ERROR_FILE_NOT_FOUND / ERROR_PATH_NOT_FOUND
    case 126: return Problem::DependencyMissing;          // ERROR_MOD_NOT_FOUND for an existing file
    case 193: case 216: return Problem::WrongArchitecture; // ERROR_BAD_EXE_FORMAT / ERROR_EXE_MACHINE_TYPE_MISMATCH
    default: return Problem::LoadFailed;
    }
}

QString problemText(Problem problem)
{
    switch (problem) {
    case Problem::None: return QStringLiteral("loaded");
    case Problem::NotFound: return QStringLiteral("PCANBasic.dll not found");
    case Problem::WrongArchitecture: return QStringLiteral("wrong architecture (BlueV8 needs the x64 PCANBasic.dll)");
    case Problem::DependencyMissing: return QStringLiteral("PCANBasic.dll found, but a library it depends on is missing");
    case Problem::MissingExports: return QStringLiteral("PCANBasic.dll is missing required functions (wrong or outdated version)");
    case Problem::LoadFailed: return QStringLiteral("PCANBasic.dll could not be loaded");
    case Problem::NotSupported: return QStringLiteral("PCAN-Basic is only available in the Windows x64 build");
    case Problem::Untrusted: return QStringLiteral("PCANBasic.dll is not a verified PEAK-System file and is not used");
    }
    return {};
}

DllReport locate(const QStringList& candidates, const Loader& load, const Verifier& verify)
{
    DllReport report;
    bool haveProblem = false;
    auto record = [&](Problem problem, const QString& path, const QString& what, quint32 error = 0,
                      const QStringList& missing = {}) {
        report.searched << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(path), what);
        if (haveProblem) return;
        haveProblem = true;
        report.problem = problem; report.path = path; report.osError = error;
        report.missingExports = missing; report.detail = what;
    };
    for (const auto& path : candidates) {
        if (!QFileInfo(path).isFile()) {
            report.searched << QStringLiteral("%1: not found").arg(QDir::toNativeSeparators(path));
            continue;
        }
        QString error;
        const quint16 machine = peMachine(path, &error);
        if (machine != 0x8664) {
            record(Problem::WrongArchitecture, path,
                   machine ? QStringLiteral("%1 DLL, x64 required").arg(machineName(machine)) : error);
            continue;
        }
        const Trust trust = verify ? verify(path) : Trust{false, {}, QStringLiteral("no signature check")};
        if (!trust.trusted) {
            record(Problem::Untrusted, path, QStringLiteral("not used: %1").arg(trust.detail));
            continue;
        }
        const LoadAttempt attempt = load(path);
        if (!attempt.loaded) {
            const Problem problem = classifyLoadError(attempt.error);
            record(problem, path, QStringLiteral("%1 (Windows error %2)").arg(problemText(problem)).arg(attempt.error), attempt.error);
            continue;
        }
        if (!attempt.missingExports.isEmpty()) {
            record(Problem::MissingExports, path, QStringLiteral("missing %1").arg(attempt.missingExports.join(", ")), 0,
                   attempt.missingExports);
            continue;
        }
        // The module Windows mapped must be the file that was checked (not one already loaded
        // under the same name from elsewhere).
        if (!attempt.loadedPath.isEmpty() &&
            QDir::cleanPath(attempt.loadedPath).compare(QDir::cleanPath(path), Qt::CaseInsensitive) != 0) {
            record(Problem::Untrusted, path, QStringLiteral("the module loaded is %1, not this verified file")
                                                 .arg(QDir::toNativeSeparators(attempt.loadedPath)));
            continue;
        }
        report.searched << QStringLiteral("%1: x64, signed by %2, loaded, all functions present")
                               .arg(QDir::toNativeSeparators(path), trust.signer);
        report.problem = Problem::None; report.path = path; report.osError = 0;
        report.missingExports.clear(); report.detail.clear();
        report.signer = trust.signer;
        report.loadedPath = attempt.loadedPath.isEmpty() ? QStringLiteral("UNKNOWN") : QDir::toNativeSeparators(attempt.loadedPath);
        report.fileVersion = attempt.fileVersion.isEmpty() ? QStringLiteral("UNKNOWN") : attempt.fileVersion;
        return report;
    }
    if (!haveProblem) {
        report.problem = Problem::NotFound;
        report.path.clear();
        report.detail = QStringLiteral("not found in the application folder or Windows System32");
    }
    return report;
}

#ifdef Q_OS_WIN
} // namespace PcanRuntime
#include <qt_windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <winver.h>
#pragma comment(lib, "version.lib")
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")
namespace PcanRuntime {
namespace {
QString fileVersionOf(const QString& file)
{
    const std::wstring path = QDir::toNativeSeparators(file).toStdWString();
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return {};
    std::vector<char> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info || length < sizeof(*info))
        return {};
    return QStringLiteral("%1.%2.%3.%4").arg(HIWORD(info->dwFileVersionMS)).arg(LOWORD(info->dwFileVersionMS))
        .arg(HIWORD(info->dwFileVersionLS)).arg(LOWORD(info->dwFileVersionLS));
}

QString moduleFile(HMODULE module)
{
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(module, path, DWORD(std::size(path)));
    if (n == 0 || n >= std::size(path)) return {};
    return QDir::fromNativeSeparators(QString::fromWCharArray(path, int(n)));
}

LoadAttempt nativeLoad(const QString& path)
{
    LoadAttempt attempt;
    // No Windows error box for a missing dependency; thread-local, unlike SetErrorMode.
    DWORD previous = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previous);
    // Absolute path; dependencies from the DLL's own folder and the system folders.
    const HMODULE module = LoadLibraryExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), nullptr,
                                          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    attempt.error = module ? 0 : GetLastError();
    SetThreadErrorMode(previous, nullptr);
    if (!module) return attempt;
    attempt.loaded = true;
    attempt.loadedPath = moduleFile(module); // what Windows actually mapped
    attempt.fileVersion = fileVersionOf(attempt.loadedPath.isEmpty() ? path : attempt.loadedPath);
    for (const auto& name : requiredExports())
        if (!GetProcAddress(module, name.toLatin1().constData())) attempt.missingExports << name;
    // Kept loaded for the process: the connection's adapter loads the same file and
    // nothing unloads it underneath a running capture.
    return attempt;
}

// Issue #4 7522363555 item 7: Authenticode, checked offline (no revocation lookup, so a computer
// without internet still works), and the signer's name must be PEAK-System's.
Trust nativeVerify(const QString& path)
{
    Trust trust;
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = file.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &fileInfo;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    if (status == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR* signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        if (signer && signer->csCertChain && signer->pasCertChain && signer->pasCertChain[0].pCert) {
            wchar_t name[256] = {};
            const DWORD n = CertGetNameStringW(signer->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr,
                                               name, DWORD(std::size(name)));
            if (n > 1) trust.signer = QString::fromWCharArray(name);
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    if (status != ERROR_SUCCESS) {
        trust.detail = QStringLiteral("no valid Authenticode signature (WinVerifyTrust 0x%1)").arg(quint32(status), 8, 16, QLatin1Char('0'));
        return trust;
    }
    trust.trusted = isPeakSigner(trust.signer);
    trust.detail = trust.trusted ? QStringLiteral("signed by %1").arg(trust.signer)
                                 : QStringLiteral("signed by \"%1\", not PEAK-System").arg(trust.signer.isEmpty() ? QStringLiteral("UNKNOWN") : trust.signer);
    return trust;
}
}
#endif

DllReport dll(bool refresh)
{
#ifdef Q_OS_WIN
    static QMutex mutex;
    static bool searched = false;
    static DllReport cached;
    QMutexLocker lock(&mutex);
    if (searched && (cached.problem == Problem::None || !refresh)) return cached;
    wchar_t system[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    const QString systemDir = length && length < MAX_PATH ? QString::fromWCharArray(system, int(length)) : QString();
    cached = locate(candidatePaths(QCoreApplication::applicationDirPath(), systemDir), nativeLoad, nativeVerify);
    searched = true;
    return cached;
#else
    Q_UNUSED(refresh);
    DllReport report;
    report.problem = Problem::NotSupported;
    report.detail = problemText(Problem::NotSupported);
    return report;
#endif
}

QString describe(const DllReport& report)
{
    QString text = report.problem == Problem::None
        ? QStringLiteral("PCANBasic.dll loaded from %1").arg(QDir::toNativeSeparators(report.path))
        : problemText(report.problem);
    if (report.problem != Problem::None && !report.path.isEmpty())
        text += QStringLiteral(" (%1)").arg(QDir::toNativeSeparators(report.path));
    if (!report.searched.isEmpty() && report.problem != Problem::None)
        text += QStringLiteral(". Searched: %1").arg(report.searched.join(QStringLiteral("; ")));
    return text;
}


QJsonObject identity(PCANBasicApi* api, quint16 channel)
{
    QJsonObject o;
    const auto text = [api](TPCANHandle handle, TPCANParameter parameter) -> QJsonValue {
        TPCANStatus status = PCAN_ERROR_OK;
        const QString value = api ? getText(api, handle, parameter, &status) : QString();
        if (!value.isEmpty()) return value;
        return api ? QStringLiteral("UNKNOWN (status %1)").arg(hex(status)) : QStringLiteral("UNKNOWN");
    };
    const auto number = [api](TPCANHandle handle, TPCANParameter parameter) -> QJsonValue {
        DWORD value = 0;
        const TPCANStatus status = api ? api->get(handle, parameter, &value, sizeof(value)) : PCAN_ERROR_UNKNOWN;
        if (status == PCAN_ERROR_OK) return qint64(value);
        return api ? QStringLiteral("UNKNOWN (status %1)").arg(hex(status)) : QStringLiteral("UNKNOWN");
    };
    o.insert("api_version", text(PCAN_NONEBUS, PCAN_API_VERSION));
    o.insert("channel_version", text(channel, PCAN_CHANNEL_VERSION)); // driver/channel version string
    o.insert("hardware_name", text(channel, PCAN_HARDWARE_NAME));
    o.insert("firmware_version", text(channel, PCAN_FIRMWARE_VERSION));
    o.insert("device_part_number", text(channel, PCAN_DEVICE_PART_NUMBER));
    o.insert("device_guid", text(channel, PCAN_DEVICE_GUID));
    o.insert("device_id", number(channel, PCAN_DEVICE_ID));
    o.insert("controller_number", number(channel, PCAN_CONTROLLER_NUMBER));
    // Issue #4 7522363555 item 7: the library this process verified and loaded (dll()), not a
    // lookup by module name, which could name another file.
    const DllReport loaded = dll();
    const bool verified = loaded.problem == Problem::None;
    o.insert("dll_path", verified ? loaded.loadedPath : QStringLiteral("UNKNOWN"));
    o.insert("dll_file_version", verified ? loaded.fileVersion : QStringLiteral("UNKNOWN"));
    o.insert("dll_signer", verified ? loaded.signer : QStringLiteral("UNKNOWN"));
    o.insert("read_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    return o;
}

QList<Item> probe(PCANBasicApi* api, const DllReport& dll)
{
    Item runtime{QStringLiteral("pcan_runtime"), QStringLiteral("PCAN-Basic runtime (PCANBasic.dll)")};
    Item driver{QStringLiteral("pcan_driver"), QStringLiteral("PEAK device driver")};
    Item device{QStringLiteral("pcan_device"), QStringLiteral("PCAN-USB adapter (PCAN_USBBUS1)")};
    const QString notChecked = QStringLiteral("Not checked: the PCAN-Basic runtime is not available");

    if (dll.problem != Problem::None || !api || !api->available()) {
        runtime.level = dll.problem == Problem::NotSupported ? Level::NotApplicable : Level::ActionRequired;
        runtime.detail = dll.problem != Problem::None ? describe(dll)
                       : api ? api->loadError() : QStringLiteral("No PCAN-Basic adapter");
        if (runtime.level == Level::ActionRequired) {
            runtime.action = installAction();
            if (dll.problem == Problem::WrongArchitecture && !dll.path.isEmpty())
                runtime.action = QStringLiteral("The file %1 is not the x64 library. Remove that copy, then ")
                                     .arg(QDir::toNativeSeparators(dll.path)) + runtime.action;
        }
        driver.level = device.level = runtime.level == Level::NotApplicable ? Level::NotApplicable : Level::Unknown;
        driver.detail = device.detail = notChecked;
        return {runtime, driver, device};
    }

    TPCANStatus status = PCAN_ERROR_OK;
    const QString apiVersion = getText(api, PCAN_NONEBUS, PCAN_API_VERSION, &status);
    runtime.level = Level::Ok;
    runtime.detail = describe(dll) + QStringLiteral("; API version %1")
        .arg(apiVersion.isEmpty() ? QStringLiteral("UNKNOWN (status %1)").arg(hex(status)) : apiVersion);

    DWORD count = 0;
    const TPCANStatus countStatus = api->get(PCAN_NONEBUS, PCAN_ATTACHED_CHANNELS_COUNT, &count, sizeof(count));
    DWORD condition = PCAN_CHANNEL_UNAVAILABLE;
    const TPCANStatus conditionStatus = api->get(PCAN_USBBUS1, PCAN_CHANNEL_CONDITION, &condition, sizeof(condition));
    TPCANStatus versionStatus = PCAN_ERROR_OK;
    const QString channelVersion = getText(api, PCAN_USBBUS1, PCAN_CHANNEL_VERSION, &versionStatus);

    const bool noDriver = countStatus == PCAN_ERROR_NODRIVER || conditionStatus == PCAN_ERROR_NODRIVER;
    if (noDriver) {
        driver.level = Level::ActionRequired;
        driver.detail = QStringLiteral("PCAN-Basic reports that the PEAK driver is not loaded (status %1)").arg(hex(PCAN_ERROR_NODRIVER));
        driver.action = installAction();
        device.level = Level::Unknown;
        device.detail = QStringLiteral("Not checked: no PEAK driver");
        return {runtime, driver, device};
    }

    QString attached;
    if (countStatus == PCAN_ERROR_OK) {
        attached = QStringLiteral("%1 PCAN channel(s) attached").arg(count);
        if (count > 0 && count <= 64) {
            std::vector<TPCANChannelInformation> channels(count);
            if (api->get(PCAN_NONEBUS, PCAN_ATTACHED_CHANNELS, channels.data(), DWORD(channels.size() * sizeof(TPCANChannelInformation))) == PCAN_ERROR_OK) {
                QStringList names;
                for (const auto& channel : channels) {
                    char name[MAX_LENGTH_HARDWARE_NAME] = {};
                    std::memcpy(name, channel.device_name, sizeof(name) - 1);
                    names << QStringLiteral("%1 (handle %2, device id %3)").arg(QString::fromLocal8Bit(name).simplified(),
                                                                                hex(channel.channel_handle)).arg(channel.device_id);
                }
                attached += QStringLiteral(": ") + names.join(QStringLiteral(", "));
            }
        }
    } else {
        attached = QStringLiteral("attached channel count not available (status %1)").arg(hex(countStatus));
    }
    const QString version = channelVersion.isEmpty()
        ? QStringLiteral("driver/channel version UNKNOWN (status %1)").arg(hex(versionStatus))
        : QStringLiteral("driver/channel version: %1").arg(channelVersion);
    driver.level = countStatus == PCAN_ERROR_OK || conditionStatus == PCAN_ERROR_OK ? Level::Ok : Level::Unknown;
    driver.detail = QStringLiteral("%1; %2").arg(attached, version);

    if (conditionStatus != PCAN_ERROR_OK) {
        device.level = Level::Unknown;
        device.detail = QStringLiteral("Channel condition could not be read (status %1)").arg(hex(conditionStatus));
    } else if (condition == PCAN_CHANNEL_AVAILABLE) {
        device.level = Level::Ok;
        device.detail = QStringLiteral("Detected and free");
    } else if (condition == PCAN_CHANNEL_OCCUPIED || condition == PCAN_CHANNEL_PCANVIEW) {
        device.level = Level::Warning;
        device.detail = condition == PCAN_CHANNEL_PCANVIEW ? QStringLiteral("In use by PCAN-View")
                                                           : QStringLiteral("In use by another application");
        device.action = QStringLiteral("Close PCAN-View or any other program using the adapter, then click Recheck.");
    } else {
        device.level = Level::Warning;
        device.detail = QStringLiteral("Not detected (condition %1)").arg(hex(condition));
        device.action = QStringLiteral("Plug in the PCAN-USB adapter (wait until Windows has finished installing it), then click Recheck. "
                                       "The connection can be saved now; capture cannot start until the adapter is detected.");
    }
    return {runtime, driver, device};
}

#ifdef BLUEV8_PCAN_TEST_HOOKS
namespace {
// check() runs on the readiness panel's background threads while a test may replace the override
// on the GUI thread: the std::function is only read or written under this lock (an unlocked
// assignment during a copy corrupted the heap on Windows, exit code 0xc0000374).
QMutex& checkOverrideMutex()
{
    static QMutex mutex;
    return mutex;
}
std::function<QList<Item>(bool)>& checkOverride()
{
    static std::function<QList<Item>(bool)> override;
    return override;
}
}
void setCheckForTest(std::function<QList<Item>(bool)> check)
{
    QMutexLocker lock(&checkOverrideMutex());
    checkOverride() = std::move(check);
}
#endif

QList<Item> check(bool refresh)
{
#ifdef BLUEV8_PCAN_TEST_HOOKS
    std::function<QList<Item>(bool)> override;
    {
        QMutexLocker lock(&checkOverrideMutex());
        override = checkOverride();
    }
    if (override) return override(refresh);
#endif
    const DllReport report = dll(refresh);
    const auto api = report.problem == Problem::None ? nativeApi() : nullptr;
    return probe(api.get(), report);
}

bool blocksStart(const Item& item)
{
    if (item.level == Level::ActionRequired) return true;
    // Start itself refuses a channel that is not available; refuse before a session folder is made.
    return item.key == QLatin1String("pcan_device") && item.level == Level::Warning;
}
}
