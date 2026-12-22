#ifndef VISUALIZER_APP_H
#define VISUALIZER_APP_H

#include "common/trace_model.h"
#include "runtime/runtime_analyze.h"
#include "model/plan_model.h"
#include "static/program_graph.h"
#include "visualizer/visualizer_config.h"
#include "visualizer/vk_context.h"
#include "visualizer/vk_pipeline.h"
#include "visualizer/scene_renderer.h"
#include "visualizer/ui_overlay.h"

#include <atomic>
#include <memory>
#include <mutex>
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
  void startExplorerLoadAsync(const std::string& filePath);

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

  // LSP symbols from the last successful load, reused when re-tracing the same file.
  std::mutex   m_symbolCacheMutex;
  ProgramGraph m_graphCache;   // last file's program graph (re-runs skip the language server)
  PlanModel    m_model;
  std::string  m_modelError;
};

void run_visualizer(const VisualizerConfig& cfg);

#endif // VISUALIZER_APP_H
