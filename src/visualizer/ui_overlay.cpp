#include "visualizer/ui_overlay.h"
#include "visualizer/imgui/imgui_impl_sdl3.h"
#include "visualizer/imgui/imgui_impl_vulkan.h"
#include "visualizer/trace_visual_adapter.h"
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <unordered_set>

static void check_vk_result(VkResult err) {
  if (err == 0) return;
  std::cerr << "[ImGui Vulkan] Error: VkResult = " << err << "\n";
  if (err < 0) abort();
}

// ─────────────────────────────────────────────────────────────────────────────
// Construction / Destruction
// ─────────────────────────────────────────────────────────────────────────────
UIOverlay::UIOverlay(SDL_Window* window, vk::Instance instance,
                     vk::PhysicalDevice physicalDevice, vk::Device device,
                     uint32_t queueFamily, vk::Queue queue,
                     vk::RenderPass renderPass, uint32_t imageCount,
                     const std::string& sourceFilePath,
                     bool startInArena)
    : m_window(window), m_device(device), m_sourcePath(sourceFilePath) {

  m_mode = startInArena ? UIMode::ARENA : UIMode::EXPLORER;
  if (!sourceFilePath.empty()) loadSourceFile(sourceFilePath);

  // If arena + file given, pre-fill the editor with its contents
  if (startInArena && !sourceFilePath.empty()) {
    std::ifstream f(sourceFilePath);
    if (f) {
      std::ostringstream ss;
      ss << f.rdbuf();
      std::string content = ss.str();
      size_t len = std::min(content.size(), sizeof(m_arena.code_buf) - 1);
      content.copy(m_arena.code_buf, len);
      m_arena.code_buf[len] = '\0';
    }
  }

  // Descriptor pool for ImGui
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
  m_imguiDescriptorPool = device.createDescriptorPool(pool_info);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  applyModernWebTheme();

  // Fonts
  {
    float scale = window ? SDL_GetWindowDisplayScale(window) : 1.0f;
    float dpi = std::max(scale, 1.0f);

    ImFontConfig fc;
    fc.OversampleH = 3; fc.OversampleV = 2; fc.PixelSnapH = true;

    const char* uiFonts[] = {
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    };
    for (const char* p : uiFonts) {
      if (std::ifstream(p).good()) {
        m_uiFont = io.Fonts->AddFontFromFileTTF(p, std::round(13.0f * dpi), &fc);
        break;
      }
    }
    if (!m_uiFont) m_uiFont = io.Fonts->AddFontDefault();

    const char* monoFonts[] = {
        "/usr/share/fonts/TTF/JetBrainsMonoNerdFont-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    };
    for (const char* p : monoFonts) {
      if (std::ifstream(p).good()) {
        m_monoFont      = io.Fonts->AddFontFromFileTTF(p, std::round(13.0f * dpi), &fc);
        m_monoFontSmall = io.Fonts->AddFontFromFileTTF(p, std::round(11.0f * dpi), &fc);
        break;
      }
    }
    if (!m_monoFont) { m_monoFont = io.Fonts->AddFontDefault(); m_monoFontSmall = m_monoFont; }

    if (dpi > 1.0f) ImGui::GetStyle().ScaleAllSizes(dpi);
  }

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

UIOverlay::~UIOverlay() {
  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  if (m_imguiDescriptorPool) m_device.destroyDescriptorPool(m_imguiDescriptorPool);
}

// ─────────────────────────────────────────────────────────────────────────────
// Theme
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::applyModernWebTheme() {
  ImGuiStyle& style = ImGui::GetStyle();
  style.WindowRounding  = 0.0f;
  style.ChildRounding   = 2.0f;
  style.FrameRounding   = 2.0f;
  style.PopupRounding   = 2.0f;
  style.TabRounding     = 2.0f;
  style.WindowBorderSize = 1.0f;
  style.ChildBorderSize  = 1.0f;
  style.FrameBorderSize  = 1.0f;

  applyDensityStyles();

  ImVec4* c = style.Colors;
  c[ImGuiCol_WindowBg]             = ImVec4(0.118f, 0.118f, 0.118f, 1.00f);
  c[ImGuiCol_ChildBg]              = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  c[ImGuiCol_PopupBg]              = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  c[ImGuiCol_Text]                 = ImVec4(0.800f, 0.800f, 0.800f, 1.00f);
  c[ImGuiCol_TextDisabled]         = ImVec4(0.588f, 0.588f, 0.588f, 1.00f);
  c[ImGuiCol_Border]               = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  c[ImGuiCol_BorderShadow]         = ImVec4(0.000f, 0.000f, 0.000f, 0.00f);
  c[ImGuiCol_FrameBg]              = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  c[ImGuiCol_FrameBgHovered]       = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  c[ImGuiCol_FrameBgActive]        = ImVec4(0.000f, 0.478f, 0.800f, 0.80f);
  c[ImGuiCol_TitleBg]              = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  c[ImGuiCol_TitleBgActive]        = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  c[ImGuiCol_MenuBarBg]            = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  c[ImGuiCol_ScrollbarBg]          = ImVec4(0.118f, 0.118f, 0.118f, 1.00f);
  c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.320f, 0.320f, 0.340f, 1.00f);
  c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);
  c[ImGuiCol_CheckMark]            = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);
  c[ImGuiCol_SliderGrab]           = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);
  c[ImGuiCol_SliderGrabActive]     = ImVec4(0.337f, 0.612f, 0.839f, 1.00f);
  c[ImGuiCol_Button]               = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  c[ImGuiCol_ButtonHovered]        = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  c[ImGuiCol_ButtonActive]         = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);
  c[ImGuiCol_Header]               = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  c[ImGuiCol_HeaderHovered]        = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  c[ImGuiCol_HeaderActive]         = ImVec4(0.000f, 0.478f, 0.800f, 0.80f);
  c[ImGuiCol_Separator]            = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  c[ImGuiCol_Tab]                  = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  c[ImGuiCol_TabHovered]           = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  c[ImGuiCol_TabActive]            = ImVec4(0.118f, 0.118f, 0.118f, 1.00f);
  c[ImGuiCol_TabUnfocused]         = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  c[ImGuiCol_TabUnfocusedActive]   = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
}

