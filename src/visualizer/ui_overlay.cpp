#include "visualizer/ui_overlay.h"
#include "runtime/trace_pipeline.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"
#include "visualizer/trace_visual_adapter.h"
#include "visualizer/theme.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>

static void check_vk_result(VkResult err) {
  if (err == 0) return;
  std::cerr << "[ImGui Vulkan] Error: VkResult = " << err << "\n";
  if (err < 0) abort();
}

// Generous descriptor pool for the ImGui Vulkan backend (font atlas + user textures).
static vk::DescriptorPool create_imgui_descriptor_pool(vk::Device device) {
  std::array<vk::DescriptorPoolSize, 11> pool_sizes = {{
    {vk::DescriptorType::eSampler,                1000},
    {vk::DescriptorType::eCombinedImageSampler,   1000},
    {vk::DescriptorType::eSampledImage,           1000},
    {vk::DescriptorType::eStorageImage,           1000},
    {vk::DescriptorType::eUniformTexelBuffer,     1000},
    {vk::DescriptorType::eStorageTexelBuffer,     1000},
    {vk::DescriptorType::eUniformBuffer,          1000},
    {vk::DescriptorType::eStorageBuffer,          1000},
    {vk::DescriptorType::eUniformBufferDynamic,   1000},
    {vk::DescriptorType::eStorageBufferDynamic,   1000},
    {vk::DescriptorType::eInputAttachment,        1000},
  }};
  vk::DescriptorPoolCreateInfo pool_info(
      vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
      1000 * 11,
      static_cast<uint32_t>(pool_sizes.size()), pool_sizes.data());
  return device.createDescriptorPool(pool_info);
}

// ─────────────────────────────────────────────────────────────────────────────
// Construction / Destruction
// ─────────────────────────────────────────────────────────────────────────────
UIOverlay::UIOverlay(SDL_Window* window, vk::Instance instance,
                     vk::PhysicalDevice physicalDevice, vk::Device device,
                     uint32_t queueFamily, vk::Queue queue,
                     vk::RenderPass renderPass, uint32_t imageCount,
                     const std::string& sourceFilePath)
    : m_window(window), m_device(device), m_sourcePath(sourceFilePath) {

  if (!sourceFilePath.empty()) loadSourceFile(sourceFilePath);

  m_imguiDescriptorPool = create_imgui_descriptor_pool(device);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  applyModernWebTheme();

  loadFonts(window);

  ImGui_ImplSDL3_InitForVulkan(window);

  ImGui_ImplVulkan_InitInfo init_info = {};
  init_info.ApiVersion        = VK_API_VERSION_1_2;
  init_info.Instance          = instance;
  init_info.PhysicalDevice    = physicalDevice;
  init_info.Device            = device;
  init_info.QueueFamily       = queueFamily;
  init_info.Queue             = queue;
  init_info.DescriptorPool    = m_imguiDescriptorPool;
  init_info.PipelineInfoMain.RenderPass  = renderPass;
  init_info.PipelineInfoMain.Subpass     = 0;
  init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
  init_info.MinImageCount     = imageCount;
  init_info.ImageCount        = imageCount;
  init_info.CheckVkResultFn   = check_vk_result;
  ImGui_ImplVulkan_Init(&init_info);
}

// UI + monospace fonts from common system paths, scaled for the display DPI.
void UIOverlay::loadFonts(SDL_Window* window) {
  ImGuiIO& io = ImGui::GetIO();
  float scale = window ? SDL_GetWindowDisplayScale(window) : 1.0f;
  float dpi = std::max(scale, 1.0f);

  ImFontConfig fc;
  fc.OversampleH = 3; fc.OversampleV = 2; fc.PixelSnapH = true;

  const char* uiFonts[] = {
      "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
  };
  ImFont* uiFont = nullptr;
  for (const char* p : uiFonts) {
    if (std::ifstream(p).good()) {
      uiFont = io.Fonts->AddFontFromFileTTF(p, std::round(13.5f * dpi), &fc);
      break;
    }
  }
  if (!uiFont) io.Fonts->AddFontDefault();

  const char* monoFonts[] = {
      "/usr/share/fonts/TTF/JetBrainsMonoNerdFont-Regular.ttf",
      "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
      "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
  };
  for (const char* p : monoFonts) {
    if (std::ifstream(p).good()) {
      m_monoFont      = io.Fonts->AddFontFromFileTTF(p, std::round(13.0f * dpi), &fc);
      m_monoFontSmall = io.Fonts->AddFontFromFileTTF(p, std::round(11.5f * dpi), &fc);
      break;
    }
  }
  if (!m_monoFont) { m_monoFont = io.Fonts->AddFontDefault(); m_monoFontSmall = m_monoFont; }

  if (dpi > 1.0f) ImGui::GetStyle().ScaleAllSizes(dpi);
}

