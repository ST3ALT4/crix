#ifndef UI_OVERLAY_H
#define UI_OVERLAY_H

#include "common/trace_model.h"
#include "visualizer/anim_engine.h"
#include "visualizer/scene_renderer.h"
#include "visualizer/trace_visual_adapter.h"
#include "model/plan_model.h"
#include "visualizer/vk_context.h"
#include "runtime/harness_generator.h"
#include <vulkan/vulkan.hpp>
#include <SDL3/SDL.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ImFont;

// ─────────────────────────────────────────────────────────────────────────────
// UI Sub-Modes
// ─────────────────────────────────────────────────────────────────────────────
enum class UIMode { EXPLORER, ARENA };
enum class FileDialogMode { OPEN_SOURCE, OPEN_ARENA_JSON, SAVE_TRACE_JSON };

struct FileDialogEntry {
  std::string name;
  bool is_dir = false;
  uintmax_t size = 0;
};

struct FileDialogState {
  bool open = false;
  bool needs_refresh = false;
  bool show_all_files = false;
  FileDialogMode mode = FileDialogMode::OPEN_SOURCE;
  std::string current_dir;
  char dir_buf[512] = {};
  char file_buf[256] = {};
  std::string selected_name;
  std::string error_msg;
  std::vector<FileDialogEntry> entries;
};

// ─────────────────────────────────────────────────────────────────────────────
// Playback State (Explorer mode)
// ─────────────────────────────────────────────────────────────────────────────
struct UIPlaybackState {
  size_t current_step = 0;
  size_t total_steps  = 0;
  bool   is_paused    = true;
  float  step_duration = 0.85f;
  float  timer = 0.0f;

  float animation_progress  = 1.0f;
  float transition_timer    = 0.0f;
  float transition_duration = 0.30f;
  bool  in_transition       = false;
  bool  skip_transition     = false;

  bool        adaptive_speed    = true;
  float       step_speed_factor = 1.0f;
  std::string pace_reason;

  bool   step_forward  = false;
  bool   step_backward = false;
  bool   restart       = false;
  bool   scrubbed      = false;
  size_t scrub_target  = 0;

  std::string selected_data_structure;
};

// ─────────────────────────────────────────────────────────────────────────────
// Arena State (Arena mode)
// ─────────────────────────────────────────────────────────────────────────────
struct ArenaInputRow {
  char name[64]  = {};
  char type[64]  = {};
  char value[256] = {};
};

struct ArenaState {
  char code_buf[65536]       = {};
  char func_name[128]        = {};      // empty = match the entry function to the inputs
  char testcase_path[512]    = {};
  int  language_idx          = 0; // 0=C,1=C++,2=Python,3=Rust,4=Go
  std::vector<ArenaInputRow> inputs;
  std::string status_msg     = "Ready — paste your function and fill in test inputs.";
  std::atomic<bool> has_trace{false};
  std::atomic<bool> running{false};
};

struct MidRunEditRequest {
  size_t step_index = 0;
  std::string var_name;
  std::string new_value;
  bool valid = false;
};

struct PrebakedStep {
  RenderPlan plan;
  VisualScene scene;
  std::vector<DataStructureCandidate> candidates;
};

// Plans -> scenes and candidate lists for every step of a pipeline result.
struct TracePipelineResult;
std::vector<PrebakedStep> prebake_steps(const TracePipelineResult& res);

struct PendingLoadResult {
  ExecutionTrace trace;
  std::string    sourcePath;
  std::string    lspStatus;
  std::string    dapStatus;
  std::vector<PrebakedStep> prebakedSteps;
};

struct SceneCache {
  uint64_t    traceGen   = 0;
  size_t      stepIdx    = SIZE_MAX;
  std::string targetVar;
  DensityMode density    = DensityMode::COMFORTABLE;
  std::string hoveredKey;
  std::string selectedKey;

  VisualScene scene;
  BuiltLayout layout;
  bool        hasScene  = false;
  bool        hasLayout = false;
  float       lastAnimProgress = -1.0f;
};

// ─────────────────────────────────────────────────────────────────────────────
// UIOverlay
// ─────────────────────────────────────────────────────────────────────────────
class UIOverlay {
public:
  UIOverlay(SDL_Window* window, vk::Instance instance,
            vk::PhysicalDevice physicalDevice, vk::Device device,
            uint32_t queueFamily, vk::Queue queue,
            vk::RenderPass renderPass, uint32_t imageCount,
            const std::string& sourceFilePath);
  ~UIOverlay();

  void attachPlatform(VulkanContext* vkCtx, SceneRenderer* renderer) {
    m_vkCtx = vkCtx;
    m_renderer = renderer;
  }
  // The render-plan model every run uses; runs are refused without one.
  void setPlanModel(const PlanModel* model) { m_model = model; }

  void newFrame();
  void renderUI(ExecutionTrace& trace, UIPlaybackState& state);
  void drawFrame(vk::CommandBuffer cmd);
  bool handleEscape();

  // Thread-safe status & trace submission (Explorer async loader & Arena)
  // Explorer background-load flag (shared by the async loader and the UI).
  bool tryBeginExplorerLoad() { return !m_explorerLoading.exchange(true); }
  void endExplorerLoad() { m_explorerLoading.store(false); }
  bool isExplorerLoading() const { return m_explorerLoading.load(); }
  void setLoadStatus(const std::string& lspStat, const std::string& dapStat);
  void submitPendingTrace(ExecutionTrace trace, const std::string& sourcePath,
                          const std::string& lspStat,
                          const std::string& dapStat,
                          std::vector<PrebakedStep> prebakedSteps = {});

