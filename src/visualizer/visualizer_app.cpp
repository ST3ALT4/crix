#include "visualizer/visualizer_app.h"
#include "report/report.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iostream>
#include <thread>

VisualizerApp::VisualizerApp(const VisualizerConfig& cfg)
    : m_cfg(cfg) {
  initVulkan();
  const std::string modelDir = m_cfg.model_dir.empty() ? PlanModel::default_dir() : m_cfg.model_dir;
  std::string modelError;
  const bool haveModel = m_model.load(modelDir, modelError);
  if (m_cfg.answer.function_body.empty()) m_uiOverlay->loadDemoAnswer();
  else m_uiOverlay->setAnswer(m_cfg.answer);
  if (!haveModel) {
    std::cerr << "[CRIX] " << modelError << "\n[CRIX] runs are refused until a model is installed\n";
    m_uiOverlay->setRunStatus("Runs are refused until a model is installed: " + modelError);
  } else if (!m_cfg.answer.inputs.empty()) {
    startAnswer(m_cfg.answer);
  }
}

VisualizerApp::~VisualizerApp() {
  // The background run uses this object: wait for it before tearing down.
  while (m_uiOverlay && m_uiOverlay->isRunning()) SDL_Delay(10);
  if (m_uiOverlay && m_uiOverlay->hasPendingTrace()) std::remove(m_uiOverlay->takePendingLoad().sourcePath.c_str());
  if (!m_harnessPath.empty()) std::remove(m_harnessPath.c_str());

  auto device = m_context->getDevice();
  device.waitIdle();

  if (m_inFlightFence)           device.destroyFence(m_inFlightFence);
  if (m_renderFinishedSemaphore) device.destroySemaphore(m_renderFinishedSemaphore);
  if (m_imageAvailableSemaphore) device.destroySemaphore(m_imageAvailableSemaphore);

  for (auto fb : m_swapChainFramebuffers)
    device.destroyFramebuffer(fb);
}

namespace {

const char* stage_text(TracePipelineStage stage) {
  switch (stage) {
    case TracePipelineStage::HARNESS: return "Setting up the example input...";
    case TracePipelineStage::LSP:     return "Reading the code...";
    case TracePipelineStage::COMPILE: return "Compiling...";
    case TracePipelineStage::TRACE:   return "Running it step by step...";
    case TracePipelineStage::PLAN:    return "Planning the animation...";
  }
  return "";
}

}  // namespace

void VisualizerApp::startAnswer(const HarnessSpec& answer) {
  if (m_uiOverlay->isRunning()) return;
  m_activeOverrides.clear();
  m_hasRestoreStep = false;
  launch([answer](TracePipelineConfig cfg, const auto& onStage) { return run_answer(answer, std::move(cfg), onStage); }, true);
}

void VisualizerApp::rerunWithEdits() {
  launch([path = m_harnessPath, entry = m_entryFunction, graph = m_graph](TracePipelineConfig cfg, const auto& onStage) {
    cfg.source_path = path;
    cfg.entry_function = entry;
    cfg.precomputed_graph = graph;
    return run_trace_pipeline(cfg, onStage);
  }, false);
}

