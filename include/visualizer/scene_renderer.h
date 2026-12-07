#ifndef SCENE_RENDERER_H
#define SCENE_RENDERER_H

#include "visualizer/vk_context.h"
#include "visualizer/vk_pipeline.h"

#include <vector>
#include <cstdint>

struct Camera2D {
  float panX = 0.0f;
  float panY = 0.0f;
  float zoom = 1.0f;
};

struct alignas(16) NodeInstanceData {
  float prevPos[2];
  float currPos[2];
  float prevSize[2];
  float currSize[2];
  float fillColor[4];
  float borderColor[4];
  float cornerRadius;
  float isMutated;
  float isHovered;
  float shapeKind; // 0=card, 1=pill, 2=bar, 3=circle, 4=hollow frame
};

struct alignas(16) EdgeInstanceData {
  float p0[2];
  float ctrl[2];
  float p1[2];
  float thickness;
  float hasArrow;
  float color[4];
  float flowSpeed;
  float isMutated;
  float pad[2];
};

struct alignas(16) GlobalUniforms {
  float viewportOrigin[2];
  float viewportSize[2];
  float cameraPan[2];
  float zoom;
  float time;
  float animProgress;
  float pad[3];
};

class SceneRenderer {
public:
  static constexpr size_t MAX_NODES = 4096;
  static constexpr size_t MAX_EDGES = 4096;

  SceneRenderer(VulkanContext &context, VulkanPipeline &pipeline);
  ~SceneRenderer();

  void setViewport(float x, float y, float width, float height);
  void setCamera(const Camera2D &cam);
  void setSceneGeometry(std::vector<NodeInstanceData> nodes,
                        std::vector<EdgeInstanceData> edges);
  void updateEdges(std::vector<EdgeInstanceData> edges);
  void updateFrameState(float timeSeconds, float animProgress);
  void render(uint32_t imageIndex, vk::CommandBuffer cmd);

private:
  void createBuffers();
  void createDescriptorPoolAndSets();
  void createBuffer(vk::DeviceSize size, vk::BufferUsageFlags usage,
                    vk::Buffer &buf, vk::DeviceMemory &mem);
  uint32_t findMemoryType(uint32_t typeFilter, vk::MemoryPropertyFlags properties);

  VulkanContext  &m_context;
  VulkanPipeline &m_pipeline;

  vk::Buffer       m_quadVertexBuffer;
  vk::DeviceMemory m_quadVertexMemory;

  vk::Buffer       m_uniformBuffer;
  vk::DeviceMemory m_uniformMemory;
  void            *m_uniformMapped = nullptr;

  vk::Buffer       m_nodeBuffer;
  vk::DeviceMemory m_nodeMemory;
  void            *m_nodeMapped = nullptr;

  vk::Buffer       m_edgeBuffer;
  vk::DeviceMemory m_edgeMemory;
  void            *m_edgeMapped = nullptr;

  vk::DescriptorPool m_descriptorPool;
  vk::DescriptorSet  m_nodeDescriptorSet;
  vk::DescriptorSet  m_edgeDescriptorSet;

  std::vector<NodeInstanceData> m_nodes;
  std::vector<EdgeInstanceData> m_edges;

  float    m_vpX = 0.0f, m_vpY = 0.0f, m_vpW = 0.0f, m_vpH = 0.0f;
  Camera2D m_camera{};
  float    m_timeSeconds = 0.0f;
  float    m_animProgress = 1.0f;
  bool     m_dirtyNodes = false;
  bool     m_dirtyEdges = false;
};

#endif // SCENE_RENDERER_H
