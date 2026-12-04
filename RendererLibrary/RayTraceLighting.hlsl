// CORE Engine - hybrid raster + compute ray-traced lighting.
//
// The raster pass produces a G-buffer (albedo/roughness and world normal/
// linear depth). A small compute pass builds a per-tile Dynamic Physical
// Lighting Resolution (DPLR) importance map, the main compute pass traces
// voxel shadow, indirect and specular rays, and a full-screen pass composites
// the result. The rasterised forward path in VoxelRenderer.hlsl remains the
// lightweight reference backend.

cbuffer ViewConstants : register(b0)
{
    float4x4 worldViewProjection;
    float4x4 world;
    float4 materialColor;
    float4 lightPositionIntensity;
    float4 lightColor;
    float4 viewportParams;      // x width, y height, z roughness (G-buffer), w material id
};

cbuffer LightingConstants : register(b1)
{
    float4x4 inverseViewProjection;
    float4 cameraPosition;      // xyz camera, w unused
    float4 cameraForward;       // xyz forward, w tanHalfFov
    float4 cameraRight;         // xyz right, w aspect
    float4 cameraUp;            // xyz up, w unused
    float4 sceneLightPosition;  // xyz position, w radiant intensity
    float4 sceneLightColor;     // rgb colour, w unused
    float4 sceneOrigin;         // xyz world position of voxel origin, w metres per voxel
    float4 sceneSize;           // xyz texel dimensions, w sampling stride
    float4 dplrWeights;         // x camera, y image, z curvature, w baseline
    float4 dplrParams;          // x adaptive strength, y spectral samples, z max secondary rays, w frame index
    float4 spacetimeParams;     // xyz source position (world), w Schwarzschild radius (world)
    float4 temporalParams;      // x history weight, y exposure, z reset history, w debug mode
    float4 opticalParams;       // x thin-film thickness (nm), y film index, z extinction, w max distance
    float4 targetParams;        // x width, y height, z tile size, w unused
    float4 spectralScale;       // xyz linear-sRGB scale for a uniform spectrum, w unused
    float4 lodParams;           // x reference distance, y min samples, z max samples, w lod bias
    float4 integrationParams;   // x geodesic step, y error tolerance, z volumetric step, w max geodesic steps
};

Texture3D<uint> SceneMaterials : register(t0);
Texture2D<float4> GBufferAlbedo : register(t1);       // rgb albedo, a roughness
Texture2D<float4> GBufferNormalDepth : register(t2);  // xyz world normal, w linear distance
Texture2D<float4> HistoryLighting : register(t3);
Texture2D<uint> TileImportance : register(t4);

RWTexture2D<float4> OutputLighting : register(u0);
RWTexture2D<uint> ImportanceOutput : register(u1);

SamplerState LinearSampler : register(s0);

static const float Pi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// Hashing and sampling
// ---------------------------------------------------------------------------
uint HashUint(uint value)
{
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    value ^= value >> 16;
    return value;
}

float Random(inout uint state)
{
    state = HashUint(state);
    return float(state & 0x00ffffffu) / 16777216.0;
}

