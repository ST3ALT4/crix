// shaders/canvas_bg.slang
// Slang shader for pan/zoom architectural canvas background grid & vignette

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

struct VSInput {
    float2 vertexPos : POSITION;
};

struct VSOutput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input) {
    VSOutput output;
    float2 ndc = input.vertexPos * 2.0 - 1.0;
    output.position = float4(ndc, 0.0, 1.0);
    output.uv = input.vertexPos;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target {
    float2 vpSize = max(ubo.viewportSize, float2(1.0, 1.0));
    float2 localPx = input.uv * vpSize;
    float  zoom = max(ubo.zoom, 0.1);
    float2 worldPos = (localPx - vpSize * 0.5) / zoom + ubo.cameraPan;

    // Subtle radial vignette over dark slate base (#161920)
    float2 centeredUv = input.uv * 2.0 - 1.0;
    float vig = 1.0 - dot(centeredUv, centeredUv) * 0.14;
    float3 baseCol = float3(0.086, 0.098, 0.125) * clamp(vig, 0.80, 1.05);

    // Minor dot/line grid (28 world units)
    float minorStep = 28.0;
    float2 minorCoord = worldPos / minorStep;
    float2 minorGrid = abs(frac(minorCoord - 0.5) - 0.5) / max(fwidth(minorCoord), float2(0.0001, 0.0001));
    float minorLine = 1.0 - min(min(minorGrid.x, minorGrid.y), 1.0);
    float minorFade = smoothstep(0.25, 0.65, zoom);

    // Major grid (140 world units)
    float majorStep = 140.0;
    float2 majorCoord = worldPos / majorStep;
    float2 majorGrid = abs(frac(majorCoord - 0.5) - 0.5) / max(fwidth(majorCoord), float2(0.0001, 0.0001));
    float majorLine = 1.0 - min(min(majorGrid.x, majorGrid.y), 1.0);

    // World origin axes
    float axisX = 1.0 - smoothstep(0.0, 1.5 / zoom, abs(worldPos.y));
    float axisY = 1.0 - smoothstep(0.0, 1.5 / zoom, abs(worldPos.x));
    float originMask = max(axisX, axisY);

    float3 col = baseCol;
    col = lerp(col, float3(0.135, 0.155, 0.195), minorLine * 0.45 * minorFade);
    col = lerp(col, float3(0.175, 0.205, 0.260), majorLine * 0.55);
    col = lerp(col, float3(0.150, 0.310, 0.480), originMask * 0.30);

    return float4(col, 1.0);
}
