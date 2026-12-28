/*
 * JSFX
 * Copyright (C) 2004 and onwards, Cockos Incorporated
 * License: LGPL
 *
 * API entrypoint/necessary inclusion to be loaded by REAPER
 */

#include "sfxui.h"

#include "jsfx_api.h"
#include "live_server.h"

#include "resource.h"

#include "../jmde/reaper_plugin.h"

#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif !defined(_WIN32)
#include <link.h>
#endif
#ifndef _WIN32
#include <dlfcn.h>
#include <unistd.h>
#endif

const char *g_config_slider_classname = "REAPERhfader";

HINSTANCE g_hInst;

extern "C" {

#ifdef _WIN32
__declspec(dllexport) jsfxAPI JesusonicAPI=
#else
__attribute__((visibility("default"))) jsfxAPI JesusonicAPI=
#endif
{
  JSFX_API_VERSION_CURRENT,

  live_createInstance,
  sx_processSamples,
  sx_createUI,
  sx_getUIwnd,
  sx_deleteUI,
  live_destroyInstance,
  sx_getEffectName,
  sx_loadState,
  sx_saveState,

  sx_getNumParms,
  sx_getParmVal,
  sx_getParmName,
  sx_setParmVal,
  sx_set_midi_ctx,

  live_provideAPIFunctionGetter,

  sx_loadSerState,
  sx_saveSerState,

  sx_getFullFN,
  sx_getCurrentLatency,

  sx_updateHostNch,
  sx_getPinInfo,
  sx_hasParmChanged,

  sx_getParmDisplay,
  sx_parmIsEnum,

  sx_set_host_ctx,

  sx_getCurPresetName,
  sx_loadPreset,
  sx_setCurPresetName,
  sx_inlineEditor,
  sx_getTailSize,
  sx_getParmValueFromString,

  sx_extended,
};


BOOL WINAPI DllMain(HINSTANCE hDllInst, DWORD fdwReason, LPVOID res)
{
  if (fdwReason==DLL_PROCESS_ATTACH)
  {
    g_hInst=hDllInst;
  }
  return TRUE;
}

};

// Loading as a REAPER extension (UserPlugins/reaper_jsfxplus.*): REAPER has already loaded its own
// jsfx library and keeps a pointer to that library's JesusonicAPI, so overwrite the table with ours.

#ifdef _WIN32

static jsfxAPI *find_stock_api()
{
  HMODULE lib = GetModuleHandleA("jsfx.dll");
  return lib ? (jsfxAPI *)GetProcAddress(lib,"JesusonicAPI") : NULL;
}

static bool write_stock_api(jsfxAPI *dest, const jsfxAPI *src)
{
  return !!WriteProcessMemory(GetCurrentProcess(),dest,src,sizeof(*dest),NULL);
}

static bool is_stock_api_writable(jsfxAPI *api)
{
  const char *p = (const char *)api, *end = p + sizeof(*api);
  while (p < end)
  {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p,&mbi,sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        !(mbi.Protect & (PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))
      return false;
    p = (const char *)mbi.BaseAddress + mbi.RegionSize;
  }
  return true;
}

#else

static jsfxAPI *get_api_if_stock(const char *fn)
{
#ifdef __APPLE__
  static const char suffix[] = "/Contents/Plugins/jsfx.dylib";
#else
  static const char suffix[] = "/Plugins/jsfx.so";
#endif
  const size_t l = fn ? strlen(fn) : 0, sl = sizeof(suffix)-1;
  if (l < sl || strcmp(fn+l-sl,suffix)) return NULL;

  void *lib = dlopen(fn,RTLD_LAZY|RTLD_NOLOAD);
  if (!lib) return NULL;
  jsfxAPI *api = (jsfxAPI *)dlsym(lib,"JesusonicAPI");
  dlclose(lib); // only releases our reference, REAPER keeps its own
  return api;
}

