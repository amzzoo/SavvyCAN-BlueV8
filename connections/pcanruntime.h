// BlueV8 issue #2; Claude Code. Read-only discovery of the PEAK PCAN-Basic runtime and a
// preflight of driver/device state. Never calls CAN_Initialize, CAN_Write or CAN_SetValue.
#ifndef PCANRUNTIME_H
#define PCANRUNTIME_H
#include "systemreadiness.h"
#include <QJsonObject>
#include <QStringList>
#include <functional>
#include <memory>

class PCANBasicApi;

namespace PcanRuntime {
// Untrusted (issue #4 7522363555 item 7): not signed by PEAK-System, or the module Windows mapped
// is not the file that was checked. Such a file is never used.
enum class Problem { None, NotFound, WrongArchitecture, DependencyMissing, MissingExports, LoadFailed, NotSupported, Untrusted };

struct DllReport {
    Problem problem = Problem::NotFound;
    QString path;           // loaded library, or the candidate the problem refers to
    QStringList searched;   // every candidate and what was found there
    QStringList missingExports;
    quint32 osError = 0;    // Windows error of LoadLibraryExW, 0 if none
    QString detail;
    // Of the library in use (problem None): who signed it, the path of the module Windows actually
    // mapped and its file version; "UNKNOWN" when it could not be read.
    QString signer, loadedPath, fileVersion;
};

// PEAK Device Driver Setup installs the x64 PCANBasic.dll in Windows\System32 and
// can also install the PCAN-Basic API: https://www.peak-system.com/quick/DrvSetup
inline const char* driverSetupUrl() { return "https://www.peak-system.com/quick/DrvSetup"; }

QStringList requiredExports();
// PE "Machine" field: 0x8664 x64, 0x014c x86, 0xAA64 ARM64; 0 when not a PE image.
quint16 peMachine(const QString& path, QString* error = nullptr);
QString machineName(quint16 machine);
// Search order (issue #4 7522363555 item 7): the System32 copy installed by PEAK Device Driver
// Setup first, then a copy beside SavvyCAN.exe. Absolute paths only: no PATH or current-directory
// search. Either is used only when it is signed by PEAK-System (Verifier below).
QStringList candidatePaths(const QString& applicationDir, const QString& systemDir);
Problem classifyLoadError(quint32 windowsError);
QString problemText(Problem problem);

struct LoadAttempt {
    bool loaded = false; quint32 error = 0; QStringList missingExports;
    QString loadedPath;  // the module Windows mapped (empty: not known)
    QString fileVersion; // its file version (empty: not known)
};
using Loader = std::function<LoadAttempt(const QString& path)>;
// Checked before a file is loaded: signed, the signature valid, the signer PEAK-System.
struct Trust { bool trusted = false; QString signer; QString detail; };
using Verifier = std::function<Trust(const QString& path)>;
// The signer name PEAK-System's own files carry ("PEAK-System Technik GmbH").
bool isPeakSigner(const QString& signer);
// First candidate that is an x64 image, is trusted, loads as that very file and has every
// export. With none, the report describes the first existing candidate's problem (or NotFound).
// An untrusted file is never loaded.
DllReport locate(const QStringList& candidates, const Loader& load, const Verifier& verify);

// Process-wide result on Windows. A failed result is searched again when refresh is
// true (e.g. after the user installed the driver); a successful one is kept.
DllReport dll(bool refresh = false);
QString describe(const DllReport& report);

// Native adapter used by PCANBasicConnection (Windows); nullptr elsewhere.
std::shared_ptr<PCANBasicApi> nativeApi();

// Issue #2 session metadata: what the SDK reports about itself and the adapter, read once after
// CAN_Initialize (GetValue only). Every value that cannot be read is "UNKNOWN" with its status.
// Also the path and file version of the PCANBasic.dll actually loaded in this process (Windows).
QJsonObject identity(PCANBasicApi* api, quint16 channel); // channel: a TPCANHandle

// GetValue only: API version, driver response, attached channels, channel condition.
// Items: pcan_runtime, pcan_driver, pcan_device.
QList<Readiness::Item> probe(PCANBasicApi* api, const DllReport& dll);
// The PCAN items that must not be Action required / device-not-ready before Start.
bool blocksStart(const Readiness::Item& item);

// dll(refresh) + nativeApi() + probe(): the one entry point the GUI uses. Thread-safe;
// runs on a background thread so a slow driver never blocks the GUI.
QList<Readiness::Item> check(bool refresh);
#ifdef BLUEV8_PCAN_TEST_HOOKS
void setCheckForTest(std::function<QList<Readiness::Item>(bool refresh)> check);
#endif
}
#endif
