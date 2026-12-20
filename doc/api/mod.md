# Mod 基础功能

## Mod 信息

| 字段 | 含义 |
|---|---|
| `mod.id` | `Info.json` 中的包名 |
| `mod.version` | Mod 版本 |
| `mod.platform`、`mod.arch` | 当前平台与架构 |
| `mod.mod_dir` | Mod 文件目录，也是 `require()` 的搜索目录 |
| `mod.private_dir` | Mod 私有数据目录 |

## 日志

```lua
mod.info("开始运行")
mod.warn("找不到目标")
mod.error("加载失败")

mod.log("debug", "当前值：", 42)
```

日志函数会把参数用空格连接。可用级别为 `trace`、`debug`、`info`、`warn`、`error` 和 `fatal`。

## 私有文件

文件 API 只能访问 `mod.private_dir` 内的相对路径：

```lua
local text, err = mod.read_file("settings.txt")
mod.write_file("settings.txt", "enabled=true")
local exists = mod.file_exists("settings.txt")
```

## 角色和世界存档

存档回调收到全局 `mod` 表。通过 `mod.save` 读写当前 Mod 的数据：

```lua
local visits = 0

function on_world_load()
    local data, version = mod.save.read()
    if version == 1 then
        visits = data.visits or 0
    end
    visits = visits + 1
end

function on_world_save()
    local ok, err = mod.save.write({ visits = visits }, 1)
    if not ok then
        mod.error(err)
    end
end
```

`read()` 返回数据和版本；没有存档时返回 `nil, nil`。`write(data, version)` 只能在保存回调里调用。
数据支持布尔值、数字、字符串、数组和字符串键表。每个 Mod 最多保存 1 MiB。

角色数据用 `on_load`/`on_save`，世界数据用 `on_world_load`/`on_world_save`。
这些是本地伴生存档，不会写入云存档；备份或移动本地角色、世界时，也要带上相应的 `.tef.ll` 文件。
