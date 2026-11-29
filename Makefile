CXX      = clang++
CXXFLAGS = -g -std=c++17 -I./include -I./include/common -I./include/static -I./include/runtime -I./include/visualizer -I./include/visualizer/imgui -I./include/report -I/usr/include -Wall -Wextra -fexceptions \
           $(shell llvm-config --cxxflags | sed 's/-fno-exceptions//g') \
           $(shell pkg-config --cflags libdw 2>/dev/null) \
           $(shell pkg-config --cflags vulkan sdl3 2>/dev/null)
LDFLAGS  = $(shell llvm-config --ldflags) \
           $(shell pkg-config --libs libdw 2>/dev/null || echo "-ldw -lelf") \
           -lcppdap -ljsoncpp -lpthread \
           -lvulkan -lSDL3 -limgui

SLANGC   = /opt/slang/bin/slangc

BUILD_DIR = build

SRC = src/main.cpp \
      src/common/compiler_helper.cpp \
      src/common/trace_model.cpp \
      src/common/track_spec.cpp \
      src/common/graph_snapshot.cpp \
      src/static/lsp_analyzer.cpp \
      src/static/lsif_analyzer.cpp \
      src/runtime/runtime_analyze.cpp \
      src/runtime/graph_snapshotter.cpp \
      src/runtime/var_scorer.cpp \
      src/runtime/complexity_estimator.cpp \
      src/runtime/topology_detector.cpp \
      src/runtime/behavior_analyzer.cpp \
      src/runtime/topology_inferrer.cpp \
      src/runtime/harness_generator.cpp \
      src/report/report.cpp \
      src/visualizer/anim_engine.cpp \
      src/visualizer/trace_visual_adapter.cpp \
      src/visualizer/vk_context.cpp \
      src/visualizer/vk_pipeline.cpp \
      src/visualizer/scene_renderer.cpp \
      src/visualizer/visualizer_app.cpp \
      src/visualizer/ui_overlay.cpp \
      src/visualizer/ui_overlay_arena.cpp \
      src/visualizer/imgui/imgui_impl_sdl3.cpp \
      src/visualizer/imgui/imgui_impl_vulkan.cpp

# Mirror source tree under build/
OBJ = $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(SRC))
OUT = $(BUILD_DIR)/crix

SHADERS_SLANG = shaders/bar_visualizer.slang
SHADERS_SPV   = $(BUILD_DIR)/shaders/bar_visualizer.vert.spv \
                $(BUILD_DIR)/shaders/bar_visualizer.frag.spv

# Collect every subdirectory that will hold .o or .spv files
OBJ_DIRS = $(sort $(dir $(OBJ)) $(BUILD_DIR)/shaders)

# ── Top-level targets ──────────────────────────────────────────────────────────

all: $(OBJ_DIRS) shaders $(OUT)

shaders: $(SHADERS_SPV)

# ── Create output directories ──────────────────────────────────────────────────

$(OBJ_DIRS):
	mkdir -p $@

# ── Shader compilation ─────────────────────────────────────────────────────────

$(BUILD_DIR)/shaders/bar_visualizer.vert.spv: $(SHADERS_SLANG) | $(BUILD_DIR)/shaders
	@if [ -x "$(SLANGC)" ]; then \
		$(SLANGC) $< -target spirv -entry vertexMain -stage vertex -o $@ && cp $@ shaders/bar_visualizer.vert.spv; \
	elif [ -f shaders/bar_visualizer.vert.spv ]; then \
		cp shaders/bar_visualizer.vert.spv $@; \
	else \
		echo "Error: slangc not found and no precompiled shader present"; exit 1; \
	fi

$(BUILD_DIR)/shaders/bar_visualizer.frag.spv: $(SHADERS_SLANG) | $(BUILD_DIR)/shaders
	@if [ -x "$(SLANGC)" ]; then \
		$(SLANGC) $< -target spirv -entry fragmentMain -stage fragment -o $@ && cp $@ shaders/bar_visualizer.frag.spv; \
	elif [ -f shaders/bar_visualizer.frag.spv ]; then \
		cp shaders/bar_visualizer.frag.spv $@; \
	else \
		echo "Error: slangc not found and no precompiled shader present"; exit 1; \
	fi

# ── Link ───────────────────────────────────────────────────────────────────────

$(OUT): $(OBJ)
	$(CXX) $(OBJ) -o $@ $(LDFLAGS)
	@echo "Built: $@"

# ── Compile (pattern rule, mirroring src tree) ─────────────────────────────────

$(BUILD_DIR)/%.o: %.cpp | $(OBJ_DIRS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# ── Utility ────────────────────────────────────────────────────────────────────

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean shaders
