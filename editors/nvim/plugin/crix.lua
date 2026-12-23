if vim.g.loaded_crix then return end
vim.g.loaded_crix = true

local function command(name, fn, desc)
  vim.api.nvim_create_user_command(name, function() require("crix")[fn]() end, { desc = desc })
end

command("Crix", "run", "Show this LeetCode answer step by step in the browser")
command("CrixNext", "next", "CRIX: one step forward")
command("CrixPrev", "prev", "CRIX: one step back")
command("CrixStop", "stop", "Close CRIX")
