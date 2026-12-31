# 按键和触摸按钮

注册一次操作，LuaLoader 会按平台接好输入。Mod 不需要逐帧查询按键状态。

```lua
local function open_panel()
    mod.gui.toggle("main")
end

function load()
    mod.controls.register {
        id = "open_panel",
        name = "Hello：打开面板",
        key = "K",
        icon = "open_panel.png",
        on_press = open_panel,
    }
end
```

- PC 使用 `key` 设置默认键位；玩家可在游戏控制设置中修改。
- Android 使用 `icon` 显示触摸按钮。图标是放在 Mod `Image/` 目录中的 PNG。请在游戏的触控布局编辑器中把 Mod 动作绑定到独立按钮或轮盘子项；注册不会自动在屏幕上放一个按钮。
- 在 PE 1.4.6 中，Mod 动作拥有独立编号，选中后直接写入原版布局。重启后，TEFKernel 按布局、槽位和 Mod 动作 ID 恢复绑定；原版布局分享码不包含 Mod 绑定。
- `name` 是设置界面和触摸按钮显示的名称，建议带上 Mod 名称。
- `on_press(id)` 和 `on_release(id)` 分别在按下、松开时调用；至少设置一个。

`id` 在同一个 Mod 内唯一，只用于标记这项操作。注册在 `load()` 中完成，卸载 Mod 时自动清理。

PE 的 `name` 支持字符串或语言表，例如 `{ en = "Tool menu", zh = "工具菜单" }`。语言表需要提供 `en`。内核切换显示语言时保留同一个按键 ID 和玩家布局。
