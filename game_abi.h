#pragma once

namespace stock_search {

// SOVIET64.exe display-name routines share the game's UTF-16 scratch buffer.
// Copy the name before another game call can overwrite the buffer.
using BuildingDisplayName = void (*)(void* game, unsigned char* building, int limit, bool, bool);
using VehicleDisplayName = const wchar_t* (*)(void* game, unsigned char* vehicle, int limit);

enum class FocusKind : int { Building = 0, Vehicle = 1 };
using FocusObject = void (*)(void* game, unsigned char* object, FocusKind kind);

} // namespace stock_search