UIOverlay::~UIOverlay() {
  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  if (m_imguiDescriptorPool) m_device.destroyDescriptorPool(m_imguiDescriptorPool);
}

// ─────────────────────────────────────────────────────────────────────────────
// Theme & Density
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::applyModernWebTheme() {
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding    = 0.0f;
  style.ChildRounding     = 4.0f;
  style.FrameRounding     = 4.0f;
  style.PopupRounding     = 4.0f;
  style.TabRounding       = 4.0f;
  style.ScrollbarRounding = 4.0f;
  style.GrabRounding      = 3.0f;
  style.WindowBorderSize  = 1.0f;
  style.ChildBorderSize   = 1.0f;
  style.FrameBorderSize   = 1.0f;

  applyDensityStyles();

  ImVec4* c = style.Colors;
  c[ImGuiCol_WindowBg]             = ImVec4(0.118f, 0.118f, 0.125f, 1.00f);
  c[ImGuiCol_ChildBg]              = ImVec4(0.140f, 0.145f, 0.160f, 1.00f);
  c[ImGuiCol_PopupBg]              = ImVec4(0.160f, 0.170f, 0.190f, 0.98f);
  c[ImGuiCol_Text]                 = ImVec4(0.860f, 0.880f, 0.910f, 1.00f);
  c[ImGuiCol_TextDisabled]         = ImVec4(0.540f, 0.575f, 0.630f, 1.00f);
  c[ImGuiCol_Border]               = ImVec4(0.240f, 0.265f, 0.310f, 1.00f);
  c[ImGuiCol_BorderShadow]         = ImVec4(0.000f, 0.000f, 0.000f, 0.00f);
  c[ImGuiCol_FrameBg]              = ImVec4(0.180f, 0.192f, 0.220f, 1.00f);
  c[ImGuiCol_FrameBgHovered]       = ImVec4(0.235f, 0.255f, 0.295f, 1.00f);
  c[ImGuiCol_FrameBgActive]        = ImVec4(0.000f, 0.478f, 0.800f, 0.85f);
  c[ImGuiCol_TitleBg]              = ImVec4(0.140f, 0.145f, 0.160f, 1.00f);
  c[ImGuiCol_TitleBgActive]        = ImVec4(0.176f, 0.188f, 0.215f, 1.00f);
  c[ImGuiCol_MenuBarBg]            = ImVec4(0.140f, 0.145f, 0.160f, 1.00f);
  c[ImGuiCol_ScrollbarBg]          = ImVec4(0.118f, 0.122f, 0.135f, 1.00f);
  c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.260f, 0.285f, 0.335f, 1.00f);
  c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.340f, 0.375f, 0.440f, 1.00f);
  c[ImGuiCol_ScrollbarGrabActive]  = theme::Blue;
  c[ImGuiCol_CheckMark]            = theme::Blue;
  c[ImGuiCol_SliderGrab]           = theme::Blue;
  c[ImGuiCol_SliderGrabActive]     = theme::Accent;
  c[ImGuiCol_Button]               = theme::ButtonIdle;
  c[ImGuiCol_ButtonHovered]        = ImVec4(0.250f, 0.275f, 0.325f, 1.00f);
  c[ImGuiCol_ButtonActive]         = theme::Blue;
  c[ImGuiCol_Header]               = ImVec4(0.195f, 0.215f, 0.255f, 1.00f);
  c[ImGuiCol_HeaderHovered]        = ImVec4(0.245f, 0.275f, 0.330f, 1.00f);
  c[ImGuiCol_HeaderActive]         = ImVec4(0.110f, 0.560f, 0.920f, 0.80f);
  c[ImGuiCol_Separator]            = ImVec4(0.240f, 0.265f, 0.310f, 1.00f);
  c[ImGuiCol_Tab]                  = ImVec4(0.145f, 0.155f, 0.175f, 1.00f);
  c[ImGuiCol_TabHovered]           = ImVec4(0.210f, 0.235f, 0.280f, 1.00f);
  c[ImGuiCol_TabActive]            = ImVec4(0.110f, 0.560f, 0.920f, 0.90f);
  c[ImGuiCol_TabUnfocused]         = ImVec4(0.140f, 0.145f, 0.160f, 1.00f);
  c[ImGuiCol_TabUnfocusedActive]   = ImVec4(0.180f, 0.195f, 0.225f, 1.00f);
}

