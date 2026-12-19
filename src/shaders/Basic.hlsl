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

// NOTE: DrawShader_DistanceField, for SDF glyphs: the R channel is 128/255 on the outline, more inside. The distance's change per
// screen pixel sets the edge's width, so the edge stays one pixel soft at any text size.
float4 psDistanceField(VsOut input) : SV_Target
{
    float distance = tex.Sample(texSampler, input.uv).r - 128.0 / 255.0;
    float width = max(length(float2(ddx(distance), ddy(distance))), 1e-5);
    float coverage = saturate(distance / width + 0.5);
    return float4(input.color.rgb, input.color.a * coverage);
}
