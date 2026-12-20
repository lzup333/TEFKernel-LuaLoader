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

常用设置：

- `solid`、`solid_top`、`block_light`：碰撞和挡光。
- `min_pick`、`mine_resist`：挖掘要求。
- `drop`、`drop_stack`：掉落物；可以用物品名或原版 ID。
- `merge_with`、`adj_tiles`：融合图格和合成站。
- `light`、`map_color`：发光颜色和小地图颜色。
- `outline_texture`：可交互图格的自定义高亮贴图。
- `on_interact(x, y, player)`：点击图格时调用；返回 `true` 表示操作已处理。
- `container = true`：使用原版箱子交互。

箱子布局使用 `object_style = "2x2"`。Terraria 的箱子存档按 2×2 占地处理；不要用其他尺寸伪装箱子。
普通家具可以选择其他预设。

图格属性会写入原版 `Terraria.Tile` 设置。动态掉落可用 `on_drop(x, y)` 返回 `物品名, 数量`；
返回 `false` 可取消掉落。

`interact_sound` 可填 [音频文件名](audio.md#自动播放)，在 `on_interact` 返回 `true` 后播放。