float3 CosineHemisphere(float3 normal, inout uint state)
{
    const float u1 = Random(state);
    const float u2 = Random(state);
    const float radius = sqrt(u1);
    const float phi = 2.0 * Pi * u2;
    float3 tangent = abs(normal.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    tangent = normalize(cross(normal, tangent));
    const float3 bitangent = cross(normal, tangent);
    const float3 direction = tangent * (radius * cos(phi))
        + bitangent * (radius * sin(phi)) + normal * sqrt(saturate(1.0 - u1));
    return normalize(direction);
}

float3 SkyRadiance(float3 direction)
{
    const float horizon = saturate(direction.y * 0.5 + 0.5);
    const float3 zenith = float3(0.035, 0.055, 0.10);
    const float3 ground = float3(0.020, 0.018, 0.016);
    float3 sky = lerp(ground, zenith, pow(horizon, 1.4));
    // A soft directional glow towards the scene light acts as a cheap sun.
    const float3 toLight = normalize(sceneLightPosition.xyz - cameraPosition.xyz);
    const float sun = pow(saturate(dot(direction, toLight)), 64.0);
    sky += sceneLightColor.rgb * sun * 0.25;
    return sky;
}

// ---------------------------------------------------------------------------
// Spectral response (matches RendererLibrary::Spectral in LightingFramework.h)
// ---------------------------------------------------------------------------
float PiecewiseGaussian(float wavelength, float mean, float widthLeft, float widthRight)
{
    const float width = wavelength < mean ? widthLeft : widthRight;
    const float t = (wavelength - mean) / width;
    return exp(-0.5 * t * t);
}

float3 CieXyz(float wavelength)
{
    const float x = 1.056 * PiecewiseGaussian(wavelength, 599.8, 37.9, 31.0)
        + 0.362 * PiecewiseGaussian(wavelength, 442.0, 16.0, 26.7)
        - 0.065 * PiecewiseGaussian(wavelength, 501.1, 20.4, 26.2);
    const float y = 0.821 * PiecewiseGaussian(wavelength, 568.8, 46.9, 40.5)
        + 0.286 * PiecewiseGaussian(wavelength, 530.9, 16.3, 31.1);
    const float z = 1.217 * PiecewiseGaussian(wavelength, 437.0, 11.8, 36.0)
        + 0.681 * PiecewiseGaussian(wavelength, 459.0, 26.0, 13.8);
    return float3(x, y, z);
}

float3 XyzToLinearRgb(float3 xyz)
{
    return float3(
        3.2406 * xyz.x - 1.5372 * xyz.y - 0.4986 * xyz.z,
        -0.9689 * xyz.x + 1.8758 * xyz.y + 0.0415 * xyz.z,
        0.0557 * xyz.x - 0.2040 * xyz.y + 1.0570 * xyz.z);
}

// Linear-sRGB weight for a monochromatic sample, scaled so a uniform spectrum
// integrates to white.
float3 SpectralBandWeight(float wavelength)
{
    return XyzToLinearRgb(CieXyz(wavelength)) * spectralScale.xyz;
}

float3 ReflectanceBasisWeights(float wavelength)
{
    const float sigma = 52.0;
    const float3 t = (wavelength - float3(610.0, 550.0, 455.0)) / sigma;
    const float3 weights = exp(-0.5 * t * t);
    const float total = weights.x + weights.y + weights.z;
    if (total <= 1.0e-12) return float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0);
    return weights / total;
}

float SpectralReflectance(float3 linearRgb, float wavelength)
{
    return saturate(dot(linearRgb, ReflectanceBasisWeights(wavelength)));
}

float SampleWavelength(float sampleIndex, float sampleCount, inout uint state)
{
    const float fraction = (sampleIndex + Random(state)) / max(sampleCount, 1.0);
    return lerp(380.0, 720.0, saturate(fraction));
}

// Two-beam thin-film interference. Returns 0 when wave optics are disabled.
float ThinFilmReflectance(float wavelengthNm, float cosTheta)
{
    const float thicknessNm = opticalParams.x;
    if (thicknessNm <= 0.0) return 0.0;
    const float filmIndex = max(opticalParams.y, 1.0);
    const float sinIncident = sqrt(saturate(1.0 - cosTheta * cosTheta)) / filmIndex;
    const float cosFilm = sqrt(saturate(1.0 - sinIncident * sinIncident));
    const float r01 = (1.0 - filmIndex) / (1.0 + filmIndex);
    const float r12 = (filmIndex - 1.5) / (filmIndex + 1.5);
    const float phase = 4.0 * Pi * filmIndex * thicknessNm * cosFilm / max(wavelengthNm, 1.0);
    const float value = r01 * r01 + r12 * r12 + 2.0 * abs(r01 * r12) * cos(phase);
    return saturate(value);
}

// ---------------------------------------------------------------------------
// Voxel traversal
// ---------------------------------------------------------------------------
struct VoxelHit
{
    bool hit;
    float3 worldPosition;
    float3 normal;
    float distance;
    uint material;
};

bool InScene(int3 cell)
{
    return cell.x >= 0 && cell.y >= 0 && cell.z >= 0
        && cell.x < int(sceneSize.x) && cell.y < int(sceneSize.y)
        && cell.z < int(sceneSize.z);
}

