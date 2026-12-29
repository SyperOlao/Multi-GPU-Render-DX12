#pragma once
#include "Voxels/WorldSettings.h"
#include "Voxels/BlockRegistry.h"
#include <windows.h>

namespace Common {
    bool EditWorldConfig(HWND owner, Voxels::WorldConfig& config);
    Voxels::BlockType ChooseBlock(HWND owner, Voxels::BlockType selected);
}
