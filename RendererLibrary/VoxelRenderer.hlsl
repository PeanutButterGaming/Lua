cbuffer ViewConstants : register(b0)
{
    float4x4 viewProjection;
    float4 materialColor;
};

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
};

struct PixelInput
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
};

PixelInput VSMain(VertexInput input)
{
    PixelInput output;
    output.position = mul(viewProjection, float4(input.position, 1.0f));
    output.normal = input.normal;
    return output;
}

float4 PSMain(PixelInput input) : SV_TARGET
{
    float3 lightDirection = normalize(float3(0.35f, 0.8f, -0.4f));
    float lighting = 0.35f + 0.65f * saturate(dot(normalize(input.normal), lightDirection));
    return float4(materialColor.rgb * lighting, materialColor.a);
}
