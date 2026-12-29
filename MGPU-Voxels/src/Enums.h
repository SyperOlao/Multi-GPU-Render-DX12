#pragma once

namespace Common {
    enum class ObjectKind { MainCamera, DirectionalLight, Sky, Floor, Chunk };

    enum class BuiltinMaterial { Seamless, Sky };
    enum class BuiltinMesh { Sphere, Quad };
    enum class BuiltinTexture { Sky, Seamless, DefaultNormal };

    enum class MeshingMode { Culling, Greedy };
    enum class MeshLayout { Triangles, VoxelQuads };
    enum class RenderLayer { Opaque, AlphaCutout, Transparent, Sky };
    enum class DebugView { None, ShadowMap, Ssao };

    enum class ShaderId {
        StandardVS, OpaquePS, AlphaDropPS,
        ShadowVS, ShadowOpaquePS, ShadowOpaqueDropPS,
        SkyBoxVS, SkyBoxPS,
        TreeSpriteVS, TreeSpriteGS, TreeSpritePS,
        DrawNormalsVS, DrawNormalsPS, DrawNormalsAlphaDropPS,
        SsaoVS, SsaoPS, SsaoBlurVS, SsaoBlurPS,
        QuadVS, QuadPS, VoxelVS, VoxelPS, VoxelGridVS, VoxelGridPS,
        IndirectVS, IndirectGridVS, IndirectShadowVS, IndirectNormalsVS
    };
    enum class ChunkPattern { Full, Random, Checkerboard, Terrain  };
}
