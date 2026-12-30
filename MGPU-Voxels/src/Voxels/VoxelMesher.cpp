//
// Created by SyperOlao on 14.12.2026.
//
#include <algorithm>
#include "VoxelMesher.h"
#include "VoxelWorld.h"
#include <cassert>
#include <cstdlib>
#include <intrin.h>

namespace {
    // The voxel layout reads TEXCOORD1 at the tangent offset of the shared Vertex.
    // These flat faces use geometric normals, so no tangent frame is needed.
    void SetLayer(Vertex& vertex, Voxels::BlockType type) {
        const auto layer = Voxels::TextureLayer(type, static_cast<int>(vertex.Normal.y));
        vertex.TangentU = Vector3{static_cast<float>(layer), 0.0f, 0.0f};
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

    struct Occlusion {
        Row masks[static_cast<unsigned>(Voxels::Surface::Count)][N]{};

        void Add(Voxels::BlockType type, int v, Row bit) {
            const auto rank = static_cast<unsigned>(Voxels::Definition(type).surface);
            for (unsigned owner = 1; owner <= rank; ++owner) masks[owner][v] |= bit;
        }

        const Row* For(Voxels::BlockType owner) const {
            return masks[static_cast<unsigned>(Voxels::Definition(owner).surface)];
        }
    };

    struct PlaneRows {
        Occlusion occupied;
        Row material[Voxels::MaterialCount][N]{};
        unsigned active = 0;
    };
    static_assert(Voxels::MaterialCount <= 32);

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

    void BorderRows(const Voxels::VoxelChunk* neighbor, const FacePlane& plane, int direction, Occlusion& rows) {
        if (!neighbor || neighbor->Empty()) return;
        if (neighbor->Uniform()) {
            for (int v = 0; v < N; ++v) rows.Add(neighbor->GetBlock(0,0,0), v, Full);
            return;
        }
        int p[3];
        p[plane.NormalAxis] = direction == 1 ? 0 : N - 1;
        for (int v = 0; v < N; ++v) {
            p[plane.VAxis] = v;
            for (int u = 0; u < N; ++u) {
                p[plane.UAxis] = u;
                rows.Add(neighbor->GetBlock(p[0], p[1], p[2]), v, static_cast<Row>(1u << u));
            }
        }
    }
}

namespace Voxels {
    // Inverse of ExpandQuad in VoxelQuad.hlsli. Only water must leave the
    // original mesh to participate in the global back-to-front draw.
    static unsigned PackWater(const Vertex* v) {
        const auto n = v->Normal;
        const auto low = Vector3::Min(v[0].Position,v[2].Position) - n*0.5f + Vector3{0.5f,0.5f,0.5f};
        const auto high = Vector3::Max(v[0].Position,v[2].Position);
        const auto size = high - Vector3::Min(v[0].Position,v[2].Position);
        const unsigned face = n.x ? (n.x > 0) : n.y ? 2+(n.y > 0) : 4+(n.z > 0);
        const unsigned u = unsigned(n.x ? low.z : low.x), width = unsigned(n.x ? size.z : size.x);
        const unsigned row = unsigned(n.y ? low.z : low.y), height = unsigned(n.y ? size.z : size.y);
        const unsigned slice = unsigned(n.x ? low.x : n.y ? low.y : low.z);
        return u | (row<<4) | (slice<<8) | ((width-1)<<12) | ((height-1)<<16) |
               (face<<20) | (unsigned(Tile::Water)<<23);
    }

