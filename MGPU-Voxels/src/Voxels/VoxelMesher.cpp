//
// Created by SyperOlao on 14.12.2026.
//
#pragma once
#include <algorithm>
#include "VoxelMesher.h"
#include <cassert>

namespace {
    struct FacePlane {
        int NormalAxis;
        int UAxis;
        int VAxis;
        int NegativeFace;
        int PositiveFace;
    };

    constexpr FacePlane FacePlanes[] = {
        {0, 2, 1, 4, 5},
        {1, 0, 2, 3, 2},
        {2, 0, 1, 0, 1},
    };

    void AppendQuad(GeometryGenerator::MeshData &result,
                    const GeometryGenerator::MeshData &box,
                    const FacePlane &plane, const int slice, const int u, const int v,
                    const int width, const int height, const int direction) {
        float coordinates[3]{};
        coordinates[plane.NormalAxis] = static_cast<float>(slice) - 0.5f;
        coordinates[plane.UAxis] = u + (width - 1) * 0.5f;
        coordinates[plane.VAxis] = v + (height - 1) * 0.5f;
        const Vector3 center {coordinates[0], coordinates[1], coordinates[2]};

        float dimensions[3]{};

        dimensions[plane.UAxis] = static_cast<float>(width);
        dimensions[plane.VAxis] = static_cast<float>(height);

        const Vector3 scale{dimensions[0], dimensions[1], dimensions[2]};

        constexpr int verticesPerFace = 4;
        const int face = direction > 0 ? plane.PositiveFace : plane.NegativeFace;
        const int first = verticesPerFace * face;
        const DWORD base = static_cast<DWORD>(result.Vertices.size());

        for (int corner = 0; corner < verticesPerFace; ++corner) {
            auto vertex = box.Vertices[first + corner];
            vertex.Position = vertex.Position * scale + center;
            vertex.TexCord.x *= static_cast<float>(width);
            vertex.TexCord.y *= static_cast<float>(height);
            result.Vertices.push_back(vertex);
        }
        result.Indices32.insert(result.Indices32.end(), {
            base, base + 1, base + 2,
            base, base + 2, base + 3,
        });
    }
}

namespace Voxels {
    GeometryGenerator::MeshData VoxelMesher::BuildCulling(const ChunkNeighbors& chunk) {
        GeometryGenerator generator;
        const auto box = generator.CreateBox(1.0f, 1.0f, 1.0f, 0);
        assert(box.Vertices.size() == 24);
        GeometryGenerator::MeshData result;
        for (int x = 0; x < VoxelChunk::Size; ++x) {
            for (int y = 0; y < VoxelChunk::Size; ++y) {
                for (int z = 0; z < VoxelChunk::Size; ++z) {
                    if (!chunk.center.IsSolid(x, y, z)) continue;
                    const Vector3 center{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                    for (int face = 0; face < 6; ++face) {
                        const int first = 4 * face;
                        const auto &n = box.Vertices[first].Normal;
                        if (chunk.IsSolid(x + static_cast<int>(n.x), y + static_cast<int>(n.y),
                                          z + static_cast<int>(n.z)))
                            continue;
                        const auto base = static_cast<DWORD>(result.Vertices.size());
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


    GeometryGenerator::MeshData VoxelMesher::BuildCulling(const VoxelChunk &chunk) {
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
                        const auto base = static_cast<DWORD>(result.Vertices.size());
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

    GeometryGenerator::MeshData VoxelMesher::BuildGreedyMeshing(const VoxelChunk &chunk) {
        GeometryGenerator generator;
        const auto box = generator.CreateBox(1.0f, 1.0f, 1.0f, 0);
        assert(box.Vertices.size() == 24);

        constexpr int size = VoxelChunk::Size;
        int mask[size][size];
        GeometryGenerator::MeshData result;

        for (const auto &plane: FacePlanes) {
            for (int slice = 0; slice <= size; ++slice) {
                for (int v = 0; v < size; ++v) {
                    for (int u = 0; u < size; ++u) {
                        int cell[3]{};
                        cell[plane.UAxis] = u;
                        cell[plane.VAxis] = v;

                        cell[plane.NormalAxis] = slice - 1;
                        const bool lowerSolid = chunk.IsSolid(cell[0], cell[1], cell[2]);
                        cell[plane.NormalAxis] = slice;
                        const bool upperSolid = chunk.IsSolid(cell[0], cell[1], cell[2]);

                        mask[v][u] = static_cast<int>(lowerSolid) - static_cast<int>(upperSolid);
                    }
                }

                for (int v = 0; v < size; ++v) {
                    for (int u = 0; u < size; ++u) {
                        const int direction = mask[v][u];
                        if (direction == 0) continue;
                        int width = 1;

                        while (u+width < size && mask[v][u + width] == direction) {
                            ++width;
                        }
                        int height = 1;
                        while (v+height < size ) {
                            const int *rowStart = mask[v + height] + u;
                            const bool matches = std::all_of(rowStart, rowStart + width,
                                [direction](const int cell) {
                               return cell == direction;
                            });
                            if (!matches) break;
                            ++height;
                        }

                        AppendQuad(result, box, plane, slice, u, v, width, height, direction);
                        for (int row = v; row < v + height; ++row) {
                            std::fill_n(mask[row] + u, width, 0);
                        }
                    }
                }
            }
        }
        return result;
    }

      GeometryGenerator::MeshData VoxelMesher::BuildGreedyMeshing(const ChunkNeighbors& chunk) {
        GeometryGenerator generator;
        const auto box = generator.CreateBox(1.0f, 1.0f, 1.0f, 0);
        assert(box.Vertices.size() == 24);

        constexpr int size = VoxelChunk::Size;
        int mask[size][size];
        GeometryGenerator::MeshData result;

        for (const auto &plane: FacePlanes) {
            for (int slice = 0; slice <= size; ++slice) {
                for (int v = 0; v < size; ++v) {
                    for (int u = 0; u < size; ++u) {
                        int cell[3]{};
                        cell[plane.UAxis] = u;
                        cell[plane.VAxis] = v;

                        cell[plane.NormalAxis] = slice - 1;
                        const bool lowerSolid = chunk.IsSolid(cell[0], cell[1], cell[2]);
                        cell[plane.NormalAxis] = slice;
                        const bool upperSolid = chunk.IsSolid(cell[0], cell[1], cell[2]);

                        int direction = 0;
                        if (lowerSolid && !upperSolid && slice > 0)
                            direction = +1;
                        if (upperSolid && !lowerSolid && slice < size)
                            direction = -1;
                        mask[v][u] = direction;
                    }
                }

                for (int v = 0; v < size; ++v) {
                    for (int u = 0; u < size; ++u) {
                        const int direction = mask[v][u];
                        if (direction == 0) continue;
                        int width = 1;

                        while (u + width < size && mask[v][u + width] == direction) {
                            ++width;
                        }
                        int height = 1;
                        while (v + height < size) {
                            const int *rowStart = mask[v + height] + u;
                            const bool matches = std::all_of(rowStart, rowStart + width,
                                [direction](const int cell) {
                                    return cell == direction;
                                });
                            if (!matches) break;
                            ++height;
                        }

                        AppendQuad(result, box, plane, slice, u, v, width, height, direction);
                        for (int row = v; row < v + height; ++row) {
                            std::fill_n(mask[row] + u, width, 0);
                        }
                    }
                }
            }
        }
        return result;
    }
}
