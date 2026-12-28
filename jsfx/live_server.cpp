/*
 * JSFX
 * License: LGPL
 *
 * live server for external tools: lets them list effects, read their state, recompile them, and control the transport.
 * The protocol is documented in LIVE_SERVER.md
 *
 * Everything runs on the main thread, from a timer which polls non-blocking sockets.
 */

#ifdef _WIN32
#include <winsock2.h> // must precede windows.h
#pragma comment(lib,"ws2_32.lib")
#else
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>

#include "sfxui.h"
#include "live_server.h"
#include "../WDL/jsonparse.h"
#include "../WDL/wdlutf8.h"

#ifdef _WIN32
typedef SOCKET socket_t;
#else
typedef int socket_t;
#define INVALID_SOCKET (-1)
#define closesocket(s) close(s)
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // macOS uses SO_NOSIGPIPE
#endif

#define LIVE_PROTOCOL_VERSION 1
#define LIVE_FOLDER ".jsfx-live" // in the user's home, must exist for the server to run

enum
{
  TIMER_OFF=3000, // interval when not listening, i.e. how often to look for the folder
  TIMER_IDLE=200, // listening, no clients
  TIMER_ACTIVE=30,
  FOLDER_CHECK_INTERVAL=3000,

  MAX_CLIENTS=16,
  MAX_REQUEST_SIZE=1<<20,
  MAX_HELLO_SIZE=4096, // same, before the client is authorized
  MAX_REQUEST_DEPTH=16, // wdl_json_parser is recursive
  MAX_PENDING_OUTPUT=1<<20, // requests wait while the client has this much to read
  MAX_MEMORY_COUNT=65536, // values per request
  NUM_USER_STRINGS=64, // same as the IDE's variable list
  HELLO_TIMEOUT=5000,
  CLOSE_TIMEOUT=2000,
};

static ReaProject *(*EnumProjects)(int idx, char *projfn, int projfn_sz);
static int (*GetPlayStateEx)(ReaProject *proj);
static void (*OnPlayButtonEx)(ReaProject *proj);
static void (*OnStopButtonEx)(ReaProject *proj);

/////////////// registry of live instances

struct liveInstance
{
  int id;
  SX_Instance *sx;
};
static WDL_Mutex s_instances_mutex; // held while using an instance, so that it can't be destroyed
static WDL_TypedBuf<liveInstance> s_instances;

SX_Instance *live_createInstance(const char *dir_root, const char *effect_name, bool *wantWak)
{
  SX_Instance *sx = sx_createInstance(dir_root,effect_name,wantWak);
  if (sx)
  {
    static int last_id;
    WDL_MutexLock lock(&s_instances_mutex);
    liveInstance rec = { ++last_id, sx };
    s_instances.Add(rec);
  }
  return sx;
}

void live_destroyInstance(SX_Instance *sx)
{
  s_instances_mutex.Enter();
  for (int x = 0; x < s_instances.GetSize(); x ++)
  {
    if (s_instances.Get()[x].sx == sx)
    {
      s_instances.Delete(x);
      break;
    }
  }
  s_instances_mutex.Leave();

  sx_destroyInstance(sx);
}

static SX_Instance *find_instance(int id) // caller must own s_instances_mutex
{
  for (int x = 0; x < s_instances.GetSize(); x ++)
    if (s_instances.Get()[x].id == id) return s_instances.Get()[x].sx;
  return NULL;
}

/////////////// JSON output

static void json_string(WDL_FastString *out, const char *str, int len=-1) // must be null-terminated even if len is specified
{
  const char * const end = str + (len < 0 ? strlen(str) : len);
  out->Append("\"");
  while (str < end)
  {
    const unsigned char b = (unsigned char) *str;
    if (b < 0x80)
    {
      if (b == '"' || b == '\\')
      {
        out->Append("\\");
        out->Append(str,1);
      }
      else if (b < ' ') out->AppendFormatted(16,"\\u%04x",b);
      else out->Append(str,1);
      str++;
    }
    else
    {
      int c;
      const int l = wdl_utf8_parsechar(str,&c);
      if (l > 1 && b >= 0xC2 && c <= 0x10FFFF && (c < 0xD800 || c > 0xDFFF))
      {
        out->Append(str,l);
        str += l;
      }
      else
      {
        out->Append("\xEF\xBF\xBD"); // U+FFFD
        str++;
      }
    }
  }
  out->Append("\"");
}

static void json_string_or_null(WDL_FastString *out, const char *str)
{
  if (str && *str) json_string(out,str);
  else out->Append("null");
}

static void json_number(WDL_FastString *out, double v)
{
  if (v != v) out->Append("\"nan\"");
  else if (v > DBL_MAX) out->Append("\"inf\"");
  else if (v < -DBL_MAX) out->Append("\"-inf\"");
  else if (v == 0.0) out->Append("0"); // most of the memory, usually
  else
  {
    char buf[64];
    snprintf(buf,sizeof(buf),"%.15g",v);
    if (strtod(buf,NULL) != v) snprintf(buf,sizeof(buf),"%.17g",v);
    for (char *p = buf; *p; p ++) if (*p == ',') *p = '.'; // depends on the locale
    out->Append(buf);
  }
}

/////////////// JSON input

