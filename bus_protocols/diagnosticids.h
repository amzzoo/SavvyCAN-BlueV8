#pragma once
// BlueV8 issue #4 7552123787 items 5 and 6; Claude Code. Which CAN IDs carry diagnostic frames,
// for the main window's statistics (Diagnostic Rx/Tx) and frame colours. The ISO 15765-4
// diagnostic addressing the ISO-TP handler already pairs requests and answers by
// (isotp_handler.cpp answerIdFits/functionalRequest) and the OBD-II poller uses:
//   11-bit: 0x7DF (functional request), 0x7E0-0x7E7 (physical requests), 0x7E8-0x7EF (answers);
//   29-bit: 0x18DBttss (functional requests), 0x18DAttss (physical requests and answers).
// By ID only: a frame on one of these IDs counts whatever its payload.
#include <QtGlobal>

namespace DiagnosticIds {

constexpr bool isDiagnostic(quint32 id, bool extended) noexcept
{
    if (extended) return (id & 0xFFFF0000u) == 0x18DA0000u || (id & 0xFFFF0000u) == 0x18DB0000u;
    return id == 0x7DF || (id >= 0x7E0 && id <= 0x7EF);
}

} // namespace DiagnosticIds
