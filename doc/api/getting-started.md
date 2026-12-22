# 创建一个 Mod

最小项目包含 3 个清单文件和一个入口脚本：

```text
hello/
├── Info.json
├── Manifest.json
├── luamod.json
└── Resources/
    └── lib/
        └── main.lua
```

## Info.json (更多信息请参考TEFManager的文档)

```json
{
  "pkgId": "example.hello",
  "name": "Hello",
  "author": "作者名",
  "version": "1.0.0",
  "versionCode": 1,
  "dependence": [],
  "support": {
    "android": { "arm64": true },
    "linux": { "x64": true }
  }
}
```

按实际支持的平台调整 `support`。`pkgId` 是 Mod 的唯一标识，也是跨 Mod 引用使用的名称。

## Manifest.json

```json
{
  "type": "Mod",
  "file": "luamod.json",
  "parentLoader": "lzup333.lualoader",
  "resources": "Resources",
  "modloader": { "type": "null" },
  "plugins": { "type": "null" },
  "tefkernel": { "minVersion": "1.1.1" }
}
```

## luamod.json

```json
{
  "schema_version": 3,
  "api_version": 3,
  "entry": "main.lua",
  "version": { "name": "1.0.0", "code": 1 },
  "multiplayer": { "safe": false }
}
```

## 入口脚本

```lua
function load()
    mod.info("你好，" .. mod.id)
end
```

用全局函数声明回调；不要返回生命周期表。内容注册放在 `load()` 中。详见 [schema 3](schema-3.md)。

## 检查和打包

从 LuaLoader 仓库运行项目检查工具：

```sh
python3 tools/validate_lua_mod.py /path/to/hello
```

把 `Info.json`、`Manifest.json`、`luamod.json` 和整个 `Resources/` 放在 ZIP 根目录，再用 TEFManager 安装。
