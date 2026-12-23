// Packed Season 3 billboard particle input and per-view camera/fog bindings.
struct Particle {
    float3 position;
    uint tint;
    float4 normal;
    uint layers;
    uint uvFlip;
    float blend;
    float rotation;
    float radius;
    float yaw;
    float alpha;
    float ramp;
    float4 lightingUV;
};
StructuredBuffer<Particle> particles : register(t63);
cbuffer Material : register(b0) {
    float4 sizeLimits : packoffset(c0);
    float4 fadeAndFog : packoffset(c1);
};
cbuffer Draw : register(b1) {
    uint branch : packoffset(c2.w);
    float3 fixedRight : packoffset(c4);
    float3 fixedUp : packoffset(c5);
};
cbuffer Camera : register(b2) {
    float cameraHeight : packoffset(c0.w);
    float4 projection[4] : packoffset(c1);
#ifdef RESOURCE_SPRITE_MOTION
    float4 previousProjection[4] : packoffset(c6);
#endif
    float4 fogDensity : packoffset(c11);
    float4 fogBase : packoffset(c12);
    float4 fogDirectional : packoffset(c13);
    float4 fogOrientation : packoffset(c14);
    float4 fogBounds : packoffset(c15);
};
cbuffer Model : register(b3) {
    float4 transform[3] : packoffset(c0);
#ifdef RESOURCE_SPRITE_MOTION
    float4 previousTransform[3] : packoffset(c3);
#endif
};
struct Raster {
    float2 uv : TEXCOORD0;
#ifndef RESOURCE_SPRITE_NO_LIGHTING
    float2 lightingUV : TEXCOORD5;
#endif
    nointerpolation uint2 layers : TEXCOORD1;
    float4 tint : COLOR0;
    float4 animation : TEXCOORD2;
#ifndef RESOURCE_SPRITE_NO_FOG
    float4 fog : TEXCOORD3;
#endif
#ifdef RESOURCE_SPRITE_MOTION
    float4 previousClip : TEXCOORD4;
#endif
    precise float4 clipPosition : SV_Position;
};

float4 projectDirection(float3 p) {
    return float4(dot(p, projection[0].xyz), dot(p, projection[1].xyz),
                  dot(p, projection[2].xyz), dot(p, projection[3].xyz));
}

float4 fogAt(float3 p, float distance) {
    float path = max(1e-5, distance + fogBase.w);
    float low = min(cameraHeight, cameraHeight + p.z);
    float span = max(cameraHeight, cameraHeight + p.z) - low;
    float2 bands = saturate((fogBounds.xy - low) / max(1e-5, span));
    float before = path * bands.x;
    float middle = mad(path, bands.y, -before);
    float after = mad(-path, bands.y, path);
    float density = mad(fogDensity.z, saturate((low - fogBounds.x) * fogBounds.z), fogDensity.x);
    float slope = saturate(span * fogBounds.z) * fogDensity.z / path;
    float baseline = mad(fogDensity.x, before, after * fogDensity.y);
    float fog = (1 - exp2(-mad(mad(middle * slope, 0.5, density), middle, baseline))) * fogDensity.w;
    float direction = saturate(fogOrientation.w * (-dot(fogOrientation.xyz, -normalize(p)) - fogDirectional.w));
    return float4(mad(fogDirectional.xyz, direction * direction, fogBase.xyz) * fadeAndFog.w, fog * fadeAndFog.z);
}