static bool json_get_int(const wdl_json_element *e, int *out) // non-negative only
{
  const char *p = e && !e->m_value_string ? e->m_value : NULL;
  if (!p || !*p) return false;
  int l = 0;
  while (p[l] >= '0' && p[l] <= '9') l++;
  if (p[l] || l > 9 || (l > 1 && *p == '0')) return false;
  *out = atoi(p);
  return true;
}

static bool json_depth_ok(const char *p, int len) // counts brackets in strings too, which is fine
{
  int depth = 0;
  while (len-- > 0)
  {
    if (*p == '[' || *p == '{') { if (++depth > MAX_REQUEST_DEPTH) return false; }
    else if (*p == ']' || *p == '}') depth--;
    p++;
  }
  return true;
}

/////////////// requests

// handlers append their result to out and return NULL, or return an error code and set msg
#define LIVE_HANDLER(name) static const char *name(const wdl_json_element *params, WDL_FastString *out, const char **msg)

LIVE_HANDLER(handle_hello) // the token was checked by the caller
{
  out->AppendFormatted(64,"{\"protocol\":%d}",LIVE_PROTOCOL_VERSION);
  return NULL;
}

static ReaProject *get_instance_project(SX_Instance *sx) // can return NULL
{
  return sx->m_hostctx && GetProjectFromFxDsp ? GetProjectFromFxDsp(sx->m_hostctx) : NULL;
}

static void append_project(ReaProject *proj, WDL_FastString *out)
{
  bool found = false;
  if (proj && EnumProjects)
  {
    char fn[4096];
    ReaProject *p;
    for (int x = 0; !found && (fn[0]=0, p = EnumProjects(x,fn,sizeof(fn))) != NULL; x ++)
    {
      if (p != proj) continue;
      found = true;
      out->AppendFormatted(64,"{\"number\":%d,\"path\":",x+1);
      json_string_or_null(out,fn);
      out->Append("}");
    }
  }
  if (!found) out->Append("null");
}

static void append_placement(SX_Instance *sx, WDL_FastString *out)
{
  void * const ctx = sx->m_hostctx;
  ReaProject * const proj = get_instance_project(sx);

  out->Append(",\"project\":");
  append_project(proj,out);

  int pos = 0, flags = 0;
  const int tridx = ctx && fxGetPlacement ? fxGetPlacement(ctx,&pos,&flags) : -99; // -1=master, -2=hardware output

  out->Append(",\"track\":");
  if (tridx == -1)
  {
    out->Append("{\"number\":0,\"name\":\"MASTER\"}"); // same name as GetTrackName()
  }
  else
  {
    MediaTrack *tr = tridx >= 0 && proj && GetTrack && GetTrackName ? GetTrack(proj,tridx) : NULL;
    char name[1024];
    name[0]=0;
    if (tr && GetTrackName(tr,name,sizeof(name)))
    {
      out->AppendFormatted(64,"{\"number\":%d,\"name\":",tridx+1);
      json_string(out,name);
      out->Append("}");
    }
    else out->Append("null");
  }

  if (tridx < -2)
  {
    out->Append(",\"chain\":null,\"fxIndex\":null,\"inContainer\":false");
  }
  else
  {
    out->AppendFormatted(128,",\"chain\":\"%s\",\"fxIndex\":%d,\"inContainer\":%s",
      tridx == -2 ? "hardware" : (flags&1) ? "take" : (flags&2) ? "input" : "track",
      pos, (flags&8) ? "true" : "false");
  }
}

// only uses things which are modified by the main thread, so that this doesn't need m_mutex, and works if @gfx is running
LIVE_HANDLER(handle_instances)
{
  WDL_MutexLock lock(&s_instances_mutex);

  out->Append("[");
  for (int x = 0; x < s_instances.GetSize(); x ++)
  {
    SX_Instance * const sx = s_instances.Get()[x].sx;

    out->AppendFormatted(64,"%s{\"id\":%d,\"path\":",x ? "," : "",s_instances.Get()[x].id);
    json_string(out,sx->m_full_actual_fn_used.Get());

    out->Append(",\"files\":[");
    int cnt = 0;
    for (int pass = 0; pass < 2; pass ++)
    {
      const WDL_PtrList<char> *list = pass ? &sx->m_files_failed : &sx->m_files;
      for (int i = 0; i < list->GetSize(); i ++)
      {
        const char *fn = list->Get(i);
        if (pass)
        {
          int j = 0;
          while (j < sx->m_files.GetSize() && strcmp(sx->m_files.Get(j),fn)) j++;
          if (j < sx->m_files.GetSize()) continue; // already listed
        }
        if (cnt++) out->Append(",");
        json_string(out,fn);
      }
    }

    out->Append("],\"name\":");
    char name[512];
    sx->m_string_sermutex.Enter(); // effects can write to #dbg_desc
    lstrcpyn_safe(name,sx->m_description.Get(),sizeof(name));
    sx->m_string_sermutex.Leave();
    json_string(out,name[0] ? name : sx->m_name.Get());

    append_placement(sx,out);

    out->Append(",\"gmem\":");
    json_string_or_null(out,sx->m_gmem_name.Get());

    out->AppendFormatted(128,",\"generation\":%d,\"loadedAt\":%.0f,\"lastError\":",sx->m_generation,sx->m_loaded_at);
    json_string_or_null(out,sx->m_last_error);
    out->Append(",\"lastErrorFile\":");
    json_string_or_null(out,sx->m_last_error_file.Get());
    out->Append(",\"lastWarning\":");
    json_string_or_null(out,sx->m_last_warning);
    out->Append("}");
  }
  out->Append("]");
  return NULL;
}

