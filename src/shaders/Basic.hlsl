cbuffer Frame : register(b0)
{
    float2 pixelToClip; // (2 / width, -2 / height)
};

Texture2D tex : register(t0);
SamplerState texSampler : register(s0);

struct VsIn
{
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

struct VsOut
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

VsOut vsMain(VsIn input)
{
    VsOut output;
    output.position = float4(input.position * pixelToClip + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 psMain(VsOut input) : SV_Target
{
    return tex.Sample(texSampler, input.uv) * input.color;
}

// NOTE: DrawShader_DistanceField, for SDF glyphs and icons: the R channel is 128/255 on the outline and changes by 32/255 per
// texel (RENDER_DISTANCE_PER_TEXEL). The edge's width comes from the UVs, not from the distance's own derivatives: those are
// wrong where two edges are closer than a pixel or two (thin stems, corners). Averages 4 samples per pixel in a rotated grid,
// each with an edge half a pixel wide.
float4 psDistanceField(VsOut input) : SV_Target
{
    static const float2 offsets[4] =
    {
        float2(-0.125, -0.375),
        float2(0.375, -0.125),
        float2(-0.375, 0.125),
        float2(0.125, 0.375),
    };
    float2 uvPerPixelX = ddx(input.uv);
    float2 uvPerPixelY = ddy(input.uv);
    float2 textureSize;
    tex.GetDimensions(textureSize.x, textureSize.y);
    float texelsPerPixel = dot((abs(uvPerPixelX) + abs(uvPerPixelY)) * textureSize, 0.5);
    float width = 0.5 * texelsPerPixel * 32.0 / 255.0;
    float coverage = 0.0;
    for (uint i = 0; i < 4; i += 1)
    {
        float2 uv = input.uv + offsets[i].x * uvPerPixelX + offsets[i].y * uvPerPixelY;
        float distance = tex.SampleLevel(texSampler, uv, 0.0).r - 128.0 / 255.0;
        coverage += 0.25 * saturate(distance / width + 0.5);
    }
    return float4(input.color.rgb, input.color.a * coverage);
}
