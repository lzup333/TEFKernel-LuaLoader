# NPC

```lua
function load()
    mod.npc.register {
        name = "green_slime",
        texture = "green_slime.png",
        frames = 2,
        width = 32,
        height = 24,
        lifeMax = 40,
        damage = 8,
        defense = 2,
        aiStyle = 1,
        friendly = false,
        language = {
            en = { name = "Green Slime", bestiary = "A small slime." },
            zh = { name = "绿史莱姆", bestiary = "一只小史莱姆。" },
        },
        loot = {
            { id = 23, count = 1 },
        },
    }
end
```

属性直接写入原版 `Terraria.NPC` 字段。`texture`、`boss_head` 和城镇头像都使用 PNG。
自定义 AI 写在 `ai(npc)`；默认会跳过原版 AI，`vanilla_ai = true` 可在自定义 AI 前运行原版 AI。
`vanilla_scaling = true` 会在自定义默认属性写入后应用原版难度缩放。适用条件和倍率由原版决定。

要直接指定不同难度的数值，在 NPC 注册表里填写：

```lua
difficulty_stats = {
    journey = { lifeMax = 500 },
    classic = { lifeMax = 1000 },
    expert = { lifeMax = 1800, damage = 40 },
    master = { lifeMax = 2600, damage = 55 },
    legendary = { lifeMax = 3400, damage = 65 },
},
```

支持 `lifeMax`、`damage`、`defense`、`knockBackResist` 和 `value`。填写的字段是最终值，会覆盖原版缩放结果。省略的字段沿用基础属性或原版缩放结果。
旅途滑块范围为 0.5 至 3 倍。属性组按 NPC 初始化时的有效难度选择，五档下限分别为 0.5、1、2、3、4。中间值用下方一档的固定数值。特殊种子可让有效难度超过滑块上限。省略 `legendary` 时沿用 `master`。省略 `journey` 时，低于 1 倍的属性沿用基础值或原版缩放结果。切换滑块后可生成新的 NPC 查看对应档位。

可在注册表中填写 `pre_ai(npc)` 和 `post_ai(npc)`。每次 NPC 执行 AI 时先调用 `pre_ai`；返回 `false` 会跳过本次原版和自定义 AI，`post_ai` 仍会调用。省略返回值表示继续执行。回调在单机、服务端和客户端各自执行，涉及生成物品、弹幕或修改世界的操作需判断执行端。

`pre_draw(npc)` 和 `post_draw(npc)` 在客户端围绕原版 NPC 绘制调用。`pre_draw` 返回 `false` 时跳过原版绘制，`post_draw` 仍会执行。Android 回调用于世界中的 NPC 绘制。

`find_frame(npc, frame_height)` 在原版和内核处理 NPC 动画帧之后调用，可通过 PatchLib 修改 `npc.frame` 或 `npc.frameCounter`。第二个参数为单帧高度（像素）。该回调用于显示，游戏不自动同步它设置的状态。

常用选项

