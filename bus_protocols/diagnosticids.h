#pragma once
// BlueV8 issue #4 7552123787 items 5 and 6; Claude Code. Which CAN IDs carry diagnostic frames,
// for the main window's statistics (Diagnostic, Diagnostic Response, Diagnostic Tx) and frame colours. The ISO 15765-4
// diagnostic addressing the ISO-TP handler already pairs requests and answers by
// (isotp_handler.cpp answerIdFits/functionalRequest) and the OBD-II poller uses:
//   11-bit: 0x7DF (functional request), 0x7E0-0x7E7 (physical requests), 0x7E8-0x7EF (answers);
//   29-bit: 0x18DBttss (functional requests), 0x18DAttss (physical requests and answers).
// By ID only: a frame on one of these IDs counts whatever its payload.
// Issue #18: the frames read are counted as requests (Diagnostic) or answers (Diagnostic Response)
// by ID as well: answers are 0x7E8-0x7EF and 0x18DAF1ss, those addressed to the external test
// equipment (address 0xF1, ISO 15765-4); every other diagnostic ID is a request. ISO-TP flow
// control frames are counted on the side of their ID.
#include <QtGlobal>

namespace DiagnosticIds {

constexpr bool isDiagnostic(quint32 id, bool extended) noexcept
{
    if (extended) return (id & 0xFFFF0000u) == 0x18DA0000u || (id & 0xFFFF0000u) == 0x18DB0000u;
    return id == 0x7DF || (id >= 0x7E0 && id <= 0x7EF);
}

// Issue #18: a diagnostic ID (above) that carries answers to the test equipment.
constexpr bool isDiagnosticResponse(quint32 id, bool extended) noexcept
{
    if (extended) return (id & 0xFFFFFF00u) == 0x18DAF100u;
    return id >= 0x7E8 && id <= 0x7EF;
}

// Issue #4 7522133770: whether an answer ID belongs to a request ID in the standard diagnostic
// addressing (ISO 15765-4). Known: it does; Wrong: the answer ID of another ECU; Unknown: not that
// addressing. The ISO-TP handler pairs requests and answers with it; issue #23 7803210799: the live
// frame table tells answers to this program's requests from answers to another device's.
enum class Pair { Known, Wrong, Unknown };
constexpr Pair answerIdFits(quint32 request, quint32 answer) noexcept
{
    if (request <= 0x7FF && answer <= 0x7FF) {
        if (request == 0x7DF) return answer >= 0x7E8 && answer <= 0x7EF ? Pair::Known : Pair::Unknown;
        if (request >= 0x7E0 && request <= 0x7E7) {
            if (answer == request + 8) return Pair::Known;
            return answer >= 0x7E8 && answer <= 0x7EF ? Pair::Wrong : Pair::Unknown;
        }
        return Pair::Unknown;
    }
    if (request > 0x7FF && answer > 0x7FF) {
        const quint32 kind = request & 0xFFFF0000u, target = (request >> 8) & 0xFF, source = request & 0xFF;
        const bool answerPhysical = (answer & 0xFFFF0000u) == 0x18DA0000u;
        const quint32 answerTarget = (answer >> 8) & 0xFF, answerSource = answer & 0xFF;
        if (kind == 0x18DB0000u) return answerPhysical && answerTarget == source ? Pair::Known : Pair::Unknown;
        if (kind == 0x18DA0000u) {
            if (answerPhysical && answerTarget == source) return answerSource == target ? Pair::Known : Pair::Wrong;
            return Pair::Unknown;
        }
    }
    return Pair::Unknown;
}

} // namespace DiagnosticIds
