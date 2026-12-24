#ifndef TRACE_MODEL_H
#define TRACE_MODEL_H

#include <string>
#include <vector>
#include <unordered_map>

enum class ValueKind {
  PRIMITIVE,
  ARRAY,
  STRUCT,
  POINTER,
  OTHER
};

struct RuntimeValue {
  ValueKind kind = ValueKind::PRIMITIVE;
  std::string type_name;
  std::string raw_value;
  std::vector<RuntimeValue> elements; // for arrays
  std::vector<std::pair<std::string, RuntimeValue>> fields; // for structs
  size_t total = 0;                   // how many elements there are, if they were not all read

  std::string to_string() const;
};

struct ArrayMutation {
  std::string variable_name;
  size_t index = 0;
  std::string prev_value;
  std::string curr_value;
};

struct StepDelta {
  std::vector<std::string> modified_vars;
  std::vector<ArrayMutation> array_mutations;
};

struct StackFrameInfo {
  std::string name;
  std::string file;
  int line = 0;
  std::vector<std::pair<std::string, RuntimeValue>> variables;
};

struct StepRecord {
  int step_number = 0;
  std::string file;
  int line = 0;
  int col = 0;
  std::string function_name;
  std::vector<StackFrameInfo> call_stack;
  std::vector<std::pair<std::string, RuntimeValue>> variables;
  StepDelta delta;
  std::string stdout_chunk;

  // What the call that ended just before this step returned, as the debugger
  // shows it; "" if none ended or its value cannot be read. Not a model input.
  std::string return_value;

  // Declaring function of each variable, from the program graph (trace_pipeline).
  std::unordered_map<std::string, std::string> var_scope_names;  // varname → scope
};

// How a run ended. Anything but FINISHED leaves the trace short.
struct RunEnding {
  enum How { FINISHED, CRASHED, STALLED, STEP_LIMIT } how = FINISHED;
  std::string reason;   // of a crash, in words
};
const char *ending_name(RunEnding::How how);   // "finished", "crashed", "stalled", "step limit"

struct ExecutionTrace {
  std::string source_file;
  RunEnding ending;
  std::vector<StepRecord> steps;

  std::string to_json() const;
};

// Compute state mutations between prev_step and curr_step
StepDelta compute_delta(const StepRecord &prev_step, const StepRecord &curr_step);

// Values as a reader expects them. A C array parameter is a pointer, so the trace
// has only its first element: it becomes the caller's array of that name. A Python
// deque is an object with its items as fields: it becomes a list. A std::string is
// a struct: only its text stays. The steps' deltas follow. The render-plan model reads the trace as recorded: call this after planning.
void prepare_for_display(ExecutionTrace &trace);

#endif // TRACE_MODEL_H