void UIOverlay::applyDensityStyles() {
  ImGuiStyle& style = ImGui::GetStyle();
  if (m_density == DensityMode::COMPACT) {
    style.WindowPadding    = ImVec2(6.0f, 6.0f);
    style.FramePadding     = ImVec2(5.0f, 3.0f);
    style.ItemSpacing      = ImVec2(5.0f, 3.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 3.0f);
  } else {
    style.WindowPadding    = ImVec2(8.0f, 8.0f);
    style.FramePadding     = ImVec2(7.0f, 4.0f);
    style.ItemSpacing      = ImVec2(7.0f, 5.0f);
    style.ItemInnerSpacing = ImVec2(5.0f, 4.0f);
  }
}

void UIOverlay::loadSourceFile(const std::string& path) {
  m_sourceLines.clear();
  std::ifstream file(path);
  if (!file.is_open()) {
    m_sourceLines.push_back("// (source not found: " + path + ")");
    return;
  }
  std::string line;
  while (std::getline(file, line)) m_sourceLines.push_back(line);
}

void UIOverlay::newFrame() {
  if (!m_window) return;
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();
}

bool UIOverlay::handleEscape() {
  if (m_fileDialog.open) {
    m_fileDialog.open = false;
    m_fileDialog.error_msg.clear();
    return true;
  }
  if (m_commandPaletteOpen) {
    closeCommandPalette();
    return true;
  }
  return false;
}

// ─────────────────────────────────────────────────────────────────────────────
// Async Load & Handoff
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::setLoadStatus(const std::string& lspStat, const std::string& dapStat) {
  std::lock_guard<std::mutex> lk(m_statusMutex);
  m_lspStatus = lspStat;
  m_dapStatus = dapStat;
}

std::vector<PrebakedStep> prebake_steps(const TracePipelineResult& res) {
  std::vector<PrebakedStep> out;
  out.reserve(res.trace.steps.size());
  for (size_t i = 0; i < res.trace.steps.size(); ++i) {
    PrebakedStep ps;
    if (i < res.plans.size()) ps.plan = res.plans[i];
    ps.scene = TraceVisualAdapter::buildVisualScene(res.trace.steps[i], ps.plan);
    ps.candidates = TraceVisualAdapter::discoverDataStructures(res.trace.steps[i], ps.plan, res.trace);
    out.push_back(std::move(ps));
  }
  return out;
}

void UIOverlay::submitPendingTrace(ExecutionTrace trace, const std::string& sourcePath,
                                   const std::string& lspStat,
                                   const std::string& dapStat,
                                   std::vector<PrebakedStep> prebakedSteps) {
  auto item = std::make_unique<PendingLoadResult>();
  item->trace         = std::move(trace);
  item->sourcePath    = sourcePath;
  item->lspStatus     = lspStat;
  item->dapStatus     = dapStat;
  item->prebakedSteps = std::move(prebakedSteps);

  {
    std::lock_guard<std::mutex> lk(m_pendingMutex);
    m_pendingLoad = std::move(item);
    m_pendingTraceReady.store(true);
  }
}

PendingLoadResult UIOverlay::takePendingLoad() {
  std::lock_guard<std::mutex> lk(m_pendingMutex);
  m_pendingTraceReady.store(false);
  PendingLoadResult res = std::move(*m_pendingLoad);
  m_pendingLoad.reset();
  return res;
}

void UIOverlay::applyLoadedMetadata(PendingLoadResult& loaded) {
  m_sourcePath = loaded.sourcePath;
  loadSourceFile(m_sourcePath);
  {
    std::lock_guard<std::mutex> lk(m_statusMutex);
    m_lspStatus = loaded.lspStatus;
    m_dapStatus = loaded.dapStatus;
  }
  m_traceGeneration++;
  m_prebakedSteps   = std::move(loaded.prebakedSteps);
  m_cache.hasScene  = false;
  m_cache.hasLayout = false;
  if (m_renderer) m_renderer->setSceneGeometry({}, {});
  m_hoveredNodeKey.clear();
  m_selectedNodeKey.clear();
  m_needsFitCamera = true;
}

std::string UIOverlay::consumeRequestedFileLoad() {
  std::string out = std::move(m_requestedFileLoad);
  m_requestedFileLoad.clear();
  return out;
}

std::string UIOverlay::consumeRequestedSavePath() {
  std::string out = std::move(m_requestedSavePath);
  m_requestedSavePath.clear();
  return out;
}

MidRunEditRequest UIOverlay::consumeRequestedMidRunEdit() {
  MidRunEditRequest req = std::move(m_pendingMidRunEdit);
  m_pendingMidRunEdit = MidRunEditRequest{};
  return req;
}

