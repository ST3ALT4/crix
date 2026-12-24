#include "runtime/debug_adapter.h"
#include "common/compiler_helper.h"
#include "runtime/pipe_stream.h"

#include <dap/network.h>

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <sys/select.h>
#include <unistd.h>

namespace {

// debugpy's debuggee side answers each request in two small writes, and Nagle's
// algorithm then holds the second for 40 ms: a second per step on a nested
// list. This turns it off for the debugger's connection.
const char DEBUGPY_SITE[] = R"(import socket
_connect = socket.socket.connect
def _connect_nodelay(self, address):
    socket.socket.connect = _connect
    _connect(self, address)
    try:
        self.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    except OSError:
        pass
socket.socket.connect = _connect_nodelay
)";

// lldb shows a Rust Vec or HashMap as an opaque struct. The Rust toolchain ships
// formatters for them, but its RefCell one has no children under lldb-dap.
const char RUST_FORMATTERS[] = R"(class RefCell:
    def __init__(self, obj, _dict):
        self.obj = obj.GetNonSyntheticValue()
    def num_children(self):
        return 1
    def get_child_index(self, name):
        return 0 if name == "value" else -1
    def get_child_at_index(self, index):
        cell = self.obj.GetChildMemberWithName("value").GetNonSyntheticValue()
        return cell.GetChildMemberWithName("value") if index == 0 else None
    def update(self):
        pass
    def has_children(self):
        return True
def __lldb_init_module(debugger, _dict):
    debugger.HandleCommand('type synthetic add -w crix -l crix_rust.RefCell -x "^core::cell::RefCell<.+>$"')
    debugger.HandleCommand("type category enable crix")
)";

// dlv only speaks DAP over TCP: read "DAP server listening at: HOST:PORT" from
// its stdout, connect, and keep draining stdout so dlv never blocks on a full pipe.
std::shared_ptr<dap::ReaderWriter> connect_tcp_adapter(crix::Subprocess &child, std::string &error) {
  std::string line;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (line.find('\n') == std::string::npos) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0) { error = "timed out waiting for the DAP server address"; return nullptr; }
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(child.stdout_fd(), &rfds);
    timeval tv{static_cast<time_t>(left / 1000), static_cast<suseconds_t>((left % 1000) * 1000)};
    if (select(child.stdout_fd() + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
    char buf[256];
    ssize_t n = read(child.stdout_fd(), buf, sizeof(buf));
    if (n <= 0) { error = "adapter exited before printing its address"; return nullptr; }
    line.append(buf, static_cast<size_t>(n));
  }
  const size_t colon = line.rfind(':', line.find('\n'));
  const int port = colon == std::string::npos ? 0 : std::atoi(line.c_str() + colon + 1);
  if (port <= 0) { error = "could not parse the DAP server address: " + line; return nullptr; }

  // Ends when dlv closes its stdout. Not joined: a child of the program may keep it open.
  std::thread([out = child.take_stdout()] {
    char sink[512];
    while (read(out.get(), sink, sizeof(sink)) > 0) {}
  }).detach();

  auto rw = dap::net::connect("127.0.0.1", port, 5000);
  if (!rw) error = "could not connect to the DAP server on port " + std::to_string(port);
  return rw;
}

}  // namespace

// ── Launching ────────────────────────────────────────────────────────────────

void make_python_hook(const std::string &adapter, bool rust, std::optional<PythonHook> &hook) {
  if (adapter == "debugpy") hook.emplace("sitecustomize", DEBUGPY_SITE);
  if (rust) hook.emplace("crix_rust", RUST_FORMATTERS);
}

// PYTHONDONTWRITEBYTECODE: no __pycache__ in the hook's folder (lldb runs Python too).
std::vector<std::string> adapter_command(const std::string &adapter, const std::string &py_hook) {
  if (adapter == "debugpy") {
    std::vector<std::string> cmd = {python_program(), "-m", "debugpy.adapter"};
    if (!py_hook.empty()) {
      const char *old = std::getenv("PYTHONPATH");
      cmd.insert(cmd.begin(), {"env", "PYTHONDONTWRITEBYTECODE=1", "PYTHONPATH=" + py_hook + (old && *old ? std::string(":") + old : "")});
    }
    return cmd;
  }
  if (adapter == "dlv-dap") return {"dlv", "dap", "--listen=127.0.0.1:0"};
  // Without this lldb downloads libc's debug symbols (Arch sets a debuginfod
  // server), which stalls a run for seconds to minutes and is never shown.
  return {"env", "-u", "DEBUGINFOD_URLS", "PYTHONDONTWRITEBYTECODE=1", adapter};
}

std::vector<std::string> rust_init_commands(const std::string &hook_dir) {
  std::vector<std::string> out;
  std::string sysroot = crix::Subprocess::spawn({"rustc", "--print", "sysroot"}, true).read_all();
  while (!sysroot.empty() && std::isspace(static_cast<unsigned char>(sysroot.back()))) sysroot.pop_back();
  const std::string lookup = sysroot + "/lib/rustlib/etc/lldb_lookup.py";
  if (!sysroot.empty() && access(lookup.c_str(), R_OK) == 0) out.push_back("command script import \"" + lookup + "\"");
  if (!hook_dir.empty()) out.push_back("command script import \"" + hook_dir + "/crix_rust.py\"");
  return out;
}

std::shared_ptr<dap::ReaderWriter> connect_adapter(const std::string &adapter, crix::Subprocess &child, std::string &error) {
  if (adapter != "dlv-dap") return std::make_shared<PipeStream>(child.take_stdout(), child.take_stdin());
  child.close_stdin();   // dlv doesn't read it
  return connect_tcp_adapter(child, error);
}

// ── Watching and ending ──────────────────────────────────────────────────────

AdapterWatchdog::AdapterWatchdog(pid_t pid) : m_pid(pid) {
  long mb = 3072;
  if (const char *env = std::getenv("CRIX_ADAPTER_MAX_MB")) mb = std::max(64L, std::atol(env));
  m_limit_mb = mb;
  m_thread = std::thread([this] { run(); });
}

void AdapterWatchdog::stop() {
  m_stop = true;
  if (m_thread.joinable()) m_thread.join();
}

std::string AdapterWatchdog::message() const {
  return "Trace stopped: the debug adapter used more than " + std::to_string(m_limit_mb) +
         " MB of memory (limit: CRIX_ADAPTER_MAX_MB).";
}

// Running or sleeping; a zombie or a missing process is dead (never reaped here).
bool AdapterWatchdog::alive() const {
  std::ifstream f("/proc/" + std::to_string(m_pid) + "/stat");
  std::string line;
  if (!std::getline(f, line)) return false;
  const size_t paren = line.rfind(')');
  return paren != std::string::npos && paren + 2 < line.size() && line[paren + 2] != 'Z' && line[paren + 2] != 'X';
}

void AdapterWatchdog::run() {
  const long page = sysconf(_SC_PAGESIZE);
  const std::string statm = "/proc/" + std::to_string(m_pid) + "/statm";
  while (!m_stop) {
    if (!alive()) {
      m_dead = true;
      return;
    }
    std::ifstream f(statm);
    long size = 0, resident = 0;
    if (f >> size >> resident && resident * page / (1024 * 1024) > m_limit_mb) {
      m_tripped = true;
      crix::kill_tree(m_pid);
      m_dead = true;   // pending requests give up (await_response) and the step loop ends
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}
