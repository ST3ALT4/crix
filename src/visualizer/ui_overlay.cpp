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

UIOverlay::UIOverlay(SDL_Window *window, vk::Instance instance,
                     vk::PhysicalDevice physicalDevice, vk::Device device,
                     uint32_t queueFamily, vk::Queue queue,
                     vk::RenderPass renderPass, uint32_t imageCount,
                     const std::string &sourceFilePath)
    : m_window(window), m_device(device), m_sourcePath(sourceFilePath) {
  loadSourceFile(sourceFilePath);

  // Dedicated Descriptor Pool for ImGui
  std::array<vk::DescriptorPoolSize, 11> pool_sizes = {
      {{vk::DescriptorType::eSampler, 1000},
       {vk::DescriptorType::eCombinedImageSampler, 1000},
       {vk::DescriptorType::eSampledImage, 1000},
       {vk::DescriptorType::eStorageImage, 1000},
       {vk::DescriptorType::eUniformTexelBuffer, 1000},
       {vk::DescriptorType::eStorageTexelBuffer, 1000},
       {vk::DescriptorType::eUniformBuffer, 1000},
       {vk::DescriptorType::eStorageBuffer, 1000},
       {vk::DescriptorType::eUniformBufferDynamic, 1000},
       {vk::DescriptorType::eStorageBufferDynamic, 1000},
       {vk::DescriptorType::eInputAttachment, 1000}}};

  vk::DescriptorPoolCreateInfo pool_info(
      vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1000 * 11,
      static_cast<uint32_t>(pool_sizes.size()), pool_sizes.data());
  m_imguiDescriptorPool = device.createDescriptorPool(pool_info);

  // Initialize ImGui
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  applyModernWebTheme();

  // Load crisp fonts with High-DPI scaling
  {
    float xscale = 1.0f, yscale = 1.0f;
    if (window) {
      float scale = SDL_GetWindowDisplayScale(window);
      if (scale > 0.0f) xscale = yscale = scale;
    }
    float dpi = std::max(xscale, yscale);
    if (dpi < 1.0f) dpi = 1.0f;

    ImFontConfig fontCfg;
    fontCfg.OversampleH = 3;
    fontCfg.OversampleV = 2;
    fontCfg.PixelSnapH = true;

    // 1. Primary UI Font (Proportional, 13px baseline)
    const char *uiFontPaths[] = {
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    };
    for (const char *path : uiFontPaths) {
      std::ifstream probe(path);
      if (probe.good()) {
        m_uiFont = io.Fonts->AddFontFromFileTTF(path, std::round(13.0f * dpi), &fontCfg);
        break;
      }
    }
    if (!m_uiFont) m_uiFont = io.Fonts->AddFontDefault();

    // 2. Monospace Font for Code, Data, Memory Values (13px standard, 11px compact)
    const char *monoFontPaths[] = {
        "/usr/share/fonts/TTF/JetBrainsMonoNerdFont-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaMono-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    };
    for (const char *path : monoFontPaths) {
      std::ifstream probe(path);
      if (probe.good()) {
        m_monoFont = io.Fonts->AddFontFromFileTTF(path, std::round(13.0f * dpi), &fontCfg);
        m_monoFontSmall = io.Fonts->AddFontFromFileTTF(path, std::round(11.0f * dpi), &fontCfg);
        break;
      }
    }

    if (!m_monoFont) {
      m_monoFont = io.Fonts->AddFontDefault();
      m_monoFontSmall = m_monoFont;
    }

    if (dpi > 1.0f) {
      ImGui::GetStyle().ScaleAllSizes(dpi);
    }
  }

  // Setup Platform/Renderer backends
  ImGui_ImplSDL3_InitForVulkan(window);

  ImGui_ImplVulkan_InitInfo init_info = {};
  init_info.ApiVersion = VK_API_VERSION_1_2;
  init_info.Instance = instance;
  init_info.PhysicalDevice = physicalDevice;
  init_info.Device = device;
  init_info.QueueFamily = queueFamily;
  init_info.Queue = queue;
  init_info.PipelineCache = VK_NULL_HANDLE;
  init_info.DescriptorPool = m_imguiDescriptorPool;
  init_info.PipelineInfoMain.RenderPass = renderPass;
  init_info.PipelineInfoMain.Subpass = 0;
  init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
  init_info.MinImageCount = imageCount;
  init_info.ImageCount = imageCount;
  init_info.CheckVkResultFn = check_vk_result;

  ImGui_ImplVulkan_Init(&init_info);
}

UIOverlay::~UIOverlay() {
  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();

  if (m_imguiDescriptorPool) {
    m_device.destroyDescriptorPool(m_imguiDescriptorPool);
  }
}

void UIOverlay::applyModernWebTheme() {
  ImGuiStyle &style = ImGui::GetStyle();
  ImVec4 *colors = style.Colors;

  // Developer Tools Geometry — Flat, 4px baseline grid, 1px borders, no bloated radii
  style.WindowRounding    = 0.0f; // Flat panel edges
  style.ChildRounding     = 2.0f;
  style.FrameRounding     = 2.0f;
  style.PopupRounding     = 2.0f;
  style.ScrollbarRounding = 2.0f;
  style.GrabRounding      = 2.0f;
  style.TabRounding       = 2.0f;

  style.WindowBorderSize  = 1.0f;
  style.ChildBorderSize   = 1.0f;
  style.FrameBorderSize   = 1.0f;

  applyDensityStyles();

  // Dark Theme Tokens (Developer Neutral Palette)
  // Backgrounds: #1e1e1e (editor), #252526 (sidebar), #2d2d30 (panels)
  colors[ImGuiCol_WindowBg]             = ImVec4(0.118f, 0.118f, 0.118f, 1.00f); // #1e1e1e
  colors[ImGuiCol_ChildBg]              = ImVec4(0.145f, 0.145f, 0.149f, 1.00f); // #252526
  colors[ImGuiCol_PopupBg]              = ImVec4(0.176f, 0.176f, 0.188f, 1.00f); // #2d2d30

  // Foreground: #cccccc (primary), #969696 (muted)
  colors[ImGuiCol_Text]                 = ImVec4(0.800f, 0.800f, 0.800f, 1.00f); // #cccccc
  colors[ImGuiCol_TextDisabled]         = ImVec4(0.588f, 0.588f, 0.588f, 1.00f); // #969696

  // Borders: #3e3e42 (subtle), #007acc (focus)
  colors[ImGuiCol_Border]               = ImVec4(0.243f, 0.243f, 0.259f, 1.00f); // #3e3e42
  colors[ImGuiCol_BorderShadow]         = ImVec4(0.000f, 0.000f, 0.000f, 0.00f);

  // Frames & Inputs
  colors[ImGuiCol_FrameBg]              = ImVec4(0.176f, 0.176f, 0.188f, 1.00f); // #2d2d30
  colors[ImGuiCol_FrameBgHovered]       = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  colors[ImGuiCol_FrameBgActive]        = ImVec4(0.000f, 0.478f, 0.800f, 0.80f); // #007acc focus

  colors[ImGuiCol_TitleBg]              = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  colors[ImGuiCol_TitleBgActive]        = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  colors[ImGuiCol_MenuBarBg]            = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  colors[ImGuiCol_ScrollbarBg]          = ImVec4(0.118f, 0.118f, 0.118f, 1.00f);
  colors[ImGuiCol_ScrollbarGrab]        = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.320f, 0.320f, 0.340f, 1.00f);
  colors[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);

  // Semantic Accents (#007acc primary, #569cd6 hover)
  colors[ImGuiCol_CheckMark]            = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);
  colors[ImGuiCol_SliderGrab]           = ImVec4(0.000f, 0.478f, 0.800f, 1.00f);
  colors[ImGuiCol_SliderGrabActive]     = ImVec4(0.337f, 0.612f, 0.839f, 1.00f);

  colors[ImGuiCol_Button]               = ImVec4(0.176f, 0.176f, 0.188f, 1.00f); // #2d2d30
  colors[ImGuiCol_ButtonHovered]        = ImVec4(0.243f, 0.243f, 0.259f, 1.00f); // #3e3e42
  colors[ImGuiCol_ButtonActive]         = ImVec4(0.000f, 0.478f, 0.800f, 1.00f); // #007acc

  colors[ImGuiCol_Header]               = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  colors[ImGuiCol_HeaderHovered]        = ImVec4(0.243f, 0.243f, 0.259f, 1.00f);
  colors[ImGuiCol_HeaderActive]         = ImVec4(0.000f, 0.478f, 0.800f, 0.80f);

  colors[ImGuiCol_Separator]            = ImVec4(0.243f, 0.243f, 0.259f, 1.00f); // #3e3e42
  colors[ImGuiCol_Tab]                  = ImVec4(0.145f, 0.145f, 0.149f, 1.00f);
  colors[ImGuiCol_TabHovered]           = ImVec4(0.176f, 0.176f, 0.188f, 1.00f);
  colors[ImGuiCol_TabActive]            = ImVec4(0.118f, 0.118f, 0.118f, 1.00f);
}

