#include "runtime/trace_pipeline.h"
#include "common/compiler_helper.h"

#include <iostream>

std::string TracePipelineResult::lsp_status() const {
  return symbols.empty() ? "no symbols" : (std::to_string(symbols.size()) + " symbols");
}

TracePipelineResult run_trace_pipeline(
    const TracePipelineConfig &cfg,
    const std::function<void(TracePipelineStage)> &on_stage) {
  auto stage = [&](TracePipelineStage s) {
    if (on_stage) on_stage(s);
  };
  TracePipelineResult out;

  // ── 1. LSP symbols (non-fatal) ────────────────────────────────────────────
  stage(TracePipelineStage::LSP);
  if (!cfg.precomputed_symbols.empty()) {
    out.symbols = cfg.precomputed_symbols;
  } else {
    LspConfig lsp_cfg;
    lsp_cfg.server_cmd = cfg.lsp_server_cmd.empty() ? detect_lsp_server(cfg.source_path)
                                                    : cfg.lsp_server_cmd;
    if (cfg.verbose) std::cerr << "[lsp] using server: " << lsp_cfg.server_cmd << "\n";
    out.symbols = lsp_analyze(cfg.source_path, lsp_cfg);
    if (cfg.verbose) {
      if (out.symbols.empty()) {
        std::cerr << "[lsp] no symbols — continuing without LSP annotations\n";
      } else {
        std::cerr << "[lsp] " << out.symbols.size() << " symbol(s) extracted\n";
      }
    }
  }

  // ── 2. Compile ────────────────────────────────────────────────────────────
  stage(TracePipelineStage::COMPILE);
  CompiledTarget target = prepare_target(cfg.source_path);
  if (!target.success) {
    out.failure = TracePipelineResult::Failure::COMPILE;
    out.error_message = target.error_message;
    return out;
  }

  // ── 3. DAP trace ──────────────────────────────────────────────────────────
  stage(TracePipelineStage::TRACE);
  RuntimeConfig rcfg;
  rcfg.max_steps = cfg.max_steps;
  rcfg.adapter_path = cfg.adapter_path.empty() ? detect_dap_adapter(cfg.source_path)
                                               : cfg.adapter_path;
  rcfg.mid_run_overrides = cfg.mid_run_overrides;
  RuntimeResult res = runtime_analyze_dap(target.binary_path, cfg.source_path, cfg.prog_args, rcfg);
  target.cleanup();
  if (!res.success) {
    out.failure = TracePipelineResult::Failure::TRACE;
    out.error_message = res.error_message;
    return out;
  }

  // ── 4. Annotate ───────────────────────────────────────────────────────────
  out.trace = std::move(res.trace);
  if (!out.symbols.empty()) annotate_trace(out.trace, out.symbols);
  return out;
}