struct liveVar
{
  const char *name;
  const EEL_F *ptr; // if NULL, v is already set
  double v;
};

static void add_var(WDL_TypedBuf<liveVar> *list, const char *name, const EEL_F *ptr, double v=0.0)
{
  liveVar rec = { name, ptr, v };
  list->Add(rec);
}

static int enum_vars_proc(const char *name, EEL_F *val, void *ctx)
{
  add_var((WDL_TypedBuf<liveVar> *)ctx,name,val);
  return 1;
}

// returns the name without _global., or NULL if not global
static const char *get_global_name(const char *name)
{
  if (!strnicmp(name,"_global.",8) && name[8]) return name+8;
  if (!strnicmp(name,"reg",3) && name[3] >= '0' && name[3] <= '9' && name[4] >= '0' && name[4] <= '9' && !name[5]) return name;
  return NULL;
}

static const char *get_instance_id(const wdl_json_element *params, int *id, const char **msg) // same return value as handlers
{
  if (params && json_get_int(params->get_item_by_name("instance"),id)) return NULL;
  *msg = "instance must be a number";
  return "invalid_params";
}

// caller must own s_instances_mutex. fails if m_mutex can't be safely waited for
static const char *get_usable_instance(int id, SX_Instance **sx, const char **msg)
{
  *sx = find_instance(id);
  if (!*sx)
  {
    *msg = "no such instance";
    return "unknown_instance";
  }
  if (!(*sx)->m_vm)
  {
    *msg = "effect has no VM";
    return "internal";
  }
  if ((*sx)->m_in_gfx)
  {
    // @gfx has a menu open or similar, and owns m_init_mutex: waiting for m_mutex could deadlock
    *msg = "@gfx is running";
    return "busy";
  }
  return NULL;
}

LIVE_HANDLER(handle_variables)
{
  int id;
  const char *err = get_instance_id(params,&id,msg);
  if (err) return err;

  const wdl_json_element *names = params->get_item_by_name("names");
  if (names)
  {
    bool ok = names->is_array();
    const wdl_json_element *e;
    for (int x = 0; ok && (e = names->enum_item(x)); x ++) ok = e->get_string_value() != NULL;
    if (!ok)
    {
      *msg = "names must be an array of strings";
      return "invalid_params";
    }
  }

  WDL_MutexLock lock(&s_instances_mutex);

  SX_Instance *sx;
  err = get_usable_instance(id,&sx,msg);
  if (err) return err;

  // variables are only added or removed by the main thread, so m_mutex is not needed to get pointers to them.
  // globals can be freed by another effect, so get their values immediately (and don't use NSEEL_VM_getvar() for them,
  // which has the side effect of keeping all globals allocated)
  WDL_TypedBuf<liveVar> vars;
  WDL_PtrList_DeleteOnDestroy<char> tmpnames(free);
  if (names)
  {
    const wdl_json_element *e;
    for (int x = 0; (e = names->enum_item(x)); x ++)
    {
      const char *name = e->get_string_value();
      const char *gname = get_global_name(name);
      if (gname)
      {
        NSEEL_HOSTSTUB_EnterMutex();
        const nseel_globalVarItem *p = nseel_globalreg_list;
        while (p && stricmp(p->name,gname)) p = p->_next;
        if (p) add_var(&vars,name,NULL,p->data);
        NSEEL_HOSTSTUB_LeaveMutex();
      }
      else
      {
        const EEL_F *ptr = sx_effect_var_resolver(sx,name); // splX
        if (!ptr) ptr = NSEEL_VM_getvar(sx->m_vm,name);
        if (ptr) add_var(&vars,name,ptr);
      }
    }
  }
  else
  {
    NSEEL_VM_enumallvars(sx->m_vm,enum_vars_proc,&vars);

    // same channels as the IDE's variable list
    int in_pins = sx->m_in_pinnames.GetSize();
    if (!in_pins && !sx->m_has_no_inputs) in_pins = sx->m_last_nch;
    int out_pins = sx->m_out_pinnames.GetSize();
    if (!out_pins && !sx->m_has_no_outputs) out_pins = sx->m_last_nch;
    const int nspl = wdl_min(wdl_max(in_pins,out_pins),MAX_NCH);
    char buf[64];
    for (int x = 0; x < nspl; x ++)
    {
      snprintf(buf,sizeof(buf),"spl%d",x);
      add_var(&vars,tmpnames.Add(strdup(buf)),sx->m_spls+x);
    }

    WDL_FastString s;
    NSEEL_HOSTSTUB_EnterMutex();
    for (const nseel_globalVarItem *p = nseel_globalreg_list; p; p = p->_next)
    {
      s.Set("_global.");
      s.Append(p->name);
      add_var(&vars,tmpnames.Add(strdup(s.Get())),NULL,p->data);
    }
    NSEEL_HOSTSTUB_LeaveMutex();
  }

  // the audio thread might be waiting for this, so only copy values
  liveVar * const list = vars.Get();
  const int n = vars.GetSize();
  sx->m_mutex.Enter();
  for (int x = 0; x < n; x ++) if (list[x].ptr) list[x].v = *list[x].ptr;
  const bool init_pending = (sx->m_need_init&2) != 0;
  sx->m_mutex.Leave();

  out->AppendFormatted(128,"{\"generation\":%d,\"initPending\":%s,\"vars\":{",sx->m_generation,init_pending ? "true" : "false");
  for (int x = 0; x < n; x ++)
  {
    if (x) out->Append(",");
    json_string(out,list[x].name);
    out->Append(":");
    json_number(out,list[x].v);
  }
  out->Append("}}");
  return NULL;
}

