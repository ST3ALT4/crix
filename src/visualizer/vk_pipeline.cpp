#include "visualizer/vk_pipeline.h"
#include <fstream>
#include <stdexcept>
#include <iostream>
#include <unistd.h>

// Shaders are compiled into <build>/shaders/, next to the executable. Prefer that
// location so stale copies elsewhere (e.g. ./shaders/) never shadow fresh builds.
static std::vector<char> readFile(const std::string &filename) {
  std::vector<std::string> candidates;

  char exePath[1024] = {0};
  ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
  if (len > 0) {
    std::string exeDir(exePath, len);
    size_t lastSlash = exeDir.find_last_of('/');
    if (lastSlash != std::string::npos) {
      exeDir = exeDir.substr(0, lastSlash);
      size_t slash = filename.find_last_of("/\\");
      std::string base = (slash != std::string::npos) ? filename.substr(slash + 1) : filename;
      candidates.push_back(exeDir + "/shaders/" + base);
      candidates.push_back(exeDir + "/" + filename);
      candidates.push_back(exeDir + "/../" + filename);
      candidates.push_back(exeDir + "/../shaders/" + base);
    }
  }
  candidates.push_back("build/" + filename);
  candidates.push_back(filename);

  for (const auto &path : candidates) {
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (file.is_open()) {
      size_t fileSize = (size_t)file.tellg();
      std::vector<char> buffer(fileSize);
      file.seekg(0);
      file.read(buffer.data(), fileSize);
      return buffer;
    }
  }

  throw std::runtime_error("Failed to open file: " + filename);
}

VulkanPipeline::VulkanPipeline(vk::Device device, vk::Extent2D extent, vk::Format format,
                               const std::string &shaderDir)
    : m_device(device) {
  createRenderPass(format);
  createDescriptorSetLayout();
  createPipelineLayout();
  m_bgPipeline   = createGraphicsPipeline(extent, shaderDir + "/canvas_bg.vert.spv", shaderDir + "/canvas_bg.frag.spv");
  m_edgePipeline = createGraphicsPipeline(extent, shaderDir + "/edge_sdf.vert.spv",  shaderDir + "/edge_sdf.frag.spv");
  m_nodePipeline = createGraphicsPipeline(extent, shaderDir + "/node_sdf.vert.spv",  shaderDir + "/node_sdf.frag.spv");
}

VulkanPipeline::~VulkanPipeline() {
  if (m_nodePipeline) m_device.destroyPipeline(m_nodePipeline);
  if (m_edgePipeline) m_device.destroyPipeline(m_edgePipeline);
  if (m_bgPipeline)   m_device.destroyPipeline(m_bgPipeline);
  if (m_layout) m_device.destroyPipelineLayout(m_layout);
  if (m_descriptorSetLayout) m_device.destroyDescriptorSetLayout(m_descriptorSetLayout);
  if (m_renderPass) m_device.destroyRenderPass(m_renderPass);
}

void VulkanPipeline::createRenderPass(vk::Format format) {
  vk::AttachmentDescription colorAttachment(
      {},
      format,
      vk::SampleCountFlagBits::e1,
      vk::AttachmentLoadOp::eClear,
      vk::AttachmentStoreOp::eStore,
      vk::AttachmentLoadOp::eDontCare,
      vk::AttachmentStoreOp::eDontCare,
      vk::ImageLayout::eUndefined,
      vk::ImageLayout::ePresentSrcKHR
  );

  vk::AttachmentReference colorAttachmentRef(0, vk::ImageLayout::eColorAttachmentOptimal);

  vk::SubpassDescription subpass(
      {},
      vk::PipelineBindPoint::eGraphics,
      0, nullptr,
      1, &colorAttachmentRef
  );

  vk::SubpassDependency dependency(
      VK_SUBPASS_EXTERNAL,
      0,
      vk::PipelineStageFlagBits::eColorAttachmentOutput,
      vk::PipelineStageFlagBits::eColorAttachmentOutput,
      {},
      vk::AccessFlagBits::eColorAttachmentWrite
  );

  vk::RenderPassCreateInfo renderPassInfo({}, 1, &colorAttachment, 1, &subpass, 1, &dependency);
  m_renderPass = m_device.createRenderPass(renderPassInfo);
}

void VulkanPipeline::createDescriptorSetLayout() {
  // Binding 0: Uniform buffer (Camera, Viewport, Time, Animation Progress)
  vk::DescriptorSetLayoutBinding uboLayoutBinding(
      0,
      vk::DescriptorType::eUniformBuffer,
      1,
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
  );

  // Binding 1: StructuredBuffer for GPU node / edge instances
  vk::DescriptorSetLayoutBinding ssboLayoutBinding(
      1,
      vk::DescriptorType::eStorageBuffer,
      1,
      vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
  );

  std::array<vk::DescriptorSetLayoutBinding, 2> bindings = {uboLayoutBinding, ssboLayoutBinding};
  vk::DescriptorSetLayoutCreateInfo layoutInfo({}, static_cast<uint32_t>(bindings.size()), bindings.data());
  m_descriptorSetLayout = m_device.createDescriptorSetLayout(layoutInfo);
}

