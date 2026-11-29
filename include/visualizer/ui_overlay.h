#ifndef UI_OVERLAY_H
#define UI_OVERLAY_H

#include "trace_model.h"
#include "visualizer/anim_engine.h"
#include "visualizer/trace_visual_adapter.h"
#include "runtime/harness_generator.h"
#include <vulkan/vulkan.hpp>
#include <SDL3/SDL.h>
#include <atomic>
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

// ─────────────────────────────────────────────────────────────────────────────
// Playback State (Explorer mode)
// ─────────────────────────────────────────────────────────────────────────────
struct UIPlaybackState {
  size_t current_step = 0;
  size_t total_steps  = 0;
  bool   is_paused    = true;
  float  step_duration = 0.8f;
  float  timer = 0.0f;

  float animation_progress  = 1.0f;
  float transition_timer    = 0.0f;
  float transition_duration = 0.12f;
  bool  in_transition       = false;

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
  char func_name[128]        = "twoSum";
  char return_type[64]       = "void";
  char testcase_path[512]    = {};
  int  language_idx          = 0;         // 0=C,1=C++,2=Python,3=Rust,4=Go
  std::vector<ArenaInputRow> inputs;
  std::string status_msg     = "Ready — paste your function and fill in test inputs.";
  bool has_trace   = false;
  bool running     = false;
  bool back_to_arena = false; // set to switch back from playback to input panel
};

// ─────────────────────────────────────────────────────────────────────────────
// UIOverlay
// ─────────────────────────────────────────────────────────────────────────────
class UIOverlay {
  friend class VisualizerApp;
public:
  UIOverlay(SDL_Window* window, vk::Instance instance,
            vk::PhysicalDevice physicalDevice, vk::Device device,
            uint32_t queueFamily, vk::Queue queue,
            vk::RenderPass renderPass, uint32_t imageCount,
            const std::string& sourceFilePath,
            bool startInArena = false);
  ~UIOverlay();

  void newFrame();
  void renderUI(ExecutionTrace& trace, UIPlaybackState& state);
  void drawFrame(vk::CommandBuffer cmd);
  void onResize(uint32_t width, uint32_t height);

  // Called by VisualizerApp each frame to pick up a pending trace from Arena
  bool hasPendingTrace() const { return m_pendingTraceReady.load(); }
  ExecutionTrace takePendingTrace();

  void toggleDensity() {
    m_density = (m_density == DensityMode::COMPACT)
                    ? DensityMode::COMFORTABLE
                    : DensityMode::COMPACT;
    applyDensityStyles();
  }
  DensityMode getDensity() const { return m_density; }

  UIMode getMode() const { return m_mode; }
  void   setMode(UIMode m) { m_mode = m; }

private:
  // ── Init helpers ──────────────────────────────────────────────────────────
  void applyModernWebTheme();
  void applyDensityStyles();
  void loadSourceFile(const std::string& path);

  // ── Mode tab bar ─────────────────────────────────────────────────────────
  void renderModeTabBar(UIPlaybackState& state);

  // ── Explorer sub-mode ────────────────────────────────────────────────────
  void renderExplorerUI(ExecutionTrace& trace, UIPlaybackState& state);
  void renderTopControlBar(const StepRecord& step, const ExecutionTrace& trace,
                           UIPlaybackState& state);
  void renderAnimationCanvasPane(const ExecutionTrace& trace,
                                 const UIPlaybackState& state,
                                 float width, float height);
  void renderInspectorDrawer(const StepRecord& step, float width, float height);
  void renderBottomMediaDock(UIPlaybackState& state);
  void renderCommandPalette(const StepRecord& step, const ExecutionTrace& trace,
                            UIPlaybackState& state);
  void renderStatusBar(const std::string& complexity, const std::string& topology);

  // ── Arena sub-mode ───────────────────────────────────────────────────────
  void renderArenaUI(UIPlaybackState& state);
  void renderArenaEditorPane(float width, float height);
  void renderArenaInputPane(float width, float height, UIPlaybackState& state);
  void runArena(); // launches background thread

  // ── Narration ────────────────────────────────────────────────────────────
  std::string generateNarrationText(const StepRecord& step);

  // ── State ────────────────────────────────────────────────────────────────
  SDL_Window*  m_window;
  vk::Device   m_device;
  vk::DescriptorPool m_imguiDescriptorPool;

  std::string              m_sourcePath;
  std::vector<std::string> m_sourceLines;
  ImFont* m_uiFont       = nullptr;
  ImFont* m_monoFont     = nullptr;
  ImFont* m_monoFontSmall = nullptr;

  std::string m_cumulativeStdout;

  AnimationEngine m_animEngine;
  DensityMode     m_density     = DensityMode::COMFORTABLE;
  UIMode          m_mode        = UIMode::EXPLORER;
  bool            m_inspectorOpen    = false;
  int             m_inspectorTabIdx  = 0;   // 0=Code,1=Vars,2=Stack,3=Stdout
  bool            m_commandPaletteOpen = false;
  char            m_commandFilter[128] = {0};

  // LSP/DAP status strings shown in status bar
  std::string m_lspStatus  = "inactive";
  std::string m_dapStatus  = "idle";
  bool        m_lspActive  = false;

  // Arena state
  ArenaState m_arena;

  // Thread-safe pending trace handoff (Arena → Explorer)
  std::shared_ptr<ExecutionTrace> m_pendingTrace;
  std::atomic<bool>               m_pendingTraceReady{false};
  std::mutex                      m_pendingTraceMutex;
};

#endif // UI_OVERLAY_H
