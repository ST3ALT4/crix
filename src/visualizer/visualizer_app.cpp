#include "visualizer/visualizer_app.h"
#include "common/compiler_helper.h"
#include "static/lsp_analyzer.h"
#include "runtime/runtime_analyze.h"
#include "runtime/topology_inferrer.h"
#include "report/report.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <thread>

VisualizerApp::VisualizerApp(const VisualizerConfig& cfg)
    : m_cfg(cfg) {
  initVulkan();
  TopologyInferrer::init("model/onnx", "general", m_cfg.verbose);

  if (!m_cfg.initial_file.empty()) {
    startExplorerLoadAsync(m_cfg.initial_file, m_cfg.lsp_symbols);
  }
}

VisualizerApp::~VisualizerApp() {
  // Wait for any background loader before tearing down
  while (m_explorerLoading.load()) {
    SDL_Delay(10);
  }

  auto device = m_context->getDevice();
  device.waitIdle();

  if (m_inFlightFence)           device.destroyFence(m_inFlightFence);
  if (m_renderFinishedSemaphore) device.destroySemaphore(m_renderFinishedSemaphore);
  if (m_imageAvailableSemaphore) device.destroySemaphore(m_imageAvailableSemaphore);

  for (auto fb : m_swapChainFramebuffers)
    device.destroyFramebuffer(fb);
}

void VisualizerApp::startExplorerLoadAsync(const std::string& filePath,
                                           const SymbolList& precomputedSymbols) {
  if (m_explorerLoading.exchange(true)) return;

  if (m_uiOverlay) {
    m_uiOverlay->setExplorerLoading(true);
    m_uiOverlay->setLoadStatus("analyzing...", "tracing...");
  }

  std::string adapterOverride = m_cfg.adapter_path;
  std::string lspOverride     = m_cfg.lsp_server_cmd;
  int maxSteps                = m_cfg.max_steps;
  std::string outJson         = m_cfg.out_json_path;
  std::vector<MidRunOverride> overrides = m_activeOverrides;

  std::thread([this, filePath, precomputedSymbols, adapterOverride, lspOverride, maxSteps, outJson, overrides]() {
    SymbolList symbols = precomputedSymbols;
    if (symbols.empty()) {
      LspConfig lsp_cfg;
      lsp_cfg.server_cmd = lspOverride.empty() ? detect_lsp_server(filePath) : lspOverride;
      symbols = lsp_analyze(filePath, lsp_cfg);
    }

    std::string lspStat = symbols.empty()
                              ? "no symbols"
                              : (std::to_string(symbols.size()) + " symbols");

    CompiledTarget target = prepare_target(filePath);
    if (!target.success) {
      if (m_uiOverlay) {
        m_uiOverlay->setLoadStatus(lspStat, "compile error");
        m_uiOverlay->setExplorerLoading(false);
      }
      std::cerr << "[CRIX] Compilation failed for " << filePath << ": " << target.error_message << "\n";
      m_explorerLoading.store(false);
      return;
    }

    RuntimeConfig rcfg;
    rcfg.max_steps         = static_cast<size_t>(maxSteps);
    rcfg.adapter_path      = adapterOverride.empty() ? detect_dap_adapter(filePath) : adapterOverride;
    rcfg.mid_run_overrides = overrides;
    RuntimeResult res = runtime_analyze_dap(target.binary_path, filePath, {}, rcfg);
    target.cleanup();

    if (!res.success) {
      if (m_uiOverlay) {
        m_uiOverlay->setLoadStatus(lspStat, "error: " + res.error_message.substr(0, 40));
        m_uiOverlay->setExplorerLoading(false);
      }
      std::cerr << "[CRIX] DAP failed for " << filePath << ": " << res.error_message << "\n";
      m_explorerLoading.store(false);
      return;
    }

    if (!symbols.empty()) annotate_trace(res.trace, symbols);

    if (!outJson.empty()) {
      export_trace_json(res.trace, outJson);
    }

    std::string dapStat = std::to_string(res.trace.steps.size()) + " steps";
    std::vector<PrebakedStep> prebaked;
    prebaked.reserve(res.trace.steps.size());
    for (const auto& stepRec : res.trace.steps) {
      PrebakedStep ps;
      ps.candidates = TraceVisualAdapter::discoverDataStructures(stepRec, res.trace);
      ps.scene = TraceVisualAdapter::buildVisualScene(stepRec, res.trace, "", 1.0f);
      prebaked.push_back(std::move(ps));
    }
    if (m_uiOverlay) {
      m_uiOverlay->submitPendingTrace(std::move(res.trace), filePath, !symbols.empty(),
                                      lspStat, dapStat, std::move(prebaked));
      m_uiOverlay->setExplorerLoading(false);
    }
    m_explorerLoading.store(false);
  }).detach();
}