- `language`：NPC 名称和图鉴简介（`name` 与 `bestiary`/`flavor`）。
- `loot`：死亡掉落，可用原版物品 ID 或物品名。
- `on_death(npc)`：死亡时调用；多人游戏中仅服务端调用，掉落也由服务端生成。
- `on_spawn(npc, source)`：原版生成 NPC 后调用。两个参数都是临时句柄，`source` 可能为 `nil`。
- `spawn`：自然生成规则。不写时不会自然生成；可设置 `weight`、`time`、`depth`、`biomes` 和 `can_spawn(player)`。
- `town`：[城镇 NPC](#城镇-npc) 的头像、对话、商店、入住条件和近战配置。

主动生成 NPC：

```lua
mod.npc.spawn("lzup333.lualoader:example.mod:green_slime", x, y)
```

坐标以世界像素为单位。自定义内容统一用 `loader_id:mod_id:name` 引用，原版内容用数字 ID。

NPC 的 AI 可以调用 [mod.projectile.spawn](projectile.md#生成弹幕)。第一个参数传当前 NPC 实例，省略 `owner` 时由单机或服务端生成。

`hit_sound` 和 `death_sound` 可填原版音效名或 [音频文件名](audio.md#自动播放)。

## 城镇 NPC

在 `load()` 中照常注册 NPC，并添加 `town` 表。内核会把它标记为友好的城镇居民；`aiStyle = 7` 使用原版城镇 AI，负责走动、坐下等行为。不需要为了对话或开店自己写 `ai`。如果确实要叠加自定义 AI，请设置 `vanilla_ai = true` 来保留原版 AI。

```lua
function load()
    mod.npc.register {
        name = "trail_merchant",
        texture = "trail_merchant.png",
        frames = 16,
        width = 18,
        height = 40,
        lifeMax = 250,
        defense = 15,
        aiStyle = 7,
        language = {
            zh = { name = "山径商人" },
            en = { name = "Trail Merchant" },
        },
        town = {
            head = "trail_merchant_head.png",
            names = {
                zh = { "林恩", "阿栗", "米洛" },
                en = { "Lynn", "Ari", "Milo" },
            },
            shimmer_texture = "trail_merchant_shimmer.png",
            dialogue = {
                "走夜路？火把多带两根准没错。",
                "空房找到了，下一步是找个好邻居。",
            },
            shop = {
                { item = 8, copper = 50 }, -- 火把：50 铜币
                { item = 9, copper = 100 }, -- 木材：1 银币
            },
            can_move_in = function()
                return true -- 允许成为入住候选，不代表立刻生成
            end,
        },
    }
end
```

| 字段 | 作用 |
|---|---|
| `town.head` | 城镇小头像 PNG，与 NPC 本体贴图分开。两张图都放在 `Resources/Image/` |
| `town.names` | 可选的个人名字池，每个语言最多 256 个非空字符串。也可直接写列表，供所有语言共用 |
| `town.shimmer_texture` | 可选的微光外观 PNG，与普通贴图使用同样的尺寸和帧布局，放在 `Resources/Image/` |
| `town.dialogue` | 非空字符串组成的数组，按顺序轮流显示；不填时显示 `...`。台词按原文显示，不会从 `language` 自动切换 |
| `town.chat(npc)` | 每次打开对话时返回字符串，可通过 PatchLib 查询状态决定台词。返回 `nil` 或回调失败时沿用 `town.dialogue` |
| `town.biomes` | 对原版群系的偏好，影响心情和商店价格 |
| `town.shop` | 商店货架，最多 40 项。每项填写 `item` 和铜币价格 `copper`。不填或留空时没有商店入口 |
| `town.can_move_in()` | 单人世界检查入住候选时调用，无参数。必须返回布尔值 `true` 才允许成为候选；省略时不会通过这条入住流程自行到访 |
| `town.attack` | 可选的城镇近战配置；省略时不启用这套近战挥击 |

`item` 可填原版数字 ID 或自定义物品的完整名称 `loader_id:mod_id:name`。开店时找不到对应物品就跳过该商品，可用来做可选联动。`copper` 为正整数，最大为 `100000000`。游戏会按居民心情调整成交价。

居民生成或获救时，从当前游戏语言的池随机选一个名字。未配置当前语言时用 `en`，两者都缺时只显示类别名。填空表可让对应语言只显示类别名。已取好的名字随 NPC 保存和同步，之后切换语言也保留原名。联机时由房主或服务端选名。

配置 `town.shimmer_texture` 后，居民泡微光会按原版流程在普通和微光外观之间切换，类型 ID、个人名字和城镇头像保持原样。若同时设置 `shimmer.npc` 或 `shimmer.item`，原版会优先处理这些变形配置。

在 `language.zh.no_home` 或其他语言的 `no_home` 中填写无家可归时的求房台词。省略时使用英语配置，英语也省略时只显示原版住房条件。

与居民对话时，「幸福度」按钮会显示原版按居住环境、拥挤程度等条件生成的心情报告。LuaLoader 为自定义居民提供了通用兜底台词，中文语言使用中文，其他语言使用英文。

用 `language.zh.mood = { LoveSpace = "这儿够宽敞，正好练剑。" }` 覆盖一句心情台词。各语言独立配置，省略的句子沿用兜底。群系偏好台词使用 `LoveBiome`、`LikeBiome`、`DislikeBiome`、`HateBiome`，其中 `{BiomeName}` 会替换为群系名称。还支持 `FarFromHome`、`HateCrowded`、`DislikeCrowded`、`LoveSpace`、`LikeNPC_Princess` 和 `Content`。

```lua
town = {
    biomes = { forest = "like", snow = "dislike" },
}
```

可设置 `forest`、`snow`、`desert`、`jungle`、`ocean`、`underground`、`hallow` 和 `mushroom`，偏好为 `love`、`like`、`dislike` 或 `hate`。重叠群系由原版选取最高偏好。邻居偏好暂不支持。

### 商品条件

`mod.content.is_loaded("item", "loader_id:mod_id:name")` 可在游戏运行时判断联动物品是否已分配 ID。商店直接填完整名称即可。自定义商品和售卖条件需要配套更新 TEFKernel。

每次打开商店时重新筛选。一个商品填了多个条件时，必须全部满足。

```lua
shop = {
    { item = 8, copper = 50 },
    { item = 9, copper = 100, moon_phase = 0, daytime = false },
}
```

- `moon_phase` 取原版编号 0–7，从满月开始，4 是新月。
- `hardmode`、`daytime`、`blood_moon` 接受布尔值。例如 `daytime = false` 表示只在夜间卖。
- `condition` 接受无参数函数。可用 PatchLib 读取其他游戏状态，返回 `true` 才上架。
- `price(base_copper)` 在每次打开商店时计算基础价格，返回正整数铜币。返回值不是有效价格或回调出错时跳过该商品。原版心情价格调整仍会应用。

### 入住

`town.can_move_in` 只负责资格，不负责找房、分配住房或直接刷出 NPC。游戏按原版周期检查房屋：没有合格空房时不会入住；有空房也可能要等下一次检查或其他优先候选。已有同类型 NPC 时不会再次成为新居民候选。这个回调和普通敌怪的 `spawn.can_spawn(player)` 是两条不同的路径。

### 近战和贴图帧

NPC 本体贴图按等高帧纵向排列，顶层 `frames` 是**整张图的总帧数**；`width` 和 `height` 是 NPC 的碰撞尺寸。若启用近战，把挥击帧接在普通帧之后。例如普通帧有 16 张，再加 4 张挥击帧，顶层 `frames` 改为 `20`，并在 `town` 表里加入：

```lua
attack = {
    damage = 15,
    knockback = 3,
    chance = 300,
    time = 30,
    frames = 4,
},
```

| `attack` 字段 | 作用 | 默认值 |
|---|---|---|
| `damage` | 挥击基础伤害（按原版居民难度倍率缩放） | `15` |
| `knockback` | 击退，不能为负 | `3` |
| `chance` | 原版攻击触发参数，正整数；不是百分比 | `300` |
| `time` | 攻击持续时间，单位为游戏帧 | `30` |
| `frames` | 尾部为攻击保留的帧数；建议有挥击贴图用 `4`，没有则用 `0` | `4` |
| `danger_range` | 感知敌怪的 `DangerDetectRange`（原版近战会保证至少 250） | `200` |

目前仅支持近战。原版 AI 负责索敌和转向，挥击中点判定一次命中。实心墙会挡住攻击，伤害随游戏难度缩放。

坐姿、待机、挥击和聊天都使用原版帧时序。与玩家聊天的气泡在第 70、216、320 帧出现，居民互相寒暄的气泡在第 40、100、160 帧出现，联机时也会同步。

## 捕捉、微光变形与救援

以下字段都写在 `mod.npc.register` 的配置表中。

### 捕捉

`catch_item` 填专属捕获物品，例如 `"lzup333.lualoader:my_mod:captured_wisp"`。用原版虫网捕捉（物品 ID 为 `1991`、`3183` 或 `4821`），使用捕获物品即可释放原 NPC。释放后有 90 帧友好保护。联机时由服务端处理释放。建议每种生物用自己的物品，避免改绑原版生物物品。

### 微光变形

`shimmer = { npc = 目标 NPC }` 会变成指定 NPC，`shimmer = { item = 目标物品 }` 会掉落指定物品。至少填写一项。NPC 接触微光并完成原版变形过程后触发，PC 和 Android 都适用。

原版城镇居民泡微光会切换外观，类型 ID 保持不变。只有显式配置 `shimmer.npc` 时，才会把当前 NPC 变为指定类型。两项都填时，NPC 变形优先。

### 救援

在被绑形态上设置 `rescue = { npc = "lzup333.lualoader:my_mod:trail_merchant", once = true }`。也可以直接将目标 ID 或完整名称赋给 `rescue`。目标可用原版居民或自定义城镇 NPC。被绑形态用贴图首帧显示，若想让它自然出现，可加 `spawn = { depth = "cavern", weight = 0.15 }`。

与被绑 NPC 交互后，它会原地变为目标居民并打开对话。`once` 默认为 `true`，救援记录随世界的 `.tef` 文件保存，读档后该形态不再自然生成。用 `mod.npc.is_rescued(被绑形态的完整名称)` 查询当前世界的状态。

在被绑形态的 `language.zh.rescue_thanks` 等语言字段中填写救援感谢语。发起救援的玩家会在当次对话中看到对应语言的台词。省略时使用获救居民的普通台词，再次交谈也使用普通台词。

## 图鉴（Bestiary）与旗帜

自定义 NPC 默认进入图鉴。击杀敌怪、靠近小动物或与居民聊天可解锁条目，进度随世界保存并通过原版联机同步。

| 字段 | 用法 |
|---|---|
| `language.zh.bestiary` | 中文简介。其他语言放在对应语言表中，也接受 `flavor` 或 `description` |
| `bestiary.kind` | `auto`（默认）、`enemy`、`critter` 或 `town`。自动按城镇配置、生命值不超过 5 且伤害为 0、其余情况依次分类 |
| `bestiary.stars` | `0` 自动计算，`1` 到 `5` 指定星级 |
| `bestiary.quick_unlock` | 设为 `true` 时击杀一次即可解锁完整信息。默认 `false`，Boss 沿用原版快速解锁 |
| `bestiary.tags` | 原版标签名列表，例如 `{ "Snow", "Surface" }`。支持 `CommonTags.SpawnConditions` 中的群系、时间、事件、入侵和视觉标签。未知标签会记录警告并跳过 |
| `bestiary.exclude` | 设为 `true` 时隐藏条目，也可直接写 `bestiary = false`。NPC 名称仍正常显示 |

`loot` 支持 `chance` 或 `chance_numerator` 和 `chance_denominator`，也可填写 `condition(npc)`：返回 `true` 时才参与掉落。条件在单机或服务端判断。

```lua
local drop_enabled = true

local function can_drop(npc)
    return drop_enabled
end

-- 写在 NPC 注册表中
loot = {
    { id = 23, chance = 0.5, condition = can_drop },
}
```

掉落会展示在图鉴中，但图鉴目前不显示自定义条件，显示的概率是满足条件后的概率。捕获物品也会显示；预览不会额外生成掉落。

`banner = { item = "lzup333.lualoader:my_mod:wisp_banner", kills = 50 }` 设置领取物品和每面所需击杀数，`kills` 默认 50。也可填写原版物品 ID，此时该物品的旗帜领取门槛会被覆盖。计数、领取通知和可领取状态走原版旗帜系统，支持存档和联机。摆放后的增益由图格样式决定，使用原版旗帜样式仍会获得该样式对应的增益。

## 智能光标、交互回调与描边

NPC 描边仅在 Android 显示。智能光标选中和交互回调也支持 PC。

- `interactable = true` 让非城镇 NPC 参与智能光标选中。填写 `on_interact` 会自动启用。Android 按距离参与候选竞争。PC 在原版未选中目标时补选最近的可交互自定义 NPC。
- `on_interact(npc, player)` 在玩家交互时调用，两个参数都是对象句柄。非城镇 NPC 的空白对话窗会自动收起，居民仍可正常对话和开店。
- `outline = true` 使用默认浅青描边 `{120, 220, 255, 230}`，只在悬停或选中时显示。自定义时写 `outline = { color = {255, 120, 80, 230}, always = true }`。颜色顺序为 RGBA，每项范围 0 到 255，`always` 默认 `false`。

用 `outline_texture = "wisp_outline.png"` 设置智能光标选中时的轮廓贴图。将透明 PNG 放在 `Resources/Image/`，尺寸、帧数和从上到下的帧顺序都与 NPC 主贴图一致。游戏会随 NPC 动画切换轮廓。单帧 NPC 只需提供一帧。