VoxelHit TraceVoxels(float3 origin, float3 direction, float maxDistance)
{
    VoxelHit result;
    result.hit = false;
    result.material = 0u;
    result.normal = float3(0.0, 0.0, 0.0);
    result.worldPosition = origin;
    result.distance = 0.0;

    const float texelScale = sceneOrigin.w * max(sceneSize.w, 1.0);
    if (texelScale <= 0.0 || sceneSize.x <= 0.0 || sceneSize.y <= 0.0 || sceneSize.z <= 0.0)
    {
        return result;
    }

    const float3 localOrigin = (origin - sceneOrigin.xyz) / texelScale;
    const float3 boxMinimum = float3(0.0, 0.0, 0.0);
    const float3 boxMaximum = sceneSize.xyz;

    float tEnter = 0.0;
    float tExit = maxDistance / texelScale;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (abs(direction[axis]) < 1.0e-8)
        {
            if (localOrigin[axis] < boxMinimum[axis] || localOrigin[axis] > boxMaximum[axis])
            {
                return result;
            }
        }
        else
        {
            float first = (boxMinimum[axis] - localOrigin[axis]) / direction[axis];
            float second = (boxMaximum[axis] - localOrigin[axis]) / direction[axis];
            if (first > second)
            {
                const float swap = first;
                first = second;
                second = swap;
            }
            tEnter = max(tEnter, first);
            tExit = min(tExit, second);
            if (tEnter > tExit) return result;
        }
    }
    if (tExit <= 0.0) return result;

    float t = max(tEnter, 0.0) + 1.0e-4;
    int3 cell = int3(floor(localOrigin + direction * t));
    const int3 step = int3(direction.x >= 0.0 ? 1 : -1,
        direction.y >= 0.0 ? 1 : -1, direction.z >= 0.0 ? 1 : -1);
    const float3 inverseDirection = float3(
        abs(direction.x) > 1.0e-8 ? 1.0 / direction.x : 1.0e8,
        abs(direction.y) > 1.0e-8 ? 1.0 / direction.y : 1.0e8,
        abs(direction.z) > 1.0e-8 ? 1.0 / direction.z : 1.0e8);
    float3 tMaximum = float3(
        ((cell.x + (step.x > 0 ? 1 : 0)) - localOrigin.x) * inverseDirection.x,
        ((cell.y + (step.y > 0 ? 1 : 0)) - localOrigin.y) * inverseDirection.y,
        ((cell.z + (step.z > 0 ? 1 : 0)) - localOrigin.z) * inverseDirection.z);
    const float3 tDelta = abs(inverseDirection);

    int lastAxis = -1;
    int lastStep = 1;
    // Bound comes from a constant buffer so the compiler keeps this as a real
    // loop instead of attempting to unroll hundreds of iterations.
    const int maxSteps = max(int(targetParams.w), 16);
    int iteration = 0;
    bool finished = false;
    while (iteration < maxSteps && !finished)
    {
        if (!InScene(cell))
        {
            finished = true;
        }
        else
        {
            const uint material = SceneMaterials.Load(int4(cell, 0));
            if (material != 0u)
            {
                result.hit = true;
                result.material = material;
                result.distance = t * texelScale;
                result.worldPosition = origin + direction * result.distance;
                if (lastAxis >= 0)
                {
                    result.normal = float3(lastAxis == 0 ? -float(lastStep) : 0.0,
                        lastAxis == 1 ? -float(lastStep) : 0.0,
                        lastAxis == 2 ? -float(lastStep) : 0.0);
                }
                else
                {
                    // Started inside solid material: face the ray so shadow and
                    // bounce rays do not produce a degenerate zero normal.
                    result.normal = -direction;
                }
                finished = true;
            }
            else
            {
                if (tMaximum.x < tMaximum.y && tMaximum.x < tMaximum.z)
                {
                    cell.x += step.x;
                    t = tMaximum.x;
                    tMaximum.x += tDelta.x;
                    lastAxis = 0;
                    lastStep = step.x;
                }
                else if (tMaximum.y < tMaximum.z)
                {
                    cell.y += step.y;
                    t = tMaximum.y;
                    tMaximum.y += tDelta.y;
                    lastAxis = 1;
                    lastStep = step.y;
                }
                else
                {
                    cell.z += step.z;
                    t = tMaximum.z;
                    tMaximum.z += tDelta.z;
                    lastAxis = 2;
                    lastStep = step.z;
                }
                if (t > tExit) finished = true;
            }
        }
        ++iteration;
    }
    return result;
}

bool TraceOccluded(float3 origin, float3 direction, float maxDistance)
{
    return TraceVoxels(origin, direction, maxDistance).hit;
}

// Weak-field null-geodesic bending. The deflection magnitude 2 r_s / b is the
// small-angle limit used by Spacetime::weakFieldPointMassDeflectionRadians.
float3 BendDirection(float3 origin, float3 direction)
{
    const float schwarzschildRadius = spacetimeParams.w;
    if (schwarzschildRadius <= 0.0) return direction;
    const float3 toSource = spacetimeParams.xyz - origin;
    const float along = dot(toSource, direction);
    const float3 closest = origin + direction * along;
    const float3 offset = spacetimeParams.xyz - closest;
    const float impact = length(offset);
    if (impact < 1.0e-5) return direction;
    const float limit = min(2.0 * schwarzschildRadius / max(impact, schwarzschildRadius * 1.5),
        0.35);
    return normalize(direction + normalize(offset) * limit);
}

