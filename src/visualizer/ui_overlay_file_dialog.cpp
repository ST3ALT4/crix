#include "visualizer/ui_overlay.h"
#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>

namespace {

bool matches_dialog_filter(const std::string& name, FileDialogMode mode) {
  auto dot = name.rfind('.');
  if (dot == std::string::npos) return false;
  std::string ext = name.substr(dot + 1);
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (mode == FileDialogMode::OPEN_SOURCE) {
    return ext == "c" || ext == "cpp" || ext == "cc" || ext == "cxx" ||
           ext == "h" || ext == "hpp" || ext == "rs" || ext == "go" || ext == "py";
  }
  if (mode == FileDialogMode::OPEN_ARENA_JSON || mode == FileDialogMode::SAVE_TRACE_JSON) {
    return ext == "json";
  }
  return true;
}

std::string default_dir_for_mode(FileDialogMode mode) {
  std::error_code ec;
  std::filesystem::path cwd = std::filesystem::current_path(ec);
  if (ec) return ".";
  if (mode == FileDialogMode::OPEN_SOURCE) {
    std::filesystem::path p = cwd / "examples";
    if (std::filesystem::is_directory(p, ec)) return p.lexically_normal().string();
  } else if (mode == FileDialogMode::OPEN_ARENA_JSON) {
    std::filesystem::path p = cwd / "tests" / "fixtures";
    if (std::filesystem::is_directory(p, ec)) return p.lexically_normal().string();
  }
  return cwd.lexically_normal().string();
}

} // namespace

void UIOverlay::refreshFileDialogEntries() {
  m_fileDialog.entries.clear();
  m_fileDialog.error_msg.clear();
  std::error_code ec;
  std::filesystem::path dir(m_fileDialog.current_dir);
  if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
    m_fileDialog.error_msg = "Directory not found: " + m_fileDialog.current_dir;
    return;
  }
  m_fileDialog.current_dir = std::filesystem::weakly_canonical(dir, ec).string();
  if (m_fileDialog.current_dir.empty()) m_fileDialog.current_dir = dir.lexically_normal().string();
  std::snprintf(m_fileDialog.dir_buf, sizeof(m_fileDialog.dir_buf), "%s",
                m_fileDialog.current_dir.c_str());

  for (const auto& entry : std::filesystem::directory_iterator(
           dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
    std::string fname = entry.path().filename().string();
    if (fname.empty() || fname[0] == '.') continue;
    bool is_dir = entry.is_directory(ec);
    if (!is_dir && !m_fileDialog.show_all_files &&
        !matches_dialog_filter(fname, m_fileDialog.mode)) {
      continue;
    }
    uintmax_t sz = 0;
    if (!is_dir) {
      sz = entry.file_size(ec);
      if (ec) sz = 0;
    }
    m_fileDialog.entries.push_back({fname, is_dir, sz});
  }

  std::sort(m_fileDialog.entries.begin(), m_fileDialog.entries.end(),
            [](const FileDialogEntry& a, const FileDialogEntry& b) {
              if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
              std::string la = a.name, lb = b.name;
              for (char& c : la) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
              for (char& c : lb) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
              return la < lb;
            });
  m_fileDialog.needs_refresh = false;
}

void UIOverlay::triggerNativeFileDialog(FileDialogMode mode) {
  if (!m_vkCtx) return;
  if (mode == FileDialogMode::OPEN_SOURCE) {
    static const SDL_DialogFileFilter filters[] = {
        {"Source Code (C, C++, Rust, Go, Python)", "c;cpp;cc;cxx;rs;go;py"},
        {"All Files", "*"}
    };
    m_vkCtx->showOpenFileDialog("open_source", filters, 2,
                                m_fileDialog.current_dir.empty() ? "examples" : m_fileDialog.current_dir);
  } else if (mode == FileDialogMode::OPEN_ARENA_JSON) {
    static const SDL_DialogFileFilter filters[] = {
        {"Arena Testcase JSON", "json"},
        {"All Files", "*"}
    };
    m_vkCtx->showOpenFileDialog("arena_json", filters, 2,
                                m_fileDialog.current_dir.empty() ? "tests/fixtures" : m_fileDialog.current_dir);
  } else {
    static const SDL_DialogFileFilter filters[] = {
        {"CRIX Trace JSON", "json"},
        {"All Files", "*"}
    };
    std::string def = m_fileDialog.current_dir.empty()
                          ? "trace.json"
                          : (std::filesystem::path(m_fileDialog.current_dir) / "trace.json").string();
    m_vkCtx->showSaveFileDialog("export_json", filters, 2, def);
  }
}

