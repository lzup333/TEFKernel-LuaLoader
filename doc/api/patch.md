# PatchLib

`mod.patch` 直接访问游戏托管类型、字段和方法。常规 Mod 优先使用物品、Buff、NPC 等内容 API；
只有需要读写额外原版状态或改写原版逻辑时再使用 PatchLib。

## 找类型和字段

```lua
local player_type = mod.patch.get_type("Terraria", "Player")
local mana_field = mod.patch.get_field(player_type, "statMana")
local value = mod.patch.get_field_value(mana_field, player, "int32")
mod.patch.set_field_value(mana_field, player, 200, "int32")
```

`player` 应是游戏对象句柄，例如 Hook 或内容回调传入的对象。
查找失败时返回无效句柄，可用 `mod.patch.is_valid(handle)` 检查。Android 读写字段请显式写类型。

支持的字段类型名：`bool`、`int8/16/32/64`、`uint8/16/32/64`、`float`、`double`、`string`、`object` 和 `pointer`。

## 调用和数组

```lua
local method = mod.patch.get_method(player_type, "Heal", 1)
mod.patch.invoke(method, player, 20)

local values = mod.patch.get_field_value(array_field, nil, "object")
local length = mod.patch.array_length(values)
local first = mod.patch.array_at(values, 0)
```

`invoke(method, instance, ...)` 调用实例方法；静态方法省略 instance。数组下标从 0 开始。
值类型数组的 `array_at`、`array_set` 和 `array_fill` 要提供类型名。
`array_create` 的元素类型用类型句柄或类型名。

`get_method` 可按参数数量找重载；需要精确选择时用 `get_method_by_names`、
`get_method_by_param_types` 或 `get_method_by_signature`。嵌套类型用 `get_inner_type` 查找。

## Hook

```lua
local reset = mod.patch.get_method(player_type, "ResetEffects", 0)

local function after_reset(player)
    -- 原版逻辑结束后修改状态
end

mod.patch.install_hook(reset, {
    postfix = after_reset,
})
```

Hook 参数为 `function(instance, args, result)`。静态方法的 `instance` 是 `nil`。
prefix 返回 `true` 会跳过原方法，返回 `false` 会继续执行；postfix 在原方法之后运行。
Hook 会在 Mod 卸载时清理。需要跨回调保留对象时使用 `mod.patch.retain(object)`。

## 其它能力

按需使用数组读写、Dictionary/List、结构体参数、方法签名和成员枚举：

| 操作 | 入口 |
|---|---|
| 查找类型、字段、属性、方法 | `get_type`、`get_field`、`get_property`、`get_method` |
| 调用与实例化 | `invoke`、`new_instance`、`construct` |
| 数组 | `array_length`、`array_at`、`array_set`、`array_create` |
| 容器 | `dictionary_*`、`list_*` |
| 托管对象 | `retain`、`object_root`、`object_unroot` |
| 结构体参数 | `struct_arg`、`struct_arg_get`、`struct_arg_set`、`invoke_value_args` |

Android 上，`install_hook` 的 `struct_result = true` 让 postfix 的第三个参数接收结构体返回值的字节串。配合 `override_result = true`，可返回同长度字节串替换结果。使用前检查 `mod.patch.struct_result_supported`，并按当前游戏版本的类型布局保留引用字段。

Android 上，`install_hook` 的 `struct_args = true` 让 prefix 和 postfix 在原有 `args` 表中以字节串读取按值结构体参数，例如用 `string.unpack("<i4i4", args[1])` 读取两个 `int32` 组成的 `Point`。使用前检查 `mod.patch.struct_args_supported`。修改 Lua 参数表不会写回原生结构体。
| 原始字段和向量 | `get_field_raw`、`set_field_raw`、`get_field_vec2`、`set_field_vec2` |
| Android 内存访问 | `field_pointer`、`mem_read`、`mem_write`、`mem_read_values`、`mem_write_values` |

原始内存接口只在 Android 可用。对象句柄会受游戏版本与平台影响；不要缓存短期回调参数。
