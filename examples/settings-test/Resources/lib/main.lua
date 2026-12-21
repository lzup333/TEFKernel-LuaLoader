local filename = "settings-test.txt"
local names = { "冷色", "暖色", "中性" }
local values = { 1, 1, 5 }
local changes = 0

function load()
    local saved = mod.read_file(filename)
    if saved then
        local a, b, c = saved:match("^([01]) ([123]) (%d+)\n$")
        c = tonumber(c)
        if a and c and c >= 1 and c <= 20 then
            values = { tonumber(a), tonumber(b), c }
        end
    end
    mod.info(("[SettingsTest] startup: toggle=%d choice=%d number=%d"):format(table.unpack(values)))
    local ok, err = mod.settings.register("Lua 设置联测", {
        { label = "显示预览", kind = "toggle", value = values[1] },
        { label = "预览配色", kind = "choice", choices = names, value = values[2] },
        { label = "预览星数", kind = "integer", min = 1, max = 20, value = values[3] },
    }, function(index, value)
        local next_values = { table.unpack(values) }
        next_values[index] = value
        local written, write_err = mod.write_file(filename, ("%d %d %d\n"):format(table.unpack(next_values)))
        if not written then
            mod.warn("[SettingsTest] save rejected: " .. tostring(write_err))
            return false
        end
        values = next_values
        changes = changes + 1
        mod.info(("[SettingsTest] applied row=%d value=%d"):format(index, value))
        return true
    end)
    if ok then
        mod.info("[SettingsTest] native settings page registered")
    else
        mod.warn("[SettingsTest] " .. tostring(err))
    end
end

function on_gui()
    mod.gui.text(("设置联测 · 本次修改 %d 次"):format(changes))
    if values[1] == 1 then
        mod.gui.text(names[values[2]] .. " " .. string.rep("*", values[3]))
    else
        mod.gui.text("预览已关闭")
    end
end
