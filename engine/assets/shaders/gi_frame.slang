// Clipmap frame data without the textures, so importers do not get gi_sample samplers in their layout
import gi_clip_common;

/// Published by GiClipmapPass after its inject and size.z 0 means no clipmap GI
[[vk::binding(24, 0)]]
StructuredBuffer<GiClipFrame> gGiClipFrame;

/// Cells of level 0 the cones start off the surface so its own cells do not shade it
static const float kGiClipConeLift = 1.5;

float giClipCellAt(GiClipFrame frame, float3 worldPosition)
{
    return frame.levels[0].w * exp2(min(giClipLevelSoft(frame, worldPosition), float(frame.size.y - 1u)));
}

float giIntensity()
{
    return gGiClipFrame[0].camera.w;
}

bool giClipCovers(float3 worldPosition)
{
    const GiClipFrame frame = gGiClipFrame[0];
    return frame.size.z != 0u && giClipLevelSoft(frame, worldPosition) < float(kGiClipMaxLevels);
}

/// Meters of contact a short ray adds below the cell the clipmap blurs at the point, valid where giClipCovers
float giContactReach(float3 worldPosition)
{
    return kGiClipConeLift * giClipCellAt(gGiClipFrame[0], worldPosition);
}