void UIOverlay::applyDensityStyles() {
  ImGuiStyle &style = ImGui::GetStyle();
  if (m_density == DensityMode::COMPACT) {
    // Compact: 24px rows, tight padding
    style.WindowPadding    = ImVec2(6.0f, 6.0f);
    style.FramePadding     = ImVec2(4.0f, 2.0f);
    style.ItemSpacing      = ImVec2(4.0f, 3.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 3.0f);
  } else {
    // Comfortable: 32px rows, breathable spacing
    style.WindowPadding    = ImVec2(8.0f, 8.0f);
    style.FramePadding     = ImVec2(6.0f, 4.0f);
    style.ItemSpacing      = ImVec2(6.0f, 4.0f);
    style.ItemInnerSpacing = ImVec2(4.0f, 4.0f);
  }
}

void UIOverlay::loadSourceFile(const std::string &path) {
  m_sourceLines.clear();
  std::ifstream file(path);
  if (!file.is_open()) {
    m_sourceLines.push_back("// (Source file could not be loaded: " + path + ")");
    return;
  }
  std::string line;
  while (std::getline(file, line)) {
    m_sourceLines.push_back(line);
  }
}

void UIOverlay::newFrame() {
  if (!m_window) return;
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();
}

std::string UIOverlay::generateNarrationText(const StepRecord &step) {
  if (!step.delta.array_mutations.empty()) {
    std::string text;
    for (size_t i = 0; i < step.delta.array_mutations.size(); ++i) {
      const auto &mut = step.delta.array_mutations[i];
      if (i > 0) text += "  |  ";
      text += mut.variable_name + "[" + std::to_string(mut.index) + "]: " +
              mut.prev_value + " -> " + mut.curr_value;
    }
    return "Mutation: " + text;
  }

  if (!step.delta.modified_vars.empty()) {
    std::string changed;
    size_t shown = std::min(step.delta.modified_vars.size(), (size_t)3);
    for (size_t i = 0; i < shown; ++i) {
      if (i > 0) changed += ", ";
      const auto &varName = step.delta.modified_vars[i];
      changed += varName;
      for (const auto &v : step.variables) {
        if (v.first == varName) {
          changed += "=" + v.second.to_string();
          break;
        }
      }
    }
    if (step.delta.modified_vars.size() > 3) {
      changed += " (+" + std::to_string(step.delta.modified_vars.size() - 3) + " more)";
    }
    return "Variables updated: " + changed;
  }

  if (step.call_stack.size() > 1) {
    return "Inside " + step.function_name + "() [depth=" +
           std::to_string(step.call_stack.size()) + "]";
  }

  return "Line " + std::to_string(step.line) + " in " + step.function_name + "()";
}

