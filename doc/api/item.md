# 物品

PE物品提示可用原版行内颜色标签，例如`[col:9DAFFF]模组名称[/col]`。标签中的六位十六进制数按RGB排列。物品提示由原版SpriteBatch测量和绘制，无需额外的绘制API。
**注意: 1.4.6移除了宽度与高度的字段**
在 `load()` 中注册。原版 `Terraria.Item` 属性直接写在注册表里。

```lua
function load()
    mod.item.register {
        name = "copper_charm",
        texture = "copper_charm.png",
        damage = 12,
        useTime = 20,
        useAnimation = 20,
        useStyle = 1,
        autoReuse = true,
        maxStack = 1,
        rare = 1,
        tooltip = true,
        use_sound = "Item1",
        language = {
            en = { name = "Copper Charm", tooltip = "A simple charm." },
            zh = { name = "铜护符", tooltip = "一枚普通的护符。" },
        },
    }
end
```

常用选项：

| 字段 | 作用 |
|---|---|
| `name` | Mod 内唯一名称，必填 |
| `texture` | 物品贴图 PNG |
| `language` | 名称和提示文字 |
| `tooltip` | 是否显示提示文字 |
| `sacrifice` | 研究所需数量 |
| `use_sound` | 原版音效名（如 `Item1`）或 [音频文件名](audio.md#自动播放) |
| `shoot` | 原版弹幕 ID 或自定义弹幕完整名称 |
| `create_tile` | 原版图格 ID 或自定义图格完整名称 |
| `shimmer` | 微光转化的目标物品 ID 或自定义物品完整名称 |
| `prefixes` | 词缀池：`melee`、`spear`、`ranged`、`magic`、`summon`、`thrown`、`accessory` |

图片放在 `Resources/Image/`。

## 回调

```lua
local function use_item(player, item)
    mod.info("使用了铜护符")
end

function load()
    mod.item.register {
        name = "copper_charm",
        useStyle = 1,
        useTime = 20,
        useAnimation = 20,
        use = use_item,
    }
end
```

回调收到原版玩家和物品对象句柄；读写其它原版字段时使用 [PatchLib](patch.md)。
`can_use(player, item, ignore_cursed)` 返回 `false` 时禁止使用。`use` 在原版使用流程中调用。
只设置回调不会让物品可用；还要设置合适的 `useStyle`、`useTime` 和 `useAnimation`。

设置 `modify_shoot_stats(player, item, stats)` 可修改射击参数，直接修改 `stats`。
其中 `position` 是世界坐标，`velocity` 是速度，两者都有 `x`、`y`；
`type`、`damage`、`knockback` 分别是弹幕 ID、伤害和击退。
一次开火调用一次；多发弹幕保留原版散射差值。`type` 可填原版 ID 或自定义弹幕的完整名称。
设置 `on_shoot(player, item, damage)` 可在修改参数后处理射击。返回 `false` 取消本次默认弹幕，省略返回值则继续。
设置 `consume(player, item)` 返回 `false` 可保留本次消耗品。
设置 `can_pickup(player, item)` 或 `can_stack(destination, source)` 可拒绝放入背包或合并。前者也会在物品转入背包时调用。
设置 `modify_tooltip(item)` 返回文字，可在悬停时追加一行动态提示。
设置 `open_bag(player, item)` 发放宝藏袋内容；返回 `false` 不消耗袋子，省略返回值则消耗。

| 回调 | 用法 |
|---|---|
| `alt_use(player, item)` | 返回 `true` 允许右键使用；使用时可读取玩家的 `altFunctionUse`，值为 2 表示副功能 |
| `consume_ammo(player, item, ammo)` | 返回 `false` 保留本次弹药 |
| `modify_hit_npc(player, item, npc, damage, knockback)` | 近战命中时返回新的伤害和击退，可只返回需要修改的值 |
| `on_hit_npc(player, item, npc, damage)` | 近战命中后收到实际伤害 |
| `pre_reforge(item)` / `post_reforge(item)` | 重铸词缀前、成功后调用 |

此命中修改仅覆盖近战对 NPC。弹幕命中请使用弹幕回调。右键使用仍需设置物品的使用属性。

```lua
local function on_shoot(player, item, damage)
    return true
end

local function modify_shoot_stats(player, item, stats)
    stats.velocity.x = stats.velocity.x * 1.2
    stats.velocity.y = stats.velocity.y * 1.2
    stats.damage = stats.damage + 5
    stats.knockback = 3
end

function load()
    mod.item.register {
        name = "test_bow",
        useStyle = 5,
        useTime = 20,
        useAnimation = 20,
        damage = 12,
        shoot = 1,
        shootSpeed = 8,
        modify_shoot_stats = modify_shoot_stats,
        on_shoot = on_shoot,
    }
end
```

手持物品时可设置 `hold` 回调：

```lua
local function hold_item(player, item)
    -- 玩家持有此物品时执行。
end

function load()
    mod.item.register {
        name = "copper_charm",
        hold = hold_item,
    }
end
```

`hold(player, item)` 在游戏更新手持物品姿势时调用，两个对象句柄仅在回调期间有效。回调可能在其他玩家的更新中调用，联机时请按需要判断玩家和网络端。使用此回调需要支持该接口的 TEFKernel。

`update_inventory(player, item)` 在玩家更新装备效果时调用。背包前 58 格和已启用的虚空袋中，每个匹配的物品槽各调用一次。注册了此回调的物品无需另外设置原版 `WorksInVoidBag`。回调可能在不同玩家和联机端运行，需要更改世界状态时应自行确认执行端。

注册成功返回 `true`。物品名可用于配方材料和产物。

## 装备与套装效果

外观槽位、翅膀参数、功能饰品和三件套回调见 [装备、饰品与翅膀](equipment.md)。
### 物品实例数据

从4.0.21.0起，`mod.item.instance_data_size(item)`可查询当前模组物品的附加数据字节数，无数据返回`0`，内核不支持查询时返回`nil`。查询不会复制数据内容。适合逐帧检查是否携带数据，长度相同不代表内容相同，实际使用前仍需读取并校验。

PE 支持 `mod.item.instance_data_available()`、`mod.item.read_instance_data(item)` 和 `mod.item.write_instance_data(item, bytes)`。只能操作当前模组注册的物品实例。数据是最多1 MiB（1048576字节）的二进制字符串，写入 `nil` 或空串可清除。普通复制会独立复制内容，重新初始化物品会清空内容。配套内核支持角色和世界伴生存档，并在普通箱子存取、整理和本地快捷堆叠的转换路径上传递实例数据。PE 联机普通箱槽更新可携带最多1 MiB的实例数据，由TEFKernel自动分片重组，需要房主和客机使用相同新版内核。

### 跨模组容器

从4.0.5.0开始，PE自定义容器可通过`mod.content.reference("item", id)`取得完整引用。调用`mod.item.read_storage_data(item, reference)`取得二进制附加数据，无数据返回空串。恢复时先解析引用并初始化同类型物品，再用`mod.item.write_storage_data(item, reference, bytes)`写入，成功返回true。引用不匹配会抛出错误。先检查`mod.item.instance_data_available()`，缺少对应模组或写入失败时保留原记录。附加数据按原样保存，不拆分带数据的堆叠。
