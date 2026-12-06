#ifndef EXPLORER_PANELS_H
#define EXPLORER_PANELS_H

#include "common/trace_model.h"
#include "visualizer/vk_context.h"
#include "imgui.h"
#include <string>
#include <vector>

void render_inspector_code_tab(const StepRecord& step,
                               const std::vector<std::string>& sourceLines,
                               ImFont* font);

void render_inspector_vars_tab(const StepRecord& step,
                               VulkanContext* vkCtx,
                               const std::string& selectedNodeKey,
                               ImFont* font);

void render_inspector_stack_tab(const StepRecord& step, ImFont* font);

void render_inspector_stdout_tab(const std::string& cumulativeStdout,
                                 VulkanContext* vkCtx,
                                 ImFont* font);

#endif // EXPLORER_PANELS_H
