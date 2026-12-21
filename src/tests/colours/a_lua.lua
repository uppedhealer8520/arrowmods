local names = { "red", "orange", "yellow", "lime", "green", "maroon", "teal", "cyan", "blue", "navy", "purple",
  "magenta", "pink", "white", "grey", "brown" }
for _, n in ipairs(names) do arrows.log(n .. " " .. arrows.colour(n)) end
arrows.log("case " .. arrows.colour("Cyan") .. " " .. arrows.colour("GRAY"))
for _, n in ipairs({ "#00e5cc", "black", "" }) do arrows.log("bad " .. tostring(pcall(arrows.colour, n))) end
