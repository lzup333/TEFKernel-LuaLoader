# 游戏内设置 `mod.settings`

用 `mod.settings.register` 把 Lua Mod 的设置加到 PC 和 PE 的「模组设置」菜单。建议在 `load()` 中注册，卸载 Mod 时页面会自动移除。

## 最小示例

```lua
local enabled = 1
local quality = 1
local amount = 5

local function change_setting(index, value)
    if index == 1 then
        enabled = value
    elseif index == 2 then
        quality = value
    elseif index == 3 then
        amount = value
    end
end

function load()
    local rows = {
        { label = "启用", kind = "toggle", value = enabled },
        { label = "档位", kind = "choice", choices = { "低", "高" }, value = quality },
        { label = "数量", kind = "integer", min = 1, max = 20, value = amount },
    }
    local ok, err = mod.settings.register("我的设置", rows, change_setting)
    if not ok then
        mod.warn(err)
    end
end
```

## 注册页面

`mod.settings.register(title, rows[, on_change])` 成功返回 `true`，失败返回 `nil, err`。

- `title`：列表里显示的页面名称。
- `rows`：按显示顺序排列的设置项，每页 1–128 项。
- `on_change`：可选，用户修改设置时调用的函数。

每个 Lua Mod 可注册一页。新版内核最多同时容纳 128 页，Lua Mod 和原生 Mod 共用名额。标题、行标签和下拉选项都可以直接写文字，也可以填已注册的本地化键。

## 设置项怎么写

每项都要填写 `label`（名称）、`kind`（控件类型）和 `value`（初始值）。`value` 必须是整数，且在该控件的有效范围内。

| `kind` | 控件 | `value` 怎么填 | 额外字段 |
|---|---|---|---|
| `toggle` | 开关 | `0` 关闭，`1` 开启，不用 `true` / `false` | 无 |
| `choice` | 下拉菜单 | 选项序号，从 `1` 开始 | `choices`：2–12 个选项 |
| `integer` | 整数输入框 | `min` 到 `max`，含两端 | `min`、`max`：整数上下限 |

## 改值和保存

上面的 `change_setting` 就是传给 `register` 的回调。比如用户修改第 2 行「档位」时，它会把新值存进 `quality`。如果 Mod 不需要接收改动，可以省略第三个参数。

`on_change(index, value)` 的 `index` 是行号，从 `1` 开始；`value` 是用户提交的新值。注册时填的初始值不会触发回调，提交相同的值也不会触发。回调返回 `false` 或抛错时，菜单保留旧值；不写 `return` 也可以接受修改。

LuaLoader 只记住菜单中的当前值，不会替 Mod 应用、保存或重载。要让修改立即生效，在回调里更新 Mod 自己的变量；要在重启后保留，就在 `load()` 里先读保存值，再用它注册页面。保存失败时可在回调里返回 `false`，避免菜单显示一个没保存成功的值。
