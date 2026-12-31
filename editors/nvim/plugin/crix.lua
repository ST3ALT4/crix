if vim.g.loaded_crix then return end
vim.g.loaded_crix = true

local function command(name, fn, desc)
  vim.api.nvim_create_user_command(name, function() require("crix")[fn]() end, { desc = desc })
end

command("Crix", "run", "Show this answer step by step in the browser")
command("CrixCheck", "check", "Look for a small input on which this answer fails")
command("CrixNext", "next", "CRIX: one step forward")
command("CrixPrev", "prev", "CRIX: one step back")
command("CrixStop", "stop", "Close CRIX")
