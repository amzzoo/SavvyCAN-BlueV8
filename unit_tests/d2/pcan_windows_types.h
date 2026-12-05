#pragma once
// Test-only scalar names needed by the unmodified official PCANBasic.h.
// This permits Mac Fake API compilation; it does NOT validate Windows calling convention/ABI.
#include <cstdint>
using BYTE = std::uint8_t;
using WORD = std::uint16_t;
using DWORD = std::uint32_t;
using UINT64 = std::uint64_t;
using LPSTR = char*;
#define __stdcall