struct liveString
{
  const char *name; // without the #, NULL if numbered
  int idx; // if numbered
  int offs, len; // in the buffer
};

LIVE_HANDLER(handle_strings)
{
  int id;
  const char *err = get_instance_id(params,&id,msg);
  if (err) return err;

  WDL_MutexLock lock(&s_instances_mutex);

  SX_Instance *sx;
  err = get_usable_instance(id,&sx,msg);
  if (err) return err;

  // the audio thread might be waiting for m_string_sermutex, so allocate outside of it, and retry if there wasn't enough space.
  // names can be added by the audio thread, but only freed by the main thread
  WDL_TypedBuf<liveString> list;
  WDL_TypedBuf<char> buf;
  int n;
  for (;;)
  {
    int size = 0;
    n = 0;
    sx->m_string_sermutex.Enter();
    bool named = true;
    for (int x = 0; named || x < NUM_USER_STRINGS; x ++)
    {
      liveString rec = { NULL, x, size, 0 };
      const char *str;
      if (named)
      {
        str = sx->EnumerateNamedStrings(x,&rec.name,&rec.len);
        if (!str)
        {
          // end of the list. #dbg_desc isn't in it
          named = false;
          x = -1;
          rec.name = "dbg_desc";
          str = sx->m_description.Get();
          rec.len = sx->m_description.GetLength();
        }
      }
      else
      {
        str = sx->GetUserString(x,&rec.len);
        if (!str || !rec.len) continue;
      }

      size += rec.len + 1;
      if (n < list.GetSize() && size <= buf.GetSize())
      {
        list.Get()[n] = rec;
        memcpy(buf.Get()+rec.offs,str,rec.len);
        buf.Get()[rec.offs+rec.len] = 0;
      }
      n++;
    }
    sx->m_string_sermutex.Leave();

    if (n <= list.GetSize() && size <= buf.GetSize()) break;

    if (!list.ResizeOK(n+64) || !buf.ResizeOK(size+4096))
    {
      *msg = "out of memory";
      return "internal";
    }
  }

  out->AppendFormatted(64,"{\"generation\":%d,\"named\":{",sx->m_generation);
  bool named = true, first = true;
  for (int x = 0; x < n; x ++)
  {
    const liveString * const rec = list.Get()+x;
    if (named && !rec->name)
    {
      out->Append("},\"numbered\":{");
      named = false;
      first = true;
    }
    if (!first) out->Append(",");
    first = false;
    if (rec->name)
    {
      WDL_FastString name("#");
      name.Append(rec->name);
      json_string(out,name.Get());
    }
    else out->AppendFormatted(64,"\"%d\"",rec->idx);
    out->Append(":");
    json_string(out,buf.Get()+rec->offs,rec->len);
  }
  if (named) out->Append("},\"numbered\":{");
  out->Append("}}");
  return NULL;
}

static const char *read_memory(const wdl_json_element *params, WDL_FastString *out, const char **msg, bool gmem)
{
  int id, offset, count;
  const char *err = get_instance_id(params,&id,msg);
  if (err) return err;

  if (!json_get_int(params->get_item_by_name("offset"),&offset) ||
      !json_get_int(params->get_item_by_name("count"),&count))
  {
    *msg = "offset and count must be non-negative integers";
    return "invalid_params";
  }
  if (count > MAX_MEMORY_COUNT) count = MAX_MEMORY_COUNT;

  WDL_MutexLock lock(&s_instances_mutex);

  SX_Instance *sx;
  err = get_usable_instance(id,&sx,msg);
  if (err) return err;

  WDL_TypedBuf<EEL_F> values;
  WDL_TypedBuf<char> valid;
  if (count && (!values.ResizeOK(count) || !valid.ResizeOK(count)))
  {
    *msg = "out of memory";
    return "internal";
  }
  if (count) memset(valid.Get(),0,count);

  // the audio thread might be waiting for this, so only copy values.
  // gmem can't be freed while sx is attached to it, and m_mutex wouldn't prevent other effects from writing to it
  if (!gmem) sx->m_mutex.Enter();
  for (int x = 0; x < count; )
  {
    // unallocated blocks (and anything past the end of the memory) return NULL
    const int addr = offset + x;
    const int l = wdl_min(count - x, NSEEL_RAM_ITEMSPERBLOCK - addr%NSEEL_RAM_ITEMSPERBLOCK);
    const EEL_F *ptr = gmem ? sx->gmemGetPtr((unsigned int)addr) : NSEEL_VM_getramptr_noalloc(sx->m_vm,(unsigned int)addr,NULL);
    if (ptr)
    {
      memcpy(values.Get()+x,ptr,l*sizeof(EEL_F));
      memset(valid.Get()+x,1,l);
    }
    x += l;
  }
  if (!gmem) sx->m_mutex.Leave();

  out->AppendFormatted(64,"{\"generation\":%d",sx->m_generation);
  if (gmem)
  {
    out->Append(",\"namespace\":");
    json_string_or_null(out,sx->m_gmem_name.Get());
    out->AppendFormatted(64,",\"size\":%d",sx->gmemGetSize());
  }
  out->Append(",\"values\":[");
  for (int x = 0; x < count; x ++)
  {
    if (x) out->Append(",");
    if (valid.Get()[x]) json_number(out,values.Get()[x]);
    else out->Append("null");
  }
  out->Append("]}");
  return NULL;
}