void VulkanPipeline::createPipelineLayout() {
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo({}, 1, &m_descriptorSetLayout);
  m_layout = m_device.createPipelineLayout(pipelineLayoutInfo);
}

vk::ShaderModule VulkanPipeline::createShaderModule(const std::vector<char> &code) {
  vk::ShaderModuleCreateInfo createInfo(
      {},
      code.size(),
      reinterpret_cast<const uint32_t *>(code.data())
  );
  return m_device.createShaderModule(createInfo);
}

vk::Pipeline VulkanPipeline::createGraphicsPipeline(vk::Extent2D extent, const std::string &vertSpvPath, const std::string &fragSpvPath) {
  auto vertCode = readFile(vertSpvPath);
  auto fragCode = readFile(fragSpvPath);

  vk::ShaderModule vertModule = createShaderModule(vertCode);
  vk::ShaderModule fragModule = createShaderModule(fragCode);

  vk::PipelineShaderStageCreateInfo vertStageInfo({}, vk::ShaderStageFlagBits::eVertex, vertModule, "main");
  vk::PipelineShaderStageCreateInfo fragStageInfo({}, vk::ShaderStageFlagBits::eFragment, fragModule, "main");
  vk::PipelineShaderStageCreateInfo shaderStages[] = {vertStageInfo, fragStageInfo};

  // Vertex input layout: quad vertex coordinates [0..1]
  vk::VertexInputBindingDescription bindingDesc(0, sizeof(float) * 2, vk::VertexInputRate::eVertex);
  vk::VertexInputAttributeDescription attrDesc(0, 0, vk::Format::eR32G32Sfloat, 0);

  vk::PipelineVertexInputStateCreateInfo vertexInputInfo({}, 1, &bindingDesc, 1, &attrDesc);

  vk::PipelineInputAssemblyStateCreateInfo inputAssembly(
      {},
      vk::PrimitiveTopology::eTriangleStrip,
      VK_FALSE
  );

  vk::Viewport viewport(0.0f, 0.0f, (float)extent.width, (float)extent.height, 0.0f, 1.0f);
  vk::Rect2D scissor({0, 0}, extent);
  vk::PipelineViewportStateCreateInfo viewportState({}, 1, &viewport, 1, &scissor);

  std::array<vk::DynamicState, 2> dynamicStates = {
      vk::DynamicState::eViewport,
      vk::DynamicState::eScissor
  };
  vk::PipelineDynamicStateCreateInfo dynamicState(
      {},
      static_cast<uint32_t>(dynamicStates.size()),
      dynamicStates.data()
  );

  vk::PipelineRasterizationStateCreateInfo rasterizer(
      {},
      VK_FALSE,
      VK_FALSE,
      vk::PolygonMode::eFill,
      vk::CullModeFlagBits::eNone,
      vk::FrontFace::eCounterClockwise,
      VK_FALSE,
      0.0f, 0.0f, 0.0f,
      1.0f
  );

  vk::PipelineMultisampleStateCreateInfo multisampling({}, vk::SampleCountFlagBits::e1, VK_FALSE);

  vk::PipelineColorBlendAttachmentState colorBlendAttachment;
  colorBlendAttachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
  colorBlendAttachment.blendEnable = VK_TRUE;
  colorBlendAttachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
  colorBlendAttachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
  colorBlendAttachment.colorBlendOp = vk::BlendOp::eAdd;
  colorBlendAttachment.srcAlphaBlendFactor = vk::BlendFactor::eOne;
  colorBlendAttachment.dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
  colorBlendAttachment.alphaBlendOp = vk::BlendOp::eAdd;

  vk::PipelineColorBlendStateCreateInfo colorBlending(
      {},
      VK_FALSE,
      vk::LogicOp::eCopy,
      1, &colorBlendAttachment
  );

  vk::GraphicsPipelineCreateInfo pipelineInfo(
      {},
      2, shaderStages,
      &vertexInputInfo,
      &inputAssembly,
      nullptr,
      &viewportState,
      &rasterizer,
      &multisampling,
      nullptr,
      &colorBlending,
      &dynamicState,
      m_layout,
      m_renderPass,
      0
  );

  auto result = m_device.createGraphicsPipeline(nullptr, pipelineInfo);
  if (result.result != vk::Result::eSuccess) {
    m_device.destroyShaderModule(fragModule);
    m_device.destroyShaderModule(vertModule);
    throw std::runtime_error("Failed to create graphics pipeline: " + vertSpvPath);
  }

  m_device.destroyShaderModule(fragModule);
  m_device.destroyShaderModule(vertModule);
  return result.value;
}