// ─────────────────────────────────────────────────────────────────────────────
// Top Control Bar (Monospace identifiers + semantic controls)
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderTopControlBar(const StepRecord &step, const ExecutionTrace &trace, UIPlaybackState &state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float barH = isCompact ? 32.0f : 38.0f;
  ImGui::BeginChild("TopControlBar", ImVec2(0, barH), true, ImGuiWindowFlags_NoScrollbar);

  // 1. Brand Badge
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.000f, 0.478f, 0.800f, 1.0f)); // #007acc
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 2.0f);
  ImGui::Button("CRIX");
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  ImGui::SameLine();

  // 2. Monospace File & Function indicator
  std::string fileName = m_sourcePath;
  size_t lastSlash = fileName.find_last_of("/\\");
  if (lastSlash != std::string::npos) fileName = fileName.substr(lastSlash + 1);

  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.80f, 0.80f, 0.80f, 1.0f), "%s", fileName.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled(":");
  ImGui::SameLine();
  ImGui::TextColored(ImVec4(0.337f, 0.612f, 0.839f, 1.0f), "%s()", step.function_name.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled("Ln %d", step.line);
  if (m_monoFont) ImGui::PopFont();

  ImGui::SameLine();
  ImGui::TextDisabled("|");
  ImGui::SameLine();

  // 3. Observed Data Structure Selector
  auto candidates = TraceVisualAdapter::discoverDataStructures(step, trace);
  std::vector<std::pair<std::string, std::string>> options;
  options.push_back({"", "Auto / Active Scope"});
  options.push_back({"call_stack", "[Stack] Call Stack / Recursion"});
  for (const auto &c : candidates) {
    std::string tag = (c.kind == VisualNodeKind::ARRAY_CELL) ? "[Arr] " :
                      (c.kind == VisualNodeKind::STRUCT_RECORD) ? "[Struct] " :
                      (c.kind == VisualNodeKind::POINTER_LINK) ? "[Ptr] " : "[Var] ";
    options.push_back({c.name, tag + c.name + " (" + c.type + ")"});
  }

  std::string currentLabel = "Auto / Active Scope";
  for (const auto &opt : options) {
    if (opt.first == state.selected_data_structure) {
      currentLabel = opt.second;
      break;
    }
  }

  ImGui::SetNextItemWidth(isCompact ? 170.0f : 200.0f);
  if (ImGui::BeginCombo("##DSTarget", currentLabel.c_str(), ImGuiComboFlags_HeightRegular)) {
    for (const auto &opt : options) {
      bool isSelected = (opt.first == state.selected_data_structure);
      if (ImGui::Selectable(opt.second.c_str(), isSelected)) {
        state.selected_data_structure = opt.first;
      }
      if (isSelected) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }

  ImGui::SameLine();
  ImGui::TextDisabled("|");
  ImGui::SameLine();

  // 4. Live Step Narration
  std::string narration = generateNarrationText(step);
  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.80f, 0.80f, 0.80f, 1.0f), "%s", narration.c_str());
  if (m_monoFont) ImGui::PopFont();

  // Right-aligned controls: Command Palette, Density Toggle, Step Counter, Status, Inspector
  float rightWidth = isCompact ? 370.0f : 430.0f;
  float rightX = ImGui::GetWindowWidth() - rightWidth;
  if (rightX > 620.0f) {
    ImGui::SameLine(rightX);
  } else {
    ImGui::SameLine();
  }

  // Command Palette Button (Ctrl+K)
  if (ImGui::SmallButton("⌘ Command [Ctrl+K]")) {
    m_commandPaletteOpen = true;
  }
  ImGui::SameLine();

  // Density Toggle
  const char *densityLabel = (m_density == DensityMode::COMPACT) ? "Dense: Compact" : "Dense: Comf";
  if (ImGui::SmallButton(densityLabel)) {
    toggleDensity();
  }
  ImGui::SameLine();

  // Step Counter (Monospace)
  if (m_monoFont) ImGui::PushFont(m_monoFont);
  ImGui::TextColored(ImVec4(0.80f, 0.80f, 0.80f, 1.0f), "%zu/%zu",
                     state.total_steps > 0 ? (state.current_step + 1) : 0, state.total_steps);
  if (m_monoFont) ImGui::PopFont();
  ImGui::SameLine();

  // Status Pill with redundant glyph
  if (state.is_paused) {
    ImGui::TextColored(ImVec4(0.80f, 0.65f, 0.00f, 1.0f), "⏸ PAUSED");
  } else {
    ImGui::TextColored(ImVec4(0.31f, 0.79f, 0.69f, 1.0f), "▶ RUNNING");
  }
  ImGui::SameLine();

  // Inspector Toggle Button
  if (m_inspectorOpen) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.000f, 0.478f, 0.800f, 0.8f));
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.176f, 0.176f, 0.188f, 1.0f));
  }
  if (ImGui::Button(m_inspectorOpen ? "Inspector ▾ [I]" : "Inspector ▸ [I]", ImVec2(isCompact ? 95 : 110, isCompact ? 22 : 24))) {
    m_inspectorOpen = !m_inspectorOpen;
  }
  ImGui::PopStyleColor();

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// C Syntax Tokenizer for Code View (VS Code Semantic Token Colors)
// ─────────────────────────────────────────────────────────────────────────────
struct CCodeToken {
  std::string text;
  ImVec4 color;
};