LIVE_HANDLER(handle_memory) { return read_memory(params,out,msg,false); }
LIVE_HANDLER(handle_gmem) { return read_memory(params,out,msg,true); }

LIVE_HANDLER(handle_recompile)
{
  int id;
  const char *err = get_instance_id(params,&id,msg);
  if (err) return err;

  const char *reset = params->get_string_by_name("reset");
  int flags;
  if (reset && !strcmp(reset,"none")) flags = 0;
  else if (reset && !strcmp(reset,"variables")) flags = SX_Instance::LOADEFFECT_RESETFLAG_VARS;
  else if (reset && !strcmp(reset,"all")) // same as the button in the IDE
    flags = SX_Instance::LOADEFFECT_RESETFLAG_CONFIGITEMS|SX_Instance::LOADEFFECT_RESETFLAG_VARS|SX_Instance::LOADEFFECT_RESETFLAG_SLIDERS;
  else
  {
    *msg = "reset must be \"none\", \"variables\" or \"all\"";
    return "invalid_params";
  }

  WDL_MutexLock lock(&s_instances_mutex);

  SX_Instance *sx;
  err = get_usable_instance(id,&sx,msg);
  if (err) return err;

  sx->recompileExternal(flags);

  out->AppendFormatted(64,"{\"ok\":%s",sx->m_last_error[0] ? "false" : "true");
  if (sx->m_last_error[0])
  {
    out->Append(",\"error\":");
    json_string(out,sx->m_last_error);
    out->Append(",\"errorFile\":");
    json_string_or_null(out,sx->m_last_error_file.Get());
  }
  if (sx->m_last_warning[0])
  {
    out->Append(",\"warning\":");
    json_string(out,sx->m_last_warning);
  }
  out->AppendFormatted(64,",\"generation\":%d}",sx->m_generation);
  return NULL;
}

LIVE_HANDLER(handle_evaluate)
{
  int id;
  const char *err = get_instance_id(params,&id,msg);
  if (err) return err;

  const char *code = params->get_string_by_name("code");
  if (!code)
  {
    *msg = "code must be a string";
    return "invalid_params";
  }

  WDL_MutexLock lock(&s_instances_mutex);

  SX_Instance *sx;
  err = get_usable_instance(id,&sx,msg);
  if (err) return err;

  WDL_FastString res;
  const bool ok = sx->replEval(code,&res);

  out->AppendFormatted(64,"{\"generation\":%d,\"ok\":%s,\"output\":",sx->m_generation,ok ? "true" : "false");
  json_string(out,res.Get());
  out->Append("}");
  return NULL;
}

enum { PLAYSTATE_PLAYING=1, PLAYSTATE_PAUSED=2, PLAYSTATE_RECORDING=4 }; // from GetPlayStateEx()

static const char *do_transport(const wdl_json_element *params, WDL_FastString *out, const char **msg,
                                void (*action)(ReaProject *proj, int state))
{
  if (!EnumProjects || !GetPlayStateEx || !OnPlayButtonEx || !OnStopButtonEx)
  {
    *msg = "not supported by this version of REAPER";
    return "internal";
  }

  ReaProject *proj = NULL;
  {
    // not held during the action, which can run arbitrary code in REAPER
    WDL_MutexLock lock(&s_instances_mutex);

    if (params && params->get_item_by_name("instance"))
    {
      int id;
      const char *err = get_instance_id(params,&id,msg);
      if (err) return err;

      SX_Instance *sx = find_instance(id);
      if (!sx)
      {
        *msg = "no such instance";
        return "unknown_instance";
      }
      proj = get_instance_project(sx);
    }

    // starting or stopping can call any effect, and waiting for its m_mutex could deadlock, see get_usable_instance()
    if (action) for (int x = 0; x < s_instances.GetSize(); x ++)
    {
      if (s_instances.Get()[x].sx->m_in_gfx)
      {
        *msg = "@gfx is running";
        return "busy";
      }
    }
  }
  if (!proj) proj = EnumProjects(-1,NULL,0); // active project

  if (action) action(proj,GetPlayStateEx(proj));

  const int state = GetPlayStateEx(proj);
  out->AppendFormatted(128,"{\"playing\":%s,\"paused\":%s,\"recording\":%s,\"project\":",
    (state&PLAYSTATE_PLAYING) ? "true" : "false",
    (state&PLAYSTATE_PAUSED) ? "true" : "false",
    (state&PLAYSTATE_RECORDING) ? "true" : "false");
  append_project(proj,out);
  out->Append("}");
  return NULL;
}

