#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include "lua.h"
#include "lauxlib.h"

#ifdef __cplusplus
}

extern "C" {
#endif

/**
 * Registers cc.NetClient into the already created "cc" Lua module.
 * Returns 1 on success.
 */
int register_all_netplugin(lua_State* L);

#ifdef __cplusplus
}
#endif
