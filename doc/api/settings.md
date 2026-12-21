# 游戏内设置 `mod.settings`

在 `load()` 中调用 `mod.settings.register(title, rows[, on_change])`，成功返回 `true`，失败返回 `nil, err`。PC 和 PE 共用接口；每个 Lua Mod 可注册一页，内核最多同时容纳 16 页（包括原生 Mod）。卸载 Lua Mod 时自动移除该页。

```lua
local enabled = 1
function load()
    local ok, err = mod.settings.register("示例设置", {
        { label = "启用", kind = "toggle", value = enabled },
        { label = "档位", kind = "choice", choices = { "低", "高" }, value = 1 },
        { label = "数量", kind = "integer", min = 1, max = 20, value = 5 },
    }, function(index, value)
        if index == 1 then enabled = value end
        return true
    end)
    if not ok then mod.warn(err) end
end
```

每页 1–16 行。开关值是整数 `0/1`，下拉有 2–12 项、从 `1` 开始编号；整数范围含两端。标题、标签和选项可用显示文本或已注册的本地化键。`on_change(index, value)` 的行号从 `1` 开始，返回 `false` 或抛错时拒绝更改；初始值和重复值不触发回调。加载器只保存页面当前值，不自动写盘或重载 Mod。需要持久化时由 Mod 读取初始值，并在回调中保存、应用。
