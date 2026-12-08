#include "afm/afmframefilter.h"

#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>
#include <cmath>

namespace {

constexpr quint32 MaxExtendedId = 0x1FFFFFFF, MaxStandardId = 0x7FF;
constexpr int MaxLength = 8;

bool isNumber(const QVariant &v)
{
    switch (v.metaType().id()) {
    case QMetaType::Int: case QMetaType::UInt: case QMetaType::LongLong: case QMetaType::ULongLong:
    case QMetaType::Double: case QMetaType::Float:
        return true;
    default:
        return false;
    }
}
bool isString(const QVariant &v) { return v.metaType().id() == QMetaType::QString; }
bool isMap(const QVariant &v) { return v.metaType().id() == QMetaType::QVariantMap; }
bool isList(const QVariant &v) { return v.metaType().id() == QMetaType::QVariantList; }

QString shown(const QVariant &v)
{
    if (isString(v)) return QLatin1Char('"') + v.toString().left(40) + QLatin1Char('"');
    if (isNumber(v)) return QString::number(v.toDouble(), 'g', 12);
    if (isMap(v)) return QStringLiteral("an object");
    if (isList(v)) return QStringLiteral("a list");
    if (v.metaType().id() == QMetaType::Bool) return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.metaType().id() == QMetaType::Nullptr) return QStringLiteral("null");
    if (!v.isValid()) return QStringLiteral("nothing");
    return QStringLiteral("a value of another type");
}

QString hex(quint32 v) { return QStringLiteral("0x%1").arg(v, 0, 16); }

// A whole number in 0..maximum: a JavaScript number, or a string ("0x"-prefixed hex when
// hexString, decimal digits otherwise).
bool whole(const QVariant &v, quint32 maximum, bool hexString, quint32 *out, QString *error, const QString &what)
{
    if (isNumber(v)) {
        const double d = v.toDouble();
        if (!std::isfinite(d) || d < 0 || d > double(maximum) || d != std::floor(d)) {
            *error = QStringLiteral("%1 %2 is not a whole number from 0 to %3").arg(what, shown(v), QString::number(maximum));
            return false;
        }
        *out = quint32(d);
        return true;
    }
    if (isString(v)) {
        const QString s = v.toString().trimmed();
        bool ok = false;
        quint64 n = 0;
        if (hexString) {
            if (s.size() > 2 && (s.startsWith(QLatin1String("0x")) || s.startsWith(QLatin1String("0X"))) && s.size() <= 10) {
                const QStringView digits = QStringView(s).mid(2);
                ok = std::all_of(digits.begin(), digits.end(), [](QChar c) { return c.isDigit() || (c.toLower() >= u'a' && c.toLower() <= u'f'); });
                if (ok) n = digits.toULongLong(&ok, 16);
            }
        } else if (!s.isEmpty() && s.size() <= 10 && std::all_of(s.begin(), s.end(), [](QChar c) { return c.isDigit(); })) {
            n = s.toULongLong(&ok, 10);
        }
        if (ok && n <= maximum) {
            *out = quint32(n);
            return true;
        }
        *error = hexString ? QStringLiteral("%1 %2 is not a 0x-prefixed hex number from 0x0 to %3").arg(what, shown(v), hex(maximum))
                           : QStringLiteral("%1 %2 is not a number from 0 to %3").arg(what, shown(v), QString::number(maximum));
        return false;
    }
    *error = QStringLiteral("%1 must be a number, not %2").arg(what, shown(v));
    return false;
}

bool onlyKeys(const QVariantMap &map, const QStringList &keys, const QString &what, QString *error)
{
    for (auto it = map.cbegin(); it != map.cend(); ++it)
        if (!keys.contains(it.key())) {
            *error = QStringLiteral("%1: unknown key \"%2\" (allowed: %3)").arg(what, it.key().left(40), keys.join(QStringLiteral(", ")));
            return false;
        }
    for (const QString &key : keys)
        if (!map.contains(key)) {
            *error = QStringLiteral("%1 needs keys %2").arg(what, keys.join(QStringLiteral(" and ")));
            return false;
        }
    return true;
}