// ---------------------------------------------------------------------------
// Adaptive null-geodesic integration
//
// Far from the hole the analytic weak-field deflection above is accurate and
// cheap. Close to the photon sphere the small-angle limit breaks down, so the
// ray is integrated with RK4 on the Cartesian null-geodesic equation
//
//     d2x/dl2 = -1.5 * h^2 * r_s * x / r^5
//
// where h = |x cross v| is the conserved specific angular momentum. The step
// shrinks with radius (integrationParams.x, y) so work is concentrated on the
// rays that actually feel strong curvature.
// ---------------------------------------------------------------------------
uint SceneMaterialAt(float3 worldPosition)
{
    const float texelScale = sceneOrigin.w * max(sceneSize.w, 1.0);
    if (texelScale <= 0.0 || sceneSize.x <= 0.0 || sceneSize.y <= 0.0
        || sceneSize.z <= 0.0)
    {
        return 0u;
    }
    const float3 local = (worldPosition - sceneOrigin.xyz) / texelScale;
    if (local.x < 0.0 || local.y < 0.0 || local.z < 0.0
        || local.x >= sceneSize.x || local.y >= sceneSize.y || local.z >= sceneSize.z)
    {
        return 0u;
    }
    return SceneMaterials.Load(int4(int3(floor(local)), 0));
}

float3 SceneNormalAt(float3 worldPosition, float3 fallbackDirection)
{
    const float texelScale = sceneOrigin.w * max(sceneSize.w, 1.0);
    const float epsilon = max(texelScale, 1.0e-4);
    const float3 dx = float3(epsilon, 0.0, 0.0);
    const float3 dy = float3(0.0, epsilon, 0.0);
    const float3 dz = float3(0.0, 0.0, epsilon);
    const float3 normal = float3(
        SceneMaterialAt(worldPosition + dx) != 0u ? 1.0 : 0.0,
        SceneMaterialAt(worldPosition + dy) != 0u ? 1.0 : 0.0,
        SceneMaterialAt(worldPosition + dz) != 0u ? 1.0 : 0.0)
        - float3(
            SceneMaterialAt(worldPosition - dx) != 0u ? 1.0 : 0.0,
            SceneMaterialAt(worldPosition - dy) != 0u ? 1.0 : 0.0,
            SceneMaterialAt(worldPosition - dz) != 0u ? 1.0 : 0.0);
    if (dot(normal, normal) < 1.0e-8) return normalize(-fallbackDirection);
    return normalize(normal);
}

float3 GeodesicAcceleration(float3 offset, float h2)
{
    const float r2 = max(dot(offset, offset), 1.0e-8);
    const float r = sqrt(r2);
    const float denominator = r2 * r2 * r + 1.0e-8;
    return offset * (-1.5 * h2 * spacetimeParams.w / denominator);
}

struct GeodesicTrace
{
    bool captured;
    bool hit;
    uint material;
    float3 direction;
    float3 worldPosition;
    float3 normal;
};

GeodesicTrace TraceGeodesic(float3 origin, float3 direction, float maxDistance)
{
    GeodesicTrace result;
    result.captured = false;
    result.hit = false;
    result.material = 0u;
    result.direction = direction;
    result.worldPosition = origin;
    result.normal = -direction;

    const float schwarzschildRadius = spacetimeParams.w;
    if (schwarzschildRadius <= 0.0)
    {
        const VoxelHit straight = TraceVoxels(origin, direction, maxDistance);
        result.hit = straight.hit;
        result.material = straight.material;
        result.worldPosition = straight.worldPosition;
        result.normal = straight.normal;
        return result;
    }

    float3 position = origin - spacetimeParams.xyz;
    float3 velocity = direction;
    const float3 angularMomentum = cross(position, velocity);
    const float h2 = dot(angularMomentum, angularMomentum);
    const float impact = length(angularMomentum);

    // Analytic weak-field path: accurate while the impact parameter is well
    // outside the strong-field region and much cheaper than integration.
    if (impact > max(8.0 * schwarzschildRadius, 1.0))
    {
        const float3 bent = BendDirection(origin, direction);
        const VoxelHit straight = TraceVoxels(origin, bent, maxDistance);
        result.hit = straight.hit;
        result.material = straight.material;
        result.worldPosition = straight.worldPosition;
        result.normal = straight.normal;
        result.direction = bent;
        return result;
    }

    const float baseStep = max(integrationParams.x, schwarzschildRadius * 0.02);
    // Lower tolerance values shrink the step and buy accuracy near the hole.
    const float toleranceScale = clamp(integrationParams.y / 0.01, 0.25, 4.0);
    const int stepLimit = max(int(integrationParams.w), 8);
    float travelled = 0.0;
    int step = 0;
    bool finished = false;
    while (step < stepLimit && !finished)
    {
        const float radius = length(position);
        if (radius <= schwarzschildRadius)
        {
            result.captured = true;
            result.direction = normalize(velocity);
            return result;
        }

        float dt = baseStep * clamp(radius / (4.0 * schwarzschildRadius), 0.25, 8.0);
        dt = max(dt * toleranceScale, schwarzschildRadius * 0.01);
        // Never step across the horizon in one go.
        dt = min(dt, max(radius - schwarzschildRadius * 1.05, baseStep * 0.05));

        const float3 k1v = GeodesicAcceleration(position, h2);
        const float3 p2 = position + velocity * (0.5 * dt);
        const float3 v2 = velocity + k1v * (0.5 * dt);
        const float3 k2v = GeodesicAcceleration(p2, h2);
        const float3 p3 = position + v2 * (0.5 * dt);
        const float3 v3 = velocity + k2v * (0.5 * dt);
        const float3 k3v = GeodesicAcceleration(p3, h2);
        const float3 p4 = position + v3 * dt;
        const float3 v4 = velocity + k3v * dt;
        const float3 k4v = GeodesicAcceleration(p4, h2);

        const float3 newPosition = position
            + (velocity + 2.0 * v2 + 2.0 * v3 + v4) * (dt / 6.0);
        const float3 newVelocity = normalize(velocity
            + (k1v + 2.0 * k2v + 2.0 * k3v + k4v) * (dt / 6.0));

        const float3 midpoint = (position + newPosition) * 0.5 + spacetimeParams.xyz;
        const uint midpointMaterial = SceneMaterialAt(midpoint);
        const float3 endPosition = newPosition + spacetimeParams.xyz;
        const uint endMaterial = SceneMaterialAt(endPosition);
        if (midpointMaterial != 0u || endMaterial != 0u)
        {
            const float3 hitPosition = midpointMaterial != 0u ? midpoint : endPosition;
            result.hit = true;
            result.material = midpointMaterial != 0u ? midpointMaterial : endMaterial;
            result.worldPosition = hitPosition;
            result.normal = SceneNormalAt(hitPosition, newVelocity);
            result.direction = newVelocity;
            return result;
        }

        position = newPosition;
        velocity = newVelocity;
        travelled += dt;
        ++step;
        if (travelled >= maxDistance) finished = true;
    }

    result.direction = normalize(velocity);
    result.worldPosition = position + spacetimeParams.xyz;
    result.normal = -result.direction;
    return result;
}

