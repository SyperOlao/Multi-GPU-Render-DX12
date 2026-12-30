#pragma once
#include "Voxels/WorldSettings.h"
#include "Assets/BlockTiles.h"
#include <windows.h>

namespace Common {
    bool EditWorldConfig(HWND owner, Voxels::WorldConfig& config, bool& streaming);
    Voxels::BlockType ChooseBlock(HWND owner, Voxels::BlockType selected, const Voxels::TileIcons& tiles);
}
