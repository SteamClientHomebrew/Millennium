/**
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|_|___|_|_|_|_|_|___|_|_|_|
 *
 * ==================================================
 *
 * Copyright (c) 2026 Project Millennium
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <lua.hpp>
#include <chrono>
#include <ctime>
#include <sstream>
#include <iomanip>
#include <cstring>

using namespace std::chrono;

static int datetime_now(lua_State* L)
{
    auto now = system_clock::now();
    auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count();
    lua_pushnumber(L, (lua_Number)ms);
    return 1;
}

static int datetime_unix(lua_State* L)
{
    auto now = system_clock::now();
    auto sec = duration_cast<seconds>(now.time_since_epoch()).count();
    lua_pushnumber(L, (lua_Number)sec);
    return 1;
}

static int datetime_from_unix(lua_State* L)
{
    lua_Number sec = luaL_checknumber(L, 1);
    lua_pushnumber(L, sec * 1000);
    return 1;
}

static int datetime_to_unix(lua_State* L)
{
    lua_Number ms = luaL_checknumber(L, 1);
    lua_pushnumber(L, ms / 1000);
    return 1;
}

static int datetime_format(lua_State* L)
{
    lua_Number ms = luaL_checknumber(L, 1);
    const char* fmt = luaL_optstring(L, 2, "%Y-%m-%d %H:%M:%S");
    bool utc = lua_toboolean(L, 3);

    auto tp = system_clock::time_point(milliseconds((long long)ms));
    auto t = system_clock::to_time_t(tp);

    std::stringstream ss;
    ss << std::put_time(utc ? std::gmtime(&t) : std::localtime(&t), fmt);

    lua_pushstring(L, ss.str().c_str());
    return 1;
}

static int datetime_parse(lua_State* L)
{
    const char* str = luaL_checkstring(L, 1);
    const char* fmt = luaL_optstring(L, 2, "%Y-%m-%d %H:%M:%S");

    std::tm tm = {};
    std::istringstream ss(str);
    ss >> std::get_time(&tm, fmt);

    if (ss.fail()) {
        lua_pushnil(L);
        lua_pushstring(L, "Parse failed");
        return 2;
    }

    tm.tm_isdst = -1; /* let mktime work out daylight saving time */
    auto tp = system_clock::from_time_t(std::mktime(&tm));
    auto ms = duration_cast<milliseconds>(tp.time_since_epoch()).count();

    lua_pushnumber(L, (lua_Number)ms);
    return 1;
}

static int datetime_add(lua_State* L)
{
    lua_Number ms = luaL_checknumber(L, 1);
    lua_Integer delta = luaL_checkinteger(L, 2);
    const char* unit = luaL_optstring(L, 3, "seconds");

    lua_Integer mult = 1000;
    if (strcmp(unit, "minutes") == 0)
        mult = 60000;
    else if (strcmp(unit, "hours") == 0)
        mult = 3600000;
    else if (strcmp(unit, "days") == 0)
        mult = 86400000;
    else if (strcmp(unit, "seconds") == 0)
        mult = 1000;
    else if (strcmp(unit, "milliseconds") == 0)
        mult = 1;

    lua_pushnumber(L, ms + (lua_Number)(delta * mult));
    return 1;
}

static int datetime_diff(lua_State* L)
{
    lua_Number ms1 = luaL_checknumber(L, 1);
    lua_Number ms2 = luaL_checknumber(L, 2);
    const char* unit = luaL_optstring(L, 3, "seconds");

    lua_Number diff_ms = ms1 - ms2;
    lua_Number result = diff_ms / 1000;

    if (strcmp(unit, "minutes") == 0)
        result = diff_ms / 60000;
    else if (strcmp(unit, "hours") == 0)
        result = diff_ms / 3600000;
    else if (strcmp(unit, "days") == 0)
        result = diff_ms / 86400000;
    else if (strcmp(unit, "milliseconds") == 0)
        result = diff_ms;

    lua_pushnumber(L, result);
    return 1;
}

static int datetime_components(lua_State* L)
{
    lua_Number ms = luaL_checknumber(L, 1);
    bool utc = lua_toboolean(L, 2);

    auto tp = system_clock::time_point(milliseconds((long long)ms));
    auto t = system_clock::to_time_t(tp);
    std::tm* tm = utc ? std::gmtime(&t) : std::localtime(&t);

    /* out of range, on Windows that includes dates before 1970 */
    if (!tm) {
        lua_pushnil(L);
        lua_pushstring(L, "Date out of range");
        return 2;
    }

    lua_createtable(L, 0, 7);
    lua_pushinteger(L, tm->tm_year + 1900);
    lua_setfield(L, -2, "year");
    lua_pushinteger(L, tm->tm_mon + 1);
    lua_setfield(L, -2, "month");
    lua_pushinteger(L, tm->tm_mday);
    lua_setfield(L, -2, "day");
    lua_pushinteger(L, tm->tm_hour);
    lua_setfield(L, -2, "hour");
    lua_pushinteger(L, tm->tm_min);
    lua_setfield(L, -2, "minute");
    lua_pushinteger(L, tm->tm_sec);
    lua_setfield(L, -2, "second");
    lua_pushinteger(L, tm->tm_wday);
    lua_setfield(L, -2, "weekday");

    return 1;
}

static int datetime_create(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);

    std::tm tm = {};

    lua_getfield(L, 1, "year");
    tm.tm_year = lua_tointeger(L, -1) - 1900;
    lua_pop(L, 1);

    lua_getfield(L, 1, "month");
    tm.tm_mon = lua_tointeger(L, -1) - 1;
    lua_pop(L, 1);

    lua_getfield(L, 1, "day");
    tm.tm_mday = lua_tointeger(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, 1, "hour");
    tm.tm_hour = lua_tointeger(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, 1, "minute");
    tm.tm_min = lua_tointeger(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, 1, "second");
    tm.tm_sec = lua_tointeger(L, -1);
    lua_pop(L, 1);

    tm.tm_isdst = -1; /* let mktime work out daylight saving time */
    auto tp = system_clock::from_time_t(std::mktime(&tm));
    auto ms = duration_cast<milliseconds>(tp.time_since_epoch()).count();

    lua_pushnumber(L, (lua_Number)ms);
    return 1;
}

static const luaL_Reg datetime_funcs[] = {
    { "now",        datetime_now        },
    { "unix",       datetime_unix       },
    { "from_unix",  datetime_from_unix  },
    { "to_unix",    datetime_to_unix    },
    { "format",     datetime_format     },
    { "parse",      datetime_parse      },
    { "add",        datetime_add        },
    { "diff",       datetime_diff       },
    { "components", datetime_components },
    { "create",     datetime_create     },
    { nullptr,      nullptr             }
};

extern "C" int luaopen_datetime_lib(lua_State* L)
{
    luaL_newlib(L, datetime_funcs);
    return 1;
}
