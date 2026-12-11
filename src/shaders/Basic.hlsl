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