float3 PaletteAlbedo(uint material)
{
    // Mirrors RendererLibrary::materialPropertiesForId for the built-in palette.
    if (material == 0u) return float3(0.66, 0.67, 0.70);
    if (material == 1u) return float3(0.62, 0.64, 0.68);
    if (material == 2u) return float3(0.42, 0.56, 0.74);
    if (material == 3u) return float3(0.74, 0.53, 0.38);
    if (material == 4u) return float3(0.40, 0.62, 0.47);
    if (material == 5u) return float3(0.70, 0.43, 0.50);
    if (material == 6u) return float3(0.76, 0.68, 0.40);
    if (material == 7u) return float3(0.52, 0.48, 0.68);
    if (material == 8u) return float3(0.68, 0.59, 0.50);
    const float hue = frac(float(material) * 0.6180339887498949);
    return saturate(0.5 + 0.5 * cos(2.0 * Pi * (hue + float3(0.0, 0.33, 0.67))));
}

float3 DirectLightAt(float3 position, float3 normal, float3 albedo, inout uint state)
{
    const float3 toLight = sceneLightPosition.xyz - position;
    const float distanceSquared = max(dot(toLight, toLight), 1.0e-4);
    const float3 lightDirection = toLight * rsqrt(distanceSquared);
    const float cosine = saturate(dot(normal, lightDirection));
    if (cosine <= 0.0) return float3(0.0, 0.0, 0.0);
    const float3 shadowOrigin = position + normal * (sceneOrigin.w * 0.05 + 1.0e-3);
    if (TraceOccluded(shadowOrigin, lightDirection, sqrt(distanceSquared) - 1.0e-3))
    {
        return float3(0.0, 0.0, 0.0);
    }
    const uint spectralSamples = uint(clamp(dplrParams.y, 1.0, 8.0));
    float3 radiance = float3(0.0, 0.0, 0.0);
    for (uint sample = 0u; sample < spectralSamples; ++sample)
    {
        const float wavelength = SampleWavelength(float(sample), float(spectralSamples), state);
        const float reflectance = SpectralReflectance(albedo, wavelength);
        radiance += SpectralBandWeight(wavelength) * reflectance;
    }
    radiance /= float(spectralSamples);
    const float3 light = sceneLightColor.rgb * sceneLightPosition.w * cosine
        / (Pi * distanceSquared);
    return radiance * light;
}

