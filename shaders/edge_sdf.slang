// shaders/edge_sdf.slang
// Slang shader for SDF quadratic Bezier edges, arrowheads, and animated data flow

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

struct EdgeInstance {
    float2 p0;
    float2 ctrl;
    float2 p1;
    float  thickness;
    float  hasArrow;
    float4 color;
    float  flowSpeed;
    float  isMutated;
    float2 pad;
};

[[vk::binding(1, 0)]]
StructuredBuffer<EdgeInstance> edges;

struct VSInput {
    float2 vertexPos : POSITION;
};

struct VSOutput {
    float4 position  : SV_Position;
    float2 worldPos  : TEXCOORD0;
    nointerpolation uint edgeIndex : TEXCOORD1;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input, uint instanceID : SV_InstanceID) {
    VSOutput output;
    EdgeInstance e = edges[instanceID];

    float zoom = max(ubo.zoom, 0.1);
    float pad  = max(e.thickness, 2.0) + 22.0 / zoom;

    float2 bbMin = min(e.p0, min(e.ctrl, e.p1)) - float2(pad, pad);
    float2 bbMax = max(e.p0, max(e.ctrl, e.p1)) + float2(pad, pad);
    float2 worldPos = lerp(bbMin, bbMax, input.vertexPos);

    float2 vpSize = max(ubo.viewportSize, float2(1.0, 1.0));
    float2 screenPx = (worldPos - ubo.cameraPan) * zoom + vpSize * 0.5;
    float2 ndc = (screenPx / vpSize) * 2.0 - 1.0;

    output.position  = float4(ndc, 0.0, 1.0);
    output.worldPos  = worldPos;
    output.edgeIndex = instanceID;
    return output;
}

float sdSegment(float2 p, float2 a, float2 b, out float segT) {
    float2 pa = p - a;
    float2 ba = b - a;
    float denom = max(dot(ba, ba), 1e-6);
    segT = clamp(dot(pa, ba) / denom, 0.0, 1.0);
    return length(pa - ba * segT);
}

float sdTriangleArrow(float2 p, float2 tip, float2 dir, float len, float halfW) {
    float2 rel = p - tip;
    float2 n   = float2(-dir.y, dir.x);
    float along = -dot(rel, dir); // 0 at tip, len at base
    float across = abs(dot(rel, n));

    float dBack = -along;
    float dBase = along - len;
    float slopeW = (along / max(len, 1e-4)) * halfW;
    float dSide = (across - slopeW) * 0.85;

    if (along < 0.0) return length(rel);
    if (along > len) return max(dBase, across - halfW);
    return max(max(dBack, dBase), dSide);
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target {
    EdgeInstance e = edges[input.edgeIndex];
    float zoom = max(ubo.zoom, 0.1);
    float px   = 1.0 / zoom;
    float aa   = 1.0 * px;

    // Piecewise Bezier closest-distance approximation (12 segments)
    const int SEGMENTS = 12;
    float minD = 1e6;
    float bestT = 0.0;
    float2 prevPt = e.p0;
    for (int i = 1; i <= SEGMENTS; ++i) {
        float t1 = float(i) / float(SEGMENTS);
        float inv = 1.0 - t1;
        float2 curPt = inv * inv * e.p0 + 2.0 * inv * t1 * e.ctrl + t1 * t1 * e.p1;
        float segT = 0.0;
        float d = sdSegment(input.worldPos, prevPt, curPt, segT);
        if (d < minD) {
            minD = d;
            float t0 = float(i - 1) / float(SEGMENTS);
            bestT = lerp(t0, t1, segT);
        }
        prevPt = curPt;
    }

    float halfThick = max(e.thickness * 0.5, 0.85 * px);
    float lineAlpha = 1.0 - smoothstep(halfThick - aa * 0.5, halfThick + aa * 0.8, minD);

    float3 col = e.color.rgb;
    float alpha = e.color.a * lineAlpha;

    // Animated directional flow pulse along active edges
    if (e.flowSpeed > 0.0 && lineAlpha > 0.01) {
        float wave = frac(bestT * 2.0 - ubo.time * e.flowSpeed);
        float pulse = smoothstep(0.70, 0.92, wave) * (1.0 - smoothstep(0.92, 1.0, wave));
        col = lerp(col, float3(0.92, 0.97, 1.0), pulse * 0.65);
    }

    // Crisp oriented arrowhead at p1
    if (e.hasArrow > 0.5) {
        float2 tangent = e.p1 - e.ctrl;
        if (length(tangent) < 1e-3) tangent = e.p1 - e.p0;
        float2 dir = normalize(tangent + float2(1e-5, 0.0));
        float arrowLen = max(8.5, e.thickness * 4.2);
        float arrowHalfW = arrowLen * 0.45;
        float dArrow = sdTriangleArrow(input.worldPos, e.p1, dir, arrowLen, arrowHalfW);
        float arrowMask = 1.0 - smoothstep(-aa * 0.5, aa * 0.8, dArrow);
        if (arrowMask > 0.01) {
            col = e.color.rgb;
            alpha = max(alpha, e.color.a * arrowMask);
        }
    }

    if (alpha < 0.004) discard;
    return float4(col, alpha);
}