Raster main(uint vertex : SV_VertexID) {
    Particle particle = particles[vertex >> 2];
    uint corner = vertex & 3u;
    uint second = (corner >> 1) & 1u;
    uint mirrored = (corner ^ second) & 1u;
    float2 side = float2(second, mirrored) * 2 - 1;
    precise float3 p = float3(dot(particle.position, transform[0].xyz),
                              dot(particle.position, transform[1].xyz),
                              dot(particle.position, transform[2].xyz))
                     + float3(transform[0].w, transform[1].w, transform[2].w);
    float distance = length(p);
    uint4 tintBytes = uint4(particle.tint, particle.tint >> 8, particle.tint >> 16, particle.tint >> 24) & 255u;
    float4 tint = float4(tintBytes) / 255.0;
    tint.rgb = 4 * tint.rgb * tint.rgb;
    float radius = particle.radius;
    if (branch & 128u) {
        float requested = max(sizeLimits.x * distance, radius);
        float start = sizeLimits.z * distance;
        float end = sizeLimits.w * distance;
        if (requested > start) {
            tint *= requested > end ? 0 : 1 - (requested - start) / (end - start);
            if (requested > end) requested = 0;
        }
        float fade = 1 - saturate((distance - fadeAndFog.x) * fadeAndFog.y);
        tint *= fade;
        radius = min(sizeLimits.y * distance, fade > 0 ? requested : 0);
    }
    if (tint.a < 1.0 / 255.0)
        radius = 0;

    float sine, cosine;
    sincos(particle.rotation, sine, cosine);
    float4 x = 0;
    float4 y = 0;
    uint facing = branch & 7u;
    if (facing == 0) {
        float3 projectedX, projectedY;
        if (branch & 256u) {
            projectedX = float3(-radius * cosine, -particle.yaw * sine, 0);
            projectedY = float3(-radius * sine, particle.yaw * cosine, 0);
        } else {
            float yawSine, yawCosine;
            sincos(particle.yaw, yawSine, yawCosine);
            float3 scale = float3(-yawCosine, 1, yawSine);
            projectedX = scale * radius * float3(cosine, -sine, cosine);
            projectedY = scale * radius * float3(sine, cosine, sine);
        }
        float3 projectionScale = float3(length(projection[0].xyz), length(projection[1].xyz),
                                       dot(projection[2].xyz, projection[3].xyz));
        x = float4(projectedX * projectionScale, projectedX.z);
        y = float4(projectedY * projectionScale, projectedY.z);
    } else if (facing == 2) {
        x = projectDirection(fixedRight * (particle.radius * cosine) - fixedUp * (particle.radius * sine));
        y = projectDirection(fixedRight * (particle.radius * sine) + fixedUp * (particle.radius * cosine));
    } else if (distance > radius * 0.5) {
        float3 right, up;
        if (facing == 3) {
            float3 reference = abs(particle.normal.z) > 0.9 ? float3(1,0,0) : float3(0,0,1);
            up = normalize(cross(particle.normal.xyz, reference));
            right = cross(particle.normal.xyz, up);
        } else {
            float yawSine, yawCosine;
            sincos(particle.yaw, yawSine, yawCosine);
            float2 direction = normalize(p.xy);
            right = float3(direction.x * yawSine - direction.y * yawCosine,
                           direction.y * yawSine + direction.x * yawCosine, 0);
            up = float3(0,0,1);
        }
        x = projectDirection(right * (radius * cosine) - up * (radius * sine));
        y = projectDirection(right * (radius * sine) + up * (radius * cosine));
        if (distance < radius * 2) {
            float scale = saturate((distance - radius * 0.5) / (radius * 0.5));
            tint *= scale * scale * (3 - 2 * scale);
        }
    }

    float4 center = projectDirection(p)
                  + float4(projection[0].w, projection[1].w, projection[2].w, projection[3].w);
    Raster output;
    uint flipped = corner ^ second ^ particle.uvFlip;
    output.uv = float2(flipped >> 1, ~flipped & 1u);
#ifndef RESOURCE_SPRITE_NO_LIGHTING
    output.lightingUV = float2(second ? particle.lightingUV.z : particle.lightingUV.x,
                               mirrored ? particle.lightingUV.y : particle.lightingUV.w);
#endif
    output.layers = uint2(particle.layers & 65535u, particle.layers >> 16);
    output.tint = tint;
#ifndef RESOURCE_SPRITE_NO_FOG
    output.fog = fogAt(p, distance);
#endif
    output.clipPosition = mad(-x, side.x, mad(y, side.y, center));
#ifdef RESOURCE_SPRITE_MOTION
    float3 previousLocal = float3(dot(particle.position, previousTransform[0].xyz),
                                 dot(particle.position, previousTransform[1].xyz),
                                 dot(particle.position, previousTransform[2].xyz))
                         + float3(previousTransform[0].w, previousTransform[1].w, previousTransform[2].w);
    float4 previousCenter = float4(dot(previousLocal, previousProjection[0].xyz),
                                   dot(previousLocal, previousProjection[1].xyz),
                                   dot(previousLocal, previousProjection[2].xyz),
                                   dot(previousLocal, previousProjection[3].xyz))
                          + float4(previousProjection[0].w, previousProjection[1].w,
                                   previousProjection[2].w, previousProjection[3].w);
    output.previousClip = mad(-x, side.x, mad(y, side.y, previousCenter));
#endif
    output.animation = float4(particle.blend, particle.alpha, 0, particle.ramp);
#ifdef RESOURCE_SPRITE_DEPTH_FEATHER
    output.animation.z = output.clipPosition.w;
#endif
    return output;
}
