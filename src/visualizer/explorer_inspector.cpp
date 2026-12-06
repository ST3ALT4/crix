#include "visualizer/ui_overlay.h"
#include "visualizer/explorer_panels.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <unordered_set>

namespace {

struct CCodeToken {
  std::string text;
  ImVec4 color;
};

std::vector<CCodeToken> tokenize_code_line(const std::string& line) {
  std::vector<CCodeToken> tokens;
  size_t i = 0, n = line.size();
  const ImVec4 colKw(0.773f, 0.525f, 0.753f, 1.0f);
  const ImVec4 colTy(0.306f, 0.788f, 0.690f, 1.0f);
  const ImVec4 colStr(0.808f, 0.569f, 0.471f, 1.0f);
  const ImVec4 colCmt(0.416f, 0.600f, 0.333f, 1.0f);
  const ImVec4 colNum(0.710f, 0.808f, 0.659f, 1.0f);
  const ImVec4 colDef(0.860f, 0.880f, 0.910f, 1.0f);

  static const std::unordered_set<std::string> kws = {
      "if", "else", "for", "while", "do", "return", "switch", "case", "break", "continue",
      "typedef", "struct", "enum", "sizeof", "const", "static", "void", "class", "public",
      "private", "protected", "new", "delete", "namespace", "template", "auto", "fn", "let",
      "mut", "impl", "use", "pub", "func", "package", "import", "def", "self", "lambda", "yield",
      "include", "in", "range", "None", "True", "False", "nullptr", "NULL", "nil"
  };
  static const std::unordered_set<std::string> types = {
      "int", "char", "float", "double", "size_t", "uint32_t", "int64_t", "bool", "string",
      "vector", "map", "unordered_map", "Node", "TreeNode", "ListNode", "Solution", "i32",
      "i64", "usize", "str", "String", "Vec", "Option", "Box"
  };

  while (i < n) {
    if ((i + 1 < n && line[i] == '/' && line[i + 1] == '/') || line[i] == '#') {
      tokens.push_back({line.substr(i), colCmt});
      break;
    }
    if (line[i] == '"' || line[i] == '\'') {
      char q = line[i];
      size_t s = i++;
      while (i < n && line[i] != q) {
        if (line[i] == '\\' && i + 1 < n) i++;
        i++;
      }
      if (i < n) i++;
      tokens.push_back({line.substr(s, i - s), colStr});
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(line[i]))) {
      size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '.')) i++;
      tokens.push_back({line.substr(s, i - s), colNum});
      continue;
    }
    if (std::isalpha(static_cast<unsigned char>(line[i])) || line[i] == '_') {
      size_t s = i++;
      while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_')) i++;
      std::string w = line.substr(s, i - s);
      if (kws.count(w))        tokens.push_back({w, colKw});
      else if (types.count(w)) tokens.push_back({w, colTy});
      else                     tokens.push_back({w, colDef});
      continue;
    }
    size_t s = i++;
    while (i < n && !std::isalnum(static_cast<unsigned char>(line[i])) && line[i] != '_' &&
           line[i] != '"' && line[i] != '\'' && line[i] != '#' &&
           !(i + 1 < n && line[i] == '/' && line[i + 1] == '/')) {
      i++;
    }
    tokens.push_back({line.substr(s, i - s), colDef});
  }
  return tokens;
}

} // namespace

void render_inspector_code_tab(const StepRecord& step, const std::vector<std::string>& sourceLines, ImFont* font) {
  if (!ImGui::BeginTabItem("Code")) return;
  if (font) ImGui::PushFont(font);
  int start = std::max(1, step.line - 8);
  int end   = std::min(static_cast<int>(sourceLines.size()), step.line + 8);
  ImGui::BeginChild("CodeScroll", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
  for (int l = start; l <= end; ++l) {
    bool active = (l == step.line);
    if (active) {
      ImVec2 pmin = ImGui::GetCursorScreenPos();
      ImVec2 pmax = {pmin.x + std::max(ImGui::GetContentRegionAvail().x, 300.0f),
                     pmin.y + ImGui::GetTextLineHeightWithSpacing()};
      ImGui::GetWindowDrawList()->AddRectFilled(pmin, pmax, IM_COL32(42, 54, 72, 255));
      ImGui::GetWindowDrawList()->AddRectFilled(pmin, {pmin.x + 3, pmax.y}, IM_COL32(28, 143, 235, 255));
      ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "%3d > ", l);
    } else {
      ImGui::TextDisabled("%3d | ", l);
    }
    if (l - 1 < static_cast<int>(sourceLines.size())) {
      for (const auto& t : tokenize_code_line(sourceLines[l - 1])) {
        ImGui::SameLine(0, 0);
        ImGui::TextColored(t.color, "%s", t.text.c_str());
      }
    }
  }
  ImGui::EndChild();
  if (font) ImGui::PopFont();
  ImGui::EndTabItem();
}


