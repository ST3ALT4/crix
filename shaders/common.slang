// shaders/common.slang
// Shared uniforms and camera transform for all CRIX canvas shaders.
// Must match GlobalUniforms in include/visualizer/scene_renderer.h.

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

// Camera zoom clamped to a safe minimum.
float cameraZoom() {
    return max(ubo.zoom, 0.1);
}

// World-space position -> clip-space position for the canvas viewport.
float4 worldToClip(float2 worldPos) {
    float2 vpSize = max(ubo.viewportSize, float2(1.0, 1.0));
    float2 screenPx = (worldPos - ubo.cameraPan) * cameraZoom() + vpSize * 0.5;
    float2 ndc = (screenPx / vpSize) * 2.0 - 1.0;
    return float4(ndc, 0.0, 1.0);
}