static std::vector<CCodeToken> tokenizeCLine(const std::string &line) {
  std::vector<CCodeToken> tokens;
  size_t i = 0;
  size_t n = line.size();

  // Semantic Syntax Palette
  const ImVec4 colKeyword(0.773f, 0.525f, 0.753f, 1.0f); // #c586c0 (Purple)
  const ImVec4 colType(0.306f, 0.788f, 0.690f, 1.0f);    // #4ec9b0 (Cyan)
  const ImVec4 colString(0.808f, 0.569f, 0.471f, 1.0f);  // #ce9178 (Terra-cotta)
  const ImVec4 colComment(0.416f, 0.600f, 0.333f, 1.0f); // #6a9955 (Green)
  const ImVec4 colNumber(0.710f, 0.808f, 0.659f, 1.0f);  // #b5cea8 (Mint)
  const ImVec4 colDefault(0.800f, 0.800f, 0.800f, 1.0f); // #cccccc (Default)

  static const std::unordered_set<std::string> keywords = {
      "if", "else", "for", "while", "do", "return", "switch", "case", "break",
      "continue", "typedef", "struct", "enum", "sizeof", "const", "static", "void"};
  static const std::unordered_set<std::string> types = {
      "int", "char", "float", "double", "size_t", "uint32_t", "int64_t", "bool",
      "Point", "Color", "auto", "Node", "TreeNode"};

  while (i < n) {
    if (i + 1 < n && line[i] == '/' && line[i + 1] == '/') {
      tokens.push_back({line.substr(i), colComment});
      break;
    }
    if (line[i] == '"' || line[i] == '\'') {
      char q = line[i];
      size_t start = i++;
      while (i < n && line[i] != q) {
        if (line[i] == '\\' && i + 1 < n) i++;
        i++;
      }
      if (i < n) i++;
      tokens.push_back({line.substr(start, i - start), colString});
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(line[i]))) {
      size_t start = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '.')) i++;
      tokens.push_back({line.substr(start, i - start), colNumber});
      continue;
    }
    if (std::isalpha(static_cast<unsigned char>(line[i])) || line[i] == '_') {
      size_t start = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_')) i++;
      std::string word = line.substr(start, i - start);
      if (keywords.count(word)) tokens.push_back({word, colKeyword});
      else if (types.count(word)) tokens.push_back({word, colType});
      else tokens.push_back({word, colDefault});
      continue;
    }
    size_t start = i++;
    while (i < n && !std::isalnum(static_cast<unsigned char>(line[i])) &&
           line[i] != '_' && line[i] != '"' && line[i] != '\'' &&
           !(i + 1 < n && line[i] == '/' && line[i + 1] == '/')) {
      i++;
    }
    tokens.push_back({line.substr(start, i - start), colDefault});
  }
  return tokens;
}