    // A flow tick updates the transparent instance stream only. Generate the
    // same packed rectangles without expanding or uploading any solid geometry.
    static std::vector<unsigned> WaterRectangles(const ChunkNeighbors& chunk,
                                                 const VoxelWorld::WaterLevels::mapped_type* sparse) {
        if (!chunk.center.HasWater()) return {};
        Row faces[6][N][N]{};
        const auto visit=[&](int x,int y,int z) {
            if (chunk.center.GetBlock(x,y,z)!=BlockType::Water) return;
            const auto open = [&](int a,int b,int c) { return chunk.GetBlock(a,b,c)==BlockType::Air; };
            if (open(x-1,y,z)) faces[0][x][y] |= Row(1u<<z);
            if (open(x+1,y,z)) faces[1][x][y] |= Row(1u<<z);
            if (open(x,y-1,z)) faces[2][y][z] |= Row(1u<<x);
            if (open(x,y+1,z)) faces[3][y][z] |= Row(1u<<x);
            if (open(x,y,z-1)) faces[4][z][y] |= Row(1u<<x);
            if (open(x,y,z+1)) faces[5][z][y] |= Row(1u<<x);
        };
        if (sparse) {
            for (const auto& [index,level] : *sparse) {
                const auto p=GlobalCell({},index);
                visit(p.x,p.y,p.z);
            }
        } else {
            for (int x=0;x<N;++x) for (int y=0;y<N;++y) for (int z=0;z<N;++z) visit(x,y,z);
        }
        std::vector<QuadRegion> rectangles;
        for (int face=0;face<6;++face)
            for (int i=0;i<N;++i)
                MergeRows(rectangles,FacePlanes[face/2],i,face,faces[face][i]);
        std::vector<unsigned> result;
        result.reserve(rectangles.size());
        for (const auto& r : rectangles)
            result.push_back(r.u | (r.v<<4) | (r.slice<<8) | ((r.width-1)<<12) |
                             ((r.height-1)<<16) | (r.key<<20) | (unsigned(Tile::Water)<<23));
        return result;
    }

    std::vector<unsigned> VoxelMesher::BuildWater(const ChunkNeighbors& chunk) {
        return WaterRectangles(chunk,nullptr);
    }

    std::vector<unsigned> VoxelMesher::BuildWater(const VoxelWorld& world,ChunkCoord c) {
        // LOD preserves the full-resolution waterline and all six neighbors
        // of a wet cell. A spring in dry terrain already lists every wet cell.
        const bool baseWater=world.Chunks().at(c).blocks.HasWater();
        const auto it=world.Waterfalls().find(c);
        if (!baseWater && it==world.Waterfalls().end()) return {};
        return WaterRectangles(world.Neighbors(c,true),baseWater ? nullptr : &it->second);
    }

    SurfaceRanges SurfaceRanges::Partition(GeometryGenerator::MeshData& mesh) {
        SurfaceRanges result;
        const auto count = static_cast<unsigned>(mesh.Indices32.size()/6);
        const auto tile = [&](unsigned q) { return static_cast<Tile>(mesh.Vertices[q*4].TangentU.x); };
        for (unsigned q=0; q<count; ++q) {
            if (tile(q) == Tile::Water) result.water.push_back(PackWater(&mesh.Vertices[q*4]));
            else if (tile(q) == Tile::Leaves) ++result.leaves;
            else ++result.opaque;
        }
        // Keep the vertex order (including SV_VertexID for the grid) and
        // stably group just the indices. Dry opaque chunks need no allocation.
        if (result.opaque == count || result.leaves == count) return result;
        std::vector<DWORD> grouped(6*(result.opaque+result.leaves));
        unsigned opaque = 0, leaves = 6*result.opaque;
        for (unsigned q=0; q<count; ++q) {
            if (tile(q) == Tile::Water) continue;
            auto& first = tile(q) == Tile::Leaves ? leaves : opaque;
            std::copy_n(mesh.Indices32.data()+6*q,6,grouped.data()+first);
            first += 6;
        }
        mesh.Indices32 = std::move(grouped);
        return result;
    }

