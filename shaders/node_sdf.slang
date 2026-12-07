// shaders/node_sdf.slang
// Slang shader for instanced SDF nodes, bars, cards, pills, and focus rings

struct GlobalUniforms {
    float2 viewportOrigin;
    float2 viewportSize;
    float2 cameraPan;
    float  zoom;
    float  time;
    float  animProgress;
    float3 pad;
};

[[vk::binding(0, 0)]]
ConstantBuffer<GlobalUniforms> ubo;

struct NodeInstance {
    float2 prevPos;
    float2 currPos;
    float2 prevSize;
    float2 currSize;
    float4 fillColor;
    float4 borderColor;
    float  cornerRadius;
    float  isMutated;
    float  isHovered;
    float  shapeKind; // 0=card, 1=pill, 2=bar, 3=circle, 4=hollow frame
};

[[vk::binding(1, 0)]]
StructuredBuffer<NodeInstance> nodes;

struct VSInput {
    float2 vertexPos : POSITION;
};

struct VSOutput {
    float4 position    : SV_Position;
    float2 localWorld  : TEXCOORD0;
    float2 halfSize    : TEXCOORD1;
    float4 fillColor   : COLOR0;
    float4 borderColor : COLOR1;
    float4 params      : TEXCOORD2; // radius, isMutated, isHovered, shapeKind
    float2 uv          : TEXCOORD3;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input, uint instanceID : SV_InstanceID) {
    VSOutput output;
    NodeInstance inst = nodes[instanceID];

    float t = clamp(ubo.animProgress, 0.0, 1.0);
    float eased = t * t * (3.0 - 2.0 * t);

    float2 center  = lerp(inst.prevPos, inst.currPos, eased);
    float2 boxSize = max(lerp(inst.prevSize, inst.currSize, eased), float2(2.0, 2.0));

    float zoom = max(ubo.zoom, 0.1);
    float margin = 12.0 / zoom;
    float2 expandedSize = boxSize + float2(margin * 2.0, margin * 2.0);
    float2 worldPos = center + (input.vertexPos - 0.5) * expandedSize;

    float2 vpSize = max(ubo.viewportSize, float2(1.0, 1.0));
    float2 screenPx = (worldPos - ubo.cameraPan) * zoom + vpSize * 0.5;
    float2 ndc = (screenPx / vpSize) * 2.0 - 1.0;

    output.position    = float4(ndc, 0.0, 1.0);
    output.localWorld  = worldPos - center;
    output.halfSize    = boxSize * 0.5;
    output.fillColor   = inst.fillColor;
    output.borderColor = inst.borderColor;
    output.params      = float4(inst.cornerRadius, inst.isMutated, inst.isHovered, inst.shapeKind);
    output.uv          = (worldPos - (center - boxSize * 0.5)) / boxSize;
    return output;
}

float sdRoundedBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + float2(r, r);
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0, 0.0))) - r;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target {
    float zoom      = max(ubo.zoom, 0.1);
    float radius    = min(input.params.x, min(input.halfSize.x, input.halfSize.y));
    float isMutated = input.params.y;
    float isHovered = input.params.z;
    float shapeKind = input.params.w;

    float dist;
    if (shapeKind > 2.5 && shapeKind < 3.5) {
        float r = min(input.halfSize.x, input.halfSize.y);
        dist = length(input.localWorld) - r;
    } else {
        dist = sdRoundedBox(input.localWorld, input.halfSize, radius);
    }

    float px = 1.0 / zoom;
    float aa = max(length(float2(ddx(dist), ddy(dist))), 0.75 * px);

    // Outer ambient shadow & interactive/mutation glow
    float3 glowCol = float3(0.0, 0.0, 0.0);
    float  glowAlpha = 0.0;

    if (dist > 0.0) {
        float shadow = exp(-dist * 0.28 * zoom) * 0.25;
        glowAlpha = shadow;
    }

    if (isMutated > 0.5) {
        float pulse = 0.65 + 0.35 * sin(ubo.time * 6.0);
        float aura  = exp(-max(dist, 0.0) * 0.22 * zoom) * 0.60 * pulse;
        glowCol   = lerp(glowCol, float3(0.96, 0.28, 0.36), clamp(aura * 2.0, 0.0, 1.0));
        glowAlpha = max(glowAlpha, aura);
    }

    if (isHovered > 1.5) {
        float cmpHalo = exp(-max(dist, 0.0) * 0.24 * zoom) * 0.55;
        glowCol   = lerp(glowCol, float3(0.95, 0.74, 0.20), clamp(cmpHalo * 2.0, 0.0, 1.0));
        glowAlpha = max(glowAlpha, cmpHalo);
    } else if (isHovered > 0.5) {
        float halo = exp(-max(dist, 0.0) * 0.26 * zoom) * 0.55;
        glowCol   = lerp(glowCol, float3(0.28, 0.72, 0.98), clamp(halo * 2.0, 0.0, 1.0));
        glowAlpha = max(glowAlpha, halo);
    }

    // Body mask
    float bodyMask = 1.0 - smoothstep(-aa, aa, dist);

    // Hollow bracket mode (shapeKind >= 3.5)
    float borderThick = ((isMutated > 0.5 || isHovered > 0.5) ? 1.8 : 1.2) * px;
    float borderMask  = (1.0 - smoothstep(0.0, aa, abs(dist + borderThick * 0.45) - borderThick * 0.5));

    float4 bodyColor = input.fillColor;
    // Subtle vertical lighting sheen inside cards and bars
    float sheen = clamp(1.0 - input.uv.y, 0.0, 1.0) * 0.06;
    bodyColor.rgb += sheen;

    if (shapeKind >= 3.5) {
        bodyColor.a *= 0.14;
    }

    float4 borderCol = input.borderColor;
    if (isHovered > 1.5) {
        borderCol = float4(0.96, 0.76, 0.22, 1.0);
    } else if (isHovered > 0.5) {
        borderCol = float4(0.35, 0.78, 1.0, 1.0);
    }

    float4 interior = lerp(bodyColor, borderCol, clamp(borderMask, 0.0, 1.0));
    float3 finalRgb = lerp(glowCol, interior.rgb, bodyMask);
    float  finalA   = max(glowAlpha * (1.0 - bodyMask), interior.a * bodyMask);

    if (finalA < 0.004) discard;
    return float4(finalRgb, finalA);
}
