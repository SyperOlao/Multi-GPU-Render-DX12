//
// Created by SyperOlao on 14.12.2026.
//
#pragma once

#include "VoxelMesher.h"
#include <cassert>

namespace Voxels {
    GeometryGenerator::MeshData VoxelMesher::Build(const VoxelChunk &chunk) {
        GeometryGenerator generator;
        const auto box = generator.CreateBox(1.0f, 1.0f, 1.0f, 0);
        assert(box.Vertices.size() == 24);

        GeometryGenerator::MeshData result;
        for (int x = 0; x < VoxelChunk::Size; ++x) {
            for (int y = 0; y < VoxelChunk::Size; ++y) {
                for (int z = 0; z < VoxelChunk::Size; ++z) {
                    if (!chunk.IsSolid(x, y, z)) continue;
                    const Vector3 center{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                    for (int face = 0; face < 6; ++face) {
                        const int first = 4 * face;
                        const auto &n = box.Vertices[first].Normal;
                        if (chunk.IsSolid(x + static_cast<int>(n.x), y + static_cast<int>(n.y),
                                          z + static_cast<int>(n.z)))
                            continue;
                        const DWORD base = static_cast<DWORD>(result.Vertices.size());
                        for (int i = 0; i < 4; ++i) {
                            auto vertex = box.Vertices[first + i];
                            vertex.Position += center;
                            result.Vertices.push_back(vertex);
                        }
                        result.Indices32.insert(result.Indices32.end(), {
                                                    base, base + 1, base + 2,
                                                    base, base + 2, base + 3,
                                                });
                    }
                }
            }
        }
        return result;
    }
}
