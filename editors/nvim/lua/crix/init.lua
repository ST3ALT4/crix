-- Drives `crix --serve --stdio`: sends it the buffer and highlights the line
-- the page is at. Messages: docs/PROTOCOL.md.
local M = {}

local LANGUAGES = { c = "c", cpp = "cpp", python = "python", rust = "rust", go = "go" }
local ns = vim.api.nvim_create_namespace("crix")

M.config = {
  cmd = nil, -- path of crix; default: the build next to this plugin, else `crix` on PATH
  args = {}, -- more arguments, e.g. { "--max-steps=2000" }
  open = nil, -- function(url) that opens the page; default: vim.ui.open
}

local job, url, buf
local partial = ""

function M.setup(opts) M.config = vim.tbl_extend("force", M.config, opts or {}) end

local function notify(text, level) vim.notify("CRIX: " .. text, level or vim.log.levels.INFO) end

local function executable()
  if M.config.cmd then return vim.fn.expand(M.config.cmd) end
  local here = debug.getinfo(1, "S").source:sub(2)
  local built = vim.fn.fnamemodify(here, ":p:h:h:h:h:h") .. "/build/crix"
  return vim.fn.executable(built) == 1 and built or "crix"
end

local function clear()
  if buf and vim.api.nvim_buf_is_valid(buf) then vim.api.nvim_buf_clear_namespace(buf, ns, 0, -1) end
end

local function show_line(line, text)
  clear()
  if not (buf and vim.api.nvim_buf_is_valid(buf)) then return end
  if line < 1 or line > vim.api.nvim_buf_line_count(buf) then return end
  vim.api.nvim_buf_set_extmark(buf, ns, line - 1, 0, { line_hl_group = "CrixLine", sign_text = "▶", sign_hl_group = "CrixSign",
    virt_text = text and text ~= "" and { { "  " .. text, "CrixText" } } or nil })
  for _, win in ipairs(vim.fn.win_findbuf(buf)) do
    -- Scroll windows that show the file, but leave the cursor of the one being typed in.
    if win ~= vim.api.nvim_get_current_win() then pcall(vim.api.nvim_win_set_cursor, win, { line, 0 }) end
  end
end

local function send(message)
  if job then vim.fn.chansend(job, vim.json.encode(message) .. "\n") end
end

local function open_page()
  if M.config.open then return M.config.open(url) end
  local _, err = vim.ui.open(url)
  if err then notify("open " .. url .. " in a browser") end
end

local handlers = {
  ready = function(m)
    url = m.url
    send({ type = "show" })
  end,
  pages = function(m)
    if m.open == 0 then open_page() end
  end,
  step = function(m) show_line(m.line or 0, m.text) end,
  error = function(m)
    clear()
    if m.stage ~= "cancelled" then notify(m.message, vim.log.levels.ERROR) end
  end,
}

local function on_stdout(_, data)
  data[1] = partial .. data[1]
  partial = table.remove(data)
  for _, line in ipairs(data) do
    -- A result is large and only for the page.
    local ok, m = pcall(vim.json.decode, line)
    if ok and handlers[m.type] then handlers[m.type](m) end
  end
end

local function start()
  if job then return true end
  local cmd = vim.list_extend({ executable(), "--serve", "--stdio" }, M.config.args)
  local errors = {}
  partial, url = "", nil
  local id
  local ok, started = pcall(vim.fn.jobstart, cmd, {
    on_stdout = on_stdout,
    on_stderr = function(_, data) vim.list_extend(errors, data) end,
    on_exit = function(_, code)
      if job ~= id then return end -- stopped by us
      job = nil
      clear()
      if code ~= 0 then notify(vim.trim(table.concat(errors, "\n")), vim.log.levels.ERROR) end
    end,
  })
  if not ok or started <= 0 then
    notify("cannot run '" .. cmd[1] .. "'. Build CRIX, or set cmd in require('crix').setup()", vim.log.levels.ERROR)
    return false
  end
  id, job = started, started
  return true
end

function M.run()
  local language = LANGUAGES[vim.bo.filetype]
  if not language then return notify("this is not a C, C++, Python, Rust or Go file", vim.log.levels.WARN) end
  clear()
  buf = vim.api.nvim_get_current_buf()
  if not start() then return end
  local code = table.concat(vim.api.nvim_buf_get_lines(buf, 0, -1, false), "\n") .. "\n"
  send({ type = "run", language = language, code = code })
  if url then send({ type = "show" }) end
end

function M.next() send({ type = "move", by = 1 }) end
function M.prev() send({ type = "move", by = -1 }) end

function M.stop()
  if not job then return end
  local id = job
  job = nil
  vim.fn.jobstop(id)
  clear()
end

vim.api.nvim_set_hl(0, "CrixLine", { link = "CursorLine", default = true })
vim.api.nvim_set_hl(0, "CrixText", { link = "DiagnosticVirtualTextInfo", default = true })
vim.api.nvim_set_hl(0, "CrixSign", { link = "DiagnosticInfo", default = true })

return M
