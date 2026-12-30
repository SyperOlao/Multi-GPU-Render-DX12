Texture2DArray blockTextures : register(t0, space2);

// The same mip-filtered alpha test in color, normals/depth and shadow passes.
void ClipLeaf(float alpha)
{
    clip(alpha - 0.5f);
}