float3 ShadeSurface(float3 position, float3 normal, float3 albedo, float3 viewDirection,
    inout uint state)
{
    const float3 ambient = albedo * 0.04;
    float3 result = ambient + DirectLightAt(position, normal, albedo, state);

    if (dplrParams.z > 0.0)
    {
        const int secondaryRays = int(clamp(dplrParams.z, 1.0, 4.0));
        int bounce = 0;
        while (bounce < secondaryRays)
        {
            const float3 bounceDirection = CosineHemisphere(normal, state);
            const GeodesicTrace hit = TraceGeodesic(position + normal * 1.0e-3,
                bounceDirection, opticalParams.w);
            if (hit.hit)
            {
                const float3 hitAlbedo = PaletteAlbedo(hit.material);
                result += albedo * hitAlbedo * DirectLightAt(hit.worldPosition,
                    hit.normal, hitAlbedo, state) / float(secondaryRays);
            }
            else if (!hit.captured)
            {
                result += albedo * SkyRadiance(hit.direction) / float(secondaryRays);
            }
            ++bounce;
        }

        // Specular reflection, integrated over the sampled spectrum so thin-film
        // interference and Fresnel behave per wavelength.
        const float3 reflected = reflect(viewDirection, normal);
        const GeodesicTrace specularHit = TraceGeodesic(position + normal * 1.0e-3,
            reflected, opticalParams.w);
        float3 specularRadiance;
        if (specularHit.hit)
        {
            const float3 hitAlbedo = PaletteAlbedo(specularHit.material);
            specularRadiance = hitAlbedo * 0.35
                + DirectLightAt(specularHit.worldPosition, specularHit.normal, hitAlbedo, state);
        }
        else if (specularHit.captured)
        {
            specularRadiance = float3(0.0, 0.0, 0.0);
        }
        else
        {
            specularRadiance = SkyRadiance(specularHit.direction);
        }
        const uint spectralSamples = uint(clamp(dplrParams.y, 1.0, 8.0));
        const float cosTheta = saturate(dot(normal, -viewDirection));
        float3 specular = float3(0.0, 0.0, 0.0);
        for (uint sample = 0u; sample < spectralSamples; ++sample)
        {
            const float wavelength = SampleWavelength(float(sample), float(spectralSamples), state);
            const float fresnel = 0.04 + 0.96 * pow(1.0 - cosTheta, 5.0);
            const float film = ThinFilmReflectance(wavelength, cosTheta);
            const float reflectance = saturate(fresnel + film * (1.0 - fresnel));
            specular += SpectralBandWeight(wavelength) * reflectance;
        }
        specular /= float(spectralSamples);
        result += specular * specularRadiance;
    }
    return result;
}

// ---------------------------------------------------------------------------
// G-buffer pass
// ---------------------------------------------------------------------------
struct GBufferVertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
};

struct GBufferVertexOutput
{
    float4 position : SV_POSITION;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 albedo : TEXCOORD2;
    float roughness : TEXCOORD3;
};

GBufferVertexOutput GBufferVS(GBufferVertexInput input)
{
    GBufferVertexOutput output;
    const float4 local = float4(input.position, 1.0);
    output.position = mul(local, worldViewProjection);
    output.worldPosition = mul(local, world).xyz;
    output.normal = normalize(input.normal);
    output.albedo = materialColor.rgb;
    output.roughness = viewportParams.z;
    return output;
}

struct GBufferPixelOutput
{
    float4 albedo : SV_Target0;
    float4 normalDepth : SV_Target1;
};

GBufferPixelOutput GBufferPS(GBufferVertexOutput input)
{
    GBufferPixelOutput output;
    output.albedo = float4(saturate(input.albedo), saturate(input.roughness));
    const float depth = distance(input.worldPosition, cameraPosition.xyz);
    output.normalDepth = float4(normalize(input.normal), depth);
    return output;
}

// ---------------------------------------------------------------------------
// DPLR importance pass
// ---------------------------------------------------------------------------
float Luminance(float3 colour)
{
    return dot(colour, float3(0.2126, 0.7152, 0.0722));
}

float ImportanceValue(float3 position, float luminance, float gradient, float curvature)
{
    const float distanceToCamera = distance(position, cameraPosition.xyz);
    const float proximity = 1.0 / (1.0 + distanceToCamera / max(lodParams.x, 0.001));
    const float imageTerm = 0.5 * saturate(luminance) + 0.3 * saturate(gradient) + 0.1;
    const float total = dplrWeights.x + dplrWeights.y + dplrWeights.z + dplrWeights.w;
    if (total <= 0.0) return 0.0;
    const float value = dplrWeights.x * proximity + dplrWeights.y * imageTerm
        + dplrWeights.z * saturate(curvature) + dplrWeights.w * 0.5;
    return saturate(value / total);
}