void UIOverlay::triggerOpenSourceDialog() {
  if (m_fileDialog.open && m_fileDialog.mode == FileDialogMode::OPEN_SOURCE) return;
  m_fileDialog.mode = FileDialogMode::OPEN_SOURCE;
  if (m_fileDialog.current_dir.empty() || !std::filesystem::is_directory(m_fileDialog.current_dir)) {
    m_fileDialog.current_dir = default_dir_for_mode(FileDialogMode::OPEN_SOURCE);
  }
  m_fileDialog.file_buf[0] = '\0';
  m_fileDialog.selected_name.clear();
  m_fileDialog.error_msg.clear();
  m_fileDialog.show_all_files = false;
  m_fileDialog.needs_refresh = true;
  m_fileDialog.open = true;
}

void UIOverlay::triggerSaveTraceDialog() {
  if (m_fileDialog.open && m_fileDialog.mode == FileDialogMode::SAVE_TRACE_JSON) return;
  m_fileDialog.mode = FileDialogMode::SAVE_TRACE_JSON;
  m_fileDialog.current_dir = default_dir_for_mode(FileDialogMode::SAVE_TRACE_JSON);
  std::snprintf(m_fileDialog.file_buf, sizeof(m_fileDialog.file_buf), "trace.json");
  m_fileDialog.selected_name.clear();
  m_fileDialog.error_msg.clear();
  m_fileDialog.show_all_files = false;
  m_fileDialog.needs_refresh = true;
  m_fileDialog.open = true;
}

void UIOverlay::triggerOpenArenaJsonDialog() {
  if (m_fileDialog.open && m_fileDialog.mode == FileDialogMode::OPEN_ARENA_JSON) return;
  m_fileDialog.mode = FileDialogMode::OPEN_ARENA_JSON;
  m_fileDialog.current_dir = default_dir_for_mode(FileDialogMode::OPEN_ARENA_JSON);
  m_fileDialog.file_buf[0] = '\0';
  m_fileDialog.selected_name.clear();
  m_fileDialog.error_msg.clear();
  m_fileDialog.show_all_files = false;
  m_fileDialog.needs_refresh = true;
  m_fileDialog.open = true;
}

