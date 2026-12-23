# 装备、饰品与翅膀

装备仍用 [`mod.item.register`](item.md) 在 `load()` 中注册。顶层 `texture` 是背包里的物品图标，`equip.texture` 是穿戴后绘制在角色身上的贴图；两张 PNG 都放在 `Resources/Image/`。

```lua
function load()
    mod.item.register {
        name = "copper_helmet",
        texture = "copper_helmet.png",
        maxStack = 1,
        defense = 2,
        equip = {
            slot = "head",
            texture = "copper_helmet_equip.png",
            sets = { HidesHead = true },
        },
    }

    mod.item.register {
        name = "paper_wings",
        texture = "paper_wings.png",
        maxStack = 1,
        accessory = true,
        equip = {
            slot = "wing",
            texture = "paper_wings_equip.png",
            frames = 2,
            wing_stats = { fly_time = 60, speed = 4, acceleration = 1 },
        },
    }
end
```

| 字段 | 作用 |
|---|---|
| `equip.slot` | 护甲：`head`、`body`、`leg`（也接受 `legs`）；饰品：`back`、`front`、`neck`、`face`、`handOn`、`handOff`、`waist`、`shield`、`wing` |
| `equip.texture` | 角色穿戴贴图，按对应原版槽位的贴图布局制作 |
| `equip.sets` | 修改该槽位已有的 `ArmorIDs.*.Sets` 布尔标记，例如头部的 `HidesHead`。标记名区分大小写；不是注册套装效果的地方 |
| `equip.frames` | 仅翅膀使用，输入帧数为 `1–4`，默认 `4` |
| `equip.wing_stats` | 仅翅膀使用，配置原版飞行参数 |

`equip.slot` 负责外观槽位，不会替你设置 `accessory = true`。要放进饰品栏的物品（包括翅膀）需显式设置它。护甲的普通防御用顶层 `defense`，无需写回调。染料沿用原版染料栏，不在物品定义里指定。

## 翅膀

翅膀贴图按等高帧**纵向排列**，不要留额外间隙。贴图高度必须能被 `frames` 整除。LuaLoader 会把输入排成原版四格，例如两帧排为 `1, 2, 1, 2`，不改变原版动画时序。

| `wing_stats` 字段 | 作用 | 默认值 |
|---|---|---|
| `fly_time` | 飞行时间，单位为游戏帧 | `25` |
| `speed` | 水平移动速度覆盖值 | `3` |
| `acceleration` | 水平加速度倍率 | `1` |
| `hover` | 启用原版向下悬停参数 | `false` |
| `hover_speed` | 向下悬停速度覆盖值；`-1` 表示不覆盖 | `-1` |
| `hover_acceleration` | 向下悬停加速度倍率 | `1` |

飞行由原版装备流程处理。时装栏翅膀可以覆盖外观，但不提供飞行时间；悬停按键和触发条件也按原版处理。

## 装备与套装效果

在 `load()` 中先注册物品，再按**当前 Mod 内的物品名**绑定回调，不需要写完整内容 ID。

| 接口 | 何时调用 |
|---|---|
| `mod.item.equip_effect(name, callback)` | 指定物品参与功能装备更新时，调用 `callback(player, item)` |
| `mod.item.armor_effect(head, body, legs, callback[, description])` | 三件指定物品都穿在功能护甲栏时，调用 `callback(player, head_item)`；同一头盔只能绑定一组 |

下面两行可放在 `load()` 的物品注册之后。示例假定已注册 `copper_charm` 和三件铜护甲：

```lua
local patch = mod.patch
local player_type = patch.get_type("Terraria", "Player")
local defense = patch.get_field(player_type, "statDefense")

local function add_defense(amount)
    return function(player)
        local value = patch.get_field_value(defense, player, "int32")
        patch.set_field_value(defense, player, value + amount, "int32")
    end
end

mod.item.equip_effect("copper_charm", add_defense(5))
mod.item.armor_effect("copper_helmet", "copper_chest", "copper_legs", add_defense(7), "防御力 +7")
```

回调在装备更新时每帧执行，不是「穿上时只执行一次」。只修改像 `statDefense` 这样由原版每帧重置的属性；不会自动撤销回调自行添加的 Buff、持久字段或生成的对象。时装栏不触发这些效果。

`description` 是可选的非空 UTF-8 套装说明。填写后，三件物品的原版提示都会出现「套装奖励」；查看功能栏里的护甲时还会显示件数，穿齐后变绿。查看背包或时装栏中的部件只显示说明，不显示当前件数。件数与回调共用功能护甲判定，包括原版配装共享的功能护甲。标题随游戏语言变化，说明按传入文本显示。省略说明或传 `nil` 时仍使用旧的回调接口，不显示套装提示。

如果物品能注册但穿戴没外观，先检查 `equip.texture`、槽名和贴图布局，再查 LuaLoader 与内核日志。使用这些 API 需要支持相应装备接口的 TEFKernel 和 LuaLoader。