// ─────────────────────────────────────────────────────────────────────────────
// Collapsible Inspector Drawer (Monospace-First + Redundant Mutation Cues)
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderInspectorDrawer(const StepRecord &step, float width, float height) {
  ImGui::BeginChild("InspectorDrawer", ImVec2(width, height), true);

  // Inspector Header
  ImGui::TextColored(ImVec4(0.80f, 0.80f, 0.80f, 1.0f), "INSPECTOR");
  ImGui::SameLine(ImGui::GetContentRegionAvail().x - 20.0f);
  if (ImGui::SmallButton("x")) {
    m_inspectorOpen = false;
  }
  ImGui::Separator();

  ImGui::BeginChild("InspectorScrollArea", ImVec2(0, 0), false);

  // 1. CODE PEEK SECTION (Monospace)
  if (ImGui::CollapsingHeader("CODE PEEK", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImFont *codeFont = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
    if (codeFont) ImGui::PushFont(codeFont);

    int startLine = std::max(1, step.line - 4);
    int endLine = std::min(static_cast<int>(m_sourceLines.size()), step.line + 4);

    for (int l = startLine; l <= endLine; ++l) {
      bool isActive = (l == step.line);
      if (isActive) {
        ImVec2 p_min = ImGui::GetCursorScreenPos();
        ImVec2 p_max = ImVec2(p_min.x + ImGui::GetContentRegionAvail().x,
                              p_min.y + ImGui::GetTextLineHeightWithSpacing());
        // #2d2d30 background step + #007acc left marker bar
        ImGui::GetWindowDrawList()->AddRectFilled(p_min, p_max, IM_COL32(45, 45, 48, 255), 0.0f);
        ImGui::GetWindowDrawList()->AddRectFilled(p_min, ImVec2(p_min.x + 2, p_max.y),
                                                  IM_COL32(0, 122, 204, 255), 0.0f);
        ImGui::TextColored(ImVec4(0.337f, 0.612f, 0.839f, 1.0f), "%3d ▶ ", l);
      } else {
        ImGui::TextDisabled("%3d │ ", l);
      }

      if (l - 1 < static_cast<int>(m_sourceLines.size())) {
        auto tokens = tokenizeCLine(m_sourceLines[l - 1]);
        for (const auto &tok : tokens) {
          ImGui::SameLine(0, 0);
          ImGui::TextColored(tok.color, "%s", tok.text.c_str());
        }
      }
    }

    if (codeFont) ImGui::PopFont();
    ImGui::Spacing();
  }

  // 2. VARIABLES IN SCOPE (Monospace + Redundant * [MUT] markers)
  if (ImGui::CollapsingHeader("VARIABLES", ImGuiTreeNodeFlags_DefaultOpen)) {
    ImFont *varFont = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
    if (varFont) ImGui::PushFont(varFont);

    if (step.variables.empty()) {
      ImGui::TextDisabled("  (No variables in local scope)");
    } else {
      std::unordered_set<std::string> mutatedSet;
      for (const auto &mv : step.delta.modified_vars) mutatedSet.insert(mv);

      for (const auto &v : step.variables) {
        const std::string &varName = v.first;
        const RuntimeValue &val = v.second;
        bool isMutated = mutatedSet.count(varName) > 0;

        std::string kindStr = "[var]";
        if (val.kind == ValueKind::ARRAY) kindStr = "[arr]";
        else if (val.kind == ValueKind::POINTER) kindStr = "[ptr]";
        else if (val.kind == ValueKind::STRUCT) kindStr = "[struct]";

        if (isMutated) {
          // Shape + Color redundancy: red text + '*' prefix + '[MUT]' label
          ImGui::TextColored(ImVec4(0.957f, 0.278f, 0.278f, 1.0f), "  * %s %s:", kindStr.c_str(), varName.c_str());
          ImGui::SameLine();
          ImGui::TextColored(ImVec4(0.957f, 0.278f, 0.278f, 1.0f), "%s [MUT]", val.to_string().c_str());
        } else {
          ImGui::TextColored(ImVec4(0.588f, 0.588f, 0.588f, 1.0f), "    %s %s:", kindStr.c_str(), varName.c_str());
          ImGui::SameLine();
          ImGui::TextColored(ImVec4(0.800f, 0.800f, 0.800f, 1.0f), "%s", val.to_string().c_str());
        }
      }
    }
    if (varFont) ImGui::PopFont();
    ImGui::Spacing();
  }

  // 3. CALL STACK (Monospace)
  if (ImGui::CollapsingHeader("CALL STACK", ImGuiTreeNodeFlags_None)) {
    ImFont *stackFont = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
    if (stackFont) ImGui::PushFont(stackFont);

    if (step.call_stack.empty()) {
      ImGui::TextDisabled("  (No active stack frames)");
    } else {
      for (size_t i = 0; i < step.call_stack.size(); ++i) {
        const auto &frame = step.call_stack[i];
        bool isTop = (i == 0);
        if (isTop) {
          ImGui::TextColored(ImVec4(0.337f, 0.612f, 0.839f, 1.0f), "  ▶ [%zu] %s()", i, frame.name.c_str());
        } else {
          ImGui::TextDisabled("    [%zu] %s()", i, frame.name.c_str());
        }
        std::string loc = "       " + (frame.file.empty() ? step.file : frame.file) + ":" + std::to_string(frame.line);
        ImGui::TextDisabled("%s", loc.c_str());
      }
    }
    if (stackFont) ImGui::PopFont();
    ImGui::Spacing();
  }

  // 4. TERMINAL STDOUT (Monospace)
  if (ImGui::CollapsingHeader("STDOUT", ImGuiTreeNodeFlags_None)) {
    if (m_cumulativeStdout.empty()) {
      ImGui::TextDisabled("  (No stdout output recorded)");
    } else {
      ImFont *outFont = (m_density == DensityMode::COMPACT) ? m_monoFontSmall : m_monoFont;
      if (outFont) ImGui::PushFont(outFont);
      ImGui::TextUnformatted(m_cumulativeStdout.c_str());
      if (outFont) ImGui::PopFont();
    }
  }

  ImGui::EndChild();
  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Hero Animation Canvas Pane (Flat Background + Monospace Big-O Badge)
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderAnimationCanvasPane(const ExecutionTrace &trace,
                                         const UIPlaybackState &state,
                                         float width, float height) {
  ImGui::BeginChild("PaneAnimationCanvas", ImVec2(width, height), true);

  if (trace.steps.empty() || state.current_step >= trace.steps.size()) {
    ImGui::TextDisabled("No active trace step available.");
    ImGui::EndChild();
    return;
  }

  const StepRecord &step = trace.steps[state.current_step];

  VisualScene scene = TraceVisualAdapter::buildVisualScene(
      step, trace, state.selected_data_structure, state.animation_progress);

  ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
  ImVec2 canvasSize   = ImGui::GetContentRegionAvail();
  ImDrawList *drawList = ImGui::GetWindowDrawList();

  // Render scene with current density mode
  m_animEngine.renderScene(drawList, scene, canvasOrigin, canvasSize,
                           state.animation_progress, m_density);
  ImGui::Dummy(canvasSize);

  // ── Big-O Complexity Badge (Monospace-First, Concrete Tokens) ─────────────
  if (!scene.complexity_hint.empty()) {
    std::string badge = "⏱ Big-O: " + scene.complexity_hint;
    ImVec2 textSz = ImGui::CalcTextSize(badge.c_str());
    float padH = 8.0f, padV = 4.0f;
    float bw = textSz.x + padH * 2.0f;
    float bh = textSz.y + padV * 2.0f;
    float bx = canvasOrigin.x + canvasSize.x - bw - 12.0f;
    float by = canvasOrigin.y + 12.0f;

    // Flat panel step (#2d2d30) with 1px border (#3e3e42)
    drawList->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh),
                            IM_COL32(45, 45, 48, 240), 2.0f);
    drawList->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh),
                      IM_COL32(62, 62, 66, 255), 2.0f, 0, 1.0f);

    // Semantic accent yellow for complexity class
    drawList->AddText(ImVec2(bx + padH, by + padV),
                      IM_COL32(204, 167, 0, 255), badge.c_str());
  }

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Bottom Playback Media Dock (Clear shortcuts, no mystery-meat navigation)
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderBottomMediaDock(UIPlaybackState &state) {
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float dockH = isCompact ? 34.0f : 42.0f;
  ImGui::BeginChild("BottomMediaDock", ImVec2(0, dockH), true, ImGuiWindowFlags_NoScrollbar);

  // Restart Button
  if (ImGui::Button("⏮ [R]", ImVec2(52, isCompact ? 22 : 26))) {
    state.restart = true;
  }
  ImGui::SameLine();

  // Step Backward Button
  if (ImGui::Button("◀ [J]", ImVec2(52, isCompact ? 22 : 26))) {
    state.step_backward = true;
  }
  ImGui::SameLine();

  // Play / Pause Button with semantic active state
  const char *playPauseLabel = state.is_paused ? "▶ [Space] Play" : "⏸ [Space] Pause";
  if (!state.is_paused) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.000f, 0.478f, 0.800f, 0.8f)); // Active focus
  } else {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.176f, 0.176f, 0.188f, 1.0f));
  }
  if (ImGui::Button(playPauseLabel, ImVec2(isCompact ? 115 : 130, isCompact ? 22 : 26))) {
    state.is_paused = !state.is_paused;
  }
  ImGui::PopStyleColor();
  ImGui::SameLine();

  // Step Forward Button
  if (ImGui::Button("Step ▶ [L]", ImVec2(isCompact ? 72 : 82, isCompact ? 22 : 26))) {
    state.step_forward = true;
  }
  ImGui::SameLine();

  // Speed Presets
  ImGui::TextDisabled("Speed:");
  ImGui::SameLine();
  const float speeds[] = {1.5f, 0.8f, 0.35f, 0.1f};
  const char *speedLabels[] = {"0.5x", "1.0x", "2.0x", "5.0x"};
  for (int sIdx = 0; sIdx < 4; ++sIdx) {
    bool isCurrent = std::abs(state.step_duration - speeds[sIdx]) < 0.01f;
    if (isCurrent) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.000f, 0.478f, 0.800f, 0.8f));
    } else {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.176f, 0.176f, 0.188f, 1.0f));
    }
    if (ImGui::Button(speedLabels[sIdx], ImVec2(38, isCompact ? 22 : 24))) {
      state.step_duration = speeds[sIdx];
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
  }

  // Scrubber Slider
  ImGui::SameLine();
  float sliderWidth = ImGui::GetContentRegionAvail().x - 10.0f;
  if (sliderWidth > 80.0f) {
    ImGui::PushItemWidth(sliderWidth);
    int currentStepInt = static_cast<int>(state.current_step);
    int maxStepsInt = state.total_steps > 0 ? static_cast<int>(state.total_steps - 1) : 0;
    if (ImGui::SliderInt("##Scrubber", &currentStepInt, 0, maxStepsInt, "Step %d")) {
      state.scrub_target = static_cast<size_t>(currentStepInt);
      state.scrubbed = true;
    }
    ImGui::PopItemWidth();
  }

  ImGui::EndChild();
}

