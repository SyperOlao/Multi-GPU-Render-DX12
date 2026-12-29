//
// Created by SyperOlao on 14.12.2026.
//
#include <algorithm>
#include "VoxelMesher.h"
#include <cassert>
#include <cstdlib>
#include <intrin.h>

namespace {
    // The voxel layout reads TEXCOORD1 at the tangent offset of the shared Vertex.
    // These flat faces use geometric normals, so no tangent frame is needed.
    void SetLayer(Vertex& vertex, Voxels::BlockType type) {
        vertex.TangentU = Vector3{static_cast<float>(Voxels::TextureLayer(type)), 0.0f, 0.0f};
    }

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
                    const int width, const int height, const int faceKey) {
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
        const int face = faceKey > 0 ? plane.PositiveFace : plane.NegativeFace;
        const int first = verticesPerFace * face;
        const DWORD base = static_cast<DWORD>(result.Vertices.size());

        for (int corner = 0; corner < verticesPerFace; ++corner) {
            auto vertex = box.Vertices[first + corner];
            SetLayer(vertex, static_cast<Voxels::BlockType>(std::abs(faceKey)));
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
    constexpr int N = Voxels::VoxelChunk::Size;
    static_assert(N == 16, "One bit row must fit in a 16-bit word");
    using Row = std::uint16_t;
    constexpr Row Full = 0xffff;

    struct PlaneRows {
        Row occupied[N]{};
        Row material[3][N]{};
    };

    struct QuadRegion {
        const FacePlane* plane;
        int slice, u, v, width, height, key;
    };

    // Peel the first horizontal run, then extend it over matching rows.
    void MergeRows(std::vector<QuadRegion>& rectangles,
                   const FacePlane& plane, int slice, int key, Row* rows) {
        for (int v = 0; v < N; ++v) {
            while (rows[v]) {
                unsigned long u, width;
                _BitScanForward(&u, rows[v]);
                _BitScanForward(&width, ~(static_cast<unsigned>(rows[v]) >> u));
                const auto run = static_cast<Row>(((1u << width) - 1) << u);
                int end = v;
                do {
                    rows[end] &= static_cast<Row>(~run);
                    ++end;
                } while (end < N && (rows[end] & run) == run);
                rectangles.push_back({&plane, slice, static_cast<int>(u), v, static_cast<int>(width), end-v, key});
            }
        }
    }

    void BorderRows(const Voxels::VoxelChunk* neighbor, const FacePlane& plane, int direction, Row* rows) {
        if (!neighbor || neighbor->Empty()) return;
        if (neighbor->Uniform()) {
            std::fill_n(rows, N, Full);
            return;
        }
        int p[3];
        p[plane.NormalAxis] = direction == 1 ? 0 : N - 1;
        for (int v = 0; v < N; ++v) {
            p[plane.VAxis] = v;
            for (int u = 0; u < N; ++u) {
                p[plane.UAxis] = u;
                if (neighbor->IsSolid(p[0], p[1], p[2]))
                    rows[v] |= static_cast<Row>(1u << u);
            }
        }
    }
}

namespace Voxels {
    GeometryGenerator::MeshData VoxelMesher::BuildCulling(const ChunkNeighbors& chunk) {
        if (chunk.center.Empty()) return {};
        GeometryGenerator generator;
        const auto box = generator.CreateBox(1.0f, 1.0f, 1.0f, 0);
        assert(box.Vertices.size() == 24);
        GeometryGenerator::MeshData result;
        for (int x = 0; x < VoxelChunk::Size; ++x) {
            for (int y = 0; y < VoxelChunk::Size; ++y) {
                for (int z = 0; z < VoxelChunk::Size; ++z) {
                    const auto type = chunk.center.GetBlock(x, y, z);
                    if (type == BlockType::Air) continue;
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
                            SetLayer(vertex, type);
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
        return BuildCulling(ChunkNeighbors{chunk});
    }

    GeometryGenerator::MeshData VoxelMesher::BuildGreedyMeshing(const VoxelChunk &chunk) {
        return BuildGreedyMeshing(ChunkNeighbors{chunk});
    }

    GeometryGenerator::MeshData VoxelMesher::BuildGreedyMeshing(const ChunkNeighbors& chunk) {
        if (chunk.center.Empty()) return {};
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
                        const auto lower = chunk.GetBlock(cell[0], cell[1], cell[2]);
                        cell[plane.NormalAxis] = slice;
                        const auto upper = chunk.GetBlock(cell[0], cell[1], cell[2]);

                        // Sign selects the normal, magnitude selects the material.
                        // A face on a chunk boundary belongs only to its solid side.
                        int key = 0;
                        if (slice > 0 && upper == BlockType::Air)
                            key = static_cast<int>(lower);
                        else if (slice < size && lower == BlockType::Air)
                            key = -static_cast<int>(upper);
                        mask[v][u] = key;
                    }
                }

                for (int v = 0; v < size; ++v) {
                    for (int u = 0; u < size; ++u) {
                        const int faceKey = mask[v][u];
                        if (faceKey == 0) continue;
                        int width = 1;

                        while (u + width < size && mask[v][u + width] == faceKey) {
                            ++width;
                        }
                        int height = 1;
                        while (v + height < size) {
                            const int *rowStart = mask[v + height] + u;
                            const bool matches = std::all_of(rowStart, rowStart + width,
                                [faceKey](const int cell) {
                                    return cell == faceKey;
                                });
                            if (!matches) break;
                            ++height;
                        }

                        AppendQuad(result, box, plane, slice, u, v, width, height, faceKey);
                        for (int row = v; row < v + height; ++row) {
                            std::fill_n(mask[row] + u, width, 0);
                        }
                    }
                }
            }
        }
        return result;
    }
    GeometryGenerator::MeshData VoxelMesher::BuildBinaryGreedy(const ChunkNeighbors& chunk, bool fastUniform) {
        if (chunk.center.Empty()) return {};
        const auto box = GeometryGenerator{}.CreateBox(1, 1, 1, 0);
        const VoxelChunk* neighbors[3][2] = {
            {chunk.minusX, chunk.plusX}, {chunk.minusY, chunk.plusY}, {chunk.minusZ, chunk.plusZ}
        };
        std::vector<QuadRegion> rectangles;
        if (fastUniform && chunk.center.Uniform()) {
            const int type = static_cast<int>(chunk.center.GetBlock(0,0,0));
            for (const auto& plane : FacePlanes) {
                for (int d : {-1, 1}) {
                    const auto* neighbor = neighbors[plane.NormalAxis][d > 0];
                    const int slice = d > 0 ? N : 0;
                    if (!neighbor || neighbor->Empty()) {
                        rectangles.push_back({&plane, slice, 0, 0, N, N, d * type});
                    } else if (!neighbor->Uniform()) {
                        Row rows[N]{};
                        BorderRows(neighbor, plane, d, rows);
                        for (auto& row : rows) row = static_cast<Row>(~row);
                        MergeRows(rectangles, plane, slice, d * type, rows);
                    }
                }
            }
        } else {
            // Decode the palette just once per cell for all three sweep directions.
            PlaneRows planes[3][N]{};
            for (int x = 0; x < N; ++x)
                for (int y = 0; y < N; ++y)
                    for (int z = 0; z < N; ++z) {
                        const auto type = chunk.center.GetBlock(x,y,z);
                        if (type == BlockType::Air) continue;
                        const int p[]{x,y,z};
                        for (const auto& plane : FacePlanes) {
                            auto& layer = planes[plane.NormalAxis][p[plane.NormalAxis]];
                            const int v = p[plane.VAxis];
                            const auto bit = static_cast<Row>(1u << p[plane.UAxis]);
                            layer.occupied[v] |= bit;
                            layer.material[TextureLayer(type)][v] |= bit;
                        }
                    }

            for (const auto& plane : FacePlanes) {
                const auto* layers = planes[plane.NormalAxis];
                for (int d : {-1, 1}) {
                    Row border[N]{};
                    BorderRows(neighbors[plane.NormalAxis][d > 0], plane, d, border);
                    for (int i = 0; i < N; ++i) {
                        const int adjacent = i + d;
                        const Row* blocked = adjacent < 0 || adjacent == N ? border : layers[adjacent].occupied;
                        for (int m = 0; m < 3; ++m) {
                            Row rows[N];
                            Row any = 0;
                            for (int v = 0; v < N; ++v) {
                                rows[v] = static_cast<Row>(layers[i].material[m][v] & ~blocked[v]);
                                any |= rows[v];
                            }
                            if (any) MergeRows(rectangles, plane, i + (d > 0), d * (m + 1), rows);
                        }
                    }
                }
            }
        }

        // Allocate the large buffers once, including for the 12,288-quad checkerboard.
        GeometryGenerator::MeshData mesh;
        mesh.Vertices.reserve(rectangles.size() * 4);
        mesh.Indices32.reserve(rectangles.size() * 6);
        for (const auto& r : rectangles)
            AppendQuad(mesh, box, *r.plane, r.slice, r.u, r.v, r.width, r.height, r.key);
        return mesh;
    }
}