[numthreads(8, 8, 1)]
void BuildImportance(uint3 id : SV_DispatchThreadID)
{
    const int2 size = int2(targetParams.xy);
    const int tileSize = max(int(targetParams.z), 1);
    const int2 tileCount = (size + tileSize - 1) / tileSize;
    if (int(id.x) >= tileCount.x || int(id.y) >= tileCount.y) return;

    const int2 tileOrigin = int2(id.xy) * tileSize;
    const int2 tileEnd = min(tileOrigin + tileSize, size);
    const int stepPixels = max(tileSize / 4, 1);

    float distanceSum = 0.0;
    float luminanceSum = 0.0;
    float gradientSum = 0.0;
    float curvatureSum = 0.0;
    float samples = 0.0;
    float3 centre = float3(0.0, 0.0, 0.0);

    for (int y = tileOrigin.y; y < tileEnd.y; y += stepPixels)
    {
        for (int x = tileOrigin.x; x < tileEnd.x; x += stepPixels)
        {
            const float4 normalDepth = GBufferNormalDepth.Load(int3(x, y, 0));
            if (normalDepth.w <= 0.0) continue;
            const float4 albedo = GBufferAlbedo.Load(int3(x, y, 0));
            const float2 uv = (float2(x, y) + 0.5) / targetParams.xy;
            const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
            float4 farWorld = mul(float4(ndc, 1.0, 1.0), inverseViewProjection);
            farWorld.xyz /= farWorld.w;
            const float3 viewDirection = normalize(farWorld.xyz - cameraPosition.xyz);
            const float3 position = cameraPosition.xyz + viewDirection * normalDepth.w;

            const float luminance = Luminance(albedo.rgb);
            const float4 left = GBufferAlbedo.Load(int3(max(x - 1, 0), y, 0));
            const float4 right = GBufferAlbedo.Load(int3(min(x + 1, size.x - 1), y, 0));
            const float4 up = GBufferAlbedo.Load(int3(x, max(y - 1, 0), 0));
            const float4 down = GBufferAlbedo.Load(int3(x, min(y + 1, size.y - 1), 0));
            const float gradient = abs(Luminance(right.rgb) - Luminance(left.rgb))
                + abs(Luminance(down.rgb) - Luminance(up.rgb));

            float curvature = 0.0;
            if (spacetimeParams.w > 0.0)
            {
                const float radius = max(distance(position, spacetimeParams.xyz), 1.0e-3);
                curvature = saturate(spacetimeParams.w / radius);
            }

            distanceSum += normalDepth.w;
            luminanceSum += luminance;
            gradientSum += gradient;
            curvatureSum += curvature;
            centre += position;
            samples += 1.0;
        }
    }

    float importance = 0.0;
    if (samples > 0.0)
    {
        centre /= samples;
        importance = ImportanceValue(centre, luminanceSum / samples,
            gradientSum / samples, curvatureSum / samples);
    }

    const int minimumSamples = int(lodParams.y);
    const int maximumSamples = max(int(lodParams.z), minimumSamples);
    const int rays = minimumSamples
        + int(round(importance * float(maximumSamples - minimumSamples)));
    const int lod = clamp(int(round((1.0 - importance) * 4.0 + lodParams.w)), 0, 4);
    const float averageGradient = samples > 0.0 ? gradientSum / samples : 0.0;
    const uint packed = uint(clamp(rays, 1, 64))
        | (uint(clamp(int(importance * 255.0), 0, 255)) << 8)
        | (uint(lod) << 16)
        | (uint(clamp(int(averageGradient * 255.0), 0, 255)) << 19);
    ImportanceOutput[int2(id.xy)] = packed;
}