// ─────────────────────────────────────────────────────────────────────────────
// Command Palette Modal (Ctrl+K / Ctrl+Shift+P)
// ─────────────────────────────────────────────────────────────────────────────
struct CommandAction {
  std::string category;
  std::string name;
  std::string shortcut;
  std::function<void()> execute;
};

void UIOverlay::renderCommandPalette(const StepRecord &step, const ExecutionTrace &trace, UIPlaybackState &state) {
  if (!m_commandPaletteOpen) return;

  ImGui::OpenPopup("CommandPaletteModal");

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(540, 320));

  ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoTitleBar;

  if (ImGui::BeginPopupModal("CommandPaletteModal", nullptr, flags)) {
    // Search input
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint("##CmdFilter", "Type a command or jump to step...", m_commandFilter, sizeof(m_commandFilter));
    ImGui::Separator();

    std::string query = m_commandFilter;
    for (char &c : query) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    // Build command registry
    std::vector<CommandAction> actions;

    // Transport actions
    actions.push_back({"Playback", state.is_paused ? "Resume Playback" : "Pause Playback", "Space", [&]() { state.is_paused = !state.is_paused; }});
    actions.push_back({"Playback", "Step Forward", "L", [&]() { state.step_forward = true; }});
    actions.push_back({"Playback", "Step Backward", "J", [&]() { state.step_backward = true; }});
    actions.push_back({"Playback", "Restart to Step 1", "R", [&]() { state.restart = true; }});

    // View toggles
    actions.push_back({"View", m_inspectorOpen ? "Close Inspector Drawer" : "Open Inspector Drawer", "I", [&]() { m_inspectorOpen = !m_inspectorOpen; }});
    actions.push_back({"View", (m_density == DensityMode::COMPACT) ? "Switch to Comfortable Density" : "Switch to Compact Density", "D", [&]() { toggleDensity(); }});

    // Data structure jump targets
    auto candidates = TraceVisualAdapter::discoverDataStructures(step, trace);
    actions.push_back({"Data Structure", "Observe: Auto / Active Scope", "", [&]() { state.selected_data_structure = ""; }});
    actions.push_back({"Data Structure", "Observe: Call Stack / Recursion", "", [&]() { state.selected_data_structure = "call_stack"; }});
    for (const auto &c : candidates) {
      std::string dsName = c.name;
      actions.push_back({"Data Structure", "Observe: " + c.name + " (" + c.type + ")", "", [&, dsName]() {
        state.selected_data_structure = dsName;
      }});
    }

    // Step jumps
    if (!trace.steps.empty()) {
      actions.push_back({"Step", "Jump to First Step (1)", "Home", [&]() { state.scrub_target = 0; state.scrubbed = true; }});
      actions.push_back({"Step", "Jump to Last Step (" + std::to_string(trace.steps.size()) + ")", "End", [&]() {
        state.scrub_target = trace.steps.size() - 1;
        state.scrubbed = true;
      }});
    }

    // Filter matching actions
    std::vector<CommandAction> matches;
    for (const auto &act : actions) {
      std::string full = act.category + " " + act.name + " " + act.shortcut;
      for (char &c : full) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (query.empty() || full.find(query) != std::string::npos) {
        matches.push_back(act);
      }
    }

    // Scrollable matches area
    ImGui::BeginChild("CmdMatchesList", ImVec2(0, -32), true);
    for (size_t mi = 0; mi < matches.size(); ++mi) {
      const auto &cmd = matches[mi];
      std::string line = "[" + cmd.category + "]  " + cmd.name;
      if (ImGui::Selectable(line.c_str(), false)) {
        cmd.execute();
        m_commandPaletteOpen = false;
        m_commandFilter[0] = '\0';
        ImGui::CloseCurrentPopup();
      }
      if (!cmd.shortcut.empty()) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 60.0f);
        ImGui::TextDisabled("%s", cmd.shortcut.c_str());
      }
    }
    ImGui::EndChild();

    // Footer with dismissal instruction
    ImGui::TextDisabled("Press [Esc] to cancel");
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
      m_commandPaletteOpen = false;
      m_commandFilter[0] = '\0';
      ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
  }
}

