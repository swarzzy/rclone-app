cbuffer Frame : register(b0)
{
    float2 pixelToClip; // (2 / width, -2 / height)
};

Texture2D sourceTexture : register(t0);
SamplerState sourceSampler : register(s0);

struct VertexInput
{
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

VertexOutput vsMain(VertexInput input)
{
    VertexOutput output;
    output.position = float4(input.position * pixelToClip + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float4 psMain(VertexOutput input) : SV_Target
{
    return sourceTexture.Sample(sourceSampler, input.uv) * input.color;
}

// NOTE: DrawShader_DistanceField, for SDF glyphs and icons: the R channel is 128/255 on the outline and changes by 32/255 per
// texel (RENDER_DISTANCE_PER_TEXEL). The edge's width comes from the UVs, not from the distance's own derivatives: those are
// wrong where two edges are closer than a pixel or two (thin stems, corners). Averages 4 samples per pixel in a rotated grid,
// each with an edge a quarter of a pixel wide: the samples are that far apart on x and y, so an edge on a pixel's border stays
// sharp.
float4 psDistanceField(VertexOutput input) : SV_Target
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
    sourceTexture.GetDimensions(textureSize.x, textureSize.y);
    float texelsPerPixel = dot((abs(uvPerPixelX) + abs(uvPerPixelY)) * textureSize, 0.5);
    float width = 0.25 * texelsPerPixel * 32.0 / 255.0;
    float coverage = 0.0;
    for (uint i = 0; i < 4; i += 1)
    {
        float2 uv = input.uv + offsets[i].x * uvPerPixelX + offsets[i].y * uvPerPixelY;
        float distance = sourceTexture.SampleLevel(sourceSampler, uv, 0.0).r - 128.0 / 255.0;
        coverage += 0.25 * saturate(distance / width + 0.5);
    }
    // NOTE: We blend sRGB values, which leaves the half-covered pixels of light shapes too dark and of dark ones too heavy, so
    // correct the coverage by the color's brightness. DirectWrite's gamma 1.8 correction, as in Windows Terminal's
    // DWrite_ApplyAlphaCorrection.
    float brightness = dot(input.color.rgb, float3(0.25, 0.5, 0.25));
    float2 correction = float2(0.148054421, 1.47590804) * brightness + float2(-0.894594550, -0.324668258);
    coverage += coverage * (1.0 - coverage) * (correction.x * coverage + correction.y);
    return float4(input.color.rgb, input.color.a * coverage);
}

// NOTE: psDistanceField as it was before, for comparison (rSetImprovedDistanceFields): one sample, the edge's width from the
// distance's derivatives, no gamma correction.
float4 psDistanceFieldOld(VertexOutput input) : SV_Target
{
    float distance = sourceTexture.Sample(sourceSampler, input.uv).r - 128.0 / 255.0;
    float width = max(length(float2(ddx(distance), ddy(distance))), 1e-5);
    float coverage = saturate(distance / width + 0.5);
    return float4(input.color.rgb, input.color.a * coverage);
}