void VisualizerApp::launch(Runner run, bool newAnswer) {
  if (!m_uiOverlay->tryBeginRun()) return;

  TracePipelineConfig pcfg;
  pcfg.adapter_path      = m_cfg.adapter_path;
  pcfg.lsp_server_cmd    = m_cfg.lsp_server_cmd;
  pcfg.max_steps         = static_cast<size_t>(m_cfg.max_steps);
  pcfg.mid_run_overrides = m_activeOverrides;
  pcfg.verbose           = m_cfg.verbose;
  pcfg.model             = &m_model;

  std::thread([this, pcfg = std::move(pcfg), run = std::move(run), newAnswer]() mutable {
    TracePipelineResult res = run(std::move(pcfg), [this](TracePipelineStage s) { m_uiOverlay->setRunStatus(stage_text(s)); });
    if (!res.success()) {
      if (newAnswer && !res.source_path.empty()) std::remove(res.source_path.c_str());
      std::cerr << "[CRIX] " << res.describe_failure() << "\n";
      m_uiOverlay->failRun(res.describe_failure());
    } else {
      m_uiOverlay->setRunStatus("Done: " + std::to_string(res.trace.steps.size()) + " steps.");
      PendingLoadResult loaded;
      loaded.prebakedSteps = prebake_steps(res);
      loaded.entryFunction = res.entry_function;
      loaded.firstStep     = res.first_step;
      loaded.sourcePath    = res.source_path;
      loaded.graph         = std::move(res.program_graph);
      loaded.trace         = std::move(res.trace);
      m_uiOverlay->submitPendingTrace(std::move(loaded));
    }
    m_uiOverlay->endRun();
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
      static_cast<uint32_t>(m_swapChainFramebuffers.size()));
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
  m_renderer->render(cmd);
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

namespace {

// Pedagogical weight of a step for adaptive pacing: >1 slows playback down.
float stepImportance(const ExecutionTrace& trace, size_t stepIdx, std::string& reason) {
  if (stepIdx >= trace.steps.size()) return 1.0f;
  const StepRecord& s = trace.steps[stepIdx];
  bool callDepthChanged = stepIdx > 0 &&
                          s.call_stack.size() != trace.steps[stepIdx - 1].call_stack.size();
  if (is_array_swap(s.delta)) {
    reason = "Slow-Mo: Swap";
    return 1.85f;
  }
  if (!s.delta.array_mutations.empty()) {
    reason = "Slow-Mo: Mutation";
    return 1.45f;
  }
  if (callDepthChanged) {
    reason = "Slow-Mo: Call";
    return 1.45f;
  }
  return s.delta.modified_vars.empty() ? 0.65f : 1.0f;
}

} // namespace

// Handle SDL3 async file dialog results
void VisualizerApp::handleDialogResults() {
  std::string dlgTag, dlgPath;
  while (m_context->consumeDialogResult(dlgTag, dlgPath)) {
    if (dlgTag == "open_answer") {
      m_uiOverlay->openAnswerFile(dlgPath);
    } else if (dlgTag == "export_json" && !m_trace.steps.empty()) {
      if (export_trace_json(m_trace, dlgPath) && m_cfg.verbose) {
        std::cerr << "[CRIX] Exported trace JSON to: " << dlgPath << "\n";
      }
    }
  }
}

// Escape closes the topmost modal / palette first; otherwise it exits.
bool VisualizerApp::escapeRequestsExit() {
  if (!m_context->consumeEscapePressed()) return false;
  if (m_uiOverlay && m_uiOverlay->handleEscape()) return false;
  return !ImGui::GetIO().WantTextInput;
}

// Pick up the trace of a finished run
void VisualizerApp::consumePendingTrace() {
  if (!m_uiOverlay || !m_uiOverlay->hasPendingTrace()) return;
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
  if (m_harnessPath != pending.sourcePath && !m_harnessPath.empty()) std::remove(m_harnessPath.c_str());
  m_harnessPath = pending.sourcePath;
  m_entryFunction = pending.entryFunction;
  m_firstStep = pending.firstStep;
  m_graph = std::move(pending.graph);
  m_uiOverlay->applyLoadedMetadata(pending);
  if (!m_cfg.out_json_path.empty() && !m_trace.steps.empty()) {
    export_trace_json(m_trace, m_cfg.out_json_path);
  }
}

// Advance playback state before building UI + GPU uniforms
void VisualizerApp::advancePlayback(float dt) {
  UIPlaybackState& ps = m_playbackState;
  if (ps.restart) {
    ps.current_step = 0;
    ps.restart = false;
    ps.timer = 0.0f;
    ps.animation_progress = 1.0f;
    ps.in_transition = false;
    ps.skip_transition = true;
  } else if (ps.step_forward) {
    if (ps.current_step + 1 < m_trace.steps.size()) {
      ps.current_step++;
      ps.transition_timer = 0.0f;
      ps.in_transition = true;
      ps.animation_progress = 0.0f;
      ps.skip_transition = false;
    }
    ps.step_forward = false;
  } else if (ps.step_backward) {
    if (ps.current_step > 0) {
      ps.current_step--;
      ps.transition_timer = 0.0f;
      ps.in_transition = true;
      ps.animation_progress = 0.0f;
      ps.skip_transition = false;
    }
    ps.step_backward = false;
  } else if (ps.scrubbed) {
    if (!m_trace.steps.empty()) {
      ps.current_step = std::min(ps.scrub_target, m_trace.steps.size() - 1);
      ps.animation_progress = 1.0f;
      ps.in_transition = false;
      ps.skip_transition = true;
    }
    ps.scrubbed = false;
  } else if (!ps.is_paused && !m_trace.steps.empty()) {
    std::string reason;
    float importanceFactor = stepImportance(m_trace, ps.current_step, reason);
    ps.step_speed_factor = ps.adaptive_speed ? importanceFactor : 1.0f;
    ps.pace_reason = ps.adaptive_speed ? reason : "";

    float effectiveStepDur = ps.step_duration * ps.step_speed_factor;
    ps.timer += dt;
    // Complete transition in the first ~55-60% of the step so the user has a
    // clear settle/hold phase to read the new state before advancing.
    float activeTransDur = std::min(ps.transition_duration * ps.step_speed_factor,
                                    effectiveStepDur * 0.60f);
    ps.animation_progress =
        activeTransDur > 0.0f
            ? std::clamp(ps.timer / activeTransDur, 0.0f, 1.0f)
            : 1.0f;
    if (ps.timer >= effectiveStepDur) {
      ps.timer = 0.0f;
      if (ps.current_step + 1 < m_trace.steps.size()) {
        ps.current_step++;
        ps.animation_progress = 0.0f;
        ps.skip_transition = false;
      } else {
        ps.is_paused = true;
        ps.animation_progress = 1.0f;
      }
    }
  } else if (ps.in_transition) {
    ps.transition_timer += dt;
    ps.animation_progress = std::clamp(ps.transition_timer / ps.transition_duration, 0.0f, 1.0f);
    if (ps.transition_timer >= ps.transition_duration) {
      ps.in_transition = false;
      ps.animation_progress = 1.0f;
    }
  }
}

// Update contextual SDL3 window title
void VisualizerApp::updateWindowTitle() {
  std::string title = "CRIX";
  if (m_uiOverlay->isRunning()) {
    title += " — Running...";
  } else if (m_uiOverlay->getMode() == UIMode::VISUALIZER && !m_trace.steps.empty()) {
    title += " — Step " + std::to_string(m_playbackState.current_step + 1) + "/" + std::to_string(m_trace.steps.size());
  }
  if (title != m_lastTitle) {
    m_context->setWindowTitle(title);
    m_lastTitle = title;
  }
}

// Run, mid-run variable edit and Save Trace requests from the UI
void VisualizerApp::handleUiRequests() {
  if (auto answer = m_uiOverlay->consumeRequestedRun()) startAnswer(*answer);
  MidRunEditRequest midEdit = m_uiOverlay->consumeRequestedMidRunEdit();
  if (midEdit.valid && !m_harnessPath.empty() && !m_uiOverlay->isRunning()) {
    const size_t wholeTraceStep = midEdit.step_index + m_firstStep;
    bool updated = false;
    for (auto& ov : m_activeOverrides) {
      if (ov.step_index == wholeTraceStep && ov.var_name == midEdit.var_name) {
        ov.new_value = midEdit.new_value;
        updated = true;
        break;
      }
    }
    if (!updated) {
      m_activeOverrides.push_back({wholeTraceStep, midEdit.var_name, midEdit.new_value});
    }
    m_hasRestoreStep = true;
    m_restoreStepAfterLoad = midEdit.step_index;
    rerunWithEdits();
  }
  std::string savePath = m_uiOverlay->consumeRequestedSavePath();
  if (!savePath.empty() && !m_trace.steps.empty()) {
    if (export_trace_json(m_trace, savePath) && m_cfg.verbose) {
      std::cerr << "[CRIX] Exported trace JSON to: " << savePath << "\n";
    }
  }
}

// Pace idle frames (~30 FPS) when paused and not transitioning to keep GPU usage low
void VisualizerApp::paceIdleFrame(uint64_t frameStartNs) {
  bool activeAnim = !m_playbackState.is_paused ||
                    m_playbackState.in_transition ||
                    m_uiOverlay->isRunning();
  if (activeAnim) return;
  uint64_t frameNs = SDL_GetTicksNS() - frameStartNs;
  constexpr uint64_t kIdleBudgetNs = 33000000ULL;
  if (frameNs < kIdleBudgetNs) {
    SDL_Delay(static_cast<Uint32>((kIdleBudgetNs - frameNs) / 1000000ULL));
  }
}

void VisualizerApp::run() {
  uint64_t startTicks = SDL_GetTicksNS();
  uint64_t lastTicks  = startTicks;
  if (m_cfg.verbose) {
    std::cout << "[CRIX] Visualizer running.\n";
  }

  while (!m_context->shouldClose()) {
    m_context->pollEvents();

    if (m_context->consumeFramebufferResized()) {
      recreateSwapChain();
    }

    handleDialogResults();
    if (escapeRequestsExit()) break;

    uint64_t nowTicks = SDL_GetTicksNS();
    float dt = static_cast<float>(nowTicks - lastTicks) / 1e9f;
    float timeSeconds = static_cast<float>(nowTicks - startTicks) / 1e9f;
    lastTicks = nowTicks;

    consumePendingTrace();
    if (m_uiOverlay && m_uiOverlay->getMode() == UIMode::VISUALIZER) {
      advancePlayback(dt);
    }

    m_renderer->updateFrameState(timeSeconds, m_playbackState.animation_progress);
    updateWindowTitle();

    if (m_uiOverlay) {
      handleUiRequests();
      m_uiOverlay->newFrame();
      m_uiOverlay->renderUI(m_trace, m_playbackState);
    }

    drawFrame();
    paceIdleFrame(nowTicks);
  }

}

void run_visualizer(const VisualizerConfig& cfg) {
  VisualizerApp app(cfg);
  app.run();
}
