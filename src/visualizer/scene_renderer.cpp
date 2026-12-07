#include "visualizer/scene_renderer.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

static const float quadVertices[] = {
    0.0f, 0.0f,
    1.0f, 0.0f,
    0.0f, 1.0f,
    1.0f, 1.0f
};

SceneRenderer::SceneRenderer(VulkanContext &context, VulkanPipeline &pipeline)
    : m_context(context), m_pipeline(pipeline) {
  createBuffers();
  createDescriptorPoolAndSets();
}

SceneRenderer::~SceneRenderer() {
  auto device = m_context.getDevice();
  if (m_uniformMapped) { device.unmapMemory(m_uniformMemory); m_uniformMapped = nullptr; }
  if (m_nodeMapped)    { device.unmapMemory(m_nodeMemory);    m_nodeMapped    = nullptr; }
  if (m_edgeMapped)    { device.unmapMemory(m_edgeMemory);    m_edgeMapped    = nullptr; }

  if (m_descriptorPool)   device.destroyDescriptorPool(m_descriptorPool);
  if (m_edgeBuffer)       device.destroyBuffer(m_edgeBuffer);
  if (m_edgeMemory)       device.freeMemory(m_edgeMemory);
  if (m_nodeBuffer)       device.destroyBuffer(m_nodeBuffer);
  if (m_nodeMemory)       device.freeMemory(m_nodeMemory);
  if (m_uniformBuffer)    device.destroyBuffer(m_uniformBuffer);
  if (m_uniformMemory)    device.freeMemory(m_uniformMemory);
  if (m_quadVertexBuffer) device.destroyBuffer(m_quadVertexBuffer);
  if (m_quadVertexMemory) device.freeMemory(m_quadVertexMemory);
}

uint32_t SceneRenderer::findMemoryType(uint32_t typeFilter, vk::MemoryPropertyFlags properties) {
  auto memProperties = m_context.getPhysicalDevice().getMemoryProperties();
  for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
    if ((typeFilter & (1 << i)) &&
        (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
      return i;
    }
  }
  throw std::runtime_error("Failed to find suitable memory type.");
}

void SceneRenderer::createBuffer(vk::DeviceSize size, vk::BufferUsageFlags usage,
                                 vk::Buffer &buf, vk::DeviceMemory &mem) {
  auto device = m_context.getDevice();
  vk::BufferCreateInfo info({}, size, usage);
  buf = device.createBuffer(info);
  auto req = device.getBufferMemoryRequirements(buf);
  vk::MemoryAllocateInfo alloc(
      req.size,
      findMemoryType(req.memoryTypeBits,
                     vk::MemoryPropertyFlagBits::eHostVisible |
                     vk::MemoryPropertyFlagBits::eHostCoherent));
  mem = device.allocateMemory(alloc);
  device.bindBufferMemory(buf, mem, 0);
}

void SceneRenderer::createBuffers() {
  auto device = m_context.getDevice();

  // 1. Quad vertex buffer
  vk::DeviceSize vertexSize = sizeof(quadVertices);
  createBuffer(vertexSize, vk::BufferUsageFlagBits::eVertexBuffer,
               m_quadVertexBuffer, m_quadVertexMemory);
  void *vData = device.mapMemory(m_quadVertexMemory, 0, vertexSize);
  std::memcpy(vData, quadVertices, vertexSize);
  device.unmapMemory(m_quadVertexMemory);

  // 2. Persistent Uniform Buffer
  vk::DeviceSize uboSize = sizeof(GlobalUniforms);
  createBuffer(uboSize, vk::BufferUsageFlagBits::eUniformBuffer,
               m_uniformBuffer, m_uniformMemory);
  m_uniformMapped = device.mapMemory(m_uniformMemory, 0, uboSize);
  GlobalUniforms initUbo{};
  initUbo.zoom = 1.0f;
  initUbo.animProgress = 1.0f;
  std::memcpy(m_uniformMapped, &initUbo, uboSize);

  // 3. Persistent Node Instance SSBO
  vk::DeviceSize nodeSize = sizeof(NodeInstanceData) * MAX_NODES;
  createBuffer(nodeSize, vk::BufferUsageFlagBits::eStorageBuffer,
               m_nodeBuffer, m_nodeMemory);
  m_nodeMapped = device.mapMemory(m_nodeMemory, 0, nodeSize);

  // 4. Persistent Edge Instance SSBO
  vk::DeviceSize edgeSize = sizeof(EdgeInstanceData) * MAX_EDGES;
  createBuffer(edgeSize, vk::BufferUsageFlagBits::eStorageBuffer,
               m_edgeBuffer, m_edgeMemory);
  m_edgeMapped = device.mapMemory(m_edgeMemory, 0, edgeSize);
}

