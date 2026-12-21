-- 不启动游戏，验证示例的应用、写盘失败和重新读回路径。
local storage, callback, rows, preview
local refuse_write = false
mod = {
    read_file = function() return storage end,
    write_file = function(_, text)
        if refuse_write then return nil, "mock write failure" end
        storage = text
        return true
    end,
    info = function() end,
    warn = function() end,
    gui = { text = function(line) preview[#preview + 1] = line end },
    settings = { register = function(_, definitions, change)
        rows, callback = definitions, change
        return true
    end },
}

local function start()
    dofile("Resources/lib/main.lua")
    load()
end
local function check_preview(expected)
    preview = {}
    on_gui()
    assert(preview[2] == expected, preview[2])
end

start()
assert(rows[3].min == 1 and rows[3].max == 20)
check_preview("冷色 *****")
assert(callback(2, 3) and callback(3, 20))
check_preview("中性 " .. string.rep("*", 20))
refuse_write = true
assert(callback(1, 0) == false and storage == "1 3 20\n")
check_preview("中性 " .. string.rep("*", 20))
refuse_write = false
assert(callback(1, 0))
check_preview("预览已关闭")
start()
assert(rows[1].value == 0 and rows[2].value == 3 and rows[3].value == 20)
check_preview("预览已关闭")
assert(preview[1]:find("0", 1, true))
print("SettingsTest: apply, rejected save, and restart passed")