// A string ID item with x, X or ? after its first two characters ("0x"); not a range.
bool isWildcard(const QString &s)
{
    return s.size() > 2 && !s.contains(QLatin1Char('-')) && std::any_of(s.begin() + 2, s.end(), [](QChar c) { return c == u'x' || c == u'X' || c == u'?'; });
}

// "a-b" with both ends parsed by whole(); false (no error) when s has no '-' after its first char.
bool splitRange(const QString &s, QString *from, QString *to)
{
    const int dash = s.indexOf(QLatin1Char('-'), 1);
    if (dash < 0) return false;
    *from = s.left(dash).trimmed();
    *to = s.mid(dash + 1).trimmed();
    return true;
}

} // namespace

bool AfmFrameFilter::Rule::matches(quint32 id, bool extended, int length) const
{
    if (type && (type == 29) != extended) return false;
    if (length < 0 || length > MaxLength || !(lengths & (1u << length))) return false;
    if (anyId) return true;
    if (std::binary_search(exact.begin(), exact.end(), id)) return true;
    for (const auto &r : ranges)
        if (id >= r.first && id <= r.second) return true;
    for (const auto &m : masks)
        if ((id & m.second) == m.first) return true;
    return false;
}

bool AfmFrameFilter::parse(const QVariant &value, AfmFrameFilter *out, QString *error)
{
    QString why;
    auto fail = [&](const QString &text) {
        if (error) *error = QStringLiteral("onFrameFilter: ") + text;
        return false;
    };
    AfmFrameFilter filter;
    if (!value.isValid()) { // not declared: every frame, as before
        *out = filter;
        return true;
    }
    if (!isMap(value)) return fail(QStringLiteral("must be an object {mode, rules}, not ") + shown(value));
    const QVariantMap top = value.toMap();
    for (auto it = top.cbegin(); it != top.cend(); ++it)
        if (it.key() != QLatin1String("mode") && it.key() != QLatin1String("rules"))
            return fail(QStringLiteral("unknown key \"%1\" (allowed: mode, rules)").arg(it.key().left(40)));
    if (!top.contains(QStringLiteral("mode"))) return fail(QStringLiteral("mode is missing (\"ALL\", \"INCLUDE\" or \"EXCLUDE\")"));
    const QString mode = top.value(QStringLiteral("mode")).toString();
    if (!isString(top.value(QStringLiteral("mode"))) || (mode != QLatin1String("ALL") && mode != QLatin1String("INCLUDE") && mode != QLatin1String("EXCLUDE")))
        return fail(QStringLiteral("mode must be \"ALL\", \"INCLUDE\" or \"EXCLUDE\", not ") + shown(top.value(QStringLiteral("mode"))));
    const bool hasRules = top.contains(QStringLiteral("rules"));
    const QVariant rulesValue = top.value(QStringLiteral("rules"));
    if (hasRules && !isList(rulesValue)) return fail(QStringLiteral("rules must be a list, not ") + shown(rulesValue));
    const QVariantList rules = rulesValue.toList();
    if (mode == QLatin1String("ALL")) {
        if (!rules.isEmpty()) return fail(QStringLiteral("mode \"ALL\" takes no rules"));
        *out = filter;
        return true;
    }
    if (rules.isEmpty()) return fail(QStringLiteral("mode \"%1\" needs at least one rule").arg(mode));
    if (rules.size() > MaxRules) return fail(QStringLiteral("more than %1 rules").arg(MaxRules));
    filter.mMode = mode == QLatin1String("INCLUDE") ? Mode::Include : Mode::Exclude;
    int items = 0;
    QStringList described;
    for (int r = 0; r < rules.size(); ++r) {
        const QString where = QStringLiteral("rule %1").arg(r + 1);
        if (!isMap(rules[r])) return fail(where + QStringLiteral(" must be an object {id, type, dlc}, not ") + shown(rules[r]));
        const QVariantMap map = rules[r].toMap();
        if (map.isEmpty()) return fail(where + QStringLiteral(" is empty (give id, type and/or dlc)"));
        for (auto it = map.cbegin(); it != map.cend(); ++it)
            if (it.key() != QLatin1String("id") && it.key() != QLatin1String("type") && it.key() != QLatin1String("dlc"))
                return fail(where + QStringLiteral(": unknown key \"%1\" (allowed: id, type, dlc)").arg(it.key().left(40)));
        Rule rule;
        QStringList parts;
        if (map.contains(QStringLiteral("type"))) {
            const QVariant t = map.value(QStringLiteral("type"));
            quint32 bits = 0;
            if (!whole(t, 64, false, &bits, &why, where + QStringLiteral(" type")) || (bits != 11 && bits != 29))
                return fail(where + QStringLiteral(" type must be 11 or 29, not ") + shown(t));
            rule.type = int(bits);
        }
        if (map.contains(QStringLiteral("id"))) {
            const QVariant idValue = map.value(QStringLiteral("id"));
            const QVariantList list = isList(idValue) ? idValue.toList() : QVariantList{idValue};
            if (list.isEmpty()) return fail(where + QStringLiteral(" id list is empty"));
            rule.anyId = false;
            QStringList shownIds;
            for (const QVariant &item : list) {
                if (++items > MaxItems) return fail(QStringLiteral("more than %1 id/dlc items").arg(MaxItems));
                const QString what = where + QStringLiteral(" id");
                quint32 lowest = 0; // the smallest ID the item can match, for the 11-bit check
                if (isMap(item)) {
                    const QVariantMap m = item.toMap();
                    if (m.contains(QStringLiteral("mask"))) {
                        quint32 v = 0, mask = 0;
                        if (!onlyKeys(m, {QStringLiteral("value"), QStringLiteral("mask")}, what, &why)
                            || !whole(m.value(QStringLiteral("value")), MaxExtendedId, true, &v, &why, what + QStringLiteral(" value"))
                            || !whole(m.value(QStringLiteral("mask")), MaxExtendedId, true, &mask, &why, what + QStringLiteral(" mask")))
                            return fail(why);
                        if (v & ~mask) return fail(QStringLiteral("%1 value %2 has bits outside mask %3").arg(what, hex(v), hex(mask)));
                        rule.masks.push_back({v, mask});
                        lowest = v;
                        shownIds << hex(v) + QLatin1Char('/') + hex(mask);
                    } else {
                        quint32 from = 0, to = 0;
                        if (!onlyKeys(m, {QStringLiteral("from"), QStringLiteral("to")}, what, &why)
                            || !whole(m.value(QStringLiteral("from")), MaxExtendedId, true, &from, &why, what + QStringLiteral(" from"))
                            || !whole(m.value(QStringLiteral("to")), MaxExtendedId, true, &to, &why, what + QStringLiteral(" to")))
                            return fail(why);
                        if (from > to) return fail(QStringLiteral("%1 range %2-%3 is reversed").arg(what, hex(from), hex(to)));
                        rule.ranges.push_back({from, to});
                        lowest = from;
                        shownIds << hex(from) + QLatin1Char('-') + hex(to);
                    }
                } else if (isString(item) && isWildcard(item.toString().trimmed())) {
                    // hex wildcard: each x, X or ? is any nibble
                    const QString s = item.toString().trimmed();
                    const QStringView digits = QStringView(s).mid(2);
                    if (!(s.startsWith(QLatin1String("0x")) || s.startsWith(QLatin1String("0X"))) || digits.size() > 8)
                        return fail(QStringLiteral("%1 wildcard %2 must be 0x and up to 8 hex digits or x/?").arg(what, shown(item)));
                    quint64 v = 0, mask = 0;
                    for (const QChar c : digits) {
                        v <<= 4;
                        mask <<= 4;
                        if (c == u'x' || c == u'X' || c == u'?') continue;
                        bool ok = false;
                        const uint nibble = QString(c).toUInt(&ok, 16);
                        if (!ok) return fail(QStringLiteral("%1 wildcard %2 has a character that is not hex, x or ?").arg(what, shown(item)));
                        v |= nibble;
                        mask |= 0xF;
                    }
                    // digits not written above the pattern are zero, as in 0x7Ex = 0x7E0..0x7EF
                    mask |= ~((quint64(1) << (4 * digits.size())) - 1);
                    mask &= MaxExtendedId;
                    if (v > MaxExtendedId) return fail(QStringLiteral("%1 wildcard %2 is over 29 bits").arg(what, shown(item)));
                    rule.masks.push_back({quint32(v), quint32(mask)});
                    lowest = quint32(v);
                    shownIds << hex(quint32(v)) + QLatin1Char('/') + hex(quint32(mask));
                } else if (QString a, b; isString(item) && splitRange(item.toString().trimmed(), &a, &b)) {
                    quint32 from = 0, to = 0;
                    if (!whole(a, MaxExtendedId, true, &from, &why, what + QStringLiteral(" range start"))
                        || !whole(b, MaxExtendedId, true, &to, &why, what + QStringLiteral(" range end")))
                        return fail(why);
                    if (from > to) return fail(QStringLiteral("%1 range %2-%3 is reversed").arg(what, hex(from), hex(to)));
                    rule.ranges.push_back({from, to});
                    lowest = from;
                    shownIds << hex(from) + QLatin1Char('-') + hex(to);
                } else {
                    quint32 id = 0;
                    if (!whole(item, MaxExtendedId, true, &id, &why, what)) return fail(why);
                    rule.exact.push_back(id);
                    lowest = id;
                    shownIds << hex(id);
                }
                if (rule.type == 11 && lowest > MaxStandardId)
                    return fail(QStringLiteral("%1 %2 can never be an 11-bit ID (type 11)").arg(what, shown(item)));
            }
            std::sort(rule.exact.begin(), rule.exact.end());
            rule.exact.erase(std::unique(rule.exact.begin(), rule.exact.end()), rule.exact.end());
            parts << QStringLiteral("id ") + shownIds.join(QStringLiteral(", "));
        }
        if (rule.type) parts << QStringLiteral("type %1").arg(rule.type);
        if (map.contains(QStringLiteral("dlc"))) {
            const QVariant dlcValue = map.value(QStringLiteral("dlc"));
            const QVariantList list = isList(dlcValue) ? dlcValue.toList() : QVariantList{dlcValue};
            if (list.isEmpty()) return fail(where + QStringLiteral(" dlc list is empty"));
            rule.lengths = 0;
            QStringList shownLengths;
            for (const QVariant &item : list) {
                if (++items > MaxItems) return fail(QStringLiteral("more than %1 id/dlc items").arg(MaxItems));
                const QString what = where + QStringLiteral(" dlc");
                quint32 from = 0, to = 0;
                QString a, b;
                if (isMap(item)) {
                    const QVariantMap m = item.toMap();
                    if (!onlyKeys(m, {QStringLiteral("from"), QStringLiteral("to")}, what, &why)
                        || !whole(m.value(QStringLiteral("from")), MaxLength, false, &from, &why, what + QStringLiteral(" from"))
                        || !whole(m.value(QStringLiteral("to")), MaxLength, false, &to, &why, what + QStringLiteral(" to")))
                        return fail(why);
                } else if (isString(item) && splitRange(item.toString().trimmed(), &a, &b)) {
                    if (!whole(a, MaxLength, false, &from, &why, what + QStringLiteral(" range start"))
                        || !whole(b, MaxLength, false, &to, &why, what + QStringLiteral(" range end")))
                        return fail(why);
                } else {
                    if (!whole(item, MaxLength, false, &from, &why, what)) return fail(why);
                    to = from;
                }
                if (from > to) return fail(QStringLiteral("%1 range %2-%3 is reversed").arg(what).arg(from).arg(to));
                for (quint32 n = from; n <= to; ++n) rule.lengths |= quint16(1u << n);
                shownLengths << (from == to ? QString::number(from) : QStringLiteral("%1-%2").arg(from).arg(to));
            }
            parts << QStringLiteral("dlc ") + shownLengths.join(QStringLiteral(", "));
        }
        filter.mRules.push_back(std::move(rule));
        described << QLatin1Char('[') + parts.join(QStringLiteral(" & ")) + QLatin1Char(']');
    }
    QString text = mode + QLatin1Char(' ') + described.join(QStringLiteral(" | "));
    if (text.size() > 1000) text = text.left(999) + QChar(0x2026);
    filter.mDescription = text;
    *out = std::move(filter);
    return true;
}
