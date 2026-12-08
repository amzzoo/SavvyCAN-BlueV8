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
inline std::atomic<quint64>& session() { static std::atomic<quint64> s{0}; return s; }
} // namespace detail

// The send session installs its record and removes it at the end (empty sink).
inline void setSink(Sink sink)
{
    QMutexLocker lock(&detail::mutex());
    detail::current() = sink ? std::make_shared<Sink>(std::move(sink)) : nullptr;
    detail::active().store(bool(detail::current()));
    detail::session().fetch_add(1); // a request of one record is never answered in the next
}

inline bool active() { return detail::active().load(std::memory_order_relaxed); }
// Changes whenever a record is installed or removed (issue #4 7522133770).
inline quint64 session() { return detail::session().load(); }

inline QString hexId(quint32 id) { return QStringLiteral("0x") + QString::number(id, 16).toUpper(); }
// A service, PID or response code: always two digits, e.g. 0x0C.
inline QString hexByte(quint8 b) { return QStringLiteral("0x") + QString::number(b, 16).rightJustified(2, QLatin1Char('0')).toUpper(); }

// Vehicle identification is not written to the record (issue #4 7516969432, 7522363555 item 2).
// By content: an OBD-II VIN or engine serial number reply (49 02, 49 0D), a UDS read answer (62)
// or write request (2E) that names DID F190 (VIN), F18C (ECU serial number) or F198 (tester or
// repair shop serial) anywhere, not only first (a read of several DIDs), and a KWP VIN answer
// (5A 90). The check is conservative: it can redact harmless bytes, never the reverse on purpose.
// It recognizes only these forms; it does not promise that no other data identifies a vehicle.
inline bool identifyingDid(quint8 hi, quint8 lo)
{
    return hi == 0xF1 && (lo == 0x90 || lo == 0x8C || lo == 0x98);
}
inline QString identificationIn(const QByteArray& payload)
{
    const auto b = [&](int i) { return payload.size() > i ? quint8(payload[i]) : 0xFFu; };
    if (b(0) == 0x49 && b(1) == 0x02) return QStringLiteral("OBD-II VIN reply (49 02)");
    if (b(0) == 0x49 && b(1) == 0x0D) return QStringLiteral("OBD-II engine serial number reply (49 0D)");
    if (b(0) == 0x5A && b(1) == 0x90) return QStringLiteral("KWP VIN data (5A 90)");
    if (b(0) == 0x62 || b(0) == 0x2E) {
        for (int i = 1; i + 1 < payload.size(); ++i)
            if (identifyingDid(b(i), b(i + 1)))
                return QStringLiteral("UDS identification DID (%1 .. F1 %2)")
                    .arg(QString::number(b(0), 16).toUpper(), QString::number(b(i + 1), 16).toUpper());
    }
    return {};
}

// A request whose answer identifies the vehicle: OBD-II 09 asking PID 02 or 0D, UDS 22 asking an
// identifying DID (any of several), KWP 1A 90. Its answer is redacted whatever it looks like, so a
// truncated or oddly formed answer is covered too.
inline QString identificationAsked(const QByteArray& request)
{
    const auto b = [&](int i) { return request.size() > i ? quint8(request[i]) : 0xFFu; };
    if (b(0) == 0x09)
        for (int i = 1; i < request.size(); ++i)
            if (b(i) == 0x02 || b(i) == 0x0D) return QStringLiteral("answer to an OBD-II identification request (09)");
    if (b(0) == 0x22)
        for (int i = 1; i + 1 < request.size(); i += 2)
            if (identifyingDid(b(i), b(i + 1))) return QStringLiteral("answer to a UDS identification read (22 F1 xx)");
    if (b(0) == 0x1A && b(1) == 0x90) return QStringLiteral("answer to a KWP VIN read (1A 90)");
    return {};
}

inline void redactPayload(QJsonObject& o, const QByteArray& payload, const QString& why, const QString& key)
{
    o.insert(key, QStringLiteral("REDACTED"));
    o.insert(key + QStringLiteral("_redacted"), why);
    o.insert(key + QStringLiteral("_bytes"), payload.size());
}

inline void putPayload(QJsonObject& o, const QByteArray& payload, const QString& key = QStringLiteral("payload"))
{
    const QString what = identificationIn(payload);
    if (what.isEmpty()) { o.insert(key, QString::fromLatin1(payload.toHex(' ')).toUpper()); return; }
    redactPayload(o, payload, what, key);
}

// An answer: kept as hex only when it was matched to this handler's request and neither that
// request nor the answer is about identification. A negative answer (7F, service, code) carries
// no data and is kept. An answer that could not be tied to a request is redacted: whose it is,
// and so what it holds, is not known.
inline void putAnswer(QJsonObject& o, const QByteArray& answer, const QByteArray& request, bool matched)
{
    const QString key = QStringLiteral("payload");
    if (!answer.isEmpty() && quint8(answer[0]) == 0x7F && answer.size() <= 3) { putPayload(o, answer); return; }
    if (!matched) { redactPayload(o, answer, QStringLiteral("not matched to a request of this handler"), key); return; }
    const QString asked = identificationAsked(request);
    if (!asked.isEmpty()) { redactPayload(o, answer, asked, key); return; }
    putPayload(o, answer);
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
