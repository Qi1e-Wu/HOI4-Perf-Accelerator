-- Reduce only the number of map icons processed for grouping per frame.
-- Never raise a stricter limit from an earlier mod.
local graphics = NDefines_Graphics and NDefines_Graphics.NGraphics
if graphics and graphics.MAPICON_GROUP_PASSES and graphics.MAPICON_GROUP_PASSES > 6 then
    graphics.MAPICON_GROUP_PASSES = 6
    -- The release build may buffer stdout until a clean shutdown.
    if print and graphics.MAPICON_GROUP_PASSES == 6 then
        print("MAC_RUNTIME_V2 icon_budget=6")
    end
end