static void transport_play(ReaProject *proj, int state)
{
  // the play button would seek to the edit cursor if already playing, and could end a recording
  if (!(state&(PLAYSTATE_PLAYING|PLAYSTATE_RECORDING))) OnPlayButtonEx(proj);
}

static void transport_stop(ReaProject *proj, int state)
{
  if (state) OnStopButtonEx(proj);
}

LIVE_HANDLER(handle_transport) { return do_transport(params,out,msg,NULL); }
LIVE_HANDLER(handle_play) { return do_transport(params,out,msg,transport_play); }
LIVE_HANDLER(handle_stop) { return do_transport(params,out,msg,transport_stop); }

static const struct
{
  const char *name;
  const char *(*func)(const wdl_json_element *params, WDL_FastString *out, const char **msg);
} s_methods[] = {
  { "hello", handle_hello },
  { "instances", handle_instances },
  { "variables", handle_variables },
  { "strings", handle_strings },
  { "memory", handle_memory },
  { "gmem", handle_gmem },
  { "recompile", handle_recompile },
  { "evaluate", handle_evaluate },
  { "transport", handle_transport },
  { "play", handle_play },
  { "stop", handle_stop },
};

/////////////// server

static void delete_file(const char *fn)
{
#ifdef _WIN32
  DeleteFileUTF8(fn);
#else
  unlink(fn);
#endif
}

class liveClient
{
public:
  liveClient(socket_t s) : m_sock(s), m_authorized(false), m_eof(false), m_closing(false), m_shutdown(false), m_time(GetTickCount()) { }
  ~liveClient() { closesocket(m_sock); }

  bool run(const char *token); // returns false if the client should be deleted

private:
  socket_t m_sock;
  bool m_authorized, m_eof;
  bool m_closing; // ignore requests, disconnect once everything is sent
  bool m_shutdown;
  DWORD m_time; // of connection, or when m_closing was set
  WDL_Queue m_in, m_out;

  bool receive(int maxsize);
  bool send_pending();
  void on_request(const char *line, int len, const char *token);
};

static class liveServer
{
public:
  liveServer() : m_sock(INVALID_SOCKET), m_timer(0), m_timer_interval(0), m_last_check(0), m_in_timer(false) { m_token[0]=0; }
  ~liveServer() { if (m_info_fn.GetLength()) delete_file(m_info_fn.Get()); } // REAPER is quitting, the OS closes the sockets

  void set_timer(int interval);

private:
  socket_t m_sock; // INVALID_SOCKET if not running
  UINT_PTR m_timer;
  int m_timer_interval;
  DWORD m_last_check;
  bool m_in_timer;
  char m_token[33];
  WDL_FastString m_info_fn;
  WDL_PtrList<liveClient> m_clients;

  static void CALLBACK timer_proc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime);
  void on_timer();
  void start();
  void stop();
  bool write_info_file(int port);
} s_server;

