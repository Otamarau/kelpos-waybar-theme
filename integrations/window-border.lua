-- Muted grey-green active window border for the laptop theme.
-- Load after the main appearance settings in hyprland.lua.
hl.config({
    general = {
        col = {
            active_border = {
                colors = { "rgba(303C33FF)", "rgba(303C33FF)" },
                angle = 45,
            },
        },
    },
})
