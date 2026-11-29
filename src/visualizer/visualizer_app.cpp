#include "visualizer/visualizer_app.h"
#include "compiler_helper.h"
#include "static/lsp_analyzer.h"
#include "runtime/runtime_analyze.h"
#include "runtime/topology_inferrer.h"
#include "report/report.h"

#include <iostream>
#include <chrono>
#include <fstream>

VisualizerApp::VisualizerApp(const VisualizerConfig& cfg)
    : m_cfg(cfg) {
  initVulkan();

  // If we have an initial file and are NOT in Arena mode, run LSP+DAP now
  if (!m_cfg.arena_mode && !m_cfg.initial_file.empty()) {
    // LSP (non-fatal)
    SymbolList symbols;
    if (!m_cfg.lsp_symbols.empty()) {
      symbols = m_cfg.lsp_symbols; // already computed by main
    }
    m_uiOverlay->m_lspActive = !symbols.empty();
    if (!symbols.empty()) {
      m_uiOverlay->m_lspStatus = std::to_string(symbols.size()) + " symbols";
    } else {
      m_uiOverlay->m_lspStatus = "no symbols";
    }

    // Compile + DAP trace
    CompiledTarget target = prepare_target(m_cfg.initial_file);
    if (target.success) {
      m_uiOverlay->m_dapStatus = "tracing...";
      RuntimeConfig rcfg;
      rcfg.max_steps    = static_cast<size_t>(m_cfg.max_steps);
      rcfg.adapter_path = m_cfg.adapter_path;
      RuntimeResult res = runtime_analyze_dap(
          target.binary_path, m_cfg.initial_file, {}, rcfg);
      if (res.success) {
        if (!symbols.empty()) annotate_trace(res.trace, symbols);
        m_trace = std::move(res.trace);
        m_uiOverlay->m_dapStatus = std::to_string(m_trace.steps.size()) + " steps";

        // Auto-export JSON if requested
        if (!m_cfg.out_json_path.empty()) {
          export_trace_json(m_trace, m_cfg.out_json_path);
        }
      } else {
        m_uiOverlay->m_dapStatus = "error: " + res.error_message.substr(0, 40);
      }
    } else {
      m_uiOverlay->m_dapStatus = "compile error";
    }

    TopologyInferrer::init("model/infer.py");

    if (!m_trace.steps.empty()) {
      m_renderer->updateDataFromStep(m_trace.steps[0], 0.0f,
                                     m_playbackState.selected_data_structure);
    }
  }
}

VisualizerApp::~VisualizerApp() {
  auto device = m_context->getDevice();
  device.waitIdle();

  if (m_inFlightFence)             device.destroyFence(m_inFlightFence);
  if (m_renderFinishedSemaphore)   device.destroySemaphore(m_renderFinishedSemaphore);
  if (m_imageAvailableSemaphore)   device.destroySemaphore(m_imageAvailableSemaphore);

  for (auto fb : m_swapChainFramebuffers)
    device.destroyFramebuffer(fb);
}

void VisualizerApp::initVulkan() {
  m_context = std::make_unique<VulkanContext>(
      1280, 720, "CRIX — Code Runtime & Input eXplorer");

  m_pipeline = std::make_unique<VulkanPipeline>(
      m_context->getDevice(),
      m_context->getSwapChainExtent(),
      m_context->getSwapChainImageFormat(),
      "shaders/bar_visualizer.vert.spv",
      "shaders/bar_visualizer.frag.spv");

  m_renderer = std::make_unique<SceneRenderer>(*m_context, *m_pipeline);

  createFramebuffers();
  createCommandBuffers();
  createSyncObjects();

  m_uiOverlay = std::make_unique<UIOverlay>(
      m_context->getWindow(),
      m_context->getInstance(),
      m_context->getPhysicalDevice(),
      m_context->getDevice(),
      m_context->getGraphicsQueueFamily(),
      m_context->getGraphicsQueue(),
      m_pipeline->getRenderPass(),
      static_cast<uint32_t>(m_swapChainFramebuffers.size()),
      m_cfg.initial_file,
      m_cfg.arena_mode);
}

void VisualizerApp::createFramebuffers() {
  auto device = m_context->getDevice();
  const auto& imageViews = m_context->getSwapChainImageViews();
  auto extent = m_context->getSwapChainExtent();

  m_swapChainFramebuffers.resize(imageViews.size());
  for (size_t i = 0; i < imageViews.size(); i++) {
    vk::ImageView attachments[] = {imageViews[i]};
    vk::FramebufferCreateInfo info(
        {}, m_pipeline->getRenderPass(),
        1, attachments, extent.width, extent.height, 1);
    m_swapChainFramebuffers[i] = device.createFramebuffer(info);
  }
}