static bool would_block()
{
#ifdef _WIN32
  return WSAGetLastError() == WSAEWOULDBLOCK;
#else
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

static bool setup_socket(socket_t s) // non-blocking, not inherited by child processes
{
#ifdef _WIN32
  SetHandleInformation((HANDLE)s,HANDLE_FLAG_INHERIT,0);
  u_long nb = 1;
  return !ioctlsocket(s,FIONBIO,&nb);
#else
  fcntl(s,F_SETFD,FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
  int one = 1;
  setsockopt(s,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof(one));
#endif
  const int fl = fcntl(s,F_GETFL,0);
  return fl != -1 && fcntl(s,F_SETFL,fl|O_NONBLOCK) != -1;
#endif
}

static bool make_token(char *out) // 33 bytes
{
  unsigned char buf[16];
#ifdef _WIN32
  // RtlGenRandom()
  BOOLEAN (APIENTRY *gen)(void *, ULONG) = NULL;
  HMODULE lib = LoadLibraryA("advapi32.dll");
  if (lib) *(void **)&gen = (void*)GetProcAddress(lib,"SystemFunction036");
  if (!gen || !gen(buf,sizeof(buf))) return false;
#else
  FILE *fp = fopen("/dev/urandom","rb");
  if (!fp) return false;
  const bool ok = fread(buf,1,sizeof(buf),fp) == sizeof(buf);
  fclose(fp);
  if (!ok) return false;
#endif
  for (int x = 0; x < (int)sizeof(buf); x ++) snprintf(out+x*2,3,"%02x",buf[x]);
  return true;
}

static bool token_matches(const char *a, const char *token)
{
  const size_t l = strlen(token);
  if (!a || !l || strlen(a) != l) return false;
  int diff = 0;
  for (size_t x = 0; x < l; x ++) diff |= a[x] ^ token[x];
  return !diff;
}

static bool get_live_folder(WDL_FastString *out) // returns false if it doesn't exist
{
#ifdef _WIN32
  WCHAR w[2048];
  char home[4096];
  const DWORD l = GetEnvironmentVariableW(L"USERPROFILE",w,2048);
  if (!l || l >= 2048 || !WideCharToMultiByte(CP_UTF8,0,w,-1,home,sizeof(home),NULL,NULL)) return false;
#else
  const char *home = getenv("HOME");
  if (!home || !*home) return false;
#endif
  out->Set(home);
  out->Append(WDL_DIRCHAR_STR LIVE_FOLDER);
#ifdef _WIN32
  const DWORD attr = GetFileAttributesUTF8(out->Get());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
  struct stat st;
  return !stat(out->Get(),&st) && S_ISDIR(st.st_mode);
#endif
}

static bool file_exists(const char *fn)
{
#ifdef _WIN32
  return GetFileAttributesUTF8(fn) != INVALID_FILE_ATTRIBUTES;
#else
  struct stat st;
  return !stat(fn,&st);
#endif
}

bool liveClient::receive(int maxsize) // returns false on error
{
  while (!m_eof && m_in.GetSize() < maxsize)
  {
    char buf[16384];
    const int l = (int)recv(m_sock,buf,sizeof(buf),0);
    if (l > 0)
    {
      if (!m_closing) m_in.Add(buf,l);
    }
    else if (!l) m_eof = true;
    else return would_block();
  }
  return true;
}

bool liveClient::send_pending() // returns false on error
{
  while (m_out.GetSize() > 0)
  {
    const int l = (int)send(m_sock,(const char *)m_out.Get(),m_out.GetSize(),MSG_NOSIGNAL);
    if (l < 1) return would_block();
    m_out.Advance(l);
  }
  m_out.Compact();
  return true;
}

void liveClient::on_request(const char *line, int len, const char *token)
{
  static wdl_json_parser parser; // reuses its allocations
  WDL_FastString id("null"), result;
  const char *code = "invalid_params", *msg = "invalid request";

  wdl_json_element *req = NULL;
  if (json_depth_ok(line,len))
  {
    req = parser.parse(line,len);
    if (parser.m_err) msg = parser.m_err;
    else if (req && req->is_object())
    {
      int i;
      const wdl_json_element *e = req->get_item_by_name("id");
      if (json_get_int(e,&i)) id.SetFormatted(32,"%d",i);
      else if (e && e->get_string_value())
      {
        id.Set("");
        json_string(&id,e->get_string_value());
      }

      const char *method = req->get_string_by_name("method");
      const wdl_json_element *params = req->get_item_by_name("params");
      if (params && !params->is_object()) msg = "params must be an object";
      else if (method)
      {
        const bool is_hello = !strcmp(method,"hello");
        if (is_hello) m_authorized = params && token_matches(params->get_string_by_name("token"),token);

        if (m_authorized)
        {
          code = "unknown_method";
          msg = "unknown method";
          for (size_t x = 0; x < sizeof(s_methods)/sizeof(s_methods[0]); x ++)
          {
            if (!strcmp(method,s_methods[x].name))
            {
              code = s_methods[x].func(params,&result,&msg);
              break;
            }
          }
        }
      }
    }
  }

  if (!m_authorized)
  {
    code = "unauthorized";
    msg = "hello with a valid token must come first";
    m_closing = true;
    m_time = GetTickCount();
  }

  WDL_FastString hdr("{\"id\":");
  hdr.Append(&id);
  if (code)
  {
    hdr.Append(",\"error\":{\"code\":");
    json_string(&hdr,code);
    hdr.Append(",\"message\":");
    json_string(&hdr,msg);
    hdr.Append("}}\n");
    m_out.Add(hdr.Get(),hdr.GetLength());
  }
  else
  {
    hdr.Append(",\"result\":");
    m_out.Add(hdr.Get(),hdr.GetLength());
    m_out.Add(result.Get(),result.GetLength());
    m_out.Add("}\n",2);
  }
  parser.dispose_element(req);
}

bool liveClient::run(const char *token)
{
  if (!receive(m_authorized ? MAX_REQUEST_SIZE : MAX_HELLO_SIZE)) return false;

  bool want_more = false; // a complete request might remain in m_in
  while (!m_closing)
  {
    if (m_out.GetSize() >= MAX_PENDING_OUTPUT)
    {
      want_more = true;
      break;
    }
    const char *p = (const char *)m_in.Get();
    const char *nl = p ? (const char *)memchr(p,'\n',m_in.GetSize()) : NULL;
    if (!nl)
    {
      if (m_in.GetSize() >= (m_authorized ? MAX_REQUEST_SIZE : MAX_HELLO_SIZE)) return false; // too long
      break;
    }

    const int len = (int)(nl-p);
    int x = 0;
    while (x < len && (p[x] == ' ' || p[x] == '\t' || p[x] == '\r')) x++;
    if (x < len) on_request(p,len,token); // ignore blank lines
    m_in.Advance(len+1);
  }
  m_in.Compact();

  if (!send_pending()) return false;

  const DWORD elapsed = GetTickCount() - m_time;
  if (m_closing)
  {
    // closing immediately could discard the response, if there is something left to receive
    if (!m_out.GetSize() && !m_shutdown)
    {
      shutdown(m_sock,1);
      m_shutdown = true;
    }
    return !m_eof && elapsed < CLOSE_TIMEOUT;
  }
  if (!m_authorized) return !m_eof && elapsed < HELLO_TIMEOUT;
  return !m_eof || want_more || m_out.GetSize() > 0;
}

bool liveServer::write_info_file(int port)
{
  WDL_FastString path, tmpfn, json;
  if (!get_live_folder(&path)) return false;

#ifdef _WIN32
  const int pid = (int)GetCurrentProcessId();
#else
  const int pid = (int)getpid();
#endif
  path.AppendFormatted(64,WDL_DIRCHAR_STR "%d",pid);
  tmpfn.Set(path.Get());
  tmpfn.Append(".tmp");
  path.Append(".json");
  json.SetFormatted(256,"{\"protocol\":%d,\"pid\":%d,\"port\":%d,\"token\":\"%s\"}\n",LIVE_PROTOCOL_VERSION,pid,port,m_token);

  // write to a temporary file, so that clients never see an incomplete one
  delete_file(tmpfn.Get());
#ifdef _WIN32
  FILE *fp = fopenUTF8(tmpfn.Get(),"wb");
#else
  const int fd = open(tmpfn.Get(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
  FILE *fp = fd >= 0 ? fdopen(fd,"wb") : NULL;
  if (!fp && fd >= 0) close(fd);
#endif
  if (!fp) return false;
  bool ok = fwrite(json.Get(),1,json.GetLength(),fp) == (size_t)json.GetLength();
  if (fclose(fp)) ok = false;

#ifdef _WIN32
  if (ok)
  {
    delete_file(path.Get()); // left by a process which had the same ID
    ok = !!MoveFileUTF8(tmpfn.Get(),path.Get());
  }
#else
  if (ok) ok = !rename(tmpfn.Get(),path.Get());
#endif

  if (ok) m_info_fn.Set(path.Get());
  else delete_file(tmpfn.Get());
  return ok;
}

void liveServer::start()
{
  WDL_FastString path;
  if (!get_live_folder(&path) || !make_token(m_token)) return;

#ifdef _WIN32
  static bool wsa_init;
  if (!wsa_init)
  {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2,2),&wsa)) return;
    wsa_init = true;
  }
  typedef int socklen_t;
#endif

  m_sock = socket(AF_INET,SOCK_STREAM,0);
  if (m_sock == INVALID_SOCKET) return;

#ifdef _WIN32
  // prevent other processes from listening on the same port
  int one = 1;
  setsockopt(m_sock,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,(const char *)&one,sizeof(one));
#endif

  struct sockaddr_in addr;
  memset(&addr,0,sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0; // chosen by the OS
  socklen_t addrlen = sizeof(addr);

  if (!setup_socket(m_sock) ||
      bind(m_sock,(struct sockaddr *)&addr,sizeof(addr)) ||
      listen(m_sock,MAX_CLIENTS) ||
      getsockname(m_sock,(struct sockaddr *)&addr,&addrlen) ||
      !write_info_file(ntohs(addr.sin_port)))
    stop();
}

void liveServer::stop() // the timer keeps running
{
  if (m_info_fn.GetLength()) delete_file(m_info_fn.Get());
  m_info_fn.Set("");
  m_clients.Empty(true);
  if (m_sock != INVALID_SOCKET) closesocket(m_sock);
  m_sock = INVALID_SOCKET;
}

void liveServer::on_timer()
{
  const DWORD now = GetTickCount();
  // if the folder was replaced, restart in order to write the file again
  if (m_sock != INVALID_SOCKET && now - m_last_check >= FOLDER_CHECK_INTERVAL)
  {
    m_last_check = now;
    if (!file_exists(m_info_fn.Get())) stop();
  }

  if (m_sock == INVALID_SOCKET)
  {
    m_last_check = now;
    start();
    if (m_sock == INVALID_SOCKET)
    {
      set_timer(TIMER_OFF);
      return;
    }
  }

  while (m_clients.GetSize() < MAX_CLIENTS)
  {
    const socket_t s = accept(m_sock,NULL,NULL);
    if (s == INVALID_SOCKET) break;
    if (setup_socket(s)) m_clients.Add(new liveClient(s));
    else closesocket(s);
  }

  for (int x = 0; x < m_clients.GetSize(); x ++)
    if (!m_clients.Get(x)->run(m_token)) m_clients.Delete(x--,true);

  set_timer(m_clients.GetSize() ? TIMER_ACTIVE : TIMER_IDLE);
}

void CALLBACK liveServer::timer_proc(HWND hwnd, UINT uMsg, UINT_PTR idEvent, DWORD dwTime)
{
  if (s_server.m_in_timer) return; // in case something called by a request runs a message loop
  s_server.m_in_timer = true;
  s_server.on_timer();
  s_server.m_in_timer = false;
}

void liveServer::set_timer(int interval)
{
  if (m_timer && m_timer_interval == interval) return;
  if (m_timer) KillTimer(NULL,m_timer);
  m_timer_interval = interval;
  m_timer = SetTimer(NULL,0,interval,timer_proc);
}

void live_provideAPIFunctionGetter(void *(*getFunc)(const char *name))
{
  sx_provideAPIFunctionGetter(getFunc);
  if (!getFunc) return;

  *(void **)&EnumProjects = getFunc("EnumProjects");
  *(void **)&GetPlayStateEx = getFunc("GetPlayStateEx");
  *(void **)&OnPlayButtonEx = getFunc("OnPlayButtonEx");
  *(void **)&OnStopButtonEx = getFunc("OnStopButtonEx");
  s_server.set_timer(TIMER_IDLE); // the first one starts the server if enabled
}
