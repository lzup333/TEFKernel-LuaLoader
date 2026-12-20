# 游戏内界面

定义全局 `on_gui()` 后，LuaLoader 会创建一个可拖动窗口，并在游戏绘制时调用它。
使用 `mod.gui` 添加控件：

```lua
local count = 0

function on_gui()
    mod.gui.text("我的 Mod")
    mod.gui.separator()

    if mod.gui.button("点击") then
        count = count + 1
    end

    mod.gui.text("点击次数：" .. count)
end
```

## 常用控件

| 函数 | 用法 |
|---|---|
| `text(text)` | 显示文字 |
| `button(text)` | 点击后返回 `true` |
| `checkbox(text, value)` | 返回勾选状态 |
| `slider(text, value, min, max)` | 返回新数值 |
| `input_text(text, value)` | 返回编辑后的文字 |
| `separator()`、`spacing()` | 分隔或留空 |
| `same_line()` | 下一个控件接在同行 |
| `progress_bar(value)` | 显示 0 到 1 的进度 |

控件每帧绘制一次。把控件返回值存进 Lua 变量，就能保留它的状态。

## 显示和位置

默认窗口可通过 `mod.gui.show()`、`hide()`、`toggle()` 和 `is_visible()` 控制。
`set_pos(x, y)` 设置位置，`set_width(width)` 设置宽度。

需要多个窗口时，在 `load()` 中创建具名窗口：

```lua
local function draw_settings(window)
    mod.gui.text("设置")
    if mod.gui.button("关闭") then
        window:hide()
    end
end

function load()
    mod.gui.window {
        id = "settings",
        title = "设置",
        visible = false,
        draw = draw_settings,
    }
end
```

窗口句柄支持 `show`、`hide`、`toggle`、`is_visible`、`set_pos`、`set_size`、`set_title` 和 `destroy`。

## 图片、滚动区和物品格

图片放在 Mod 目录内，用 `load_image(path)` 加载，再用 `image(id, x, y, width, height)` 绘制。
另有 `image_fit`、`nine_slice` 和 `image_button`。

长列表可用 `begin_scroll(id, x, y, width, height, content_width, content_height)` 与 `end_scroll()`。
每次 begin 都要配一个 end。

`item_slot(id)` 可绘制游戏物品格并复用原版拖放操作。`get_item_slot`、`set_item_slot` 和
`clear_item_slot` 用于在回调外读写槽位。物品格内容是运行时数据，不会自动存档，也不会在窗口销毁时返还物品。

其它绘制方法包括 `text_wrapped`、`rect`、`text_at`、`button_at`、`set_style` 和 `set_skin`。