// ---------------------------------------------------------------------------
// Ray-traced lighting pass
// ---------------------------------------------------------------------------
[numthreads(8, 8, 1)]
void TraceLighting(uint3 id : SV_DispatchThreadID)
{
    const int2 size = int2(targetParams.xy);
    if (int(id.x) >= size.x || int(id.y) >= size.y) return;
    const int2 pixel = int2(id.xy);

    const float4 normalDepth = GBufferNormalDepth.Load(int3(pixel, 0));
    const float4 albedo = GBufferAlbedo.Load(int3(pixel, 0));
    const float2 uv = (float2(pixel) + 0.5) / targetParams.xy;
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 farWorld = mul(float4(ndc, 1.0, 1.0), inverseViewProjection);
    farWorld.xyz /= farWorld.w;
    const float3 viewDirection = normalize(farWorld.xyz - cameraPosition.xyz);

    uint state = HashUint((uint(pixel.x) * 1973u) ^ (uint(pixel.y) * 9277u)
        ^ (uint(dplrParams.w) * 26699u) ^ 0x9e3779b9u);

    float3 colour = float3(0.0, 0.0, 0.0);
    if (normalDepth.w <= 0.0)
    {
        // Background pixels still traverse the bent space-time path, so a black
        // hole lenses the sky and can occlude it entirely (photon capture).
        if (spacetimeParams.w > 0.0)
        {
            const GeodesicTrace bent = TraceGeodesic(cameraPosition.xyz, viewDirection,
                opticalParams.w);
            if (bent.captured)
            {
                colour = float3(0.0, 0.0, 0.0);
            }
            else if (bent.hit)
            {
                const float3 hitAlbedo = PaletteAlbedo(bent.material);
                colour = hitAlbedo * 0.04
                    + DirectLightAt(bent.worldPosition, bent.normal, hitAlbedo, state);
            }
            else
            {
                colour = SkyRadiance(bent.direction);
            }
        }
        else
        {
            colour = SkyRadiance(viewDirection);
        }
    }
    else
    {
        const int tileSize = max(int(targetParams.z), 1);
        const uint packed = TileImportance.Load(int3(pixel / tileSize, 0));
        int rays = int(packed & 0xffu);
        if (rays < 1) rays = 1;
        const float3 position = cameraPosition.xyz + viewDirection * normalDepth.w;
        const float3 normal = normalize(normalDepth.xyz);
        int sample = 0;
        while (sample < rays)
        {
            colour += ShadeSurface(position, normal, albedo.rgb, viewDirection, state);
            ++sample;
        }
        colour /= float(rays);
    }

    // Temporal accumulation. History is invalidated on camera movement (the CPU
    // sets temporalParams.z) and on resize.
    const float historyWeight = temporalParams.z > 0.5 ? 0.0 : saturate(temporalParams.x);
    if (historyWeight > 0.0)
    {
        const float3 history = HistoryLighting.Load(int3(pixel, 0)).rgb;
        colour = lerp(colour, history, historyWeight);
    }

    if (temporalParams.w > 0.5)
    {
        const int tileSize = max(int(targetParams.z), 1);
        const uint packed = TileImportance.Load(int3(pixel / tileSize, 0));
        const float importance = float((packed >> 8) & 0xffu) / 255.0;
        const float opticalLod = float((packed >> 16) & 7u) / 4.0;
        const float gradient = float((packed >> 19) & 0xffu) / 255.0;
        const float cost = float(packed & 0xffu) / max(lodParams.z, 1.0);
        const float3 hitPosition = cameraPosition.xyz
            + viewDirection * max(normalDepth.w, 0.0);
        float metric = 0.0;
        if (temporalParams.w < 1.5)
        {
            metric = importance;                       // calculation density
        }
        else if (temporalParams.w < 2.5)
        {
            metric = opticalLod;                       // optical LOD
        }
        else if (temporalParams.w < 3.5)
        {
            const float radius = max(distance(hitPosition, spacetimeParams.xyz), 1.0e-3);
            metric = spacetimeParams.w > 0.0
                ? saturate(spacetimeParams.w / radius) : 0.0;
        }
        else if (temporalParams.w < 4.5)
        {
            metric = gradient;                         // luminance-gradient variance
        }
        else if (temporalParams.w < 5.5)
        {
            metric = saturate(cost);                   // GPU ray-cost proxy
        }
        else
        {
            const float texelScale = max(sceneOrigin.w * max(sceneSize.w, 1.0), 1.0e-6);
            const float3 local = (hitPosition - sceneOrigin.xyz) / texelScale;
            const bool inside = local.x >= 0.0 && local.y >= 0.0 && local.z >= 0.0
                && local.x < sceneSize.x && local.y < sceneSize.y
                && local.z < sceneSize.z;
            metric = (inside && normalDepth.w > 0.0) ? 0.55 : 0.0;
            if (inside && normalDepth.w > 0.0)
            {
                const uint material = SceneMaterials.Load(
                    int4(int3(floor(local)), 0));
                metric = material != 0u ? 1.0 : 0.55;
            }
        }
        colour = lerp(colour, float3(metric, metric, metric), 0.9);
    }

    // History stores radiance, so exposure is applied only during presentation.
    OutputLighting[pixel] = float4(max(colour, 0.0), 1.0);
}

// ---------------------------------------------------------------------------
// Composite pass
// ---------------------------------------------------------------------------
Texture2D<float4> LightingTexture : register(t5);

struct FullscreenOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

FullscreenOutput FullscreenVS(uint vertexId : SV_VertexID)
{
    FullscreenOutput output;
    const float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.uv = uv;
    output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

float3 AcesTonemap(float3 colour)
{
    // Narkowicz 2015 ACES fit.
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((colour * (a * colour + b)) / (colour * (c * colour + d) + e));
}

float4 CompositePS(FullscreenOutput input) : SV_TARGET
{
    const float3 hdr = LightingTexture.SampleLevel(LinearSampler, input.uv, 0).rgb;
    const float3 mapped = AcesTonemap(hdr * temporalParams.y);
    return float4(pow(mapped, 1.0 / 2.2), 1.0);
}
