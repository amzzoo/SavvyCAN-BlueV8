#pragma once
// Issue #4 7516969432: what the diagnostic handlers (ISO-TP, OBD-II, UDS) tell the running send
// session's diagnostics record (connections/diagnosticslog.h). Header only, so every target that
// builds a handler needs nothing more. Without a running send session note() does nothing; with
// one it hands the entry over without waiting (the record is bounded and written off this thread).
#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QMutex>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

namespace DiagnosticNotes {

using Sink = std::function<void(QJsonObject)>;

namespace detail {
inline QMutex& mutex() { static QMutex m; return m; }
inline std::shared_ptr<Sink>& current() { static std::shared_ptr<Sink> s; return s; }
inline std::atomic<bool>& active() { static std::atomic<bool> a{false}; return a; }
} // namespace detail

// The send session installs its record and removes it at the end (empty sink).
inline void setSink(Sink sink)
{
    QMutexLocker lock(&detail::mutex());
    detail::current() = sink ? std::make_shared<Sink>(std::move(sink)) : nullptr;
    detail::active().store(bool(detail::current()));
}

inline bool active() { return detail::active().load(std::memory_order_relaxed); }

inline QString hexId(quint32 id) { return QStringLiteral("0x") + QString::number(id, 16).toUpper(); }
// A service, PID or response code: always two digits, e.g. 0x0C.
inline QString hexByte(quint8 b) { return QStringLiteral("0x") + QString::number(b, 16).rightJustified(2, QLatin1Char('0')).toUpper(); }

// Vehicle identification is not written to the record: an OBD-II VIN reply (49 02) and a UDS read
// of DID F190 (VIN, 62 F1 90) or F18C (ECU serial number, 62 F1 8C) keep only their length.
// Everything else is kept as hex.
inline QString identificationIn(const QByteArray& payload)
{
    const auto b = [&](int i) { return payload.size() > i ? quint8(payload[i]) : 0xFFu; };
    if (b(0) == 0x49 && b(1) == 0x02) return QStringLiteral("OBD-II VIN reply (49 02)");
    if (b(0) == 0x62 && b(1) == 0xF1 && b(2) == 0x90) return QStringLiteral("UDS VIN data (62 F1 90)");
    if (b(0) == 0x62 && b(1) == 0xF1 && b(2) == 0x8C) return QStringLiteral("UDS ECU serial number (62 F1 8C)");
    return {};
}

inline void putPayload(QJsonObject& o, const QByteArray& payload, const QString& key = QStringLiteral("payload"))
{
    const QString what = identificationIn(payload);
    if (what.isEmpty()) { o.insert(key, QString::fromLatin1(payload.toHex(' ')).toUpper()); return; }
    o.insert(key, QStringLiteral("REDACTED"));
    o.insert(key + QStringLiteral("_redacted"), what);
    o.insert(key + QStringLiteral("_bytes"), payload.size());
}

// One entry: source ("isotp", "obd2", "uds"), event (request, transmit, response, result, negative,
// timeout, not_sent) and its fields. Time is added here, when it happened.
inline void note(const QString& source, const QString& event, QJsonObject fields)
{
    if (!active()) return;
    std::shared_ptr<Sink> sink;
    { QMutexLocker lock(&detail::mutex()); sink = detail::current(); }
    if (!sink) return;
    fields.insert(QStringLiteral("utc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    fields.insert(QStringLiteral("source"), source);
    fields.insert(QStringLiteral("event"), event);
    (*sink)(std::move(fields));
}

} // namespace DiagnosticNotes