void VisualizerApp::createCommandBuffers() {
  auto device = m_context->getDevice();
  auto pool   = m_context->getCommandPool();
  vk::CommandBufferAllocateInfo allocInfo(
      pool, vk::CommandBufferLevel::ePrimary,
      static_cast<uint32_t>(m_swapChainFramebuffers.size()));
  m_commandBuffers = device.allocateCommandBuffers(allocInfo);
}

void VisualizerApp::createSyncObjects() {
  auto device = m_context->getDevice();
  vk::SemaphoreCreateInfo semInfo{};
  vk::FenceCreateInfo     fenceInfo(vk::FenceCreateFlagBits::eSignaled);
  m_imageAvailableSemaphore = device.createSemaphore(semInfo);
  m_renderFinishedSemaphore = device.createSemaphore(semInfo);
  m_inFlightFence           = device.createFence(fenceInfo);
}

void VisualizerApp::recreateSwapChain() {
  auto device = m_context->getDevice();
  device.waitIdle();
  for (auto fb : m_swapChainFramebuffers) device.destroyFramebuffer(fb);
  m_swapChainFramebuffers.clear();
  m_context->recreateSwapChain();
  createFramebuffers();
}

void VisualizerApp::drawFrame() {
  auto device = m_context->getDevice();
  (void)device.waitForFences(1, &m_inFlightFence, VK_TRUE, UINT64_MAX);
  (void)device.resetFences(1, &m_inFlightFence);

  uint32_t imageIndex;
  try {
    auto result = device.acquireNextImageKHR(
        m_context->getSwapChain(), UINT64_MAX,
        m_imageAvailableSemaphore, nullptr);
    imageIndex = result.value;
  } catch (const vk::OutOfDateKHRError&) {
    recreateSwapChain();
    return;
  }

  auto cmd = m_commandBuffers[imageIndex];
  cmd.reset();
  cmd.begin(vk::CommandBufferBeginInfo{});

  vk::ClearValue clearColor(
      vk::ClearColorValue(std::array<float, 4>{0.04f, 0.06f, 0.09f, 1.0f}));
  vk::RenderPassBeginInfo rpInfo(
      m_pipeline->getRenderPass(),
      m_swapChainFramebuffers[imageIndex],
      vk::Rect2D({0, 0}, m_context->getSwapChainExtent()),
      1, &clearColor);

  cmd.beginRenderPass(rpInfo, vk::SubpassContents::eInline);
  m_renderer->render(imageIndex, cmd);
  if (m_uiOverlay) m_uiOverlay->drawFrame(cmd);
  cmd.endRenderPass();
  cmd.end();

  vk::Semaphore waitSems[]   = {m_imageAvailableSemaphore};
  vk::PipelineStageFlags stages[] = {vk::PipelineStageFlagBits::eColorAttachmentOutput};
  vk::Semaphore signalSems[] = {m_renderFinishedSemaphore};
  vk::SubmitInfo submitInfo(1, waitSems, stages, 1, &cmd, 1, signalSems);
  m_context->getGraphicsQueue().submit(submitInfo, m_inFlightFence);

  vk::SwapchainKHR swapChains[] = {m_context->getSwapChain()};
  vk::PresentInfoKHR presentInfo(1, signalSems, 1, swapChains, &imageIndex);
  try {
    (void)m_context->getPresentQueue().presentKHR(presentInfo);
  } catch (const vk::OutOfDateKHRError&) {
    recreateSwapChain();
  }
}

