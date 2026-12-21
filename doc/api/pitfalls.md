# 常见问题

- 内容和配方要在 `load()` 中注册。
- 自定义内容一律用 `loader_id:mod_id:name` 引用。
- 物品使用回调不会替你设置使用方式。按原版需要设置 `useStyle`、`useTime` 和 `useAnimation`。
- PatchLib 的托管对象句柄可能只在本次回调中有效。需要跨帧保留时使用 `mod.patch.retain()`。
- Android 读写字段时显式填写类型，例如 `int32`。
- 联机时由服务端修改世界。客机需要通过 `mod.net` 发起请求, 随后服务端处理并广播
