#ifndef AFMFRAMEFILTER_H
#define AFMFRAMEFILTER_H

#include <QString>
#include <QVariant>
#include <utility>
#include <vector>

// Optional onFrame input prefilter of an AFM logic (issue #4 7516969432 item 2).
//
// The logic declares it in its own script, so the package signature covers it:
//   var onFrameFilter = {mode: "INCLUDE", rules: [{id: "0x100-0x1FF", type: 11, dlc: 8},
//                                                  {id: ["0x7E8", "0x18DAF1xx"]}]};
// No onFrameFilter (or mode "ALL") gives onFrame every frame, as before.
// - mode: "ALL", "INCLUDE" (only frames some rule matches) or "EXCLUDE" (all but those).
// - rules: 1..MaxRules objects. Within a rule every field given must match (AND); a frame
//   matches the filter when any rule matches (OR). A rule has at least one field:
//   - id:   one item or a list of items; an item is a number, "0x7E8" (exact, hex needs 0x),
//           "0x100-0x1FF" or {from, to} (inclusive range), {value, mask} ((id & mask) ==
//           value) or a hex wildcard such as "0x18DAF1xx" (x, X or ? is any nibble; the
//           same as value/mask with the digits not given above it zero).
//   - type: 11 or 29 (standard or extended ID).
//   - dlc:  data length 0..8: one item or a list; an item is a number, "8", "0-4" or {from, to}.
// Everything is checked and precomputed when the logic loads; anything not described here
// (unknown keys, IDs over 29 bits, an 11-bit rule whose ID can never be 11-bit, empty
// lists, reversed ranges, value bits outside the mask) is refused, and the run faults.
//
// The filter only decides whether onFrame is called. Reception, the raw record, display,
// diagnostics and onTick timing do not change; frames it holds back are counted as filtered.
class AfmFrameFilter
{
public:
    enum class Mode { All, Include, Exclude };
    static constexpr int MaxRules = 256;
    static constexpr int MaxItems = 4096; // id and dlc items over all rules

    // value: the logic's onFrameFilter converted with QJSValue::toVariant(); an invalid
    // QVariant (undefined) is ALL. False with error set when it is not a valid filter.
    static bool parse(const QVariant &value, AfmFrameFilter *out, QString *error);

    bool passes(quint32 id, bool extended, int length) const
    {
        if (mMode == Mode::All) return true;
        bool matched = false;
        for (const Rule &rule : mRules)
            if (rule.matches(id, extended, length)) { matched = true; break; }
        return matched == (mMode == Mode::Include);
    }
    Mode mode() const { return mMode; }
    bool isAll() const { return mMode == Mode::All; }
    int ruleCount() const { return int(mRules.size()); }
    // Normalized text for the run record, e.g.
    // INCLUDE [id 0x100-0x1ff & type 11 & dlc 8] | [id 0x7e8, 0x18daf100/0x1fffff00]
    QString describe() const { return mDescription; }

private:
    struct Rule
    {
        bool anyId = true;
        std::vector<quint32> exact; // sorted, unique
        std::vector<std::pair<quint32, quint32>> ranges, masks; // {from, to}, {value, mask}
        int type = 0;                // 0: either, 11 or 29
        quint16 lengths = 0x1FF;     // bit n: data length n allowed
        bool matches(quint32 id, bool extended, int length) const;
    };
    Mode mMode = Mode::All;
    std::vector<Rule> mRules;
    QString mDescription = QStringLiteral("ALL");
};

#endif // AFMFRAMEFILTER_H