// ─────────────────────────────────────────────────────────────────────────────
// Root UI Dispatcher
// ─────────────────────────────────────────────────────────────────────────────
void UIOverlay::renderUI(const ExecutionTrace &trace, UIPlaybackState &state) {
  state.total_steps = trace.steps.size();

  // Accumulate console output
  m_cumulativeStdout.clear();
  for (size_t i = 0; i <= state.current_step && i < trace.steps.size(); ++i) {
    if (!trace.steps[i].stdout_chunk.empty()) {
      m_cumulativeStdout += trace.steps[i].stdout_chunk;
    }
  }

  // Handle Global Power-User Hotkeys
  ImGuiIO &io = ImGui::GetIO();
  if (!io.WantTextInput) {
    // Command Palette hotkey: Ctrl+K or Ctrl+Shift+P
    bool ctrlPressed = io.KeyCtrl;
    if ((ctrlPressed && ImGui::IsKeyPressed(ImGuiKey_K)) ||
        (ctrlPressed && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_P))) {
      m_commandPaletteOpen = !m_commandPaletteOpen;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Space)) {
      state.is_paused = !state.is_paused;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_J)) {
      state.step_backward = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_L)) {
      state.step_forward = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_R)) {
      state.restart = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_I)) {
      m_inspectorOpen = !m_inspectorOpen;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_D)) {
      toggleDensity();
    }
  }

  // Fullscreen container
  ImGuiViewport *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->Pos);
  ImGui::SetNextWindowSize(viewport->Size);

  ImGuiWindowFlags rootFlags =
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
      ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;

  ImGui::Begin("CRIXVisualizerRoot", nullptr, rootFlags);

  const StepRecord emptyStep{};
  const StepRecord &currentStep =
      trace.steps.empty() ? emptyStep : trace.steps[state.current_step];

  // 1. Top Control Strip
  renderTopControlBar(currentStep, trace, state);

  // 2. Main Workspace Layout
  const bool isCompact = (m_density == DensityMode::COMPACT);
  const float dockH = isCompact ? 34.0f : 42.0f;
  float totalHeight = ImGui::GetContentRegionAvail().y - dockH - (isCompact ? 4.0f : 6.0f);
  float totalWidth  = ImGui::GetContentRegionAvail().x;

  float inspectorWidth = isCompact ? 300.0f : 340.0f;
  float canvasWidth = m_inspectorOpen ? (totalWidth - inspectorWidth - (isCompact ? 6.0f : 8.0f)) : totalWidth;

  // HERO ANIMATION CANVAS
  renderAnimationCanvasPane(trace, state, canvasWidth, totalHeight);

  // OPTIONAL COLLAPSIBLE INSPECTOR DRAWER
  if (m_inspectorOpen) {
    ImGui::SameLine();
    renderInspectorDrawer(currentStep, inspectorWidth, totalHeight);
  }

  // 3. Bottom Playback Media Dock
  renderBottomMediaDock(state);

  // 4. Command Palette (when active)
  renderCommandPalette(currentStep, trace, state);

  ImGui::End();
  ImGui::Render();
}

void UIOverlay::drawFrame(vk::CommandBuffer cmd) {
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}

void UIOverlay::onResize(uint32_t width, uint32_t height) {
  (void)width;
  (void)height;
}