void UIOverlay::renderFileDialogModal(UIPlaybackState& state) {
  (void)state;
  if (!m_fileDialog.open) return;

  if (m_fileDialog.needs_refresh) {
    refreshFileDialogEntries();
  }

  if (!ImGui::IsPopupOpen("CRIXFileDialogModal")) {
    ImGui::OpenPopup("CRIXFileDialogModal");
  }
  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(640, 440), ImGuiCond_Appearing);

  const char* title = (m_fileDialog.mode == FileDialogMode::SAVE_TRACE_JSON)
                          ? "Export Execution Trace JSON###CRIXFileDialogModal"
                      : (m_fileDialog.mode == FileDialogMode::OPEN_ARENA_JSON)
                          ? "Open Arena Testcase JSON###CRIXFileDialogModal"
                          : "Open Source File###CRIXFileDialogModal";

  if (!ImGui::BeginPopupModal(title, &m_fileDialog.open, ImGuiWindowFlags_NoCollapse)) {
    return;
  }

  auto confirm_selection = [&](const std::string& path_str) {
    std::error_code ec;
    std::filesystem::path p(path_str);
    if (p.is_relative()) {
      p = std::filesystem::path(m_fileDialog.current_dir) / p;
    }
    p = p.lexically_normal();

    if (m_fileDialog.mode == FileDialogMode::SAVE_TRACE_JSON) {
      if (p.filename().empty()) {
        m_fileDialog.error_msg = "Enter a file name to save.";
        return;
      }
      m_requestedSavePath = p.string();
      m_fileDialog.open = false;
      ImGui::CloseCurrentPopup();
      return;
    }

    if (std::filesystem::is_directory(p, ec)) {
      m_fileDialog.current_dir = p.string();
      m_fileDialog.file_buf[0] = '\0';
      m_fileDialog.selected_name.clear();
      m_fileDialog.needs_refresh = true;
      return;
    }
    if (!std::filesystem::exists(p, ec)) {
      m_fileDialog.error_msg = "File not found: " + p.string();
      return;
    }
    if (m_fileDialog.mode == FileDialogMode::OPEN_SOURCE) {
      m_requestedFileLoad = p.string();
      m_mode = UIMode::EXPLORER;
    } else if (m_fileDialog.mode == FileDialogMode::OPEN_ARENA_JSON) {
      loadArenaJsonFile(p.string());
    }
    m_fileDialog.open = false;
    ImGui::CloseCurrentPopup();
  };

  if (ImGui::SmallButton("Up (..)")) {
    std::filesystem::path parent = std::filesystem::path(m_fileDialog.current_dir).parent_path();
    if (!parent.empty()) {
      m_fileDialog.current_dir = parent.string();
      m_fileDialog.needs_refresh = true;
    }
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Tests")) {
    m_fileDialog.current_dir = default_dir_for_mode(m_fileDialog.mode);
    m_fileDialog.needs_refresh = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("CWD")) {
    std::error_code ec;
    m_fileDialog.current_dir = std::filesystem::current_path(ec).string();
    m_fileDialog.needs_refresh = true;
  }
  ImGui::SameLine();
  if (ImGui::Checkbox("All files", &m_fileDialog.show_all_files)) {
    m_fileDialog.needs_refresh = true;
  }

  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 52.0f);
  if (ImGui::InputText("##FileDlgDir", m_fileDialog.dir_buf, sizeof(m_fileDialog.dir_buf),
                       ImGuiInputTextFlags_EnterReturnsTrue)) {
    m_fileDialog.current_dir = m_fileDialog.dir_buf;
    m_fileDialog.needs_refresh = true;
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Go")) {
    m_fileDialog.current_dir = m_fileDialog.dir_buf;
    m_fileDialog.needs_refresh = true;
  }

  ImGui::Separator();

  float listH = ImGui::GetContentRegionAvail().y - 76.0f;
  ImGui::BeginChild("FileEntries", ImVec2(0, std::max(120.0f, listH)), true);
  for (const auto& entry : m_fileDialog.entries) {
    std::string label = entry.is_dir ? ("[DIR]  " + entry.name + "/") : ("       " + entry.name);
    bool is_sel = (m_fileDialog.selected_name == entry.name);
    if (ImGui::Selectable(label.c_str(), is_sel, ImGuiSelectableFlags_AllowDoubleClick)) {
      m_fileDialog.selected_name = entry.name;
      m_fileDialog.error_msg.clear();
      if (!entry.is_dir) {
        std::snprintf(m_fileDialog.file_buf, sizeof(m_fileDialog.file_buf), "%s", entry.name.c_str());
      }
      if (ImGui::IsMouseDoubleClicked(0)) {
        if (entry.is_dir) {
          m_fileDialog.current_dir = (std::filesystem::path(m_fileDialog.current_dir) / entry.name).string();
          m_fileDialog.selected_name.clear();
          m_fileDialog.needs_refresh = true;
        } else {
          confirm_selection(entry.name);
        }
      }
    }
    if (!entry.is_dir) {
      ImGui::SameLine(ImGui::GetWindowWidth() - 95.0f);
      if (entry.size < 1024) {
        ImGui::TextDisabled("%llu B", static_cast<unsigned long long>(entry.size));
      } else {
        ImGui::TextDisabled("%.1f KB", static_cast<double>(entry.size) / 1024.0);
      }
    }
  }
  ImGui::EndChild();

  ImGui::TextDisabled("File:");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
  if (ImGui::InputText("##FileDlgInput", m_fileDialog.file_buf, sizeof(m_fileDialog.file_buf),
                       ImGuiInputTextFlags_EnterReturnsTrue) &&
      m_fileDialog.file_buf[0] != '\0') {
    confirm_selection(m_fileDialog.file_buf);
  }

  if (!m_fileDialog.error_msg.empty()) {
    ImGui::TextColored(ImVec4(0.960f, 0.440f, 0.440f, 1.0f), "%s", m_fileDialog.error_msg.c_str());
  } else {
    ImGui::Spacing();
  }

  const char* action_lbl = (m_fileDialog.mode == FileDialogMode::SAVE_TRACE_JSON) ? "Save" : "Open";
  if (ImGui::Button(action_lbl, ImVec2(90, 0))) {
    if (m_fileDialog.file_buf[0] != '\0') {
      confirm_selection(m_fileDialog.file_buf);
    } else if (!m_fileDialog.selected_name.empty()) {
      confirm_selection(m_fileDialog.selected_name);
    } else {
      m_fileDialog.error_msg = "Select a file first.";
    }
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel", ImVec2(90, 0))) {
    m_fileDialog.open = false;
    ImGui::CloseCurrentPopup();
  }
  if (m_vkCtx) {
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 125.0f);
    if (ImGui::Button("System Dialog...", ImVec2(125, 0))) {
      FileDialogMode mode = m_fileDialog.mode;
      m_fileDialog.open = false;
      ImGui::CloseCurrentPopup();
      triggerNativeFileDialog(mode);
    }
  }

  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    m_fileDialog.open = false;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}