  bool hasPendingTrace() const { return m_pendingTraceReady.load(); }
  PendingLoadResult takePendingLoad();
  void applyLoadedMetadata(PendingLoadResult& loaded);
  std::string consumeRequestedFileLoad();
  std::string consumeRequestedSavePath();
  MidRunEditRequest consumeRequestedMidRunEdit();
  bool loadArenaJsonFile(const std::string& filepath);

  void toggleDensity() {
    m_density = (m_density == DensityMode::COMPACT)
                    ? DensityMode::COMFORTABLE
                    : DensityMode::COMPACT;
    applyDensityStyles();
  }

  UIMode getMode() const { return m_mode; }
  void   setMode(UIMode m) { m_mode = m; }

private:
  // ── Init helpers ──────────────────────────────────────────────────────────
  void applyModernWebTheme();
  void loadFonts(SDL_Window* window);
  void applyDensityStyles();
  void loadSourceFile(const std::string& path);
  void ensureSceneCache(const ExecutionTrace& trace, UIPlaybackState& state);
  void openFileDialog(FileDialogMode mode);
  void triggerNativeFileDialog(FileDialogMode mode);
  void refreshFileDialogEntries();
  void renderFileDialogModal();
  void renderFileDialogToolbar();
  void renderFileDialogEntries();
  void confirmFileDialogSelection(const std::string& pathStr);

  // ── Mode tab bar ─────────────────────────────────────────────────────────
  void renderModeTabBar();

  // ── Explorer sub-mode ────────────────────────────────────────────────────
  void renderExplorerUI(ExecutionTrace& trace, UIPlaybackState& state);
  void renderTopControlBar(const StepRecord& step, const ExecutionTrace& trace,
                           UIPlaybackState& state);
  void renderAnimationCanvasPane(const ExecutionTrace& trace,
                                 UIPlaybackState& state,
                                 float width, float height);
  // Pieces of the canvas pane
  void renderCanvasWelcomeCard(ImVec2 sz);
  void handleCanvasInput(ImVec2 origin, ImVec2 sz);
  void renderCanvasHudPills(ImDrawList* dl, const ExecutionTrace& trace,
                            const UIPlaybackState& state, ImVec2 origin, ImVec2 sz);
  void renderVariablesIsland(const StepRecord& activeStep, UIPlaybackState& state,
                             ImVec2 origin, ImVec2 sz);
  void renderCanvasCameraHud(ImVec2 origin, ImVec2 sz);
  void renderInspectorDrawer(const StepRecord& step, float width, float height);
  void renderBottomMediaDock(UIPlaybackState& state);
  void renderCommandPalette(const StepRecord& step, const ExecutionTrace& trace,
                            UIPlaybackState& state);
  struct CommandAction;
  std::vector<CommandAction> buildCommands(const ExecutionTrace& trace, UIPlaybackState& state);
  void closeCommandPalette();
  const std::vector<DataStructureCandidate>& candidatesForStep(const StepRecord& step,
                                                               const ExecutionTrace& trace,
                                                               size_t stepIdx);

  // ── Arena sub-mode ───────────────────────────────────────────────────────
  void renderArenaUI();
  void renderArenaEditorPane(float width, float height);
  void renderArenaInputPane(float width, float height);
  void runArena();

  // ── State ────────────────────────────────────────────────────────────────
  SDL_Window*        m_window   = nullptr;
  vk::Device         m_device;
  vk::DescriptorPool m_imguiDescriptorPool;
  VulkanContext*     m_vkCtx    = nullptr;
  SceneRenderer*     m_renderer = nullptr;

  ImFont* m_monoFont      = nullptr;
  ImFont* m_monoFontSmall = nullptr;

  UIMode                   m_mode = UIMode::EXPLORER;
  std::string              m_sourcePath;
  std::vector<std::string> m_sourceLines;
  std::string              m_requestedFileLoad;
  std::string              m_requestedSavePath;
  FileDialogState          m_fileDialog;

  // Status
  std::mutex        m_statusMutex;
  std::atomic<bool> m_explorerLoading{false};
  std::string       m_lspStatus = "standby";
  std::string       m_dapStatus = "standby";

  // Explorer chrome
  bool        m_inspectorOpen      = true;
  bool        m_commandPaletteOpen = false;
  char        m_commandFilter[128] = {};
  DensityMode m_density            = DensityMode::COMFORTABLE;
  std::string m_cumulativeStdout;

  // Interactive Canvas Camera & Caching
  AnimationEngine m_animEngine;
  Camera2D        m_camera{};
  bool        m_needsFitCamera = true;
  bool        m_autoFitCamera  = true;
  bool        m_isPanning      = false;
  std::string m_hoveredNodeKey;
  std::string m_selectedNodeKey;
  uint64_t    m_traceGeneration = 1;
  SceneCache  m_cache;
  std::vector<PrebakedStep> m_prebakedSteps;
  const PlanModel* m_model = nullptr;
  std::vector<DataStructureCandidate> m_candidateScratch; // when no prebaked step exists

  // Arena state & pending trace handoff
  ArenaState                         m_arena;
  std::mutex                         m_pendingMutex;
  std::unique_ptr<PendingLoadResult> m_pendingLoad;
  std::atomic<bool>                  m_pendingTraceReady{false};

  // Variables Island mid-run editing
  std::string       m_editVarName;
  char              m_editVarBuf[128] = {};
  MidRunEditRequest m_pendingMidRunEdit;
};

#endif // UI_OVERLAY_H
