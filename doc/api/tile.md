# 图格

图格贴图按 Terraria 图格图集格式制作。多格家具请使用对应的 `object_style`：

```lua
function load()
    mod.tile.register {
        name = "gem_workbench",
        texture = "gem_workbench.png",
        object_style = "2x2",
        solid = false,
        frame_important = true,
        adj_tiles = { 18 },
        map_color = { r = 100, g = 80, b = 220 },
    }
end
```

可用预设：`none`、`torch`、`platform`、`chair`、`workbench`、`table`、`sapling`、`banner`、
`closed_door`、`1x1`、`1x2`、`2x1`、`2x2`、`3x2`、`3x3`、`3x3_wall`。

需要匹配非等高的贴图行时，可用 `coordinate_heights = { 16, 18 }` 为两行家具指定像素高度，间隔仍沿用图格的 2 像素默认值。列表长度应与 `object_style` 的行数一致。可用 `mod.tile.coordinate_heights_supported` 检测接口。

常用设置：

- `solid`、`solid_top`、`block_light`：碰撞和挡光。
- `min_pick`、`mine_resist`：挖掘要求。
- `drop`、`drop_stack`：掉落物；可以用物品名或原版 ID。
- `merge_with`、`adj_tiles`：融合图格和合成站。
- `light`、`map_color`：发光颜色和小地图颜色。
- `outline_texture` 可指定智能光标描边 PNG。尺寸、帧顺序和格间距与主贴图一致，轮廓画白色，其余透明。省略时不显示描边，仍可交互。
- `on_interact(x, y, player)`：点击图格时调用；返回 `true` 表示操作已处理。
- `random_update(x, y)`：原版随机选中这一格并处理后调用。频率由游戏决定，联机时随服务端世界更新执行。
- `can_place(x, y)`、`can_kill(x, y)`：返回 `false` 拒绝放置或破坏。多格物体的原版放置检查也会调用 `can_place`，一次操作可能检查多次。结构失去支撑后的内部拆除仍由原版流程处理。联机时让回调只读取各端一致的状态。
- `animation`：循环播放或交互时播放，见下方示例。

多格图格如果通过了原版检查、却被 `can_place` 拒绝，放置预览会显示为不可放置。
- `on_wire(x, y)`：电线信号到达时调用。
- `container = true`：使用原版箱子交互。

箱子布局使用 `object_style = "2x2"`。Terraria 的箱子存档按 2×2 占地处理；不要用其他尺寸伪装箱子。
普通家具可以选择其他预设。

图格属性会写入原版 `Terraria.Tile` 设置。动态掉落可用 `on_drop(x, y)` 返回 `物品名, 数量`；
返回 `false` 可取消掉落。

`interact_sound` 可填 [音频文件名](audio.md#自动播放)，在 `on_interact` 返回 `true` 后播放。

## 动画

把完整的每一帧从上到下排列。下面的 2×2 宝箱依次画关闭、半开、打开三帧，每帧占 36 像素高（含间距）。

```lua
function load()
    mod.tile.register {
        name = "gem_chest",
        texture = "gem_chest.png",
        outline_texture = "gem_chest_outline.png",
        object_style = "2x2",
        frame_important = true,
        container = true,
        animation = {
            trigger = "interact",
            frames = 3,
            frame_height = 36,
            ticks_per_frame = 5,
        },
    }
end
```

- `frames` 包含静止帧，至少 2 帧。`frame_height` 是相邻两帧起点的像素距离。`ticks_per_frame` 是每帧持续的游戏更新次数。
- `trigger = "interact"` 只播放被点击的物件。宝箱打开后停在末帧，关闭时倒放，不用写回调。
- 普通家具省略 `container`，提供 `on_interact`。返回 `true` 时从第二帧开始播放一次，再回到首帧。再次触发会重新播放。
- 省略 `trigger` 或填 `"loop"` 时，同种图格一起循环播放。
- Android端LuaLoader 4.0.14.0配合TEFKernel 1.5.4支持循环动画的`start_y`（0至32767像素，默认0）。例如`animation = { frames = 10, frame_height = 54, ticks_per_frame = 12, start_y = 54 }`让原图格帧纵坐标小于54的关机区域保持静止，开机区域播放10帧。只改变绘制偏移，不写入世界。可用`mod.tile.loop_start_y_supported`检测，不与交互动画混用。

交互动画只影响本地显示，不改变图格存档。

## 电线

```lua
function wire_hit(x, y)
    mod.info("电线触发图格：", x, y)
end

function load()
    mod.tile.register {
        name = "wire_test",
        texture = "wire_test.png",
        on_wire = wire_hit,
    }
end
```

坐标是信号经过的那一格。多格家具的多格分别接线时，每格都可能触发；不同颜色的电线也可能分别触发。回调在原版电线处理后执行。联机时由服务端执行，修改世界后需要按修改内容同步给客户端。

### 图格绘制颜色（Android ARM64，LuaLoader 4.0.12.0起）

`mod.tile.set_draw_lights(rules[, alpha])`整批替换当前Mod的普通图格绘制光色，返回是否成功。仅影响本地绘制，不改变世界光照、图格或存档。特殊绘制路径可能不经过此接口。先检查函数是否存在。

```lua
mod.tile.set_draw_lights({
    {6, 0xFF8040},
    {185, 0x40C0FF, 576, 882, 18},
}, 255)
-- 效果结束时清除本Mod规则
mod.tile.set_draw_lights({})
```

规则依次为图格编号、RGB整数，可追加帧X最小值与最大值（含端点），再选填精确帧Y。帧坐标单位为像素。整批透明度alpha为0至255，默认255。每种图格保留最后一条规则。多个Mod匹配同一格时，最近提交的优先，清除后恢复之前的匹配。仅在状态变化时提交，卸载Mod自动清除。