void SceneRenderer::createDescriptorPoolAndSets() {
  auto device = m_context.getDevice();

  std::array<vk::DescriptorPoolSize, 2> poolSizes = {
      vk::DescriptorPoolSize(vk::DescriptorType::eUniformBuffer, 2),
      vk::DescriptorPoolSize(vk::DescriptorType::eStorageBuffer, 2)
  };
  vk::DescriptorPoolCreateInfo poolInfo(
      vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
      2,
      static_cast<uint32_t>(poolSizes.size()), poolSizes.data());
  m_descriptorPool = device.createDescriptorPool(poolInfo);

  auto layout = m_pipeline.getDescriptorSetLayout();
  std::array<vk::DescriptorSetLayout, 2> layouts = {layout, layout};
  vk::DescriptorSetAllocateInfo allocInfo(m_descriptorPool, 2, layouts.data());
  auto sets = device.allocateDescriptorSets(allocInfo);
  m_nodeDescriptorSet = sets[0];
  m_edgeDescriptorSet = sets[1];

  vk::DescriptorBufferInfo uboInfo(m_uniformBuffer, 0, sizeof(GlobalUniforms));
  vk::DescriptorBufferInfo nodeInfo(m_nodeBuffer, 0, sizeof(NodeInstanceData) * MAX_NODES);
  vk::DescriptorBufferInfo edgeInfo(m_edgeBuffer, 0, sizeof(EdgeInstanceData) * MAX_EDGES);

  std::array<vk::WriteDescriptorSet, 4> writes = {
      vk::WriteDescriptorSet(m_nodeDescriptorSet, 0, 0, 1, vk::DescriptorType::eUniformBuffer, nullptr, &uboInfo, nullptr),
      vk::WriteDescriptorSet(m_nodeDescriptorSet, 1, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &nodeInfo, nullptr),
      vk::WriteDescriptorSet(m_edgeDescriptorSet, 0, 0, 1, vk::DescriptorType::eUniformBuffer, nullptr, &uboInfo, nullptr),
      vk::WriteDescriptorSet(m_edgeDescriptorSet, 1, 0, 1, vk::DescriptorType::eStorageBuffer, nullptr, &edgeInfo, nullptr)
  };
  device.updateDescriptorSets(writes, nullptr);
}

void SceneRenderer::setViewport(float x, float y, float width, float height) {
  m_vpX = std::max(0.0f, x);
  m_vpY = std::max(0.0f, y);
  m_vpW = std::max(0.0f, width);
  m_vpH = std::max(0.0f, height);
}

void SceneRenderer::setCamera(const Camera2D &cam) {
  m_camera = cam;
}

void SceneRenderer::setSceneGeometry(std::vector<NodeInstanceData> nodes,
                                     std::vector<EdgeInstanceData> edges) {
  if (nodes.size() > MAX_NODES) nodes.resize(MAX_NODES);
  if (edges.size() > MAX_EDGES) edges.resize(MAX_EDGES);
  m_nodes = std::move(nodes);
  m_edges = std::move(edges);
  m_dirtyNodes = true;
  m_dirtyEdges = true;
}

