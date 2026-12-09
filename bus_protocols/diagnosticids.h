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

} // namespace DiagnosticIds
