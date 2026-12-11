/*******************************************************************************
 * LuaLoader - lua_state_lock
 * Copyright (C) 2026 lzup333
 *
 * 每个 Lua 状态机一把递归锁，指针放在 lua_State 的 extraspace 里。
 * 协程（lua_newthread）会拷贝主线程的 extraspace，所以同属一个状态机的
 * 所有线程共享同一把锁。
 *
 * 背景：游戏的钩子可能从任意线程触发（世界生成线程、网络线程、渲染线程），
 * 而一个 Mod 只有一份 lua_State。两个线程同时进入会把 VM 的调用帧踩坏，
 * 表现就是 luaV_execute 里读到 NULL 闭包后 SIGSEGV。
 * 因此所有 C++ → Lua 的入口都必须持有这把锁。
 *******************************************************************************/

#pragma once

#include <mutex>

extern "C" {
#include "lua.h"
}

namespace lualoader {

struct StateLockSlot {
    std::recursive_mutex mutex;
};

inline StateLockSlot *&state_lock_slot(lua_State *L) {
    return *static_cast<StateLockSlot **>(lua_getextraspace(L));
}

/// 状态机创建后立刻调用一次
inline void install_state_lock(lua_State *L) {
    if (L)
        state_lock_slot(L) = new StateLockSlot();
}

/// RAII：C++ 调进 Lua 时持锁，递归锁允许同一线程内的钩子嵌套回调
class StateLock {
public:
    explicit StateLock(lua_State *L)
        : slot_(L ? state_lock_slot(L) : nullptr) {
        if (slot_)
            slot_->mutex.lock();
    }

    ~StateLock() {
        if (slot_)
            slot_->mutex.unlock();
    }

    StateLock(const StateLock &) = delete;
    StateLock &operator=(const StateLock &) = delete;

private:
    StateLockSlot *slot_;
};

} // namespace lualoader
