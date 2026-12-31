# arrowmods build (run on Linux; the Windows DLL is cross-compiled with mingw-w64).
#   make            -> build/linux/arrowmods.so and build/windows/dwmapi.dll
#   make harness    -> build/linux/harness.so and build/windows-harness/dwmapi.dll
TP      ?= ../third_party
LUA     := $(TP)/lua-5.4.8/src
QJS     := $(TP)/quickjs
LUA_SRC := $(filter-out $(LUA)/lua.c $(LUA)/luac.c,$(wildcard $(LUA)/*.c))
QJS_SRC := $(QJS)/quickjs.c $(QJS)/libregexp.c $(QJS)/libunicode.c $(QJS)/dtoa.c
PPY     := $(TP)/pocketpy
INC     := -I. -I$(LUA) -I$(QJS) -I$(TP)
CFLAGS  := -O2 -g0 -fvisibility=hidden -fno-strict-aliasing $(INC)
WARN    := -Wall -Wextra -Wno-unused-function
LIN_CC  := gcc
WIN_CC  := x86_64-w64-mingw32-gcc

OBJ_L   := build/linux/obj
OBJ_W   := build/windows/obj

LUA_OBJ_L := $(patsubst $(LUA)/%.c,$(OBJ_L)/lua_%.o,$(LUA_SRC))
QJS_OBJ_L := $(patsubst $(QJS)/%.c,$(OBJ_L)/qjs_%.o,$(QJS_SRC))
LUA_OBJ_W := $(patsubst $(LUA)/%.c,$(OBJ_W)/lua_%.o,$(LUA_SRC))
QJS_OBJ_W := $(patsubst $(QJS)/%.c,$(OBJ_W)/qjs_%.o,$(QJS_SRC))

all: build/linux/arrowmods.so build/windows/dwmapi.dll
harness: build/linux/harness.so build/windows-harness/dwmapi.dll

PPY_DEF := -DPK_ENABLE_OS=0 -DNDEBUG
PPY_OBJ_L := $(OBJ_L)/pocketpy.o
PPY_OBJ_W := $(OBJ_W)/pocketpy.o
$(PPY_OBJ_L): $(PPY)/pocketpy.c $(PPY)/pocketpy.h | $(OBJ_L)
	$(LIN_CC) $(CFLAGS) -w -fPIC $(PPY_DEF) -c $< -o $@
$(PPY_OBJ_W): $(PPY)/pocketpy.c $(PPY)/pocketpy.h | $(OBJ_W)
	$(WIN_CC) $(CFLAGS) -w -std=gnu11 -include $(PPY)/win_shim.h $(PPY_DEF) -c $< -o $@

$(OBJ_L)/lua_%.o: $(LUA)/%.c | $(OBJ_L)
	$(LIN_CC) $(CFLAGS) -fPIC -DLUA_USE_LINUX -c $< -o $@
$(OBJ_L)/qjs_%.o: $(QJS)/%.c | $(OBJ_L)
	$(LIN_CC) $(CFLAGS) -fPIC -D_GNU_SOURCE -c $< -o $@
$(OBJ_W)/lua_%.o: $(LUA)/%.c | $(OBJ_W)
	$(WIN_CC) $(CFLAGS) -c $< -o $@
$(OBJ_W)/qjs_%.o: $(QJS)/%.c | $(OBJ_W)
	$(WIN_CC) $(CFLAGS) -c $< -o $@

$(OBJ_L) $(OBJ_W) build/windows-harness:
	mkdir -p $@

COMMON := am_lua.c am_js.c am_py.c am_native.c
build/linux/arrowmods.so: arrowmods.c am_replay.h am_fast.h $(COMMON) am_api.h am_plugin.h $(LUA_OBJ_L) $(QJS_OBJ_L) $(PPY_OBJ_L)
	$(LIN_CC) $(CFLAGS) $(WARN) -fPIC -shared -o $@ arrowmods.c $(COMMON) $(LUA_OBJ_L) $(QJS_OBJ_L) $(PPY_OBJ_L) -ldl -lpthread -lm -s
build/linux/harness.so: harness_am.c harness_extra.c arrowmods.c am_replay.h am_fast.h $(COMMON) am_api.h am_plugin.h $(LUA_OBJ_L) $(QJS_OBJ_L) $(PPY_OBJ_L)
	$(LIN_CC) $(CFLAGS) -w -fPIC -shared -o $@ harness_am.c $(COMMON) $(LUA_OBJ_L) $(QJS_OBJ_L) $(PPY_OBJ_L) -ldl -lpthread -lm

WIN_LIBS := -static -static-libgcc
build/windows/dwmapi.dll: arrowmods.c am_replay.h am_fast.h $(COMMON) am_api.h am_plugin.h dwmapi_proxy.S dwmapi.def $(LUA_OBJ_W) $(QJS_OBJ_W) $(PPY_OBJ_W)
	$(WIN_CC) $(CFLAGS) $(WARN) -shared -o $@ arrowmods.c $(COMMON) dwmapi_proxy.S dwmapi.def $(LUA_OBJ_W) $(QJS_OBJ_W) $(PPY_OBJ_W) $(WIN_LIBS) -s
build/windows-harness/dwmapi.dll: harness_am.c harness_extra.c arrowmods.c am_replay.h am_fast.h $(COMMON) am_api.h am_plugin.h dwmapi_proxy.S dwmapi.def $(LUA_OBJ_W) $(QJS_OBJ_W) $(PPY_OBJ_W) | build/windows-harness
	$(WIN_CC) $(CFLAGS) -w -shared -o $@ harness_am.c $(COMMON) dwmapi_proxy.S dwmapi.def $(LUA_OBJ_W) $(QJS_OBJ_W) $(PPY_OBJ_W) $(WIN_LIBS)

clean:
	rm -rf build
.PHONY: all harness clean

# Example/test native plugin (tests/mods/e_native): plugin.so for Linux, plugin.dll for Windows.
PLUG := tests/mods/e_native
plugins: $(PLUG)/plugin.so $(PLUG)/plugin.dll
$(PLUG)/plugin.so: $(PLUG)/plugin.cpp am_plugin.h am_plugin.hpp
	g++ -std=c++20 -O2 -shared -fPIC -fvisibility=hidden -I. -o $@ $< -s
$(PLUG)/plugin.dll: $(PLUG)/plugin.cpp am_plugin.h am_plugin.hpp
	x86_64-w64-mingw32-g++ -std=c++20 -O2 -shared -I. -static -o $@ $< -s
.PHONY: plugins