void render_inspector_vars_tab(const StepRecord& step, VulkanContext* vkCtx,
                               const std::string& selectedNodeKey, ImFont* font) {
  if (!ImGui::BeginTabItem("Vars")) return;
  {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.14f, 0.19f, 0.95f));
    ImGui::BeginChild("ActiveScopeBanner", ImVec2(0, 42), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (font) ImGui::PushFont(font);
    const std::string fnLabel = step.function_name.empty() ? "(global)" : (step.function_name + "()");
    ImGui::TextDisabled("SCOPE");
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), "%s", fnLabel.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("Ln %d", step.line);
    if (step.call_stack.size() > 1) {
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.65f, 0.75f, 0.88f, 1.0f), "[depth %zu]", step.call_stack.size());
    }
    ImGui::SameLine();
    ImGui::TextDisabled("| %zu vars", step.variables.size());
    if (!step.delta.modified_vars.empty()) {
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.957f, 0.278f, 0.340f, 1.0f), "(%zu modified)",
                         step.delta.modified_vars.size());
    }
    if (font) ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleColor();
  }
  if (vkCtx && !step.variables.empty() && ImGui::SmallButton("Copy All")) {
    std::ostringstream ss;
    for (const auto& v : step.variables) {
      ss << v.first << " (" << v.second.type_name << ") = " << v.second.to_string() << "\n";
    }
    vkCtx->setClipboardText(ss.str());
  }
  if (font) ImGui::PushFont(font);
  std::unordered_set<std::string> mutSet(step.delta.modified_vars.begin(), step.delta.modified_vars.end());
  ImGui::BeginChild("VarsScroll", ImVec2(0, 0), false);
  if (step.variables.empty()) {
    ImGui::TextDisabled("  (no variables in scope)");
  } else {
    for (const auto& v : step.variables) {
      bool mut = mutSet.count(v.first) > 0;
      bool selected = (!selectedNodeKey.empty() && selectedNodeKey.find(v.first) != std::string::npos);
      const char* kstr =
          v.second.kind == ValueKind::ARRAY   ? "[arr]" :
          v.second.kind == ValueKind::POINTER ? "[ptr]" :
          v.second.kind == ValueKind::STRUCT  ? "[str]" : "[var]";
      if (selected) {
        ImVec2 pmin = ImGui::GetCursorScreenPos();
        ImVec2 pmax = {pmin.x + ImGui::GetContentRegionAvail().x,
                       pmin.y + ImGui::GetTextLineHeightWithSpacing()};
        ImGui::GetWindowDrawList()->AddRectFilled(pmin, pmax, IM_COL32(30, 58, 92, 180));
      }
      if (mut) {
        ImGui::TextColored(ImVec4(0.957f, 0.278f, 0.340f, 1.0f), " * %s %s:", kstr, v.first.c_str());
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.957f, 0.278f, 0.340f, 1.0f), "%s [MUT]", v.second.to_string().c_str());
      } else {
        ImGui::TextDisabled("   %s %s:", kstr, v.first.c_str());
        ImGui::SameLine();
        ImGui::TextWrapped("%s", v.second.to_string().c_str());
      }
    }
  }
  ImGui::EndChild();
  if (font) ImGui::PopFont();
  ImGui::EndTabItem();
}

void render_inspector_stack_tab(const StepRecord& step, ImFont* font) {
  if (!ImGui::BeginTabItem("Stack")) return;
  if (font) ImGui::PushFont(font);
  if (step.call_stack.empty()) {
    ImGui::TextDisabled("  (no active stack frames)");
  } else {
    for (size_t i = 0; i < step.call_stack.size(); ++i) {
      const auto& fr = step.call_stack[i];
      if (i == 0) {
        ImGui::TextColored(ImVec4(0.337f, 0.710f, 0.940f, 1.0f), " > [%zu] %s()", i, fr.name.c_str());
      } else {
        ImGui::TextDisabled("   [%zu] %s()", i, fr.name.c_str());
      }
      std::string loc = "     " + (fr.file.empty() ? step.file : fr.file) + ":" + std::to_string(fr.line);
      ImGui::TextDisabled("%s", loc.c_str());
    }
  }
  if (font) ImGui::PopFont();
  ImGui::EndTabItem();
}

void render_inspector_stdout_tab(const std::string& cumulativeStdout, VulkanContext* vkCtx, ImFont* font) {
  if (!ImGui::BeginTabItem("Stdout")) return;
  if (vkCtx && !cumulativeStdout.empty() && ImGui::SmallButton("Copy Stdout")) {
    vkCtx->setClipboardText(cumulativeStdout);
  }
  if (cumulativeStdout.empty()) {
    ImGui::TextDisabled("  (no stdout output)");
  } else {
    if (font) ImGui::PushFont(font);
    ImGui::TextWrapped("%s", cumulativeStdout.c_str());
    if (font) ImGui::PopFont();
  }
  ImGui::EndTabItem();
}


// ─────────────────────────────────────────────────────────────────────────────
// Narration
// ─────────────────────────────────────────────────────────────────────────────