#ifndef __APPLE__
static int find_stock_api_cb(struct dl_phdr_info *info, size_t sz, void *ctx)
{
  jsfxAPI *api = get_api_if_stock(info->dlpi_name);
  if (api) *(jsfxAPI **)ctx = api;
  return api != NULL;
}
#endif

static jsfxAPI *find_stock_api()
{
  jsfxAPI *api = NULL;
#ifdef __APPLE__
  for (uint32_t x = 0; !api && x < _dyld_image_count(); x ++)
    api = get_api_if_stock(_dyld_get_image_name(x));
#else
  dl_iterate_phdr(find_stock_api_cb,&api);
#endif
  return api;
}

// goes through a pipe, because read() fails with EFAULT rather than crashing if dest isn't writable
static bool write_stock_api(jsfxAPI *dest, const jsfxAPI *src)
{
  int fds[2];
  if (pipe(fds)) return false;
  const ssize_t sz = (ssize_t)sizeof(*dest); // fits in the pipe's buffer
  const bool ok = write(fds[1],src,sz) == sz && read(fds[0],dest,sz) == sz;
  close(fds[0]);
  close(fds[1]);
  return ok;
}

static bool is_stock_api_writable(jsfxAPI *api)
{
  const jsfxAPI tmp = *api;
  return write_stock_api(api,&tmp);
}

#endif

// Enabled setting, with its action and menu item. It is only applied at startup: REAPER can't pass effects
// created by one library to the other, so the table can't be changed once effects may have been loaded.
// When disabled, the functions below are the only part of this library that REAPER knows about.

#define ENABLED_INI_SECTION "jsfxplus"
#define ENABLED_INI_KEY "enabled"

static bool s_enabled; // setting, for the next startup
static bool s_active; // whether REAPER is using this library
static HWND s_main_hwnd;
static const char *(*s_get_ini_file)();
static void (*s_RefreshToolbar)(int command_id);
static gaccel_register_t s_toggle_action = { { 0, 0, 0 }, "JSFX+: Toggle enabled (applies after restarting REAPER)" };

static bool toggle_hookcommand(int command, int flag)
{
  if (!command || command != s_toggle_action.accel.cmd) return false;

  if (!WritePrivateProfileString(ENABLED_INI_SECTION,ENABLED_INI_KEY,s_enabled ? "0" : "1",s_get_ini_file()))
  {
    MessageBox(s_main_hwnd,"The setting could not be saved to REAPER's configuration file.","JSFX+",MB_OK);
    return true;
  }
  s_enabled = !s_enabled;
  if (s_RefreshToolbar) s_RefreshToolbar(command);

  if (s_enabled != s_active)
    MessageBox(s_main_hwnd,s_enabled ?
        "JSFX+ will be enabled the next time REAPER starts." :
        "JSFX+ will be disabled the next time REAPER starts, and REAPER's own JSFX will be used.",
        "JSFX+",MB_OK);
  return true;
}

static int toggle_state(int command)
{
  return command && command == s_toggle_action.accel.cmd ? (s_enabled ? 1 : 0) : -1;
}

static void toggle_menuhook(const char *menuidstr, void *menu, int flag)
{
  if (!menu || !menuidstr || strcmp(menuidstr,"Main extensions")) return;

  const int cmd = s_toggle_action.accel.cmd;
  if (flag == 0)
  {
    HMENU sub = CreatePopupMenu();
    InsertMenu(sub,0,MF_BYPOSITION|MF_STRING,cmd,"Enabled");
    InsertMenu((HMENU)menu,-1,MF_BYPOSITION|MF_POPUP|MF_STRING,(UINT_PTR)sub,"JSFX+");
  }
  else if (flag == 1)
  {
    CheckMenuItem((HMENU)menu,cmd,MF_BYCOMMAND|(s_enabled ? MF_CHECKED : MF_UNCHECKED));
  }
}