// ─────────────────────────────────────────────────────────────────────────────
// Scene + GPU Layout Cache (Zero redundant IPC per frame)
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::ensureSceneCache(const ExecutionTrace& trace, UIPlaybackState& state) {
  if (trace.steps.empty() || state.current_step >= trace.steps.size()) {
    if (m_cache.hasLayout) {
      m_cache = SceneCache{};
      if (m_renderer) m_renderer->setSceneGeometry({}, {});
    }
    return;
  }

  bool traceChanged = (m_cache.traceGen != m_traceGeneration);
  bool sceneDirty = !m_cache.hasScene ||
                    traceChanged ||
                    m_cache.stepIdx   != state.current_step ||
                    m_cache.targetVar != state.selected_data_structure;

  bool canUsePrebakedScene =
      state.current_step < m_prebakedSteps.size() &&
      state.selected_data_structure.empty();

  if (sceneDirty) {
    if (canUsePrebakedScene) {
      m_cache.scene = m_prebakedSteps[state.current_step].scene;
    } else {
      const StepRecord& step = trace.steps[state.current_step];
      static const RenderPlan noPlan;
      const RenderPlan& plan = state.current_step < m_prebakedSteps.size()
                                   ? m_prebakedSteps[state.current_step].plan : noPlan;
      m_cache.scene = TraceVisualAdapter::buildVisualScene(step, plan, state.selected_data_structure);
    }
    m_cache.hasScene = true;
  }

  if (traceChanged || state.skip_transition) {
    m_animEngine.resetTransitions();
    state.skip_transition = false;
  }

  bool stepTransition = sceneDirty && (m_cache.stepIdx != state.current_step) && !traceChanged;
  bool layoutDirty = sceneDirty ||
                     !m_cache.hasLayout ||
                     m_cache.density     != m_density ||
                     m_cache.hoveredKey  != m_hoveredNodeKey ||
                     m_cache.selectedKey != m_selectedNodeKey;

  if (layoutDirty) {
    m_cache.layout = m_animEngine.buildLayout(
        m_cache.scene, m_density, m_hoveredNodeKey, m_selectedNodeKey, stepTransition);
    m_cache.traceGen    = m_traceGeneration;
    m_cache.stepIdx     = state.current_step;
    m_cache.targetVar   = state.selected_data_structure;
    m_cache.density     = m_density;
    m_cache.hoveredKey  = m_hoveredNodeKey;
    m_cache.selectedKey = m_selectedNodeKey;
    m_cache.hasLayout   = true;
    m_cache.lastAnimProgress = state.animation_progress;

    if (m_renderer) {
      m_renderer->setSceneGeometry(
          m_cache.layout.nodes,
          AnimationEngine::evaluateEdges(m_cache.layout, state.animation_progress));
    }
  } else if (m_renderer &&
             std::abs(m_cache.lastAnimProgress - state.animation_progress) > 1e-4f) {
    m_cache.lastAnimProgress = state.animation_progress;
    m_renderer->updateEdges(
        AnimationEngine::evaluateEdges(m_cache.layout, state.animation_progress));
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Mode Tab Bar & Root Dispatcher
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderModeTabBar() {
  ImGui::PushStyleColor(ImGuiCol_TabActive, theme::Blue);
  if (ImGui::BeginTabBar("##CRIXModeTabs", ImGuiTabBarFlags_None)) {
    bool explorerActive = (m_mode == UIMode::EXPLORER);
    bool arenaActive    = (m_mode == UIMode::ARENA);

    ImGuiTabItemFlags explorerFlags = explorerActive ? ImGuiTabItemFlags_SetSelected : 0;
    ImGuiTabItemFlags arenaFlags    = arenaActive    ? ImGuiTabItemFlags_SetSelected : 0;

    if (ImGui::BeginTabItem("Explorer (Full Source)", nullptr, explorerFlags)) {
      m_mode = UIMode::EXPLORER;
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Arena (LeetCode Mode)", nullptr, arenaFlags)) {
      m_mode = UIMode::ARENA;
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::PopStyleColor();
}

void UIOverlay::renderUI(ExecutionTrace& trace, UIPlaybackState& state) {
  ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->Pos);
  ImGui::SetNextWindowSize(vp->Size);
  ImGuiWindowFlags rootFlags =
      ImGuiWindowFlags_NoTitleBar  | ImGuiWindowFlags_NoResize  |
      ImGuiWindowFlags_NoMove      | ImGuiWindowFlags_NoCollapse |
      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
      ImGuiWindowFlags_NoBackground;
  ImGui::Begin("CRIXRoot", nullptr, rootFlags);

  renderModeTabBar();
  ImGui::Separator();

  if (m_mode == UIMode::EXPLORER) {
    renderExplorerUI(trace, state);
  } else {
    if (m_renderer) m_renderer->setViewport(0.0f, 0.0f, 0.0f, 0.0f);
    renderArenaUI();
  }

  renderFileDialogModal();

  ImGui::End();
  ImGui::Render();
}

void UIOverlay::drawFrame(vk::CommandBuffer cmd) {
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}