void UIOverlay::applyDensityStyles() {
  ImGuiStyle& style = ImGui::GetStyle();
  if (m_density == DensityMode::COMPACT) {
    style.WindowPadding    = ImVec2(6.0f, 6.0f);
    style.FramePadding     = ImVec2(4.0f, 2.0f);
    style.ItemSpacing      = ImVec2(4.0f, 3.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 3.0f);
  } else {
    style.WindowPadding    = ImVec2(8.0f, 8.0f);
    style.FramePadding     = ImVec2(6.0f, 4.0f);
    style.ItemSpacing      = ImVec2(6.0f, 4.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 4.0f);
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

// ─────────────────────────────────────────────────────────────────────────────
// Narration
// ─────────────────────────────────────────────────────────────────────────────
std::string UIOverlay::generateNarrationText(const StepRecord& step) {
  if (!step.delta.array_mutations.empty()) {
    std::string text;
    for (size_t i = 0; i < step.delta.array_mutations.size(); ++i) {
      const auto& m = step.delta.array_mutations[i];
      if (i > 0) text += "  |  ";
      text += m.variable_name + "[" + std::to_string(m.index) + "]: "
              + m.prev_value + " → " + m.curr_value;
    }
    return "Mutation: " + text;
  }
  if (!step.delta.modified_vars.empty()) {
    std::string s;
    size_t shown = std::min(step.delta.modified_vars.size(), (size_t)3);
    for (size_t i = 0; i < shown; ++i) {
      if (i > 0) s += ", ";
      const auto& vn = step.delta.modified_vars[i];
      s += vn;
      for (const auto& v : step.variables)
        if (v.first == vn) { s += "=" + v.second.to_string(); break; }
    }
    if (step.delta.modified_vars.size() > 3)
      s += " (+" + std::to_string(step.delta.modified_vars.size() - 3) + " more)";
    return "Updated: " + s;
  }
  if (step.call_stack.size() > 1)
    return "In " + step.function_name + "() [depth=" +
           std::to_string(step.call_stack.size()) + "]";
  return "Line " + std::to_string(step.line) + " in " + step.function_name + "()";
}

// ─────────────────────────────────────────────────────────────────────────────
// Pending Trace (Arena → Explorer handoff)
// ─────────────────────────────────────────────────────────────────────────────
ExecutionTrace UIOverlay::takePendingTrace() {
  std::lock_guard<std::mutex> lk(m_pendingTraceMutex);
  m_pendingTraceReady.store(false);
  ExecutionTrace t = std::move(*m_pendingTrace);
  m_pendingTrace.reset();
  return t;
}

// ─────────────────────────────────────────────────────────────────────────────
// Mode Tab Bar
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderModeTabBar(UIPlaybackState& state) {
  (void)state;
  ImGui::PushStyleColor(ImGuiCol_TabActive, ImVec4(0.000f, 0.478f, 0.800f, 1.0f));
  if (ImGui::BeginTabBar("##CRIXModeTabs", ImGuiTabBarFlags_None)) {
    bool explorerActive = (m_mode == UIMode::EXPLORER);
    bool arenaActive    = (m_mode == UIMode::ARENA);

    ImGuiTabItemFlags explorerFlags = explorerActive ? ImGuiTabItemFlags_SetSelected : 0;
    ImGuiTabItemFlags arenaFlags    = arenaActive    ? ImGuiTabItemFlags_SetSelected : 0;

    if (ImGui::BeginTabItem("Explorer", nullptr, explorerFlags)) {
      m_mode = UIMode::EXPLORER;
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Arena", nullptr, arenaFlags)) {
      m_mode = UIMode::ARENA;
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::PopStyleColor();
}

// ─────────────────────────────────────────────────────────────────────────────
// C Syntax tokenizer for code peek
// ─────────────────────────────────────────────────────────────────────────────
struct CCodeToken { std::string text; ImVec4 color; };

static std::vector<CCodeToken> tokenizeCLine(const std::string& line) {
  std::vector<CCodeToken> tokens;
  size_t i = 0, n = line.size();
  const ImVec4 colKw(0.773f,0.525f,0.753f,1.0f);
  const ImVec4 colTy(0.306f,0.788f,0.690f,1.0f);
  const ImVec4 colStr(0.808f,0.569f,0.471f,1.0f);
  const ImVec4 colCmt(0.416f,0.600f,0.333f,1.0f);
  const ImVec4 colNum(0.710f,0.808f,0.659f,1.0f);
  const ImVec4 colDef(0.800f,0.800f,0.800f,1.0f);
  static const std::unordered_set<std::string> kws = {
    "if","else","for","while","do","return","switch","case","break","continue",
    "typedef","struct","enum","sizeof","const","static","void","class","public",
    "private","protected","new","delete","namespace","template","auto","fn","let",
    "mut","impl","use","pub","func","package","import","def","self","lambda","yield"
  };
  static const std::unordered_set<std::string> types = {
    "int","char","float","double","size_t","uint32_t","int64_t","bool","string",
    "vector","map","unordered_map","Node","TreeNode","ListNode","Solution","i32",
    "i64","usize","str","String","Vec"
  };
  while (i < n) {
    if (i+1 < n && line[i]=='/' && line[i+1]=='/') {
      tokens.push_back({line.substr(i), colCmt}); break;
    }
    if (line[i]=='"' || line[i]=='\'') {
      char q = line[i]; size_t s=i++;
      while (i<n && line[i]!=q) { if (line[i]=='\\' && i+1<n) i++; i++; }
      if (i<n) i++;
      tokens.push_back({line.substr(s,i-s), colStr}); continue;
    }
    if (std::isdigit((unsigned char)line[i])) {
      size_t s=i++;
      while (i<n && (std::isalnum((unsigned char)line[i])||line[i]=='.')) i++;
      tokens.push_back({line.substr(s,i-s), colNum}); continue;
    }
    if (std::isalpha((unsigned char)line[i]) || line[i]=='_') {
      size_t s=i++;
      while (i<n && (std::isalnum((unsigned char)line[i])||line[i]=='_')) i++;
      std::string w = line.substr(s,i-s);
      if (kws.count(w))   tokens.push_back({w, colKw});
      else if (types.count(w)) tokens.push_back({w, colTy});
      else tokens.push_back({w, colDef});
      continue;
    }
    size_t s=i++;
    while (i<n && !std::isalnum((unsigned char)line[i]) && line[i]!='_'
           && line[i]!='"' && line[i]!='\''
           && !(i+1<n && line[i]=='/' && line[i+1]=='/')) i++;
    tokens.push_back({line.substr(s,i-s), colDef});
  }
  return tokens;
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Top Control Bar
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderTopControlBar(const StepRecord& step, const ExecutionTrace& trace,
                                    UIPlaybackState& state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float barH = isCompact ? 32.0f : 38.0f;
  ImGui::BeginChild("TopControlBar", ImVec2(0, barH), true,
                     ImGuiWindowFlags_NoScrollbar);

  // Brand badge
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.478f, 0.8f, 1.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
  ImGui::Button("CRIX");
  ImGui::PopStyleVar(); ImGui::PopStyleColor();
  ImGui::SameLine();

  // File + function
  std::string fileName = m_sourcePath;
  size_t sl = fileName.find_last_of("/\\");
  if (sl != std::string::npos) fileName = fileName.substr(sl+1);

  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::Text("%s", fileName.c_str());
  ImGui::SameLine(); ImGui::TextDisabled(":");  ImGui::SameLine();
  ImGui::TextColored(ImVec4(0.337f,0.612f,0.839f,1.0f), "%s()", step.function_name.c_str());
  ImGui::SameLine(); ImGui::TextDisabled("Ln %d", step.line);
  if (m_monoFont) ImGui::PopFont();

  ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();

  // Data structure selector
  auto candidates = TraceVisualAdapter::discoverDataStructures(step, trace);
  std::vector<std::pair<std::string,std::string>> opts;
  opts.push_back({"", "Auto / Active Scope"});
  opts.push_back({"call_stack", "[Stack] Call Stack"});
  for (const auto& c : candidates) {
    std::string tag = (c.kind==VisualNodeKind::ARRAY_CELL)   ? "[Arr] "  :
                      (c.kind==VisualNodeKind::STRUCT_RECORD) ? "[Str] "  :
                      (c.kind==VisualNodeKind::POINTER_LINK)  ? "[Ptr] "  : "[Var] ";
    opts.push_back({c.name, tag + c.name + " (" + c.type + ")"});
  }
  std::string curLabel = "Auto / Active Scope";
  for (const auto& o : opts)
    if (o.first == state.selected_data_structure) { curLabel = o.second; break; }

  ImGui::SetNextItemWidth(isCompact ? 170.0f : 200.0f);
  if (ImGui::BeginCombo("##DSTarget", curLabel.c_str(), ImGuiComboFlags_HeightRegular)) {
    for (const auto& o : opts) {
      bool sel = (o.first == state.selected_data_structure);
      if (ImGui::Selectable(o.second.c_str(), sel))
        state.selected_data_structure = o.first;
      if (sel) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }

  ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();

  // Narration
  std::string narration = generateNarrationText(step);
  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.8f,0.8f,0.8f,1.0f), "%s", narration.c_str());
  if (m_monoFont) ImGui::PopFont();

  // Right side controls
  float rightW = isCompact ? 390.0f : 460.0f;
  float rightX = ImGui::GetWindowWidth() - rightW;
  if (rightX > 620.0f) ImGui::SameLine(rightX);
  else ImGui::SameLine();

  // Command palette
  if (ImGui::SmallButton("⌘ [Ctrl+K]")) m_commandPaletteOpen = true;
  ImGui::SameLine();

  // Density
  const char* densityLbl = (m_density==DensityMode::COMPACT) ? "Compact" : "Comfy";
  if (ImGui::SmallButton(densityLbl)) toggleDensity();
  ImGui::SameLine();

  // Step counter
  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.8f,0.8f,0.8f,1.0f), "%zu/%zu",
      state.total_steps>0 ? state.current_step+1 : 0, state.total_steps);
  if (m_monoFont) ImGui::PopFont();
  ImGui::SameLine();

  // Play/Pause status
  if (state.is_paused)
    ImGui::TextColored(ImVec4(0.8f,0.65f,0.0f,1.0f), "⏸ PAUSED");
  else
    ImGui::TextColored(ImVec4(0.31f,0.79f,0.69f,1.0f), "▶ RUNNING");
  ImGui::SameLine();

  // LSP badge
  if (m_lspActive)
    ImGui::TextColored(ImVec4(0.31f,0.79f,0.69f,1.0f), "⬤ LSP");
  else
    ImGui::TextDisabled("○ LSP");
  ImGui::SameLine();

  // Inspector toggle
  if (m_inspectorOpen)
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f,0.478f,0.8f,0.8f));
  else
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.176f,0.176f,0.188f,1.0f));
  if (ImGui::Button(m_inspectorOpen ? "Inspector ▾ [I]" : "Inspector ▸ [I]",
                    ImVec2(isCompact?95:110, isCompact?22:24)))
    m_inspectorOpen = !m_inspectorOpen;
  ImGui::PopStyleColor();

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Animation Canvas Pane
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderAnimationCanvasPane(const ExecutionTrace& trace,
                                          const UIPlaybackState& state,
                                          float width, float height) {
  ImGui::BeginChild("PaneAnimationCanvas", ImVec2(width, height), true);

  if (trace.steps.empty() || state.current_step >= trace.steps.size()) {
    ImGui::Spacing();
    ImGui::TextDisabled("  No trace loaded.");
    ImGui::TextDisabled("  Open a file in Explorer mode or run from Arena to begin.");
    ImGui::EndChild(); return;
  }

  const StepRecord& step = trace.steps[state.current_step];
  VisualScene scene = TraceVisualAdapter::buildVisualScene(
      step, trace, state.selected_data_structure, state.animation_progress);

  ImVec2 origin = ImGui::GetCursorScreenPos();
  ImVec2 sz     = ImGui::GetContentRegionAvail();
  ImDrawList* dl = ImGui::GetWindowDrawList();

  m_animEngine.renderScene(dl, scene, origin, sz, state.animation_progress, m_density);
  ImGui::Dummy(sz);

  // Big-O badge
  if (!scene.complexity_hint.empty()) {
    std::string badge = "⏱ " + scene.complexity_hint;
    ImVec2 tsz = ImGui::CalcTextSize(badge.c_str());
    float ph=8.f, pv=4.f;
    float bx = origin.x + sz.x - tsz.x - ph*2 - 12.f;
    float by = origin.y + 12.f;
    dl->AddRectFilled({bx,by},{bx+tsz.x+ph*2,by+tsz.y+pv*2},
                      IM_COL32(45,45,48,240), 2.f);
    dl->AddRect({bx,by},{bx+tsz.x+ph*2,by+tsz.y+pv*2},
                IM_COL32(62,62,66,255), 2.f, 0, 1.f);
    dl->AddText({bx+ph,by+pv}, IM_COL32(204,167,0,255), badge.c_str());
  }

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Tabbed Inspector Drawer
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderInspectorDrawer(const StepRecord& step, float width, float height) {
  ImGui::BeginChild("InspectorDrawer", ImVec2(width, height), true);

  // Header row
  ImGui::Text("INSPECTOR");
  ImGui::SameLine(ImGui::GetContentRegionAvail().x - 20.f);
  if (ImGui::SmallButton("x")) m_inspectorOpen = false;
  ImGui::Separator();

  // Tab bar: Code | Vars | Stack | Stdout
  if (ImGui::BeginTabBar("##InspectorTabs")) {

    // ── Code Peek ──────────────────────────────────────────────────────
    if (ImGui::BeginTabItem("Code")) {
      ImFont* cf = (m_density==DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
      if (cf) ImGui::PushFont(cf);
      int start = std::max(1, step.line-4);
      int end   = std::min((int)m_sourceLines.size(), step.line+4);
      for (int l = start; l <= end; ++l) {
        bool active = (l == step.line);
        if (active) {
          ImVec2 pmin = ImGui::GetCursorScreenPos();
          ImVec2 pmax = {pmin.x + ImGui::GetContentRegionAvail().x,
                         pmin.y + ImGui::GetTextLineHeightWithSpacing()};
          ImGui::GetWindowDrawList()->AddRectFilled(pmin, pmax, IM_COL32(45,45,48,255));
          ImGui::GetWindowDrawList()->AddRectFilled(pmin, {pmin.x+2,pmax.y}, IM_COL32(0,122,204,255));
          ImGui::TextColored(ImVec4(0.337f,0.612f,0.839f,1.0f), "%3d ▶ ", l);
        } else {
          ImGui::TextDisabled("%3d │ ", l);
        }
        if (l-1 < (int)m_sourceLines.size()) {
          auto toks = tokenizeCLine(m_sourceLines[l-1]);
          for (const auto& t : toks) { ImGui::SameLine(0,0); ImGui::TextColored(t.color,"%s",t.text.c_str()); }
        }
      }
      if (cf) ImGui::PopFont();
      ImGui::EndTabItem();
    }

    // ── Variables ──────────────────────────────────────────────────────
    if (ImGui::BeginTabItem("Vars")) {
      ImFont* vf = (m_density==DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
      if (vf) ImGui::PushFont(vf);
      std::unordered_set<std::string> mutSet(
          step.delta.modified_vars.begin(), step.delta.modified_vars.end());
      if (step.variables.empty()) {
        ImGui::TextDisabled("  (no variables in scope)");
      } else {
        for (const auto& v : step.variables) {
          bool mut = mutSet.count(v.first) > 0;
          std::string kstr =
              v.second.kind==ValueKind::ARRAY   ? "[arr]"    :
              v.second.kind==ValueKind::POINTER  ? "[ptr]"    :
              v.second.kind==ValueKind::STRUCT   ? "[struct]" : "[var]";
          if (mut) {
            ImGui::TextColored(ImVec4(0.957f,0.278f,0.278f,1.0f),
                               "  * %s %s:", kstr.c_str(), v.first.c_str());
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.957f,0.278f,0.278f,1.0f),
                               "%s [MUT]", v.second.to_string().c_str());
          } else {
            ImGui::TextDisabled("    %s %s:", kstr.c_str(), v.first.c_str());
            ImGui::SameLine();
            ImGui::Text("%s", v.second.to_string().c_str());
          }
        }
      }
      if (vf) ImGui::PopFont();
      ImGui::EndTabItem();
    }

    // ── Call Stack ─────────────────────────────────────────────────────
    if (ImGui::BeginTabItem("Stack")) {
      ImFont* sf = (m_density==DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
      if (sf) ImGui::PushFont(sf);
      if (step.call_stack.empty()) {
        ImGui::TextDisabled("  (no active stack frames)");
      } else {
        for (size_t i = 0; i < step.call_stack.size(); ++i) {
          const auto& fr = step.call_stack[i];
          if (i==0)
            ImGui::TextColored(ImVec4(0.337f,0.612f,0.839f,1.0f),
                               "  ▶ [%zu] %s()", i, fr.name.c_str());
          else
            ImGui::TextDisabled("    [%zu] %s()", i, fr.name.c_str());
          std::string loc = "       " + (fr.file.empty() ? step.file : fr.file)
                            + ":" + std::to_string(fr.line);
          ImGui::TextDisabled("%s", loc.c_str());
        }
      }
      if (sf) ImGui::PopFont();
      ImGui::EndTabItem();
    }

    // ── Stdout ─────────────────────────────────────────────────────────
    if (ImGui::BeginTabItem("Stdout")) {
      if (m_cumulativeStdout.empty()) {
        ImGui::TextDisabled("  (no stdout output)");
      } else {
        ImFont* of = (m_density==DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
        if (of) ImGui::PushFont(of);
        ImGui::TextUnformatted(m_cumulativeStdout.c_str());
        if (of) ImGui::PopFont();
      }
      ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
  }
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Bottom Playback Media Dock
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderBottomMediaDock(UIPlaybackState& state) {
  const bool isCompact = (m_density==DensityMode::COMPACT);
  const float dockH = isCompact ? 34.0f : 42.0f;
  ImGui::BeginChild("BottomMediaDock", ImVec2(0, dockH), true,
                     ImGuiWindowFlags_NoScrollbar);

  float btnH = isCompact ? 22.0f : 26.0f;

  if (ImGui::Button("⏮ [R]", ImVec2(52,btnH))) state.restart = true;
  ImGui::SameLine();
  if (ImGui::Button("◀ [J]", ImVec2(52,btnH))) state.step_backward = true;
  ImGui::SameLine();

  const char* ppLabel = state.is_paused ? "▶ [Space] Play" : "⏸ [Space] Pause";
  ImGui::PushStyleColor(ImGuiCol_Button,
      !state.is_paused ? ImVec4(0.0f,0.478f,0.8f,0.8f)
                       : ImVec4(0.176f,0.176f,0.188f,1.0f));
  if (ImGui::Button(ppLabel, ImVec2(isCompact?115:130,btnH)))
    state.is_paused = !state.is_paused;
  ImGui::PopStyleColor();
  ImGui::SameLine();

  if (ImGui::Button("Step ▶ [L]", ImVec2(isCompact?72:82,btnH))) state.step_forward = true;
  ImGui::SameLine();

  ImGui::TextDisabled("Speed:");
  ImGui::SameLine();
  const float speeds[]      = {1.5f, 0.8f, 0.35f, 0.1f};
  const char* speedLabels[] = {"0.5x","1.0x","2.0x","5.0x"};
  for (int s = 0; s < 4; ++s) {
    bool cur = std::abs(state.step_duration - speeds[s]) < 0.01f;
    ImGui::PushStyleColor(ImGuiCol_Button,
        cur ? ImVec4(0.0f,0.478f,0.8f,0.8f) : ImVec4(0.176f,0.176f,0.188f,1.0f));
    if (ImGui::Button(speedLabels[s], ImVec2(38,btnH)))
      state.step_duration = speeds[s];
    ImGui::PopStyleColor();
    ImGui::SameLine();
  }

  // Scrubber
  float sliderW = ImGui::GetContentRegionAvail().x - 10.0f;
  if (sliderW > 80.0f) {
    ImGui::PushItemWidth(sliderW);
    int cur = (int)state.current_step;
    int max = state.total_steps > 0 ? (int)(state.total_steps-1) : 0;
    if (ImGui::SliderInt("##Scrubber", &cur, 0, max, "Step %d")) {
      state.scrub_target = (size_t)cur;
      state.scrubbed = true;
    }
    ImGui::PopItemWidth();
  }
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer: Status Bar
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderStatusBar(const std::string& complexity, const std::string& topology) {
  const float barH = 20.0f;
  ImGui::BeginChild("StatusBar", ImVec2(0, barH), false,
                     ImGuiWindowFlags_NoScrollbar);
  ImGui::Separator();
  ImGui::TextDisabled("LSP: %s  |  DAP: %s  |  Topology: %s  |  Big-O: %s",
      m_lspStatus.c_str(), m_dapStatus.c_str(),
      topology.empty() ? "—" : topology.c_str(),
      complexity.empty() ? "—" : complexity.c_str());
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Command Palette
// ─────────────────────────────────────────────────────────────────────────────
struct CommandAction {
  std::string category, name, shortcut;
  std::function<void()> execute;
};

void UIOverlay::renderCommandPalette(const StepRecord& step, const ExecutionTrace& trace,
                                     UIPlaybackState& state) {
  if (!m_commandPaletteOpen) return;
  ImGui::OpenPopup("CommandPaletteModal");
  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f,0.5f));
  ImGui::SetNextWindowSize(ImVec2(540,320));
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoTitleBar;
  if (ImGui::BeginPopupModal("CommandPaletteModal", nullptr, flags)) {
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::InputTextWithHint("##CmdFilter","Type a command...",m_commandFilter,sizeof(m_commandFilter));
    ImGui::Separator();

    std::string q = m_commandFilter;
    for (char& c : q) c = (char)std::tolower((unsigned char)c);

    std::vector<CommandAction> actions;
    actions.push_back({"Playback",state.is_paused?"Resume":"Pause","Space",[&]{state.is_paused=!state.is_paused;}});
    actions.push_back({"Playback","Step Forward","L",[&]{state.step_forward=true;}});
    actions.push_back({"Playback","Step Backward","J",[&]{state.step_backward=true;}});
    actions.push_back({"Playback","Restart","R",[&]{state.restart=true;}});
    actions.push_back({"View",m_inspectorOpen?"Close Inspector":"Open Inspector","I",[&]{m_inspectorOpen=!m_inspectorOpen;}});
    actions.push_back({"View","Toggle Density","D",[&]{toggleDensity();}});
    actions.push_back({"Mode","Switch to Arena","",[&]{m_mode=UIMode::ARENA;}});
    auto candidates = TraceVisualAdapter::discoverDataStructures(step, trace);
    for (const auto& c : candidates) {
      std::string dsName = c.name;
      actions.push_back({"Data","Observe: "+c.name,"",[&,dsName]{state.selected_data_structure=dsName;}});
    }
    if (!trace.steps.empty()) {
      actions.push_back({"Step","Jump to First","Home",[&]{state.scrub_target=0;state.scrubbed=true;}});
      actions.push_back({"Step","Jump to Last","End",[&]{state.scrub_target=trace.steps.size()-1;state.scrubbed=true;}});
    }

    ImGui::BeginChild("CmdList",ImVec2(0,-32),true);
    for (const auto& a : actions) {
      std::string full = a.category+" "+a.name+" "+a.shortcut;
      for (char& c : full) c=(char)std::tolower((unsigned char)c);
      if (!q.empty() && full.find(q)==std::string::npos) continue;
      std::string line = "["+a.category+"]  "+a.name;
      if (ImGui::Selectable(line.c_str(),false)) {
        a.execute(); m_commandPaletteOpen=false;
        m_commandFilter[0]='\0'; ImGui::CloseCurrentPopup();
      }
      if (!a.shortcut.empty()) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x-60.f);
        ImGui::TextDisabled("%s",a.shortcut.c_str());
      }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("Esc to cancel");
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      m_commandPaletteOpen=false; m_commandFilter[0]='\0'; ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Explorer sub-mode root
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderExplorerUI(ExecutionTrace& trace, UIPlaybackState& state) {
  state.total_steps = trace.steps.size();

  m_cumulativeStdout.clear();
  for (size_t i = 0; i <= state.current_step && i < trace.steps.size(); ++i)
    if (!trace.steps[i].stdout_chunk.empty())
      m_cumulativeStdout += trace.steps[i].stdout_chunk;

  // Global hotkeys (only when not in text input)
  ImGuiIO& io = ImGui::GetIO();
  if (!io.WantTextInput) {
    if ((io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K)) ||
        (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_P)))
      m_commandPaletteOpen = !m_commandPaletteOpen;
    if (ImGui::IsKeyPressed(ImGuiKey_Space)) state.is_paused = !state.is_paused;
    if (ImGui::IsKeyPressed(ImGuiKey_J)) state.step_backward = true;
    if (ImGui::IsKeyPressed(ImGuiKey_L)) state.step_forward  = true;
    if (ImGui::IsKeyPressed(ImGuiKey_R)) state.restart = true;
    if (ImGui::IsKeyPressed(ImGuiKey_I)) m_inspectorOpen = !m_inspectorOpen;
    if (ImGui::IsKeyPressed(ImGuiKey_D)) toggleDensity();
  }

  const StepRecord emptyStep{};
  const StepRecord& cur = trace.steps.empty() ? emptyStep : trace.steps[state.current_step];

  renderTopControlBar(cur, trace, state);

  const bool isCompact = (m_density==DensityMode::COMPACT);
  const float dockH    = isCompact ? 34.0f : 42.0f;
  const float statusH  = 20.0f;
  float totalH = ImGui::GetContentRegionAvail().y - dockH - statusH - (isCompact?8.0f:10.0f);
  float totalW = ImGui::GetContentRegionAvail().x;
  float inspW  = isCompact ? 300.0f : 340.0f;
  float canvasW = m_inspectorOpen ? (totalW - inspW - (isCompact?6.0f:8.0f)) : totalW;

  renderAnimationCanvasPane(trace, state, canvasW, totalH);
  if (m_inspectorOpen) { ImGui::SameLine(); renderInspectorDrawer(cur, inspW, totalH); }

  renderBottomMediaDock(state);

  // Status bar — gather topology from last scene
  std::string complexity, topology;
  if (!trace.steps.empty() && state.current_step < trace.steps.size()) {
    VisualScene sc = TraceVisualAdapter::buildVisualScene(
        trace.steps[state.current_step], trace,
        state.selected_data_structure, 1.0f);
    complexity = sc.complexity_hint;
    topology   = sc.graph.description;
  }
  renderStatusBar(complexity, topology);

  renderCommandPalette(cur, trace, state);
}

// ─────────────────────────────────────────────────────────────────────────────
// Root renderUI dispatcher
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderUI(ExecutionTrace& trace, UIPlaybackState& state) {
  ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->Pos);
  ImGui::SetNextWindowSize(vp->Size);
  ImGuiWindowFlags rootFlags =
      ImGuiWindowFlags_NoTitleBar  | ImGuiWindowFlags_NoResize  |
      ImGuiWindowFlags_NoMove      | ImGuiWindowFlags_NoCollapse |
      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
  ImGui::Begin("CRIXRoot", nullptr, rootFlags);

  renderModeTabBar(state);
  ImGui::Separator();

  if (m_mode == UIMode::EXPLORER) {
    renderExplorerUI(trace, state);
  } else {
    renderArenaUI(state);
  }

  ImGui::End();
  ImGui::Render();
}

void UIOverlay::drawFrame(vk::CommandBuffer cmd) {
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}
void UIOverlay::onResize(uint32_t, uint32_t) {}