void SceneRenderer::updateEdges(std::vector<EdgeInstanceData> edges) {
  if (edges.size() > MAX_EDGES) edges.resize(MAX_EDGES);
  m_edges = std::move(edges);
  m_dirtyEdges = true;
}

void SceneRenderer::updateFrameState(float timeSeconds, float animProgress) {
  m_timeSeconds  = timeSeconds;
  m_animProgress = std::clamp(animProgress, 0.0f, 1.0f);
}

void SceneRenderer::render(uint32_t imageIndex, vk::CommandBuffer cmd) {
  (void)imageIndex;
  if (m_vpW <= 1.0f || m_vpH <= 1.0f) return;

  // Upload UBO
  GlobalUniforms ubo{};
  ubo.viewportOrigin[0] = m_vpX;
  ubo.viewportOrigin[1] = m_vpY;
  ubo.viewportSize[0]   = m_vpW;
  ubo.viewportSize[1]   = m_vpH;
  ubo.cameraPan[0]      = m_camera.panX;
  ubo.cameraPan[1]      = m_camera.panY;
  ubo.zoom              = std::max(m_camera.zoom, 0.1f);
  ubo.time              = m_timeSeconds;
  ubo.animProgress      = m_animProgress;
  std::memcpy(m_uniformMapped, &ubo, sizeof(ubo));

  if (m_dirtyNodes && !m_nodes.empty()) {
    std::memcpy(m_nodeMapped, m_nodes.data(), sizeof(NodeInstanceData) * m_nodes.size());
    m_dirtyNodes = false;
  }
  if (m_dirtyEdges && !m_edges.empty()) {
    std::memcpy(m_edgeMapped, m_edges.data(), sizeof(EdgeInstanceData) * m_edges.size());
    m_dirtyEdges = false;
  }

  auto ext = m_context.getSwapChainExtent();
  int32_t sx = std::clamp(static_cast<int32_t>(m_vpX), 0, static_cast<int32_t>(ext.width));
  int32_t sy = std::clamp(static_cast<int32_t>(m_vpY), 0, static_cast<int32_t>(ext.height));
  uint32_t sw = std::min(static_cast<uint32_t>(m_vpW), ext.width  - static_cast<uint32_t>(sx));
  uint32_t sh = std::min(static_cast<uint32_t>(m_vpH), ext.height - static_cast<uint32_t>(sy));
  if (sw == 0 || sh == 0) return;

  vk::Viewport viewport(static_cast<float>(sx), static_cast<float>(sy),
                        static_cast<float>(sw), static_cast<float>(sh), 0.0f, 1.0f);
  vk::Rect2D scissor({sx, sy}, {sw, sh});
  cmd.setViewport(0, 1, &viewport);
  cmd.setScissor(0, 1, &scissor);

  vk::Buffer vertexBuffers[] = {m_quadVertexBuffer};
  vk::DeviceSize offsets[] = {0};
  cmd.bindVertexBuffers(0, 1, vertexBuffers, offsets);

  // 1. Background Grid Shader
  cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, m_pipeline.getBgPipeline());
  cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, m_pipeline.getLayout(),
                         0, 1, &m_nodeDescriptorSet, 0, nullptr);
  cmd.draw(4, 1, 0, 0);

  // 2. SDF Bezier Edges Shader
  if (!m_edges.empty()) {
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, m_pipeline.getEdgePipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, m_pipeline.getLayout(),
                           0, 1, &m_edgeDescriptorSet, 0, nullptr);
    cmd.draw(4, static_cast<uint32_t>(m_edges.size()), 0, 0);
  }

  // 3. SDF Nodes / Cards / Bars Shader
  if (!m_nodes.empty()) {
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, m_pipeline.getNodePipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, m_pipeline.getLayout(),
                           0, 1, &m_nodeDescriptorSet, 0, nullptr);
    cmd.draw(4, static_cast<uint32_t>(m_nodes.size()), 0, 0);
  }
}
