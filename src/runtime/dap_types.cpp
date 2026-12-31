#include "runtime/dap_types.h"

#include <dap/serialization.h>

namespace dap {
DAP_IMPLEMENT_STRUCT_TYPEINFO_EXT(
    CrixLaunchRequest,
    LaunchRequest,
    "launch",
    DAP_FIELD(program, "program"),
    DAP_FIELD(cwd, "cwd"),
    DAP_FIELD(stopOnEntry, "stopOnEntry"),
    DAP_FIELD(showReturnValue, "showReturnValue"),
    DAP_FIELD(mode, "mode"),
    DAP_FIELD(initCommands, "initCommands"),
    DAP_FIELD(showGlobalVariables, "showGlobalVariables"),
    DAP_FIELD(outputMode, "outputMode"),
    DAP_FIELD(env, "env")
);
}  // namespace dap

namespace {

// Reads a message out of nothing: visits every field, and one element of every
// array, so that cppdap describes their types.
class TypeVisitor : public dap::Deserializer {
public:
  bool deserialize(dap::boolean *) const override { return true; }
  bool deserialize(dap::integer *) const override { return true; }
  bool deserialize(dap::number *) const override { return true; }
  bool deserialize(dap::string *) const override { return true; }
  bool deserialize(dap::object *) const override { return true; }
  bool deserialize(dap::any *) const override { return true; }

  size_t count() const override { return m_depth < MAX_DEPTH ? 1 : 0; }

  bool array(const std::function<bool(dap::Deserializer *)> &element) const override {
    if (m_depth >= MAX_DEPTH) return true;
    TypeVisitor inner(m_depth + 1);
    return element(&inner);
  }

  bool field(const std::string &, const std::function<bool(dap::Deserializer *)> &value) const override {
    TypeVisitor inner(m_depth);
    return value(&inner);
  }

  TypeVisitor() = default;

private:
  static constexpr int MAX_DEPTH = 3;   // arrays in arrays: a Source holds Sources
  explicit TypeVisitor(int depth) : m_depth(depth) {}
  int m_depth = 0;
};

template <typename... T>
void visit() {
  auto one = [](auto message) {
    TypeVisitor visitor;
    dap::TypeOf<decltype(message)>::type()->deserialize(&visitor, &message);
  };
  (one(T{}), ...);
}

template <typename... Request>
void visit_requests() {
  visit<Request...>();
  visit<typename Request::Response...>();
}

}  // namespace

void load_dap_types() {
  static const bool loaded = [] {
    dap::TypeOf<dap::array<dap::any>>::type();
    visit_requests<dap::InitializeRequest, dap::CrixLaunchRequest, dap::SetFunctionBreakpointsRequest,
                   dap::SetExceptionBreakpointsRequest, dap::SetBreakpointsRequest,
                   dap::ConfigurationDoneRequest, dap::StackTraceRequest, dap::ScopesRequest, dap::VariablesRequest,
                   dap::EvaluateRequest, dap::SetVariableRequest, dap::NextRequest,
                   dap::StepInRequest, dap::StepOutRequest, dap::DisconnectRequest>();
    visit<dap::ErrorResponse, dap::InitializedEvent, dap::StoppedEvent, dap::OutputEvent, dap::TerminatedEvent,
          dap::ExitedEvent>();
    return true;
  }();
  (void)loaded;
}