static void register_toggle(reaper_plugin_info_t *rec)
{
  if (!rec->Register || !s_get_ini_file) return;

  const int cmd = rec->Register("command_id",(void *)"JSFXPlusToggleEnabled");
  if (!cmd) return;

  s_main_hwnd = rec->hwnd_main;
  *(void **)&s_RefreshToolbar = rec->GetFunc("RefreshToolbar");
  s_toggle_action.accel.cmd = cmd;
  rec->Register("gaccel",&s_toggle_action);
  rec->Register("hookcommand",(void *)toggle_hookcommand);
  rec->Register("toggleaction",(void *)toggle_state);

  bool (*AddExtensionsMainMenu)();
  *(void **)&AddExtensionsMainMenu = rec->GetFunc("AddExtensionsMainMenu");
  if (AddExtensionsMainMenu)
  {
    rec->Register("hookcustommenu",(void *)toggle_menuhook);
    AddExtensionsMainMenu();
  }
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t *rec)
{
  if (!rec) return 0; // quitting. the stock table must keep pointing to us, REAPER may still use it

  if (rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc) return 0;

  *(void **)&s_get_ini_file = rec->GetFunc("get_ini_file");
  s_enabled = !s_get_ini_file || GetPrivateProfileInt(ENABLED_INI_SECTION,ENABLED_INI_KEY,1,s_get_ini_file()) != 0;
  if (!s_enabled)
  {
    register_toggle(rec);
    return 1;
  }

  const char *err = NULL;
  jsfxAPI *stock = find_stock_api();
  if (!stock || stock == &JesusonicAPI) err = "REAPER's JSFX library was not found";
  else if (stock->ver != JSFX_API_VERSION_CURRENT) err = "this version of REAPER uses a different JSFX API";
  else if (!is_stock_api_writable(stock)) err = "REAPER's JSFX function table is read-only";

  if (!err)
  {
    // from here we can't be unloaded, since this registers callbacks with REAPER
    JesusonicAPI.setREAPERapi(rec->GetFunc);
    write_stock_api(stock,&JesusonicAPI);
    s_active = true;
    register_toggle(rec);
    return 1;
  }

  void (*ShowConsoleMsg)(const char *msg);
  *(void **)&ShowConsoleMsg = rec->GetFunc("ShowConsoleMsg");
  if (ShowConsoleMsg)
  {
    char buf[512];
    snprintf(buf,sizeof(buf),"JSFX+ could not be loaded, using REAPER's own JSFX: %s.\n",err);
    ShowConsoleMsg(buf);
  }
  return 0;
}

extern int g_last_srate;

INT_PTR sx_extended(SX_Instance *sx, int msg, void *parm1, void *parm2)
{
  if (msg == JSFX_EXT_SET_SRATE)
    g_last_srate = (int) (INT_PTR)parm1;
  if (sx) switch (msg)
  {
    case JSFX_EXT_GETFLAGS: return sx->m_misc_flags;
    case JSFX_EXT_GET_GR:
      if (!sx->m_ext_gr_meter || *sx->m_ext_gr_meter > 9999.0)
        return 0;
      if (parm1) *(double *)parm1 = *sx->m_ext_gr_meter;
    return 1;
    case JSFX_EXT_GET_DEFVAL:
      return sx->get_param_default_value_normalized((int)(INT_PTR)parm1, (double*)parm2)?1:0;
    case JSFX_EXT_GET_NOTENAME:
    {
      const int *parms = (const int*)parm1;
      return parms ? (INT_PTR)sx->get_note_name(parms[0],parms[1],parms[2]) : 0;
    }
  }
  return 0;
}


#ifndef _WIN32 // MAC resources
#define TVS_HASBUTTONS 0
#define TBS_AUTOTICKS 0
#define SS_CENTERIMAGE 0
#include "../WDL/swell/swell-dlggen.h"
#include "res.rc_mac_dlg"
#undef BEGIN
#undef END
#include "../WDL/swell/swell-menugen.h"
#include "res.rc_mac_menu"
#endif
