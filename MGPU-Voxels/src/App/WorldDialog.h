#pragma once
#include "Voxels/WorldSettings.h"
#include "Assets/BlockTiles.h"
#include <windows.h>

namespace Common {
    // Same order as Voxels::Precipitation and the saved weather index.
    inline constexpr const wchar_t* WeatherNames[] = {L"Ясно", L"Дождь", L"Снег", L"Авто"};
    bool EditWorldConfig(HWND owner, Voxels::WorldConfig& config, bool& streaming);
    Voxels::BlockType ChooseBlock(HWND owner, Voxels::BlockType selected, const Voxels::TileIcons& tiles);
}
