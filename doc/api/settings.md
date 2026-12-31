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

同一模组注册多页时，逐页调用 `mod.settings.register_page(title, rows[, on_change])`。每页最多128项，`on_change` 收到当前页内从1开始的行号。卸载模组时会移除它注册的全部页面。

`mod.settings.sync_values(values)` 按注册顺序接收所有页面的当前值。全部值通过校验后才更新显示，并且不会调用 `on_change`。在模组应用预设或从文件重新载入设置后，可用它同步设置菜单。

页面标题、每行的 `label` 和 `choices` 中的每个选项都可以传入语言表，例如
`{ en = "Display", zh = "显示", ru = "Отображение" }`。语言表需要提供 `en`，内核按当前游戏语言选择标签，缺少译文时使用英文。原有的字符串和游戏本地化键仍可使用。

- `title`：列表里显示的页面名称。
- `rows`：按显示顺序排列的设置项，每页 1–128 项。
- `on_change`：可选，用户修改设置时调用的函数。

`register`只适用于单页。内核最多同时容纳128页，Lua Mod和原生Mod共用名额。

## 一个入口下注册多个分类

从TEFKernel 1.5.3和LuaLoader 4.0.11.0起，PC和PE都支持
`mod.settings.register_category(mod_title, category_title, rows[, on_change])`。
同一个Lua Mod的分类共用一个入口，入口显示首个分类提供的模组名。两个标题都可传语言表。
每个分类占一页，回调行号在分类内从1开始。返回时先回到分类列表，再回到模组列表。

```lua
local title = { zh = "我的模组", en = "My Mod" }
mod.settings.register_category(title, { zh = "显示", en = "Display" }, {
    { label = "显示提示", kind = "toggle", value = 1 }
}, function(index, value) show_hint = value == 1 end)
mod.settings.register_category(title, { zh = "工具", en = "Tools" }, {
    { label = "刷新列表", kind = "action" }
}, function(index, value) refresh_list() end)
```

操作按钮仅用于分类页，必须提供回调。每次点击都传入行号和0。调用`sync_values`时跳过按钮，其余值按分类注册顺序和行顺序排列。

## 设置项怎么写

每项都要填写`label`和`kind`。除操作按钮外，还要填写有效范围内的整数初始值`value`。

| `kind` | 控件 | `value` 怎么填 | 额外字段 |
|---|---|---|---|
| `toggle` | 开关 | `0` 关闭，`1` 开启，不用 `true` / `false` | 无 |
| `choice` | 下拉菜单 | 选项序号，从 `1` 开始 | `choices`：2–12 个选项 |
| `integer` | 整数输入框 | `min` 到 `max`，含两端 | `min`、`max`：整数上下限 |
| `action` | 操作按钮 | 省略 | 仅分类页，需提供回调 |

## 改值和保存

上面的 `change_setting` 就是传给 `register` 的回调。比如用户修改第 2 行「档位」时，它会把新值存进 `quality`。如果 Mod 不需要接收改动，可以省略第三个参数。

`on_change(index, value)` 的 `index` 是行号，从 `1` 开始；`value` 是用户提交的新值。注册时填的初始值不会触发回调，提交相同的值也不会触发。回调返回 `false` 或抛错时，菜单保留旧值；不写 `return` 也可以接受修改。

LuaLoader 只记住菜单中的当前值，不会替 Mod 应用、保存或重载。要让修改立即生效，在回调里更新 Mod 自己的变量；要在重启后保留，就在 `load()` 里先读保存值，再用它注册页面。保存失败时可在回调里返回 `false`，避免菜单显示一个没保存成功的值。
