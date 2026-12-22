#ifndef VISUALIZER_APP_H
#define VISUALIZER_APP_H

#include "common/trace_model.h"
#include "runtime/trace_pipeline.h"
#include "model/plan_model.h"
#include "static/program_graph.h"
#include "visualizer/visualizer_config.h"
#include "visualizer/vk_context.h"
#include "visualizer/vk_pipeline.h"
#include "visualizer/scene_renderer.h"
#include "visualizer/ui_overlay.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class VisualizerApp {
public:
  explicit VisualizerApp(const VisualizerConfig& cfg);
  ~VisualizerApp();

  void run();

private:
  void initVulkan();
  void createFramebuffers();
  void createCommandBuffers();
  void createSyncObjects();
  void recreateSwapChain();
  void drawFrame();
  // One background run at a time: a new answer, or the shown one again with edited values.
  using Runner = std::function<TracePipelineResult(TracePipelineConfig, const std::function<void(TracePipelineStage)>&)>;
  void startAnswer(const HarnessSpec& answer);
  void rerunWithEdits();
  void launch(Runner run, bool newAnswer);

  // Per-frame steps of run()
  void handleDialogResults();
  bool escapeRequestsExit();
  void consumePendingTrace();
  void advancePlayback(float dt);
  void updateWindowTitle();
  void handleUiRequests();
  void paceIdleFrame(uint64_t frameStartNs);

  VisualizerConfig m_cfg;
  ExecutionTrace   m_trace;
  UIPlaybackState  m_playbackState;

  std::unique_ptr<VulkanContext>  m_context;
  std::unique_ptr<VulkanPipeline> m_pipeline;
  std::unique_ptr<SceneRenderer>  m_renderer;
  std::unique_ptr<UIOverlay>      m_uiOverlay;

  std::vector<vk::Framebuffer>    m_swapChainFramebuffers;
  std::vector<vk::CommandBuffer>  m_commandBuffers;

  vk::Semaphore m_imageAvailableSemaphore;
  vk::Semaphore m_renderFinishedSemaphore;
  vk::Fence     m_inFlightFence;

  std::string m_lastTitle;
  std::vector<MidRunOverride> m_activeOverrides;
  bool   m_hasRestoreStep       = false;
  size_t m_restoreStepAfterLoad = 0;

  // The harness on screen (a temporary file) and its program graph, for re-runs.
  std::string  m_harnessPath;
  std::string  m_entryFunction;
  size_t       m_firstStep = 0;   // TracePipelineResult::first_step
  ProgramGraph m_graph;
  PlanModel    m_model;
};

void run_visualizer(const VisualizerConfig& cfg);

#endif // VISUALIZER_APP_H
