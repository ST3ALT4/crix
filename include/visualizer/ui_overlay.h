#ifndef UI_OVERLAY_H
#define UI_OVERLAY_H

#include "trace_model.h"
#include "visualizer/anim_engine.h"
#include "visualizer/trace_visual_adapter.h"
#include <vulkan/vulkan.hpp>
#include <SDL3/SDL.h>
#include <string>
#include <vector>

struct ImFont;

struct UIPlaybackState {
  size_t current_step = 0;
  size_t total_steps = 0;
  bool is_paused = true;
  float step_duration = 0.8f; // Seconds per step
  float timer = 0.0f;

  float animation_progress = 1.0f; // 0.0f to 1.0f within active step transition
  float transition_timer = 0.0f;
  float transition_duration = 0.12f; // Fast, crisp transition (< 150ms)
  bool in_transition = false;

  bool step_forward = false;
  bool step_backward = false;
  bool restart = false;
  bool scrubbed = false;
  size_t scrub_target = 0;

  // Name of the observed variable/data structure selected in drop sidebar
  std::string selected_data_structure;
};

class UIOverlay {
public:
  UIOverlay(SDL_Window *window, vk::Instance instance, vk::PhysicalDevice physicalDevice,
            vk::Device device, uint32_t queueFamily, vk::Queue queue,
            vk::RenderPass renderPass, uint32_t imageCount,
            const std::string &sourceFilePath);
  ~UIOverlay();

  void newFrame();
  void renderUI(const ExecutionTrace &trace, UIPlaybackState &state);
  void drawFrame(vk::CommandBuffer cmd);
  void onResize(uint32_t width, uint32_t height);

  void toggleDensity() {
    m_density = (m_density == DensityMode::COMPACT) ? DensityMode::COMFORTABLE : DensityMode::COMPACT;
    applyDensityStyles();
  }

  DensityMode getDensity() const { return m_density; }

private:
  void applyModernWebTheme();
  void applyDensityStyles();
  void loadSourceFile(const std::string &path);

  // Minimal top control strip
  void renderTopControlBar(const StepRecord &step, const ExecutionTrace &trace, UIPlaybackState &state);

  // Hero Animation Canvas (occupies full width or main pane)
  void renderAnimationCanvasPane(const ExecutionTrace &trace, const UIPlaybackState &state, float width, float height);

  // Optional Collapsible Inspector Drawer (Variables, Call Stack, Code Peek, Stdout)
  void renderInspectorDrawer(const StepRecord &step, float width, float height);

  // Bottom playback media player dock
  void renderBottomMediaDock(UIPlaybackState &state);

  // Command Palette modal (Ctrl+K / Ctrl+Shift+P)
  void renderCommandPalette(const StepRecord &step, const ExecutionTrace &trace, UIPlaybackState &state);

  std::string generateNarrationText(const StepRecord &step);

  SDL_Window *m_window;
  vk::Device m_device;
  vk::DescriptorPool m_imguiDescriptorPool;

  std::string m_sourcePath;
  std::vector<std::string> m_sourceLines;
  ImFont *m_uiFont = nullptr;
  ImFont *m_monoFont = nullptr;
  ImFont *m_monoFontSmall = nullptr;
  std::string m_cumulativeStdout;

  // Modular animation engine
  AnimationEngine m_animEngine;

  // Density Mode (Compact vs Comfortable)
  DensityMode m_density = DensityMode::COMFORTABLE;

  // Collapsible inspector drawer toggle state
  bool m_inspectorOpen = false;

  // Command Palette state
  bool m_commandPaletteOpen = false;
  char m_commandFilter[128] = {0};
};

#endif // UI_OVERLAY_H
