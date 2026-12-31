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
| `input_text(label, value, width?, focus?, placeholder?)` | 返回编辑后的文字 |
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

## 自定义窗口

从LuaLoader 4.0.4.0起，给具名窗口设置`custom = true`即可自行绘制背景、标题栏、边框和控件。窗口仍由LuaLoader处理焦点、触摸、层级、滚动、物品格及键盘输入。自定义窗口保留指定的宽高，标题栏拖动和关闭按钮由模组按布局实现。旧预览版的内核画布入口已移除。

```lua
local query = ""
function load()
    local gui = mod.gui
    gui.window {
        id = "filter", x = 80, y = 80, w = 280, h = 160, custom = true,
        draw = function(window, frame)
            if frame.game_menu or frame.options_open then return end
            local x, y = window:get_pos()
            gui.paint.rect(x, y, 280, 160, 0xe023315b)
            gui.paint.text("物品筛选", x + 12, y + 6, 1, 0xffffffff)
            gui.set_cursor(12, 40)
            query = gui.input_text("filter", query, 252)
            gui.set_cursor(12, 96)
            gui.item_slot("sample")
        end,
    }
end
```

`set_cursor(x, y)`以窗口内容区左上角为原点，作用于下一个控件。自定义窗口的内容区从窗口左上角开始。`input_text(label, value, width)`的宽度可省略。

`mod.gui.paint`在绘制回调内使用绝对UI像素，左上角为原点，颜色为`0xAARRGGBB`，默认白色。绘制不会移动控件布局光标。

| 方法 | 用途 |
|---|---|
| `layer()` | 从4.0.5.0开始，在绘制弹窗前开启新层，前一层文字会被新层底图遮挡 |
| `rect(x, y, w, h, color)` | 绘制纯色矩形 |
| `text(label, x, y, scale, color)` | 绘制文字 |
| `image(image, x, y, w, h, color, rotation)` | 绘制本模组的图片ID或游戏Texture2D句柄。4.0.15.0起，Android上的模组图片ID及4.0.17.0起的游戏Texture2D可附加顺时针旋转弧度，默认0，绕目标矩形中心旋转。旋转后超出裁剪区时整张跳过。PC忽略旋转参数。 |
| `image_region(id, sx, sy, sw, sh, x, y, w, h, color, rotation, flip)` | Android 4.0.16.0起，从本模组图片（4.0.17.0起也支持游戏Texture2D句柄）左上角起按整数像素截取源矩形，宽高须为正，越界不绘制。目标位置、可选颜色与旋转同上。4.0.19.0起可选整数`flip`，0为原图（默认），1为水平镜像，2为垂直镜像，3为双向镜像。 |
| `supports_flip` | Android 4.0.19.0起为`true`，可在调用`image_region`前检查是否支持镜像。 |
| `item_icon(item, x, y, size, scale)` | 从4.0.10.0起仅PE可用。传入有效的Terraria.Item句柄，在左上角为(x,y)、边长为size的区域居中绘制原版动态图标和染色层。scale为窗口缩放比例，默认1。调用后可释放句柄。背景、数量和交互由调用方处理。 |
| `input_region(x, y, w, h)` | 在设置了`passthrough = true`的自定义窗口内声明触控区。每帧重新声明，其他区域允许触摸穿过 |
| `item_drag(true)` | Android自绘格子成功拿起原版光标物品后，在拖动期间调用。手指离开窗口时允许原版背包接管。普通`item_slot`已自动处理 |

从4.0.5.0开始，携带物品时焦点跟随拖动目标。无需接收物品的窗口可设置`accept_items = false`，普通点击仍然有效。

从4.0.8.0起，普通点击按绘制顺序从上往下命中。默认`on_gui`窗口覆盖具名窗口时，点击重叠区只会交给默认窗口。收起后只有图标区域挡住点击。已经开始的窗口拖动会持续到松手。

自定义窗口回调的第二个参数含`screen_w`、`screen_h`、`mouse_x`、`mouse_y`、`mouse_down`、`mouse_pressed`、`mouse_released`、`accept_input`、`game_menu`、`options_open`、`inventory_open`和`fancy_ui_open`。仅获得触控的窗口收到按下和松手事件。主菜单和游戏选项打开时暂停自定义窗口输入。

资源包内的图片用`mod.gui.load_resource_image("目录/文件.png")`加载，路径相对模组的Image目录。图片ID可在同一模组的多个窗口中复用。
Android版4.0.18.0起可用`mod.gui.load_resource_image("目录/控件.png", true)`为单张图片开启双线性采样、Clamp边界和MipMap。适合缩放的圆角控件，建议使用高分辨率源图，图集各区域之间留足透明间隔。省略第二个参数或传false仍使用默认像素采样。两种模式分别缓存，桌面端忽略采样选项。

从4.0.9.0起，第五个参数可指定输入框为空且未聚焦时显示的占位文字。省略或传`nil`时沿用`(tap to edit)`，传`""`可隐藏提示。占位文字只用于显示，不会写入编辑内容或返回值。第四个参数传`nil`时仍只返回文字。

```lua
query = mod.gui.input_text("filter", query, 252, nil, "搜索药水")
```

需要主动打开键盘时，使用`local text, state = mod.gui.input_text(label, value, width, focus)`。第四个参数传布尔值才返回状态。首次弹出时传`true`，后续帧传`false`。状态包括`editing`、`idle`、`done`、`cancel`和`blur`。完成时读取本次返回的最终文字，取消时丢弃草稿，失焦时可保留草稿。调用`mod.gui.end_input(label)`可以主动关闭当前窗口对应输入框。