void VisualizerApp::initVulkan() {
  m_context = std::make_unique<VulkanContext>(
      1400, 840, "CRIX — Code Runtime & Input eXplorer");

  m_pipeline = std::make_unique<VulkanPipeline>(
      m_context->getDevice(),
      m_context->getSwapChainExtent(),
      m_context->getSwapChainImageFormat(),
      "shaders");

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
      false);
  m_uiOverlay->attachPlatform(m_context.get(), m_renderer.get());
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
  if (m_uiOverlay) {
    auto ext = m_context->getSwapChainExtent();
    m_uiOverlay->onResize(ext.width, ext.height);
  }
}

void VisualizerApp::drawFrame() {
  auto device = m_context->getDevice();
  (void)device.waitForFences(1, &m_inFlightFence, VK_TRUE, UINT64_MAX);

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

  (void)device.resetFences(1, &m_inFlightFence);

  auto cmd = m_commandBuffers[imageIndex];
  cmd.reset();
  cmd.begin(vk::CommandBufferBeginInfo{});

  vk::ClearValue clearColor(
      vk::ClearColorValue(std::array<float, 4>{0.118f, 0.118f, 0.118f, 1.0f}));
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
  uint64_t startTicks = SDL_GetTicksNS();
  uint64_t lastTicks  = startTicks;
  if (m_cfg.verbose) {
    std::cout << "[CRIX] Visualizer running. Mode: "
              << "Explorer\n";
  }

  while (!m_context->shouldClose()) {
    m_context->pollEvents();

    if (m_context->consumeFramebufferResized()) {
      recreateSwapChain();
    }
    float newScale = 1.0f;
    if (m_context->consumeDisplayScaleChanged(newScale) && m_uiOverlay) {
      m_uiOverlay->onDisplayScaleChanged(newScale);
    }

    // Handle SDL3 async file dialog results
    std::string dlgTag, dlgPath;
    while (m_context->consumeDialogResult(dlgTag, dlgPath)) {
      if (dlgTag == "open_source") {
        m_cfg.initial_file = dlgPath;
        if (m_uiOverlay) m_uiOverlay->setMode(UIMode::EXPLORER);
        startExplorerLoadAsync(dlgPath);
      } else if (dlgTag == "arena_json" && m_uiOverlay) {
        m_uiOverlay->loadArenaJsonFile(dlgPath);
      } else if (dlgTag == "export_json" && !m_trace.steps.empty()) {
        if (export_trace_json(m_trace, dlgPath) && m_cfg.verbose) {
          std::cerr << "[CRIX] Exported trace JSON to: " << dlgPath << "\n";
        }
      }
    }

    // Handle Escape cleanly (modal first, else exit)
    if (m_context->consumeEscapePressed()) {
      if (m_uiOverlay && m_uiOverlay->handleEscape()) {
        // Consumed by modal / command palette
      } else if (!ImGui::GetIO().WantTextInput) {
        break;
      }
    }

    uint64_t nowTicks = SDL_GetTicksNS();
    float dt = static_cast<float>(nowTicks - lastTicks) / 1e9f;
    float timeSeconds = static_cast<float>(nowTicks - startTicks) / 1e9f;
    lastTicks = nowTicks;

    // Pick up new trace from Explorer async loader or Arena runner
    if (m_uiOverlay && m_uiOverlay->hasPendingTrace()) {
      auto pending = m_uiOverlay->takePendingLoad();
      m_trace = std::move(pending.trace);
      bool keepAdaptive = m_playbackState.adaptive_speed;
      float keepStepDur = m_playbackState.step_duration;
      float keepTransDur = m_playbackState.transition_duration;
      std::string keepDS = m_playbackState.selected_data_structure;
      m_playbackState = UIPlaybackState{};
      m_playbackState.adaptive_speed = keepAdaptive;
      m_playbackState.step_duration = keepStepDur;
      m_playbackState.transition_duration = keepTransDur;
      m_playbackState.is_paused = true;
      m_playbackState.animation_progress = 1.0f;
      if (m_hasRestoreStep && !m_trace.steps.empty()) {
        m_playbackState.current_step = std::min(m_restoreStepAfterLoad, m_trace.steps.size() - 1);
        m_playbackState.selected_data_structure = keepDS;
        m_playbackState.skip_transition = true;
        m_hasRestoreStep = false;
      }
      m_uiOverlay->applyLoadedMetadata(pending);
      if (!m_cfg.out_json_path.empty() && !m_trace.steps.empty()) {
        export_trace_json(m_trace, m_cfg.out_json_path);
      }
    }

    // Advance Explorer playback state before building UI + GPU uniforms
    if (m_uiOverlay && m_uiOverlay->getMode() == UIMode::EXPLORER) {
      if (m_playbackState.restart) {
        m_playbackState.current_step = 0;
        m_playbackState.restart = false;
        m_playbackState.timer = 0.0f;
        m_playbackState.animation_progress = 1.0f;
        m_playbackState.in_transition = false;
        m_playbackState.skip_transition = true;
      } else if (m_playbackState.step_forward) {
        if (m_playbackState.current_step + 1 < m_trace.steps.size()) {
          m_playbackState.current_step++;
          m_playbackState.transition_timer = 0.0f;
          m_playbackState.in_transition = true;
          m_playbackState.animation_progress = 0.0f;
          m_playbackState.skip_transition = false;
        }
        m_playbackState.step_forward = false;
      } else if (m_playbackState.step_backward) {
        if (m_playbackState.current_step > 0) {
          m_playbackState.current_step--;
          m_playbackState.transition_timer = 0.0f;
          m_playbackState.in_transition = true;
          m_playbackState.animation_progress = 0.0f;
          m_playbackState.skip_transition = false;
        }
        m_playbackState.step_backward = false;
      } else if (m_playbackState.scrubbed) {
        if (!m_trace.steps.empty()) {
          m_playbackState.current_step = std::min(
              m_playbackState.scrub_target, m_trace.steps.size() - 1);
          m_playbackState.animation_progress = 1.0f;
          m_playbackState.in_transition = false;
          m_playbackState.skip_transition = true;
        }
        m_playbackState.scrubbed = false;
      } else if (!m_playbackState.is_paused && !m_trace.steps.empty()) {
        // Compute pedagogical step importance for adaptive pacing
        float importanceFactor = 1.0f;
        std::string reason;
        if (m_playbackState.current_step < m_trace.steps.size()) {
          const StepRecord& s = m_trace.steps[m_playbackState.current_step];
          const auto& muts = s.delta.array_mutations;
          bool isSwap = (muts.size() == 2 &&
                         muts[0].variable_name == muts[1].variable_name &&
                         muts[0].prev_value == muts[1].curr_value &&
                         muts[0].curr_value == muts[1].prev_value);
          bool callDepthChanged = false;
          if (m_playbackState.current_step > 0) {
            callDepthChanged = (s.call_stack.size() !=
                                m_trace.steps[m_playbackState.current_step - 1].call_stack.size());
          }
          if (isSwap) {
            importanceFactor = 1.85f;
            reason = "Slow-Mo: Swap";
          } else if (!muts.empty()) {
            importanceFactor = 1.45f;
            reason = "Slow-Mo: Mutation";
          } else if (callDepthChanged) {
            importanceFactor = 1.45f;
            reason = "Slow-Mo: Call";
          } else if (!s.delta.modified_vars.empty()) {
            importanceFactor = 1.0f;
          } else {
            importanceFactor = 0.65f;
          }
        }
        m_playbackState.step_speed_factor = m_playbackState.adaptive_speed ? importanceFactor : 1.0f;
        m_playbackState.pace_reason = m_playbackState.adaptive_speed ? reason : "";

        float effectiveStepDur = m_playbackState.step_duration * m_playbackState.step_speed_factor;
        m_playbackState.timer += dt;
        // Complete transition in the first ~55-60% of the step so the user has a
        // clear settle/hold phase to read the new state before advancing.
        float activeTransDur = std::min(m_playbackState.transition_duration * m_playbackState.step_speed_factor,
                                        effectiveStepDur * 0.60f);
        m_playbackState.animation_progress =
            activeTransDur > 0.0f
                ? std::clamp(m_playbackState.timer / activeTransDur, 0.0f, 1.0f)
                : 1.0f;
        if (m_playbackState.timer >= effectiveStepDur) {
          m_playbackState.timer = 0.0f;
          if (m_playbackState.current_step + 1 < m_trace.steps.size()) {
            m_playbackState.current_step++;
            m_playbackState.animation_progress = 0.0f;
            m_playbackState.skip_transition = false;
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
        if (m_playbackState.transition_timer >= m_playbackState.transition_duration) {
          m_playbackState.in_transition = false;
          m_playbackState.animation_progress = 1.0f;
        }
      }
    }

    m_renderer->updateFrameState(timeSeconds, m_playbackState.animation_progress);

    // Update contextual SDL3 window title
    std::string title = "CRIX";
    if (m_uiOverlay && m_uiOverlay->getMode() == UIMode::ARENA) {
      title += " — LeetCode Arena";
    } else if (!m_trace.source_file.empty()) {
      std::string fname = m_trace.source_file;
      size_t sl = fname.find_last_of("/\\");
      if (sl != std::string::npos) fname = fname.substr(sl + 1);
      title += " — " + fname;
      if (!m_trace.steps.empty()) {
        title += " [Step " + std::to_string(m_playbackState.current_step + 1) +
                 "/" + std::to_string(m_trace.steps.size()) + "]";
      }
    } else if (m_explorerLoading.load()) {
      title += " — Loading...";
    }
    if (title != m_lastTitle) {
      m_context->setWindowTitle(title);
      m_lastTitle = title;
    }

    // Check if user requested Open File or Save Trace from UI / File Picker modal
    if (m_uiOverlay) {
      std::string quickFile = m_uiOverlay->consumeRequestedFileLoad();
      if (!quickFile.empty()) {
        m_cfg.initial_file = quickFile;
        m_activeOverrides.clear();
        m_hasRestoreStep = false;
        m_uiOverlay->setMode(UIMode::EXPLORER);
        startExplorerLoadAsync(quickFile);
      }
      MidRunEditRequest midEdit = m_uiOverlay->consumeRequestedMidRunEdit();
      if (midEdit.valid && !m_cfg.initial_file.empty() && !m_explorerLoading.load()) {
        bool updated = false;
        for (auto& ov : m_activeOverrides) {
          if (ov.step_index == midEdit.step_index && ov.var_name == midEdit.var_name) {
            ov.new_value = midEdit.new_value;
            updated = true;
            break;
          }
        }
        if (!updated) {
          m_activeOverrides.push_back({midEdit.step_index, midEdit.var_name, midEdit.new_value});
        }
        m_hasRestoreStep = true;
        m_restoreStepAfterLoad = midEdit.step_index;
        startExplorerLoadAsync(m_cfg.initial_file, m_cfg.lsp_symbols);
      }
      std::string savePath = m_uiOverlay->consumeRequestedSavePath();
      if (!savePath.empty() && !m_trace.steps.empty()) {
        if (export_trace_json(m_trace, savePath) && m_cfg.verbose) {
          std::cerr << "[CRIX] Exported trace JSON to: " << savePath << "\n";
        }
      }
      m_uiOverlay->newFrame();
      m_uiOverlay->renderUI(m_trace, m_playbackState);
    }

    drawFrame();

    // Pace idle frames (~30 FPS) when paused and not transitioning to keep GPU usage low
    bool activeAnim = !m_playbackState.is_paused ||
                      m_playbackState.in_transition ||
                      m_explorerLoading.load();
    if (!activeAnim) {
      uint64_t frameNs = SDL_GetTicksNS() - nowTicks;
      constexpr uint64_t kIdleBudgetNs = 33000000ULL;
      if (frameNs < kIdleBudgetNs) {
        SDL_Delay(static_cast<Uint32>((kIdleBudgetNs - frameNs) / 1000000ULL));
      }
    }
  }

  TopologyInferrer::shutdown();
}

void run_visualizer(const VisualizerConfig& cfg) {
  VisualizerApp app(cfg);
  app.run();
}