    GeometryGenerator::MeshData VoxelMesher::BuildCulling(const ChunkNeighbors& chunk) {
        if (chunk.center.Empty()) return {};
        GeometryGenerator generator;
        const auto box = generator.CreateBox(1.0f, 1.0f, 1.0f, 0);
        assert(box.Vertices.size() == 24);
        GeometryGenerator::MeshData result;
        // At shared edges depth ties can change normals and SSAO. Match the
        // GPU's (orientation, slice, material, row, column) order even for
        // unit faces. Keep the visibility test independent of binary greedy.
        for (const auto& plane : FacePlanes) {
            for (int d : {-1,1}) {
                for (int slice=0; slice<N; ++slice) {
                    Row visible[MaterialCount][N]{};
                    int p[3];
                    for (int v=0; v<N; ++v) {
                        p[plane.VAxis] = v;
                        for (int u=0; u<N; ++u) {
                            p[plane.UAxis] = u;
                            p[plane.NormalAxis] = slice;
                            const auto type = chunk.GetBlock(p[0],p[1],p[2]);
                            if (type == BlockType::Air) continue;
                            p[plane.NormalAxis] += d;
                            if (VisibleFace(type,chunk.GetBlock(p[0],p[1],p[2])))
                                visible[unsigned(type)-1][v] |= Row(1u << u);
                        }
                    }
                    for (int m=0; m<int(MaterialCount); ++m)
                        for (int v=0; v<N; ++v)
                            for (unsigned row=visible[m][v]; row; row &= row-1) {
                                unsigned long u;
                                _BitScanForward(&u,row);
                                AppendQuad(result,box,plane,slice+(d>0),int(u),v,1,1,d*(m+1));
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
                        // Only the owner of the interface may emit it.
                        int key = 0;
                        if (slice > 0 && VisibleFace(lower, upper))
                            key = static_cast<int>(lower);
                        else if (slice < size && VisibleFace(upper, lower))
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
                    const auto owner = static_cast<BlockType>(type);
                    if (!neighbor || neighbor->Uniform()) {
                        if (!neighbor || VisibleFace(owner, neighbor->GetBlock(0,0,0)))
                            rectangles.push_back({&plane, slice, 0, 0, N, N, d * type});
                    } else {
                        Occlusion border;
                        BorderRows(neighbor, plane, d, border);
                        Row rows[N];
                        for (int v = 0; v < N; ++v) rows[v] = static_cast<Row>(~border.For(owner)[v]);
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
                            const auto material = static_cast<unsigned>(type) - 1;
                            layer.occupied.Add(type, v, bit);
                            layer.material[material][v] |= bit;
                            layer.active |= 1u << material;
                        }
                    }

            for (const auto& plane : FacePlanes) {
                const auto* layers = planes[plane.NormalAxis];
                for (int d : {-1, 1}) {
                    Occlusion border;
                    BorderRows(neighbors[plane.NormalAxis][d > 0], plane, d, border);
                    for (int i = 0; i < N; ++i) {
                        const int adjacent = i + d;
                        const auto& occlusion = adjacent < 0 || adjacent == N ? border : layers[adjacent].occupied;
                        for (unsigned active = layers[i].active; active; active &= active - 1) {
                            unsigned long m;
                            _BitScanForward(&m, active);
                            const int type = static_cast<int>(m) + 1;
                            const auto* blocked = occlusion.For(static_cast<BlockType>(type));
                            Row rows[N];
                            Row any = 0;
                            for (int v = 0; v < N; ++v) {
                                rows[v] = static_cast<Row>(layers[i].material[m][v] & ~blocked[v]);
                                any |= rows[v];
                            }
                            if (any) MergeRows(rectangles, plane, i + (d > 0), d * type, rows);
                        }
                    }
                }
            }
        }

        // Allocate the output buffers once even for a fully exposed mixed chunk.
        GeometryGenerator::MeshData mesh;
        mesh.Vertices.reserve(rectangles.size() * 4);
        mesh.Indices32.reserve(rectangles.size() * 6);
        for (const auto& r : rectangles)
            AppendQuad(mesh, box, *r.plane, r.slice, r.u, r.v, r.width, r.height, r.key);
        return mesh;
    }
}
