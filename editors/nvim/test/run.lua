-- The plugin in a real Neovim, with a small stand-in for the browser page:
--   nvim --headless -u NONE -l editors/nvim/test/run.lua [path of crix]
-- Needs python3 (the stand-in) and what a C answer needs (clang, lldb-dap).
local root = vim.fn.fnamemodify(debug.getinfo(1, "S").source:sub(2), ":p:h:h:h:h")
vim.opt.runtimepath:append(root .. "/editors/nvim")
vim.cmd("runtime plugin/crix.lua")
local crix = require("crix")

-- Waits for the result, tells which step it shows, obeys "move".
local PAGE = [[
import sys, json, urllib.request as u
host, tok = sys.argv[1].split("/?token=")
at = 0; steps = []; run = 0
def tell():
    m = {"type": "step", "run": run, "step": at, "line": steps[at]["line"], "text": f"step {at}"}
    u.urlopen(u.Request(host + "/message", json.dumps(m).encode(), {"X-Crix-Token": tok}))
for l in u.urlopen(f"{host}/events?token={tok}"):
    if not l.startswith(b"data:"): continue
    m = json.loads(l[5:])
    if m["type"] == "result": steps = m["steps"]; run = m["run"]; at = 0; tell()
    elif m["type"] == "move" and steps: at = max(0, min(len(steps) - 1, at + m["by"])); tell()
]]

local notes, opened, page = {}, 0, nil
vim.notify = function(text) notes[#notes + 1] = text end
crix.setup({ cmd = arg and arg[1], open = function(url)
  opened = opened + 1
  page = vim.fn.jobstart({ "python3", "-c", PAGE, url })
end })

local function finish(code)
  crix.stop()
  if page then vim.fn.jobstop(page) end
  os.exit(code)
end
local function check(what, ok)
  if ok then return print("ok " .. what .. "\n") end
  print("FAILED " .. what .. "; notes: " .. vim.inspect(notes) .. "\n")
  finish(1)
end
local function marks(buf) return vim.api.nvim_buf_get_extmarks(buf, vim.api.nvim_create_namespace("crix"), 0, -1, { details = true }) end
local function shows(buf, text)
  return vim.wait(30000, function()
    local m = marks(buf)[1]
    return m ~= nil and m[4].virt_text ~= nil and m[4].virt_text[1][1]:find(text, 1, true) ~= nil
  end, 20)
end
local function noted(text)
  return vim.wait(30000, function() return #notes > 0 and notes[#notes]:find(text, 1, true) ~= nil end, 20)
end
local function buffer(filetype, lines)
  local b = vim.api.nvim_create_buf(true, true)
  vim.api.nvim_set_current_buf(b)
  vim.api.nvim_buf_set_lines(b, 0, -1, false, lines)
  vim.bo[b].filetype = filetype
  return b
end

vim.cmd("CrixNext"); vim.cmd("CrixPrev"); vim.cmd("CrixStop")
check("nothing to step through or stop is no error", #notes == 0)
buffer("text", { "hello" })
vim.cmd("Crix")
check("another kind of file is refused", noted("not a C, C++, Python, Rust or Go file") and opened == 0)

local good = buffer("c", { "// input: n = 2", "int f(int n) {", "    int a = n;", "    return a;", "}" })
vim.cmd("Crix")
check("a run marks the first step", shows(good, "step 0") and opened == 1)
check("at its line", marks(good)[1][2] + 1 == 3)
vim.cmd("CrixNext")
check("next", shows(good, "step 1") and marks(good)[1][2] + 1 == 4)
vim.cmd("CrixPrev")
check("previous", shows(good, "step 0") and #marks(good) == 1)

local bad = buffer("c", { "int f(int n) { return n; }" })
vim.cmd("Crix")
check("no input is explained", noted("// input:"))
check("and nothing is marked", #marks(bad) == 0 and #marks(good) == 0)
vim.api.nvim_set_current_buf(good)
vim.cmd("Crix")
check("the open page is used again", shows(good, "step 0") and opened == 1)

-- A program with its input and a slow answer in files beside it.
notes = {}
vim.cmd("edit " .. root .. "/examples/programs/max_subarray.cpp")
vim.bo.filetype = "cpp"
vim.cmd("CrixCheck")
check("a check shows the run of the failing input", shows(0, "step 0") and #notes == 0)
vim.api.nvim_set_current_buf(good)
vim.cmd("Crix")
check("back to the first file", shows(good, "step 0"))

vim.cmd("CrixStop")
check("stop clears the mark", #marks(good) == 0)
notes = {}
vim.cmd("CrixStop")
check("stopping twice is no error", #notes == 0)
vim.cmd("Crix")
vim.api.nvim_buf_delete(good, { force = true })
check("a buffer closed during a run does no harm", vim.wait(3000, function() return #notes > 0 end) == false)

crix.stop()
crix.setup({ cmd = "/no/such/crix" })
buffer("c", { "// input: n = 2", "int f(int n) { return n; }" })
vim.cmd("Crix")
check("a missing crix is explained", noted("cannot run '/no/such/crix'"))
finish(0)
