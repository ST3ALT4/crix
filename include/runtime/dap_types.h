#ifndef CRIX_DAP_TYPES_H
#define CRIX_DAP_TYPES_H

#include <dap/protocol.h>
#include <dap/typeof.h>

namespace dap {

// `launch` with the fields of the adapters CRIX uses.
struct CrixLaunchRequest : public LaunchRequest {
  string program;
  string cwd;
  boolean stopOnEntry = false;
  optional<boolean> showReturnValue;     // debugpy
  optional<string> mode;                 // dlv: "exec" to debug a prebuilt binary
  optional<array<string>> initCommands;  // lldb-dap: run before the target is created
  optional<boolean> showGlobalVariables; // dlv
  optional<string> outputMode;           // dlv
  optional<object> env;                  // debugpy
};

DAP_DECLARE_STRUCT_TYPEINFO(CrixLaunchRequest);

}  // namespace dap

// cppdap describes each message type on first use and keeps the descriptions in
// one list without a lock. A session's receiving thread and its sender can then
// append at the same time, which corrupts the heap. Call this before a session
// starts: it describes every type CRIX uses, on one thread.
void load_dap_types();

#endif  // CRIX_DAP_TYPES_H
