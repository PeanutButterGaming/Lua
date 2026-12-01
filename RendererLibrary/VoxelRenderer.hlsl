cbuffer ViewConstants : register(b0)
{
    float4x4 worldViewProjection;
    float4x4 world;
    float4 materialColor;
    float4 lightPositionIntensity;
    float4 lightColor;
    float4 viewportParams;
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
    float3 worldPosition : TEXCOORD0;
};

PixelInput VSMain(VertexInput input)
{
    PixelInput output;
    float4 localPosition = float4(input.position, 1.0f);
    output.position = mul(localPosition, worldViewProjection);
    output.worldPosition = mul(localPosition, world).xyz;
    output.normal = normalize(input.normal);
    return output;
}

[maxvertexcount(33)]
void GSMain(triangle PixelInput input[3], inout LineStream<PixelInput> output)
{
    const float tau = 6.28318530718f;
    for (uint edge = 0; edge < 3; ++edge)
    {
        output.Append(input[edge]);
        output.Append(input[(edge + 1) % 3]);
        output.RestartStrip();
    }
    for (uint vertex = 0; vertex < 3; ++vertex)
    {
        PixelInput marker = input[vertex];
        float2 center = marker.position.xy;
        float2 radius = viewportParams.z * 2.0f / viewportParams.xy;
        for (uint segment = 0; segment <= 8; ++segment)
        {
            float angle = tau * segment / 8.0f;
            marker.position.xy = center + float2(cos(angle), sin(angle))
                * radius * marker.position.w;
            output.Append(marker);
        }
        output.RestartStrip();
    }
}

float4 PSMain(PixelInput input) : SV_TARGET
{
    float3 toLight = lightPositionIntensity.xyz - input.worldPosition;
    float distanceSquared = max(dot(toLight, toLight), 0.04f);
    float3 lightDirection = toLight * rsqrt(distanceSquared);
    float cosine = saturate(dot(normalize(input.normal), lightDirection));
    float3 direct = lightColor.rgb * lightPositionIntensity.w * cosine
        / (3.14159265f * distanceSquared);
    float3 lighting = 0.08f + direct;
    return float4(materialColor.rgb * lighting, materialColor.a);
}
