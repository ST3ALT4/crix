// shaders/bar_visualizer.slang
// Slang shader for array bar visualization in Vulkan

struct UniformData {
    float4x4 projection;
    float time;
    float highlightIntensity;
    float2 padding;
};

[[vk::binding(0, 0)]]
ConstantBuffer<UniformData> globalUniforms;

struct ElementInstance {
    float2 position;
    float2 size;
    float4 color;
    float isMutated;
    float3 pad;
};

[[vk::binding(1, 0)]]
StructuredBuffer<ElementInstance> elements;

struct VSInput {
    float2 vertexPos : POSITION;
};

struct VSOutput {
    float4 position : SV_Position;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
    float isMutated : TEXCOORD1;
};

[shader("vertex")]
VSOutput vertexMain(VSInput input, uint instanceID : SV_InstanceID) {
    VSOutput output;
    ElementInstance inst = elements[instanceID];

    float2 worldPos = inst.position + input.vertexPos * inst.size;
    output.position = mul(globalUniforms.projection, float4(worldPos, 0.0, 1.0));
    output.color = inst.color;
    output.uv = input.vertexPos;
    output.isMutated = inst.isMutated;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target {
    float4 baseColor = input.color;

    if (input.isMutated > 0.5) {
        // Solid mutation highlight (Rose 500)
        baseColor = float4(0.957, 0.247, 0.369, 1.0);
    }

    // Crisp 1px solid border (no gradients)
    bool isBorder = (input.uv.x < 0.03 || input.uv.x > 0.97 ||
                     input.uv.y < 0.03 || input.uv.y > 0.97);

    if (isBorder) {
        float4 borderColor = (input.isMutated > 0.5)
            ? float4(0.996, 0.447, 0.541, 1.0)  // Rose 400
            : float4(0.278, 0.333, 0.412, 1.0); // Slate 600
        return borderColor;
    }

    return baseColor;
}