void VisualizerApp::run() {
  auto lastTime = std::chrono::high_resolution_clock::now();
  std::cout << "[CRIX] Visualizer running. Mode: "
            << (m_cfg.arena_mode ? "Arena" : "Explorer") << "\n";

  while (!m_context->shouldClose()) {
    m_context->pollEvents();

    auto now = std::chrono::high_resolution_clock::now();
    float dt = std::chrono::duration<float, std::chrono::seconds::period>(
        now - lastTime).count();
    lastTime = now;

    // Check if Arena produced a new trace
    if (m_uiOverlay && m_uiOverlay->hasPendingTrace()) {
      m_trace = m_uiOverlay->takePendingTrace();
      m_playbackState = UIPlaybackState{};
      m_playbackState.is_paused = true;
      if (!m_trace.steps.empty()) {
        m_renderer->updateDataFromStep(
            m_trace.steps[0], 0.0f,
            m_playbackState.selected_data_structure);
      }
      // Auto-export if configured
      if (!m_cfg.out_json_path.empty()) {
        export_trace_json(m_trace, m_cfg.out_json_path);
      }
      TopologyInferrer::init("model/infer.py");
    }

    // Render UI frame
    if (m_uiOverlay) {
      m_uiOverlay->newFrame();
      m_uiOverlay->renderUI(m_trace, m_playbackState);
    }

    // Explorer playback logic
    if (m_uiOverlay && m_uiOverlay->getMode() == UIMode::EXPLORER) {
      if (m_playbackState.restart) {
        m_playbackState.current_step = 0;
        m_playbackState.restart = false;
        m_playbackState.timer = 0.0f;
        m_playbackState.animation_progress = 1.0f;
        m_playbackState.in_transition = false;
        if (!m_trace.steps.empty())
          m_renderer->updateDataFromStep(m_trace.steps[0], 1.0f,
                                         m_playbackState.selected_data_structure);
      } else if (m_playbackState.step_forward) {
        if (m_playbackState.current_step + 1 < m_trace.steps.size()) {
          m_playbackState.current_step++;
          m_playbackState.transition_timer = 0.0f;
          m_playbackState.in_transition = true;
          m_playbackState.animation_progress = 0.0f;
          m_renderer->updateDataFromStep(
              m_trace.steps[m_playbackState.current_step], 0.0f,
              m_playbackState.selected_data_structure);
        }
        m_playbackState.step_forward = false;
      } else if (m_playbackState.step_backward) {
        if (m_playbackState.current_step > 0) {
          m_playbackState.current_step--;
          m_playbackState.transition_timer = 0.0f;
          m_playbackState.in_transition = true;
          m_playbackState.animation_progress = 0.0f;
          m_renderer->updateDataFromStep(
              m_trace.steps[m_playbackState.current_step], 0.0f,
              m_playbackState.selected_data_structure);
        }
        m_playbackState.step_backward = false;
      } else if (m_playbackState.scrubbed) {
        if (!m_trace.steps.empty()) {
          m_playbackState.current_step = std::min(
              m_playbackState.scrub_target, m_trace.steps.size() - 1);
          m_playbackState.animation_progress = 1.0f;
          m_playbackState.in_transition = false;
          m_renderer->updateDataFromStep(
              m_trace.steps[m_playbackState.current_step], 1.0f,
              m_playbackState.selected_data_structure);
        }
        m_playbackState.scrubbed = false;
      } else if (!m_playbackState.is_paused && !m_trace.steps.empty()) {
        m_playbackState.timer += dt;
        m_playbackState.animation_progress =
            m_playbackState.step_duration > 0.0f
                ? std::clamp(m_playbackState.timer / m_playbackState.step_duration, 0.0f, 1.0f)
                : 1.0f;
        m_renderer->updateDataFromStep(
            m_trace.steps[m_playbackState.current_step],
            m_playbackState.animation_progress,
            m_playbackState.selected_data_structure);
        if (m_playbackState.timer >= m_playbackState.step_duration) {
          m_playbackState.timer = 0.0f;
          if (m_playbackState.current_step + 1 < m_trace.steps.size()) {
            m_playbackState.current_step++;
            m_playbackState.animation_progress = 0.0f;
            m_renderer->updateDataFromStep(
                m_trace.steps[m_playbackState.current_step], 0.0f,
                m_playbackState.selected_data_structure);
          } else {
            m_playbackState.is_paused = true;
            m_playbackState.animation_progress = 1.0f;
          }
        }
      } else if (m_playbackState.in_transition) {
        m_playbackState.transition_timer += dt;
        m_playbackState.animation_progress = std::clamp(
            m_playbackState.transition_timer / m_playbackState.transition_duration,
            0.0f, 1.0f);
        if (!m_trace.steps.empty())
          m_renderer->updateDataFromStep(
              m_trace.steps[m_playbackState.current_step],
              m_playbackState.animation_progress,
              m_playbackState.selected_data_structure);
        if (m_playbackState.transition_timer >= m_playbackState.transition_duration) {
          m_playbackState.in_transition = false;
          m_playbackState.animation_progress = 1.0f;
        }
      }
    }

    drawFrame();
  }

  TopologyInferrer::shutdown();
}

void run_visualizer(const VisualizerConfig& cfg) {
  VisualizerApp app(cfg);
  app.run();
}
