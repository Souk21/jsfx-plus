/*
 * JSFX
 * Copyright (C) 2004 and onwards, Cockos Incorporated
 * License: LGPL
 *
 * IDE
 */

#ifdef _WIN32
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#else
#include "../WDL/swell/swell.h"
#endif
#include <math.h>
#include <float.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <objc/message.h>
#endif
#include "sfxui.h"
#include "../WDL/win32_utf8.h"
#include "../WDL/win32_curses/curses.h"
#undef CURSES_INSTANCE
#define CURSES_INSTANCE ((win32CursesCtx*)m_cursesCtx)
#include "../WDL/win32_curses/curses_editor.h"

#include "../WDL/eel2/ns-eel-int.h"
#include "../WDL/localize/localize.h"

#include "../WDL/wdlutf8.h"
#include "sfxui.h"
#include "sfx_edit.h"
#include "resource.h"


static WDL_StringKeyedArray<const char *> s_regvar_list(false);
static void mkregvarlist()
{
  if (s_regvar_list.GetSize()) return;
  static const char * const list[] = {
     "ext_noinit\0set to 1 in @init to prevent @init from being called again",
     "ext_midi_bus\0set to 1 in @init to enable MIDI bus support (see midi_bus)",
     "ext_nodenorm\0set to 1 in @init to disable anti-denormal noise",
     "ext_tail_size\0set to 0 for infinite tail (default), -1 for no tail (automatically flush on silence, good for compressor envelopes, etc), -2 for no tail (no state flush needed), or >0 for exact tail length in samples",
     "ext_gr_meter\0set to 0 in @init, then update with negative values in @block with current gain reduction. set to 10000.0 to disable GR metering.",
     "midi_bus\0bus index 0..127, set by midi_recv(), used by midi_send()",
     "srate\0[RO] current samplerate",
     "samplesblock\0[RO] current block size in samples",
     "ts_num\0[RO] time signature numerator",
     "ts_denom\0[RO] time signature denominator",
     "pdc_delay\0current delay added by the plug-in which should be compensated",
     "pdc_top_ch\0index+1 of the last channel that should be delay compensated",
     "pdc_bot_ch\0index of first channel which should be delay compensated",
     "pdc_midi\0set to 1 if MIDI output should be delay compensated",
     "num_ch\0[RO] specifies the channel count that will potentially be used",
     "tempo\0[RO] current tempo",
     "play_position\0[RO] current project playback position in seconds",
     "beat_position\0[RO] current project playback position in beats",
     "play_state\0[RO] play state, 0=stopped, 1=playing, 2=paused, 5 recording, 6 record-paused",
     "trigger\0a bitmask of triggers that were clicked by the user.",
     "gfx_r\0current drawing color red 0..1 (@gfx only)",
     "gfx_g\0current drawing color green 0..1 (@gfx only)",
     "gfx_b\0current drawing color blue 0..1 (@gfx only)",
     "gfx_a\0current drawing opacity 0..1 (@gfx only)",
     "gfx_a2\0current drawing color alpha 0..1 (@gfx only)",
     "gfx_w\0[RO] current UI width (@gfx only)",
     "gfx_h\0[RO] current UI height (@gfx only)",
     "gfx_x\0current drawing position X (@gfx only)",
     "gfx_y\0current drawing position Y (@gfx only)",
     "gfx_mode\0current drawing mode, 1=additive blend, etc (@gfx only)",
     "gfx_clear\0set to a non-negative value to clear with 0xRRGGBB each frame (@gfx only)",
     "gfx_texth\0current font text line height (@gfx only)",
     "gfx_dest\0current drawing destination, -1 = default (@gfx only)",
     "gfx_ext_retina\0set to 1 in @init, will be set to >1.0 if current view is hidpi/retina",
     "gfx_ext_flags\0[RO] will be set to 1 if TCP/MCP embedded, 2 if running idle (@gfx only)",
     "mouse_x\0[RO] current mouse position X (@gfx only)",
     "mouse_y\0[RO] current mouse position Y (@gfx only)",
     "mouse_cap\0[RO] current mouse/keyboard modifier state (@gfx only)",
     "mouse_wheel\0mouse wheel accumulated move (clear after reading) (@gfx only)",
     "mouse_hwheel\0mouse horizontal wheel accumulated move (clear after reading) (@gfx only)",
     "#dbg_desc\0set value to update description in main UI for debugging purposes",
  };
  int x;
  for (x = 0; x < (int) (sizeof(list)/sizeof(list[0])); x++)
    s_regvar_list.AddUnsorted(list[x],list[x]+strlen(list[x])+1);
  char tmp[64], tmp2[128];
  for (x=0;x<100;x++)
  {
    snprintf(tmp,sizeof(tmp),"reg%02d",x);
    s_regvar_list.AddUnsorted(tmp,"global register (shared across all JSFX)");
  }
  for (x=0;x<MAX_NCH;x++)
  {
    snprintf(tmp,sizeof(tmp),"spl%d",x);
    s_regvar_list.AddUnsorted(tmp,"current sample in @sample");
  }
  for (x=0;x<NUM_SLIDERS;x++)
  {
    snprintf(tmp,sizeof(tmp),"slider%d",x+1);
    snprintf(tmp2,sizeof(tmp2),"slider %d value",x+1);
    s_regvar_list.AddUnsorted(tmp,strdup(tmp2));
  }

  s_regvar_list.Resort();
}

int SX_Editor::namedTokenHighlight(const char *tokStart, int len, int state)
{
  mkregvarlist();
  if (len < 32)
  {
    char tmp[64];
    lstrcpyn_safe(tmp,tokStart,len+1);
    if (s_regvar_list.Get(tmp)) return SYNTAX_REGVAR;
  }
  return EEL_Editor::namedTokenHighlight(tokStart,len,state);
}


void SX_FileStamp::get(const char *fn)
{
  *this = SX_FileStamp();

  struct stat st;
  if (statUTF8(fn,&st)) return;

  m_size = st.st_size;
#ifdef __APPLE__
  m_mtime = st.st_mtimespec.tv_sec;
  m_mtime_ns = st.st_mtimespec.tv_nsec;
#else
  m_mtime = st.st_mtime;
  #ifdef __linux__
  m_mtime_ns = st.st_mtim.tv_nsec;
  #endif
#endif
}

int SX_Editor::init(const char *fn, const char *init_if_empty)
{
  // get this before reading, so that a write during the read will be detected as a change
  m_disk_stamp.get(fn);
  const int rv = EEL_Editor::init(fn,init_if_empty);
  if (!m_disk_stamp.exists()) m_disk_stamp.get(fn); // might have been created
  return rv;
}

int SX_Editor::reload_file(bool clearUndo)
{
  SX_FileStamp stamp;
  stamp.get(m_filename.Get()); // before reading, see init()

  const int rv = EEL_Editor::reload_file(clearUndo);
  if (rv) return rv;

  m_disk_stamp = stamp;
  if (m_suggestion_hwnd) DestroyWindow(m_suggestion_hwnd);
  return 0;
}

int SX_Editor::checkExternalChange()
{
  SX_FileStamp stamp;
  stamp.get(m_filename.Get());

  const bool settled = stamp == m_disk_stamp_seen;
  m_disk_stamp_seen = stamp;

  // some editors save by replacing the file, so it can be briefly missing
  if (!stamp.exists() || stamp == m_disk_stamp) return EXTCHANGE_NONE;
  return settled ? EXTCHANGE_READY : EXTCHANGE_PENDING;
}

int SX_Editor::updateFile()  // overrides for recompile
{
  int rv = EEL_Editor::updateFile();
  if (rv) return rv;

  m_disk_stamp.get(m_filename.Get());
  recompile();

  if (plugin_register) plugin_register("jsfx_namecache_remove", (void*)m_filename.Get());

  return 0;
}

void SX_Editor::recompile(int resetFlags)
{
  if (m_parent) for (int x = 0; x < m_parent->m_editor_list.GetSize(); x ++)
    m_parent->m_editor_list.Get(x)->m_imported.reset();

  WDL_FastString str;
  m_parent->DoRecompile(m_parent->m_hwndwatch, resetFlags, &str);
  draw_message(str.Get()[0]?str.Get():(char*)"RECOMPILED OK!");
}

int SX_Editor::GetTabCount()
{
  return m_parent ? m_parent->m_editor_list.GetSize() : 0;
}

WDL_CursesEditor *SX_Editor::GetTab(int idx)
{
  return m_parent ? m_parent->m_editor_list.Get(idx) : NULL;
}

bool SX_Editor::AddTab(const char *fn)
{
  if (!m_parent) return false;

  SX_Editor *e = new SX_Editor(m_parent, CURSES_INSTANCE);
  e->init(fn);
  m_parent->m_editor_list.Add(e);
  m_parent->switchToEditor(m_parent->m_editor_list.GetSize()-1);
  return true;
}
void SX_Editor::CloseCurrentTab()
{
  if (!m_parent) return;

  const int idx=m_parent->m_editor_list.Find(this);
  m_parent->m_editor_list.Delete(idx);
  m_cursesCtx=NULL;
  SwitchTab(idx-1,false);
}

void SX_Editor::SwitchTab(int idx, bool rel)
{
  if (!m_parent) return;
  if (rel)
  {
    int a=m_parent->m_editor_list.Find(this);
    if (a<0) idx=0;
    else idx+=a;
  }

  SX_Editor *ed = m_parent->m_editor_list.Get(idx);
  if (ed && ed != this)
    m_parent->switchToEditor(idx);
}

FILE *scanForEffect(const char *fn, WDL_FastString *actualfn, const char *config_effectdir, WDL_PtrList<char> *files=NULL);

FILE *SX_Editor::tryToFindOrCreateFile(const char *fnp, WDL_FastString *s)
{
  FILE *fp = m_parent ? scanForEffect(fnp,s,m_parent->m_effectdir.Get()) : NULL;
  if (fp) return fp;

  s->Set("");
  if (m_filename.Get()[0])
  {
    s->Set(m_filename.Get());
    s->remove_filepart();
  }
  if (m_parent && !s->GetLength()) s->Set(m_parent->m_effectdir.Get());

  if (s->GetLength())
  {
    s->Append(WDL_DIRCHAR_STR);
    s->Append(fnp);
  }
  return NULL;
}

void SX_Editor::get_text(WDL_FastString *out) const
{
  out->Set("");
  for (int x = 0; x < m_text.GetSize(); x ++)
  {
    const WDL_FastString *s = m_text.Get(x);
    if (s) out->Append(s);
    out->Append("\n");
  }
}

bool SX_Editor::get_open_file_text(void *ctx, const char *fn, WDL_FastString *out)
{
  SX_Instance *inst = ((SX_Editor *)ctx)->m_parent;
  if (inst) for (int x = 0; x < inst->m_editor_list.GetSize(); x ++)
  {
    SX_Editor *e = inst->m_editor_list.Get(x);
    if (e && !stricmp(e->m_filename.Get(),fn))
    {
      e->get_text(out);
      return true;
    }
  }
  return false;
}

void SX_Editor::update_imported()
{
  if (!m_parent || !m_imported.needsUpdate()) return;
  WDL_FastString text;
  get_text(&text);
  m_imported.update(m_filename.Get(),text.Get(),m_curs_y,
      m_parent->m_full_actual_fn_used.Get(),m_parent->m_effectdir.Get(),
      get_open_file_text,this);
}

bool SX_Editor::update_unused()
{
  WDL_FastString text;
  get_text(&text);
  update_imported();
  if (m_unused_updatecnt == m_imported.getUpdateCount() &&
      text.GetLength() == m_unused_text.GetLength() &&
      !memcmp(text.Get(),m_unused_text.Get(),text.GetLength())) return false;

  m_unused_updatecnt = m_imported.getUpdateCount();
  m_unused_text.Set(&text);

  SX_FileSymbols self;
  self.parse(text.Get());

  // globals of imported files might be used by other effects
  const bool want_globals = m_parent && !m_imported.isIncomplete() &&
    !stricmp(m_filename.Get(),m_parent->m_full_actual_fn_used.Get());

  if (want_globals) for (int x = 0; x < m_imported.getFileCount(); x ++)
    self.m_usage.merge(&m_imported.getFile(x)->m_usage);

  WDL_TypedBuf<SX_VarUsage::tokenPos> list;
  self.m_usage.getUnused(&list,want_globals);

  if (list.GetSize() == m_unused.GetSize() &&
      (!list.GetSize() || !memcmp(list.Get(),m_unused.Get(),list.GetSizeBytes()))) return false;

  m_unused.Resize(0,false);
  m_unused.Add(list.Get(),list.GetSize());
  return true;
}

void SX_Editor::draw(int lineidx)
{
  win32CursesCtx *ctx = (win32CursesCtx *)m_cursesCtx;
  if (ctx)
  {
    // halfway between normal text and the background
    const int fg = ctx->colortab[0][0], bg = ctx->colortab[0][1];
    __init_pair(ctx,SYNTAX_UNUSED>>NUM_ATTRBITS,((fg&0xfefefe)>>1) + ((bg&0xfefefe)>>1),bg);

    if (update_unused()) lineidx = -1; // other lines can be affected
  }
  EEL_Editor::draw(lineidx);
}

void SX_Editor::draw_line_highlight(int y, const char *p, int *c_comment_state, int line_n)
{
  m_draw_text = p;
  m_draw_line = line_n;
  EEL_Editor::draw_line_highlight(y,p,c_comment_state,line_n);
  m_draw_text = NULL;
}

bool SX_Editor::is_unused_token(const char *tok, int toklen)
{
  if (!m_draw_text) return false;
  const int pos = (int)(tok-m_draw_text);
  int a = 0, b = m_unused.GetSize();
  while (a < b)
  {
    const int m = (a+b)/2;
    const SX_VarUsage::tokenPos *r = m_unused.Get()+m;
    if (r->line == m_draw_line && r->pos == pos) return r->len == toklen;
    if (r->line < m_draw_line || (r->line == m_draw_line && r->pos < pos)) a = m+1;
    else b = m;
  }
  return false;
}

bool SX_Editor::goto_file_definition(const char *fn, int line, const char *name, bool is_func)
{
  if (!m_parent) return false;

  const WDL_FastString tmp(fn); // fn might be owned by m_imported
  OpenFileInTab(tmp.Get());

  SX_Editor *e = m_parent->m_editor_list.Get(m_parent->m_editor_cur);
  if (!e || stricmp(e->m_filename.Get(),tmp.Get())) return false;

  e->goto_definition(line,name,is_func);
  return true;
}

void SX_Editor::get_external_functions(WDL_PtrList<externalFunc> *list)
{
  m_imported.forceUpdate();
  update_imported();
  for (int x = 0; x < m_imported.getFileCount(); x ++)
  {
    const SX_FileSymbols *f = m_imported.getFile(x);
    for (int i = 0; i < f->m_funcs.GetSize(); i ++)
    {
      const SX_FileSymbols::funcRec *r = f->m_funcs.Get(i);
      externalFunc *rec = new externalFunc;
      rec->fn.Set(f->m_fn.Get());
      rec->name.Set(r->name.Get());
      rec->label.Set(r->desc.Get(),r->parms_end);
      rec->line = r->line;
      list->Add(rec);
    }
  }
}

void SX_Editor::goto_external(const externalFunc *f)
{
  goto_file_definition(f->fn.Get(),f->line,f->name.Get(),true);
}

bool SX_Editor::goto_external_function(const char *name)
{
  m_imported.forceUpdate();
  update_imported();

  const char *fn = NULL;
  const SX_FileSymbols::funcRec *r = m_imported.findFunction(name,&fn);
  return r && goto_file_definition(fn,r->line,name,true);
}

bool SX_Editor::goto_variable(const char *name, int bytepos)
{
  WDL_FastString text;
  get_text(&text);
  SX_FileSymbols self;
  self.parse(text.Get(),m_curs_y,bytepos);

  if (self.m_local_line >= 0)
  {
    if (self.m_local_line == m_curs_y) return false;
    goto_definition(self.m_local_line,name,false);
    return true;
  }

  m_imported.forceUpdate();
  update_imported();

  const char *fn = NULL;
  const SX_FileSymbols::varRec *r = self.m_vars.GetPtr(name), *imp = m_imported.findVariable(name,&fn);

  // if already at the definition in this file, go to the imported one, if any
  if (imp && (!r || r->line == m_curs_y || imp->kind > r->kind)) return goto_file_definition(fn,imp->line,name,false);

  if (!r || r->line == m_curs_y) return false;
  goto_definition(r->line,name,false);
  return true;
}

int SX_Editor::is_code_start_line(const char *p)
{
  if (!p) return 1;

  if (*p != '@') return 0;

  static const char *list=
      "@init\0"
      "@slider\0"
      "@block\0"
      "@sample\0"
      "@serialize\0"
      "@gfx\0"
      ;

  const char *pl = list;
  while (*pl)
  {
    const int pl_sz=strlen(pl);
    if (!strncmp(pl,p,pl_sz) && (!p[pl_sz] || isspace_safe(p[pl_sz]))) return pl_sz;
    pl += pl_sz+1;
  }
  return 0;
}

int SX_Editor::overrideSyntaxDrawingForLine(int *skipcnt, const char **p, int *c_comment_state, int *last_attr)
{
  int amt=0, sidx = get_slider_from_name(*p,':', &amt);
  if (sidx > 0)
  {
    draw_string(skipcnt,*p,amt+1,last_attr,*c_comment_state == STATE_BEFORE_CODE ? SYNTAX_HIGHLIGHT1 : SYNTAX_ERROR);
    *p+=amt+1;
    return -2;
  }
  int a=is_code_start_line(*p);
  if (a)
  {
    draw_string(skipcnt,*p,a,last_attr,SYNTAX_HIGHLIGHT1);
    *p+=a;
    return -1;
  }
  if (**p == '@') return 100;

  static const char *prefix_highlights =
        "desc:\0"
        "options:\0"
        "config:\0"
        "tabsize:\0"
        "filename:\0"
        "in_pin:\0"
        "out_pin:\0"
        "import\0"
        ;
  const char *pfptr=prefix_highlights;

  while (*pfptr)
  {
    a=strlen(pfptr);
    if (!strncmp(*p,pfptr,a) && (pfptr[a-1]==':' || !p[a] || isspace_safe((*p)[a])))
    {
      draw_string(skipcnt,*p,a,last_attr,*c_comment_state == STATE_BEFORE_CODE ? SYNTAX_HIGHLIGHT1 : SYNTAX_ERROR);
      *p+=a;
      return 1;
    }
    pfptr+=a+1;
  }
  return 0;
}


void *SX_Editor::peek_get_VM(const char *forCode)
{
  SX_Instance *p = m_parent;
  return p ? p->m_vm : NULL;
}

int SX_Editor::peek_get_named_string_value(const char *name, char *sstr, size_t sstr_sz)
{
  int rv=-1;
  SX_Instance *proc = m_parent;
  if (proc)
  {
    proc->m_string_sermutex.Enter();
    int idx=0;
    const char *p=proc->GetNamedStringValue(name,&idx);
    if (p)
    {
      lstrcpyn_safe(sstr,p,sstr_sz);
      rv=idx;
    }
    proc->m_string_sermutex.Leave();
  }
  return rv;
}

bool SX_Editor::peek_get_numbered_string_value(double idx, char *sstr, size_t sstr_sz)
{
  bool rv=false;
  SX_Instance *proc = m_parent;
  if (proc)
  {
    proc->m_string_sermutex.Enter();
    const char *p=proc->GetStringForIndex(idx,NULL);
    if (p)
    {
      lstrcpyn_safe(sstr,p,sstr_sz);
      rv=true;
    }
    proc->m_string_sermutex.Leave();
  }
  return rv;
}
void SX_Editor::peek_lock()
{
  if (m_parent) m_parent->m_mutex.Enter();
}
void SX_Editor::peek_unlock()
{
  if (m_parent) m_parent->m_mutex.Leave();
}

void SX_Editor::get_suggested_token_names(const char *fname, int chkmask, suggested_matchlist *list)
{
  mkregvarlist();
  for (int x=0;x<s_regvar_list.GetSize();x++)
  {
    const char *k=NULL;
    s_regvar_list.Enumerate(x,&k);
    if (WDL_NORMALLY(k))
    {
      int score = fuzzy_match(fname,k);
      if (score>0) list->add(k,score,suggested_matchlist::MODE_REGVAR);
    }
  }
  EEL_Editor::get_suggested_token_names(fname,chkmask,list);

  if (!(chkmask & (KEYWORD_MASK_USER_FUNC|KEYWORD_MASK_USER_VAR))) return;

  update_imported();
  for (int x=0;x<m_imported.getFileCount();x++)
  {
    const SX_FileSymbols *f = m_imported.getFile(x);
    if (chkmask & KEYWORD_MASK_USER_FUNC) for (int i=0;i<f->m_funcs.GetSize();i++)
    {
      const char *k = f->m_funcs.Get(i)->name.Get();
      int score = fuzzy_match(fname,k);
      if (score>0) list->add(k,score,suggested_matchlist::MODE_USERFUNC);
    }
    if (chkmask & KEYWORD_MASK_USER_VAR) for (int i=0;i<f->m_vars.GetSize();i++)
    {
      const char *k=NULL;
      const SX_FileSymbols::varRec *r = f->m_vars.EnumeratePtr(i,&k);
      if (!r || !k || *k == '#' || r->kind == SX_FileSymbols::VARDEF_SLIDER) continue;
      int score = fuzzy_match(fname,k);
      if (score<=0 || s_regvar_list.Get(k)) continue;

      // already in the list if it's in the VM. it won't be if not compiled since importing
      peek_lock();
      const bool in_vm = m_parent && m_parent->m_vm && NSEEL_VM_getvar(m_parent->m_vm,k);
      peek_unlock();
      if (!in_vm) list->add(k,score,suggested_matchlist::MODE_VAR);
    }
  }
}

void SX_Editor::on_help(const char *str, int curChar) // curChar is current character if str is NULL
{
#ifdef WDL_IS_FAKE_CURSES
  char buf[512];
  if (!str)
  {
    snprintf(buf,sizeof(buf),"http://www.reaper.fm/sdk/js/search.php?ord=%d",(int)curChar);
    ShellExecute(CURSES_INSTANCE ? CURSES_INSTANCE->m_hwnd : NULL,"open",buf,"","",0);
  }
  else
  {
    snprintf(buf,sizeof(buf),"http://www.reaper.fm/sdk/js/search.php?search=%s",str);
    ShellExecute(CURSES_INSTANCE ? CURSES_INSTANCE->m_hwnd : NULL,"open",buf,"","",0);
  }
#endif
}

void SX_Editor::get_extra_filepos_names(WDL_LogicalSortStringKeyedArray<int> * list, int pass)
{
  if (pass == 1)
  {
    int cnt=0;
    for (int x = 0; x < m_text.GetSize(); x ++)
    {
      if (is_code_start_line(m_text.Get(x)->Get()))
      {
        list->AddUnsorted(m_text.Get(x)->Get(),x);
        cnt++;
      }
    }
    if (cnt)
    {
      WDL_HeapBuf tmp;
      const int recsz = sizeof(list->m_data.Get()[0]);
      if (WDL_NORMALLY(tmp.ResizeOK(cnt * recsz)))
      {
        // shuffle our items to the start of the list
        memcpy(tmp.Get(),list->m_data.Get() + list->m_data.GetSize() - cnt, cnt * recsz);
        memmove(list->m_data.Get() + cnt, list->m_data.Get(), (list->m_data.GetSize() - cnt)*recsz);
        memcpy(list->m_data.Get(), tmp.Get(), cnt*recsz);
      }
    }
  }
}

bool SX_Editor::line_has_openable_file(const char *line, int cursor_pos, char *fnout, size_t fnout_sz)
{
  if (!strncmp(line,"import",6) && isspace_safe(line[6]))
  {
    const char *p=line+6;
    while (*p == ' ') p++;
    lstrcpyn_safe(fnout,p,fnout_sz);
    //remove trailing whitespace
    char *ep = fnout;
    while (*ep) ep++;
    while (ep > fnout && (ep[-1] == '\n' || ep[-1] == '\t' || ep[-1] == ' ')) *--ep = 0;
    if (!*fnout) return false;

    WDL_FastString s;

    FILE *fp=NULL;
    const char *ptr = fnout;
    while (!fp && *ptr)
    {
      // first try same path as loading effect
      if (m_filename.Get()[0])
      {
        s.Set(m_filename.Get());
        const char *sp=s.Get()+s.GetLength();
        while (sp>=s.Get() && *sp != '\\' && *sp != '/') sp--;
        s.SetLen(sp + 1 - s.Get());
        if (s.GetLength())
        {
          s.Append(ptr);
          fp=fopenUTF8(s.Get(),"rb");
        }
      }

      // scan past any / or \\, and try again
      if (!fp)
      {
        while (*ptr && *ptr != '\\' && *ptr != '/') ptr++;
        if (*ptr) ptr++;
      }
    }

    if (!fp) fp = tryToFindOrCreateFile(fnout,&s);
    if (fp) fclose(fp);

    lstrcpyn_safe(fnout,s.Get(),fnout_sz);

    return fnout[0] != 0;
  }
  return false;
}

int SX_Editor::get_func_parms_flags(const char *name, bool is_user)
{
  int rv = EEL_Editor::get_func_parms_flags(name,is_user);
  if (is_user)
  {
    update_imported();
    for (int x = 0; x < m_imported.getFileCount(); x ++)
    {
      const SX_FileSymbols *f = m_imported.getFile(x);
      for (int i = 0; i < f->m_funcs.GetSize(); i ++)
      {
        const SX_FileSymbols::funcRec *r = f->m_funcs.Get(i);
        if (!stricmp(r->name.Get(),name)) rv |= parse_parms_flags(r->desc.Get());
      }
    }
  }
  return rv;
}

int SX_Editor::peek_get_token_info(const char *name, char *sstr, size_t sstr_sz, int chkmask, int ignoreline)
{
  int r = EEL_Editor::peek_get_token_info(name,sstr,sstr_sz,chkmask,ignoreline);
  if (r != KEYWORD_MASK_USER_FUNC && (chkmask & KEYWORD_MASK_USER_FUNC))
  {
    update_imported();
    const SX_FileSymbols::funcRec *f = m_imported.findFunction(name,NULL);
    if (f)
    {
      lstrcpyn_safe(sstr,f->desc.Get(),sstr_sz);
      return KEYWORD_MASK_USER_FUNC;
    }
  }

  if (m_parent && (chkmask & KEYWORD_MASK_USER_VAR))
  {
    EEL_F *p = sx_effect_var_resolver(m_parent,name);
    if (p)
    {
      snprintf(sstr,sstr_sz,"%s=%.14f",name,*p);
      WDL_remove_trailing_decimal_zeros(sstr,2);
      return KEYWORD_MASK_USER_VAR;
    }
  }
  if (r == KEYWORD_MASK_USER_VAR)
  {
    mkregvarlist();
    const char *desc = s_regvar_list.Get(name);
    if (desc && *desc)
    {
      char *p = (char *)strstr(sstr," ");
      if (p && *name != '#') *p = 0; // don't show mem/string values for regvars
      snprintf_append(sstr,sstr_sz, ": %s", desc);
    }
  }
  else if (r == KEYWORD_MASK_BUILTIN_FUNC)
  {
    // cheat and ask reaper for reascript's version of the help
    const char *p = get_eel_funcdesc ? get_eel_funcdesc(name) : NULL;
    if (p&&*p)
    {
      char buf[512];
      const char* q=strchr(p, '\t');
      if (q) lstrcpyn(buf, p, q-p+1);
      snprintf(sstr,sstr_sz, "%s(%s)%s%s", name, q ? buf : p, q?": ":"",q?q+1:"");
    }
    else
    {
      static const char * const doclist[] =
      {
        "file_open\0index/slider/string\0Open file, return handle, <0 on error",
        "file_close\0handle\0Close file opened with file_open()",
        "file_rewind\0handle\0Rewind to beginning of file",
        "file_var\0handle,var\0Read/write var from handle (or handle=0 for serialization context)",
        "file_string\0handle,str\0Read/write string from handle (or handle=0 for serialization context)",
        "file_mem\0handle,offset,length\0Read/write values from handle (or handle=0 for serialization context)",
        "file_riff\0handle,nch,samplerate\0If the file was a media file, nch/samplerate will be set. In REAPER 6.29+ if the caller sets nch to 'rqsr' and samplerate to a valid sample rate, the file will be resampled to the desired sample rate (this must ONLY be called before any file_var() or file_mem() calls and will change the value returned by file_avail())",
        "file_text\0handle\0If the file was a txt file, returns 1",
        "file_avail\0handle\0Returns items remaining in file if handle in read mode, or <0 if in write mode",
        "sliderchange\0mask or sliderX\0Notify host that slider has been changed without automating",
        "slider_automate\0mask or sliderX[,done=1]\0Notify host that slider is being tweaked by the user. Specify a second parameter of 0 to specify that the tweaking will continue.",
        "slider_show\0mask or sliderX,show\0 0=hide, 1=show, -1 toggle visibility of slider or sliders",
        "strcpy_fromslider\0str,slider\0Gets the filename if a file-slider, or the string if the slider specifies string translations, otherwise gets an empty string",
        "midisend\0offset,msg1,msg2[,msg3]\0Send a MIDI message, if msg3 is omitted high byte of msg2 is used for msg3",
        "midisend_buf\0offset,buf,len\0Send a MIDI message (SysEx or normal) from buf",
        "midirecv_buf\0offset,buf,maxlen\0Receives a MIDI message (SysEx or normal) to buf, returns length or 0 on fail",
        "midirecv\0offset,msg1,msg2[,msg3]\0Receives a MIDI message, if msg3 is omitted high byte of msg2 will be used. Returns 0 on fail",
        "midisyx\0offset,msg,len\0deprecated, use midisend_buf",
        "set_midi_note_name\0mode,note,channel,string\0sets the note name (mode=0), CC name (mode=1), or program name (mode=2) for note/channel. Call with mode=-1 to clear all names. Channel is ignored for program names. Use channel=-1 for all channels.",
        "spl\0channel\0spl(zero) is spl0, spl(1) is spl1, etc",
        "slider\0index\0slider(1) is slider1, etc",
        "slider_next_chg\0slider_index,nextval\0Return sample offset and set nextval to the next value. return <= 0 if no more changes",
        "export_buffer_to_project\0memoffs,len_samples,nch,sr,tidx,flags,tempo,planar_pitch\0see p=1583188. planar_pitch is 6.30+, defaults to 0",
        "midisend_str\0offset, string\0Sends a MIDI message encoded as a string, can be SysEx or regular bytes",
        "midirecv_str\0offset, string\0Receives a MIDI messages into a string, returns nonzero if success",
        "get_host_numchan\0(no parameters)\0Get the number of track or media item take channels",
        "set_host_numchan\0numchan\0Set the number of track or media item take channels. only valid in @gfx section",
        "get_pin_mapping\0inout,pin,startchan,chanmask\0Get a bitfield (maximum 32 bits) representing the channel mappings for this pin",
        "set_pin_mapping\0inout,pin,startchan,chanmask,mapping\0Set the channel mappings for this pin/startchan/chanmask. only valid in @gfx section",
        "get_pinmapper_flags\0(no parameters)\0Get the pinmapper flags for this fx. !&1=pass through unmapped output channels, &1=zero out unmapped output channels",
        "set_pinmapper_flags\0flags\0Set the pinmapper flags for this fx. see get_pinmapper_flags. only valid in @gfx section",
        "get_host_placement\0chain_pos,flags[,track_name]\0Returns track index, or -1 for master track, or -2 for hardware output FX. chain_pos will be position in chain. flags will have 1 set if takeFX, 2 if record input, 4 if in inactive project, 8 if in container (in this case, chain_pos will be set to the address, see TrackFX_GetParamEx etc). If track_name specified and in @gfx/@serialize or other main thread context, track_name will be set to the track name.",
      };
      int x;
      for (x=0;x<sizeof(doclist)/sizeof(doclist[0]);x++)
      {
        if (!stricmp(doclist[x],name))
        {
          const char *p = doclist[x];
          p += strlen(p)+1;
          if (*p)
          {
            snprintf(sstr,sstr_sz, "%s(%s) %s", name, p, p+strlen(p)+1);
          }
          break;
        }
      }
    }
  }
  else if (!r && (chkmask & KEYWORD_MASK_USER_VAR))
  {
    // not in the VM, but might be once compiled
    update_imported();
    const char *fn = NULL;
    const SX_FileSymbols::varRec *v = m_imported.findVariable(name,&fn);
    if (v)
    {
      snprintf(sstr,sstr_sz,"%s: set in %s, line %d",name,WDL_get_filepart(fn),v->line+1);
      return KEYWORD_MASK_USER_VAR;
    }
  }
  return r;
}

#if defined(_WIN32) || defined(__APPLE__)
#define WATCH_PIN_ON "\xe2\x98\x91" // ballot box with check
#define WATCH_PIN_OFF "\xe2\x98\x90"
#else
#define WATCH_PIN_ON "[x]" // SWELL-generic has no font fallback for missing glyphs
#define WATCH_PIN_OFF "[ ]"
#endif

#define SetListViewRow(list,l,i,name,val,rc) _SetListViewRow(&m_watch_cache, list,l,i,"",name,val,rc)
#define SetListViewRowPin(list,l,i,pinned,name,val,rc) _SetListViewRow(&m_watch_cache, list,l,i,(pinned) ? WATCH_PIN_ON : WATCH_PIN_OFF,name,val,rc)
static void _SetListViewRow(WDL_PtrList<char> *prev_val_cache, HWND list, int l, int i, const char *pin, const char *name, const char *val, int rc)
{
  char rcb[64];
  if (rc < 0) rcb[0]=0; else sprintf(rcb,"%d",rc);

  const int cache_idx = i*NUM_WATCHLIST_COLS;
  while (prev_val_cache->GetSize() < cache_idx+NUM_WATCHLIST_COLS)
    prev_val_cache->Add(NULL);

  int chg_mask = 0;
  for (int x = 0; x < NUM_WATCHLIST_COLS; x ++)
  {
    const char *tv = x==0?pin : x==1?name : x==2?val : x==3?rcb:"";
    char *cv = prev_val_cache->Get(cache_idx+x);
    if (strcmp(tv?tv:"",cv?cv:""))
    {
      free(cv);
      prev_val_cache->Set(cache_idx+x, tv && *tv ? strdup(tv) : NULL);
      chg_mask|=1<<x;
    }
  }

  if (i>=l)
  {
    LVITEM item={0,};
    item.mask = LVIF_TEXT;
    item.iItem = i;
    item.pszText=(char*)pin;
    int a=ListView_InsertItem(list, &item);
    ListView_SetItemText(list,a,1,(char*)name);
    ListView_SetItemText(list,a,2,(char*)val);
    ListView_SetItemText(list,a,3,(char*)rcb);
  }
  else
  {
    if (chg_mask&1) ListView_SetItemText(list,i,0,(char*)pin);
    if (chg_mask&2) ListView_SetItemText(list,i,1,(char*)name);
    if (chg_mask&4) ListView_SetItemText(list,i,2,(char*)val);
    if (chg_mask&8) ListView_SetItemText(list,i,3,(char*)rcb);
  }
}

static bool do_refs_value_compare(const char *filtstr, int refcnt, const double *varval)
{
  if (strnicmp(filtstr,"refs",4) && strnicmp(filtstr,"value",5)) return false;

  const char *tok;
  int toklen;
  const char *filtstr_end = filtstr+strlen(filtstr);

  if (NULL == (tok=nseel_simple_tokenizer(&filtstr,filtstr_end,&toklen,NULL))) return false;

  if ((toklen == 4 && !strnicmp(tok,"refs",4))||(toklen == 5 && !strnicmp(tok,"value",5)))
  {
    const char *fs_work = filtstr;
    int optl;
    const char *op = nseel_simple_tokenizer(&fs_work,filtstr_end,&optl,NULL);

    if (op)
    {
      while (fs_work < filtstr_end && (*fs_work == '=' || *fs_work == '>' || *fs_work == '<')) fs_work++; // skip over multibyte comparisons
      const char *val = nseel_simple_tokenizer(&fs_work,filtstr_end,&optl,NULL);
      if (val)
      {
        const double vv=atof(val);
        double v;
        if (toklen == 5 && varval) v = *varval;
        else if (toklen == 4) v = refcnt;
        else return false;

        bool match = false;

        switch(*op)
        {
          case '<':
            switch (op[1])
            {
              case '=': match = v<=vv; break;
              case '>': match = v!=vv; break;
              default:  match = v<vv; break;
            }
          break;
          case '>':
            switch (op[1])
            {
              case '=': match = v>=vv; break;
              default:  match = v>vv; break;
            }
          break;
          case '=':
            if (op[1] == '=' && op[2] == '=') match = v!=vv;
            else match = fabs(v-vv)<0.0000000001;
          break;
          case '!':
            if (op[1] == '=')
            {
              if (op[2] == '=') match = v!=vv;
              else match = fabs(v-vv)>=0.0000000001;
            }
          break;
          case '&':
            match = v>0.0 && ((int) v & (int) vv);
          break;
          default:
          break;
        }

        if (match)
          return true;
      }
    }
  }
  return false;
}

#define WDL_HASSTRINGS_EXTRA_PARAMETERS ,int refcnt, const double *varval
#define WDL_HASSTRINGS_PRE_MATCH(n) do_refs_value_compare(n,refcnt,varval)
#define WDL_HASSTRINGS_EXPORT static

#include "../WDL/lineparse.h"
#include "../WDL/has_strings.h"


#ifndef _WIN32
static WDL_PtrList<struct HWND__> s_editorWindows;

static int acProc(MSG *msg, accelerator_register_t *ctx)
{
  if (msg->hwnd)
  {
    const int n = s_editorWindows.GetSize();
    for (int x = 0; x < n; x ++)
    {
      HWND h = s_editorWindows.Get(x);
      if (IsChild(h,msg->hwnd))
      {
        if (msg->hwnd == GetDlgItem(h,IDC_EDIT_RECT))
        {
          SendMessage(msg->hwnd,msg->message,msg->wParam,msg->lParam);
          return 1;
        }

        // virtual key codes overlap with characters, e.g. VK_DOWN is '('
        if (msg->message == WM_KEYDOWN && (msg->lParam & FVIRTKEY) && !(msg->lParam & (FCONTROL|FALT|FSHIFT)))
        {
          SX_Instance *inst = (SX_Instance *)GetWindowLongPtr(h,GWLP_USERDATA);
          HWND input = inst && inst->m_hwndrepl ? GetDlgItem(inst->m_hwndrepl,IDC_REPL_INPUT) : NULL;
          HWND foc = GetFocus();
          if (input && (foc == input || IsChild(input,foc)) && inst->replOnKey(msg->wParam)) return 1;
        }

        if (msg->message == WM_KEYDOWN && msg->wParam == VK_RETURN &&
            (msg->lParam & (FVIRTKEY|FCONTROL|FALT|FSHIFT)) == (FVIRTKEY|FCONTROL)) // Cmd+Enter on macOS
        {
          HWND filter = GetDlgItem(h,IDC_WATCH_FILTER), foc = GetFocus();
          if (filter && (foc == filter || IsChild(filter,foc)))
          {
            PostMessage(h,WM_COMMAND,IDC_WATCH_ADD,0);
            return 1;
          }
        }
        return 0;
      }
    }
  }
  return 0;
}

static accelerator_register_t accelRec = { acProc, true, };

#else

static WNDPROC s_repl_input_oldproc;
static LRESULT CALLBACK replInputProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  switch (uMsg)
  {
    case WM_GETDLGCODE:
      if (lParam && ((const MSG *)lParam)->message == WM_KEYDOWN && ((const MSG *)lParam)->wParam == VK_RETURN)
        return DLGC_WANTALLKEYS;
    break;
    case WM_KEYDOWN:
      {
        SX_Instance *inst = (SX_Instance *)GetWindowLongPtr(GetParent(hwnd),GWLP_USERDATA);
        if (inst && inst->replOnKey(wParam)) return 0;
      }
    break;
    case WM_CHAR:
      if (wParam == '\r') return 0; // avoid beep
    break;
  }
  return CallWindowProc(s_repl_input_oldproc,hwnd,uMsg,wParam,lParam);
}

static WNDPROC s_watch_filter_oldproc;
static LRESULT CALLBACK watchFilterProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  const bool ctrl = (GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_MENU)&0x8000) && !(GetKeyState(VK_SHIFT)&0x8000);
  switch (uMsg)
  {
    case WM_GETDLGCODE:
      if (ctrl && lParam && ((const MSG *)lParam)->message == WM_KEYDOWN && ((const MSG *)lParam)->wParam == VK_RETURN)
        return DLGC_WANTALLKEYS;
    break;
    case WM_KEYDOWN:
      if (ctrl && wParam == VK_RETURN)
      {
        PostMessage(GetParent(hwnd),WM_COMMAND,IDC_WATCH_ADD,0);
        return 0;
      }
    break;
    case WM_CHAR:
      if (wParam == '\n') return 0; // Ctrl+Enter, avoid beep
    break;
  }
  return CallWindowProc(s_watch_filter_oldproc,hwnd,uMsg,wParam,lParam);
}

#endif

// in m_watchresize units
#define REPL_SPLITTER_SIZE 10 // height of the draggable gap above the REPL
#define REPL_MIN_SIZE 70
#define WATCH_MIN_LIST_SIZE 90 // enough for the memory view's controls and a few rows

WDL_DLGRET SX_Instance::_memViewDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  if (uMsg == WM_INITDIALOG) SetWindowLongPtr(hwndDlg,GWLP_USERDATA,lParam);
  SX_Instance *_this = (SX_Instance *)GetWindowLongPtr(hwndDlg,GWLP_USERDATA);
  return _this ? _this->MemViewDlgProc(hwndDlg,uMsg,wParam,lParam) : 0;
}

WDL_DLGRET SX_Instance::_replDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  if (uMsg == WM_INITDIALOG) SetWindowLongPtr(hwndDlg,GWLP_USERDATA,lParam);
  SX_Instance *_this = (SX_Instance *)GetWindowLongPtr(hwndDlg,GWLP_USERDATA);
  return _this ? _this->ReplDlgProc(hwndDlg,uMsg,wParam,lParam) : 0;
}

// evaluates the expressions of the memory view and variable list, with the same precedences and semantics as EEL2.
// supports numbers, existing variables, [] and gmem[], operators other than assignments, and the math functions of evalFunction()
// this doesn't use the EEL compiler because evaluating on every refresh shouldn't be able to have side effects
class IdeExpr
{
  public:
    IdeExpr(SX_Instance *inst) : m_inst(inst), m_p(""), m_depth(0), m_err(NULL) { }

    bool eval(const char *str, double *out) // caller must own SX_Instance::m_mutex
    {
      m_p = str;
      m_depth = 0;
      m_err = NULL;
      m_errname.Set("");
      m_unknown.Set("");
      *out = parseExpr();
      if (!m_err && *m_p) setErr(__LOCALIZE("syntax error","jsfx_ide"),str,(int)strlen(str));
      if (m_err)
      {
        if (!m_errname.GetLength()) m_errname.Set(str); // unexpected end
        return false;
      }

      if (m_unknown.GetLength())
      {
        setErr(__LOCALIZE("unknown variable","jsfx_ide"),m_unknown.Get(),m_unknown.GetLength());
        return false;
      }
      return true;
    }

    const char *getErr() const { return m_err; }
    const char *getErrName() const { return m_errname.Get(); }
    bool isUnknownVar() const { return m_err && m_unknown.GetLength() && !strcmp(m_errname.Get(),m_unknown.Get()); } // valid, might work after a recompile

  private:
    SX_Instance *m_inst;
    const char *m_p;
    int m_depth;
    const char *m_err;
    WDL_FastString m_errname;
    WDL_FastString m_unknown; // first unknown variable. not in m_err, so that the rest is still checked

    enum { OP_LOGICAL_AND, OP_LOGICAL_OR, OP_LT, OP_GT, OP_LTE, OP_GTE, OP_EQ, OP_EQ_EXACT, OP_NE, OP_NE_EXACT,
           OP_AND, OP_OR, OP_XOR, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_SHL, OP_SHR, OP_POW };

    void setErr(const char *err, const char *name, int namelen)
    {
      if (m_err) return;
      m_err = err;
      m_errname.Set(name,namelen);
    }

    char peek() // skips whitespace
    {
      while (*m_p == ' ' || *m_p == '\t') m_p++;
      return *m_p;
    }

    static bool isTrue(double v) { return fabs(v) >= NSEEL_CLOSEFACTOR; }

    double parseExpr()
    {
      const double v = parseBinary(0);
      if (m_err || peek() != '?') return v;

      const char * const start = m_p++;
      const double a = parseExpr();
      expect(':',start);
      const double b = m_err ? 0.0 : parseExpr();
      return isTrue(v) ? a : b;
    }

    // precedences are from eel2.y. unlike in C, each of + - * / has its own
    bool peekOperator(int *op, int *len, int *prec)
    {
      static const struct { const char *str; int op, prec; } ops[] = { // longest first
        { "===", OP_EQ_EXACT, 1 }, { "!==", OP_NE_EXACT, 1 },
        { "&&", OP_LOGICAL_AND, 0 }, { "||", OP_LOGICAL_OR, 0 },
        { "==", OP_EQ, 1 }, { "!=", OP_NE, 1 }, { "<=", OP_LTE, 1 }, { ">=", OP_GTE, 1 },
        { "<<", OP_SHL, 7 }, { ">>", OP_SHR, 7 },
        { "<", OP_LT, 1 }, { ">", OP_GT, 1 },
        { "&", OP_AND, 2 }, { "|", OP_OR, 2 }, { "~", OP_XOR, 2 },
        { "+", OP_ADD, 3 }, { "-", OP_SUB, 4 }, { "*", OP_MUL, 5 }, { "/", OP_DIV, 6 },
        { "%", OP_MOD, 7 }, { "^", OP_POW, 8 },
      };
      peek();
      for (size_t x = 0; x < sizeof(ops)/sizeof(ops[0]); x ++)
      {
        const int l = (int)strlen(ops[x].str);
        if (!strncmp(m_p,ops[x].str,l))
        {
          *op = ops[x].op;
          *len = l;
          *prec = ops[x].prec;
          return true;
        }
      }
      return false;
    }

    double parseBinary(int minprec)
    {
      double v = parseValue();
      int op, len, prec;
      while (!m_err && peekOperator(&op,&len,&prec) && prec >= minprec)
      {
        m_p += len;
        const double v2 = parseBinary(prec+1);
        if (!m_err) v = evalOperator(op,v,v2);
      }
      return v;
    }

    // converting an out of range value is undefined, and it can be anything here
    static WDL_INT64 toInt64(double v) { return v > -9.2e18 && v < 9.2e18 ? (WDL_INT64)v : 0; }
#if !defined(__x86_64__) && !defined(_M_X64)
    static int toInt(double v) { return v > -2147483649.0 && v < 2147483648.0 ? (int)v : 0; }
#endif

    static double evalOperator(int op, double a, double b)
    {
      switch (op)
      {
        case OP_LOGICAL_AND: return isTrue(a) && isTrue(b) ? 1.0 : 0.0;
        case OP_LOGICAL_OR: return isTrue(a) || isTrue(b) ? 1.0 : 0.0;
        case OP_LT: return a < b ? 1.0 : 0.0;
        case OP_GT: return a > b ? 1.0 : 0.0;
        case OP_LTE: return a <= b ? 1.0 : 0.0;
        case OP_GTE: return a >= b ? 1.0 : 0.0;
        case OP_EQ: return fabs(a-b) < NSEEL_CLOSEFACTOR ? 1.0 : 0.0;
        case OP_EQ_EXACT: return a == b ? 1.0 : 0.0;
        case OP_NE: return fabs(a-b) >= NSEEL_CLOSEFACTOR ? 1.0 : 0.0;
        case OP_NE_EXACT: return a != b ? 1.0 : 0.0;
        case OP_AND: return (double) (toInt64(a) & toInt64(b));
        case OP_OR: return (double) (toInt64(a) | toInt64(b));
        case OP_XOR: return (double) (toInt64(a) ^ toInt64(b));
        case OP_ADD: return a + b;
        case OP_SUB: return a - b;
        case OP_MUL: return a * b;
        case OP_DIV: return a / b;
        case OP_MOD:
          {
            const WDL_INT64 d = toInt64(fabs(b));
            return d ? (double) (toInt64(fabs(a)) % d) : 0.0;
          }
#if defined(__x86_64__) || defined(_M_X64)
        // same as nseel_asm_shl/shr, which shift the zero-extended value and keep the low 32 bits
        case OP_SHL: return (double) (int) (unsigned int) ((WDL_UINT64)(unsigned int)toInt64(a) << (toInt64(b)&63));
        case OP_SHR: return (double) (int) (unsigned int) ((WDL_UINT64)(unsigned int)toInt64(a) >> (toInt64(b)&63));
#else
        case OP_SHL: return (double) (int) ((unsigned int)toInt(a) << (toInt(b)&31));
        case OP_SHR: return (double) (toInt(a) >> (toInt(b)&31));
#endif
        case OP_POW: return pow(a,b);
      }
      return 0.0;
    }

    // returns the number of parameters, or 0 if not supported
    static int evalFunction(const char *name, double a, double b, double *out)
    {
      #define FUNC(n,np,v) if (!stricmp(name,n)) { *out = (v); return np; }
      FUNC("abs",1,fabs(a))
      FUNC("floor",1,floor(a))
      FUNC("ceil",1,ceil(a))
      FUNC("sign",1,a > 0.0 ? 1.0 : a < 0.0 ? -1.0 : 0.0)
      FUNC("sqr",1,a*a)
      FUNC("sqrt",1,sqrt(fabs(a)))
      FUNC("invsqrt",1,1.0/sqrt(a))
      FUNC("sin",1,sin(a))
      FUNC("cos",1,cos(a))
      FUNC("tan",1,tan(a))
      FUNC("asin",1,asin(a))
      FUNC("acos",1,acos(a))
      FUNC("atan",1,atan(a))
      FUNC("exp",1,exp(a))
      FUNC("log",1,log(a))
      FUNC("log10",1,log10(a))
      FUNC("min",2,a < b ? a : b)
      FUNC("max",2,a > b ? a : b)
      FUNC("pow",2,pow(a,b))
      FUNC("atan2",2,atan2(a,b))
      #undef FUNC
      return 0;
    }

    double parseFunction(const char *name) // m_p is at the opening parenthesis
    {
      const char * const start = m_p++;
      double parms[2] = { 0.0, 0.0 }, v = 0.0;
      const int np = evalFunction(name,0.0,0.0,&v);
      if (!np)
      {
        setErr(__LOCALIZE("function not supported here","jsfx_ide"),name,(int)strlen(name));
        return 0.0;
      }
      for (int x = 0; x < np && !m_err; x ++)
      {
        if (x) expect(',',start);
        if (!m_err) parms[x] = parseExpr();
      }
      expect(')',start);
      if (!m_err) evalFunction(name,parms[0],parms[1],&v);
      return v;
    }

    double getVariable(const char *name)
    {
      const char *gname = NULL;
      if (!strnicmp(name,"_global.",8) && name[8]) gname = name+8;
      else if (!strnicmp(name,"reg",3) && isdigit((unsigned char)name[3]) && isdigit((unsigned char)name[4]) && !name[5]) gname = name;

      if (gname)
      {
        // NSEEL_VM_getvar() would keep all globals allocated
        NSEEL_HOSTSTUB_EnterMutex();
        const nseel_globalVarItem *p = nseel_globalreg_list;
        while (p && stricmp(p->name,gname)) p = p->_next;
        const double v = p ? p->data : 0.0;
        NSEEL_HOSTSTUB_LeaveMutex();
        if (p) return v;
      }
      else
      {
        const EEL_F *var = sx_effect_var_resolver(m_inst,name); // splX
        if (!var) var = NSEEL_VM_getvar(m_inst->m_vm,name);
        if (var) return *var;
      }

      if (!m_unknown.GetLength()) m_unknown.Set(name);
      return 0.0;
    }

    double parseIndex(const char *start) // m_p is at the opening bracket
    {
      m_p++;
      const double v = peek() != ']' ? parseExpr() : 0.0;
      expect(']',start);
      return v;
    }

    double parseValue()
    {
      const char c = peek();
      const char * const start = m_p;
      if (++m_depth > 100)
      {
        setErr(__LOCALIZE("syntax error","jsfx_ide"),start,(int)strlen(start));
        return 0.0;
      }

      double v = 0.0;
      if (c == '-' || c == '+' || c == '!')
      {
        m_p++;
        v = parseValue();
        m_depth--;
        return c == '-' ? -v : c == '!' ? (isTrue(v) ? 0.0 : 1.0) : v;
      }

      if (c == '(')
      {
        m_p++;
        v = parseExpr();
        expect(')',start);
      }
      else if ((c == '0' || c == '$') && (m_p[1] == 'x' || m_p[1] == 'X') && isxdigit((unsigned char)m_p[2]))
      {
        char *end = NULL;
        v = (double) strtoul(m_p+2,&end,16);
        m_p = end;
      }
      else if ((c >= '0' && c <= '9') || (c == '.' && m_p[1] >= '0' && m_p[1] <= '9'))
      {
        // not atof(), which supports exponents
        char buf[128];
        int l = 0;
        while ((*m_p >= '0' && *m_p <= '9') || *m_p == '.')
        {
          if (l < (int)sizeof(buf)-1) buf[l++] = *m_p;
          m_p++;
        }
        buf[l] = 0;
        v = atof(buf);
      }
      else if (c == '$' || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
      {
        m_p++;
        while (*m_p > 0 && (isalnum((unsigned char)*m_p) || *m_p == '_' || *m_p == '.')) m_p++;
        WDL_FastString name;
        name.Set(start,(int)(m_p-start));
        const char next = peek();
        if (c == '$')
        {
          if (!stricmp(name.Get(),"$pi")) v = 3.141592653589793;
          else if (!stricmp(name.Get(),"$e")) v = 2.718281828459045;
          else if (!stricmp(name.Get(),"$phi")) v = 1.618033988749895;
          else setErr(__LOCALIZE("syntax error","jsfx_ide"),start,(int)strlen(start));
        }
        else if (next == '(')
        {
          v = parseFunction(name.Get());
        }
        else if (next == '[' && !stricmp(name.Get(),"gmem"))
        {
          v = parseIndex(start) + NSEEL_CLOSEFACTOR;
          const EEL_F *mem = !m_err && v >= 0.0 && v < (double)m_inst->gmemGetSize() ? m_inst->gmemGetPtr((unsigned int)v) : NULL;
          v = mem ? *mem : 0.0;
        }
        else v = getVariable(name.Get());
      }
      else
      {
        setErr(__LOCALIZE("syntax error","jsfx_ide"),start,(int)strlen(start));
      }

      while (!m_err && peek() == '[')
      {
        v += parseIndex(start);
        v += NSEEL_CLOSEFACTOR;
        const EEL_F *mem = v >= 0.0 && v < (double)(NSEEL_RAM_BLOCKS*NSEEL_RAM_ITEMSPERBLOCK) ?
          NSEEL_VM_getramptr_noalloc(m_inst->m_vm,(unsigned int)v,NULL) : NULL;
        v = mem ? *mem : 0.0;
      }
      m_depth--;
      return v;
    }

    void expect(char c, const char *start)
    {
      if (peek() == c) m_p++;
      else setErr(__LOCALIZE("syntax error","jsfx_ide"),start,(int)strlen(start));
    }
};

int SX_Instance::memViewGetSize() const
{
  return m_mem_gmem ? gmemGetSize() : NSEEL_RAM_BLOCKS*NSEEL_RAM_ITEMSPERBLOCK;
}

const EEL_F *SX_Instance::memViewGetPtr(unsigned int addr) const
{
  if (!m_vm || addr >= (unsigned int)memViewGetSize()) return NULL;
  return m_mem_gmem ? gmemGetPtr(addr) : NSEEL_VM_getramptr_noalloc(m_vm,addr,NULL);
}

void SX_Instance::memViewRefresh()
{
  // if @gfx is running, m_init_mutex is held and locking m_mutex could deadlock with the audio thread
  if (!m_hwndmem || m_watch_mode != WATCH_MODE_MEM || is_in_gfx()) return;

  static const int ids[2] = { IDC_MEM_START, IDC_MEM_LENGTH };
  int x;
  for (x = 0; x < 2; x ++)
  {
    char buf[512], *p = buf;
    buf[0]=0;
    GetDlgItemText(m_hwndmem,ids[x],buf,sizeof(buf));
    while (*p == ' ' || *p == '\t') p++;
    int l = (int)strlen(p);
    while (l > 0 && (p[l-1] == ' ' || p[l-1] == '\t')) l--;
    m_mem_expr[x].Set(p,l);
  }

  double v[2] = { 0.0, 0.0 };
  WDL_FastString errname;
  const char *err = NULL;

  m_mutex.Enter();
  const double memsize = (double)memViewGetSize();
  if (!m_vm)
  {
    err = __LOCALIZE("effect not loaded","jsfx_ide");
  }
  else
  {
    IdeExpr expr(this);
    for (x = 0; x < 2 && !err; x ++)
    {
      if (m_mem_expr[x].GetLength() && !expr.eval(m_mem_expr[x].Get(),&v[x]))
      {
        err = expr.getErr();
        errname.Set(expr.getErrName());
      }
    }
  }
  m_mutex.Leave();

  int addr = 0, rows = 0;
  if (!err)
  {
    const double start = floor(v[0] + NSEEL_CLOSEFACTOR), len = floor(v[1] + NSEEL_CLOSEFACTOR);
    if (!(start >= 0.0 && start < memsize)) // also if NaN
    {
      err = __LOCALIZE("not a valid address","jsfx_ide");
      errname.Set(m_mem_expr[0].Get());
    }
    else if (!(len >= 1.0))
    {
      err = __LOCALIZE("not a valid length","jsfx_ide");
      errname.Set(m_mem_expr[1].Get());
    }
    else
    {
      addr = (int)start;
      rows = (int)wdl_min(len,memsize - start);
    }
  }
  if (err) rows = 1;

  // display anything more complicated than a variable as (expression)[index]
  // for gmem, memViewGetText() displays gmem[expression+index]
  WDL_FastString name;
  name.Set(m_mem_expr[0].Get());
  for (const char *p = name.Get(); *p && !m_mem_gmem; p ++)
  {
    if (*p > 0 && !isalnum((unsigned char)*p) && *p != '_' && *p != '.')
    {
      name.Insert("(",0);
      name.Append(")");
      break;
    }
  }

  bool redraw = err != m_mem_err || addr != m_mem_addr ||
                strcmp(name.Get(),m_mem_name.Get()) || strcmp(errname.Get(),m_mem_errname.Get());

  m_mem_err = err;
  m_mem_errname.Set(errname.Get());
  m_mem_name.Set(name.Get());
  m_mem_addr = addr;

  HWND list = GetDlgItem(m_hwndmem,IDC_MEM_LIST);
  if (rows != m_mem_rows)
  {
    m_mem_rows = rows;
    m_mem_cache_cnt = 0;
    redraw = true;
    ListView_SetItemCount(list,rows);
  }

  if (m_mem_graph)
  {
    RECT r;
    if (!memViewGetGraphRect(&r)) return;

    WDL_TypedBuf<memViewPeak> old;
    old.Add(m_mem_peaks.Get(),m_mem_peaks.GetSize());

    memViewLoadPeaks(r.right-r.left);

    if (redraw || old.GetSize() != m_mem_peaks.GetSize() ||
        memcmp(old.Get(),m_mem_peaks.Get(),old.GetSizeBytes()))
      InvalidateRect(m_hwndmem,&r,FALSE);
    return;
  }

  const int top = wdl_clamp(ListView_GetTopIndex(list),0,rows-1);
  if (!err)
  {
    const int old_start = m_mem_cache_start, old_cnt = m_mem_cache_cnt;
    memViewValue old[MEMVIEW_CACHE_SIZE];
    memcpy(old,m_mem_cache,sizeof(old));

    memViewLoadCache(top);

    if (old_start != m_mem_cache_start || old_cnt != m_mem_cache_cnt ||
        memcmp(old,m_mem_cache,m_mem_cache_cnt*sizeof(old[0]))) redraw = true;
  }
  else m_mem_cache_cnt = 0;

  if (redraw)
    ListView_RedrawItems(list,top,wdl_min(top + ListView_GetCountPerPage(list) + 1,rows-1));
}

void SX_Instance::memViewLoadPeaks(int width)
{
  m_mem_peaks.Resize(0,false);
  if (m_mem_err || width < 1 || m_mem_rows < 1 || is_in_gfx()) return; // see memViewRefresh()

  const int npeaks = wdl_min(width,m_mem_rows);
  memViewPeak *peak = m_mem_peaks.ResizeOK(npeaks,false);
  if (!peak) return;

  int pos = 0, idx = 0;
  double minv = HUGE_VAL, maxv = -HUGE_VAL;
  while (pos < m_mem_rows)
  {
    // the range can be large, so unlock between blocks to avoid stalling the audio thread
    const unsigned int addr = m_mem_addr + pos;
    const int block_end = pos + wdl_min(m_mem_rows - pos, (int) (NSEEL_RAM_ITEMSPERBLOCK - addr%NSEEL_RAM_ITEMSPERBLOCK));

    m_mutex.Enter();
    const EEL_F *rd = memViewGetPtr(addr);
    while (pos < block_end)
    {
      const int peak_end = (int) (((WDL_INT64)(idx+1) * m_mem_rows) / npeaks);
      const int end = wdl_min(peak_end,block_end);
      if (rd)
      {
        for (; pos < end; pos ++)
        {
          const double v = *rd++;
          if (v >= -DBL_MAX && v <= DBL_MAX) // ignore inf/NaN
          {
            if (v < minv) minv = v;
            if (v > maxv) maxv = v;
          }
        }
      }
      else // not allocated, reads as 0
      {
        if (minv > 0.0) minv = 0.0;
        if (maxv < 0.0) maxv = 0.0;
        pos = end;
      }

      if (pos == peak_end)
      {
        peak[idx].minv = minv;
        peak[idx].maxv = maxv;
        idx++;
        minv = HUGE_VAL;
        maxv = -HUGE_VAL;
      }
    }
    m_mutex.Leave();
  }
}

bool SX_Instance::memViewGetGraphRect(RECT *r) const
{
  HWND list = GetDlgItem(m_hwndmem,IDC_MEM_LIST);
  if (!list) return false;
  GetWindowRect(list,r);
  ScreenToClient(m_hwndmem,(LPPOINT)r);
  ScreenToClient(m_hwndmem,((LPPOINT)r)+1);
  if (r->bottom < r->top)
  {
    const int t = r->top;
    r->top = r->bottom;
    r->bottom = t;
  }
  return r->right > r->left && r->bottom > r->top;
}

void SX_Instance::memViewUpdateMode()
{
  ShowWindow(GetDlgItem(m_hwndmem,IDC_MEM_LIST),m_mem_graph ? SW_HIDE : SW_SHOWNA);
  EnableWindow(GetDlgItem(m_hwndmem,IDC_MEM_HEX),!m_mem_graph);
  m_mem_cache_cnt = 0;
  m_mem_peaks.Resize(0,false);
  memViewRefresh();
  InvalidateRect(m_hwndmem,NULL,TRUE);
}

void SX_Instance::memViewDrawGraph(HDC hdc, const RECT *r)
{
  // same colors and font as the code editor
  const COLORREF bg = m_editor_curses.colortab[0][1];
  const COLORREF fg = m_editor_curses.colortab[0][0];
  const COLORREF line = m_editor_curses.colortab[WDL_CursesEditor::SYNTAX_KEYWORD][0];

  HBRUSH br = CreateSolidBrush(bg);
  FillRect(hdc,r,br);
  DeleteObject(br);

  HGDIOBJ oldfont = m_editor_curses.mOurFont ? SelectObject(hdc,m_editor_curses.mOurFont) : NULL;
  SetBkMode(hdc,TRANSPARENT);
  SetTextColor(hdc,fg);

  const int fonth = wdl_max(m_editor_curses.m_font_h,1);
  RECT tr = { r->left + 4, r->top + 2, r->right - 4, r->top + 2 + fonth };

  const memViewPeak *peaks = m_mem_peaks.Get();
  const int npeaks = m_mem_peaks.GetSize();
  double minv = HUGE_VAL, maxv = -HUGE_VAL;
  int x;
  for (x = 0; x < npeaks; x ++)
  {
    if (peaks[x].minv < minv) minv = peaks[x].minv;
    if (peaks[x].maxv > maxv) maxv = peaks[x].maxv;
  }

  char buf[1024];
  if (m_mem_err)
  {
    snprintf(buf,sizeof(buf),"%s%s%s",m_mem_errname.Get(),m_mem_errname.GetLength() ? ": " : "",m_mem_err);
    DrawTextUTF8(hdc,buf,-1,&tr,DT_SINGLELINE|DT_NOPREFIX|DT_TOP|DT_LEFT);
  }
  else if (npeaks > 0 && minv > maxv)
  {
    DrawTextUTF8(hdc,__LOCALIZE("no finite values","jsfx_ide"),-1,&tr,DT_SINGLELINE|DT_NOPREFIX|DT_TOP|DT_LEFT);
  }
  else if (npeaks > 0)
  {
    snprintf(buf,sizeof(buf),"%.10g",maxv);
    DrawTextUTF8(hdc,buf,-1,&tr,DT_SINGLELINE|DT_NOPREFIX|DT_TOP|DT_LEFT);
    tr.bottom = r->bottom - 2;
    tr.top = tr.bottom - fonth;
    snprintf(buf,sizeof(buf),"%.10g",minv);
    DrawTextUTF8(hdc,buf,-1,&tr,DT_SINGLELINE|DT_NOPREFIX|DT_TOP|DT_LEFT);

    // graph goes between the labels
    const int left = r->left + 2, w = wdl_max(r->right - 2 - left,1);
    const int top = r->top + fonth + 4, h = r->bottom - fonth - 4 - top;
    if (h > 1)
    {
      // halved so that the range can't overflow
      const double range = maxv*0.5 - minv*0.5;
      #define YPOS(v) (range > 0.0 ? top + (int) ((maxv*0.5 - (v)*0.5) / range * (h-1) + 0.5) : top + h/2)

      if (minv < 0.0 && maxv > 0.0)
      {
        const int y = YPOS(0.0);
        HPEN pen = CreatePen(PS_SOLID,0,((bg&0xfefefe)>>1) + ((fg&0xfefefe)>>1));
        HGDIOBJ oldpen = SelectObject(hdc,pen);
        MoveToEx(hdc,left,y,NULL);
        LineTo(hdc,left+w,y);
        SelectObject(hdc,oldpen);
        DeleteObject(pen);
      }

      HPEN pen = CreatePen(PS_SOLID,0,line);
      HGDIOBJ oldpen = SelectObject(hdc,pen);
      bool connect = false;
      for (x = 0; x < npeaks; x ++)
      {
        if (peaks[x].minv > peaks[x].maxv)
        {
          connect = false;
          continue;
        }
        const int xpos = left + (npeaks > 1 ? (int) ((WDL_INT64)x * (w-1) / (npeaks-1)) : 0);
        const int y1 = YPOS(peaks[x].maxv), y2 = YPOS(peaks[x].minv);
        if (connect) LineTo(hdc,xpos,y1);
        else MoveToEx(hdc,xpos,y1,NULL);

        if (y2 != y1) LineTo(hdc,xpos,y2);
        else if (npeaks == 1) LineTo(hdc,left+w,y1);
        else if (!connect) // make sure isolated values are visible
        {
          LineTo(hdc,xpos+1,y1);
          MoveToEx(hdc,xpos,y1,NULL);
        }
        connect = true;
      }
      SelectObject(hdc,oldpen);
      DeleteObject(pen);
      #undef YPOS
    }
  }

  if (oldfont) SelectObject(hdc,oldfont);
}

void SX_Instance::memViewLoadCache(int row)
{
  m_mem_cache_cnt = 0;
  if (m_mem_err || row < 0 || row >= m_mem_rows || is_in_gfx()) return; // see memViewRefresh()

  m_mem_cache_start = wdl_max(row - MEMVIEW_CACHE_SIZE/4,0);
  const int cnt = wdl_min(m_mem_rows - m_mem_cache_start,(int)MEMVIEW_CACHE_SIZE);
  memset(m_mem_cache,0,sizeof(m_mem_cache));

  m_mutex.Enter();
  const EEL_F *rd = NULL;
  for (int x = 0; x < cnt; x ++)
  {
    const unsigned int addr = m_mem_addr + m_mem_cache_start + x;
    if (!x || !(addr % NSEEL_RAM_ITEMSPERBLOCK)) rd = memViewGetPtr(addr);
    if (rd)
    {
      m_mem_cache[x].v = *rd++;
      m_mem_cache[x].allocated = 1;
    }
  }
  m_mutex.Leave();
  m_mem_cache_cnt = cnt;
}

static void memViewFormatValue(double v, bool hex, char *buf, int bufsz)
{
  const double a = fabs(v);
  if (hex && a < 9007199254740992.0 && a == floor(a)) // non-integers and anything over 2^53 stay decimal
  {
    const char *sign = v < 0.0 ? "-" : "";
    const unsigned int hi = (unsigned int) (a / 4294967296.0);
    const unsigned int lo = (unsigned int) (a - hi * 4294967296.0);
    if (hi) snprintf(buf,bufsz,"%s0x%X%08X",sign,hi,lo);
    else snprintf(buf,bufsz,"%s0x%02X",sign,lo);
    return;
  }
  snprintf(buf,bufsz,"%.14f",v);
  WDL_remove_trailing_decimal_zeros(buf,0);
}

void SX_Instance::memViewGetText(int row, int col, char *buf, int bufsz)
{
  buf[0]=0;
  if (row < 0 || row >= m_mem_rows) return;

  if (m_mem_err)
  {
    if (!row && col < 2) lstrcpyn_safe(buf,col ? m_mem_err : m_mem_errname.Get(),bufsz);
    return;
  }

  switch (col)
  {
    case 0:
      if (m_mem_gmem) snprintf(buf,bufsz,"gmem[%s%s%d]",m_mem_name.Get(),m_mem_name.GetLength() ? "+" : "",row);
      else snprintf(buf,bufsz,"%s[%d]",m_mem_name.Get(),row);
    break;
    case 1:
      if (row < m_mem_cache_start || row >= m_mem_cache_start + m_mem_cache_cnt) memViewLoadCache(row);
      if (row >= m_mem_cache_start && row < m_mem_cache_start + m_mem_cache_cnt)
      {
        const memViewValue *val = m_mem_cache + row - m_mem_cache_start;
        if (val->allocated) memViewFormatValue(val->v,m_mem_hex,buf,bufsz);
        else lstrcpyn_safe(buf,"<0>",bufsz); // never written to, same as in peek_get_token_info()
      }
    break;
    case 2:
      snprintf(buf,bufsz,"%d",m_mem_addr + row);
    break;
  }
}

static void replUpdateLog(HWND hwndDlg, const char *log)
{
  SetDlgItemText(hwndDlg,IDC_REPL_LOG,log);
#ifdef _WIN32
  SendDlgItemMessage(hwndDlg,IDC_REPL_LOG,WM_VSCROLL,SB_BOTTOM,0);
#else
  SendDlgItemMessage(hwndDlg,IDC_REPL_LOG,EM_SCROLL,SB_BOTTOM,0);
#endif
}

void SX_Instance::replSubmit()
{
  char buf[4096];
  buf[0]=0;
  GetDlgItemText(m_hwndrepl,IDC_REPL_INPUT,buf,sizeof(buf));

#ifdef __APPLE__
  // the system can replace " with typographic quotes as the user types
  {
    const char *rd = buf;
    char *wr = buf;
    while (*rd)
    {
      if (!strncmp(rd,"\xE2\x80\x9C",3) || !strncmp(rd,"\xE2\x80\x9D",3)) { *wr++ = '"'; rd += 3; }
      else *wr++ = *rd++;
    }
    *wr = 0;
  }
#endif

  const char *p = buf;
  while (*p == ' ' || *p == '\t') p++;
  if (!*p) return;

  const char *last = m_repl_history.Get(m_repl_history.GetSize()-1);
  if (!last || strcmp(last,buf)) m_repl_history.Add(strdup(buf));
  if (m_repl_history.GetSize() > REPL_MAX_HISTORY) m_repl_history.Delete(0,true,free);
  m_repl_history_pos = m_repl_history.GetSize();

  WDL_FastString res;
  const bool ok = replEval(buf,&res);

#ifdef _WIN32
  #define REPL_NEWLINE "\r\n"
#else
  #define REPL_NEWLINE "\n"
#endif
  if (m_repl_log.GetLength()) m_repl_log.Append(REPL_NEWLINE);
  m_repl_log.Append("> ");
  m_repl_log.Append(buf);
  if (res.GetLength())
  {
    m_repl_log.Append(REPL_NEWLINE);
    if (!ok) m_repl_log.Append("! ");
    m_repl_log.Append(res.Get());
  }
#undef REPL_NEWLINE

  if (m_repl_log.GetLength() > REPL_MAX_LOG)
  {
    // remove oldest lines
    const char *nl = strchr(m_repl_log.Get() + m_repl_log.GetLength() - REPL_MAX_LOG*3/4,'\n');
    if (nl) m_repl_log.DeleteSub(0,(int) (nl+1-m_repl_log.Get()));
  }

  SetDlgItemText(m_hwndrepl,IDC_REPL_INPUT,"");
  replUpdateLog(m_hwndrepl,m_repl_log.Get());

  if (m_hwndwatch) SendMessage(m_hwndwatch,WM_COMMAND,IDC_BUTTON1,0); // show any changes immediately
}

bool SX_Instance::replOnKey(WPARAM vk)
{
  if (!m_hwndrepl) return false;
  switch (vk)
  {
    case VK_RETURN:
      replSubmit();
    return true;
    case VK_UP:
    case VK_DOWN:
      {
        const int pos = m_repl_history_pos + (vk == VK_UP ? -1 : 1);
        if (pos >= 0 && pos <= m_repl_history.GetSize())
        {
          m_repl_history_pos = pos;
          const char *str = m_repl_history.Get(pos);
          if (!str) str = "";
          SetDlgItemText(m_hwndrepl,IDC_REPL_INPUT,str);
          const int len = (int)strlen(str);
          SendDlgItemMessage(m_hwndrepl,IDC_REPL_INPUT,EM_SETSEL,len,len);
        }
      }
    return true;
  }
  return false;
}

#ifdef __APPLE__
// calls a method which takes a NSString, if obj supports it
static void setCocoaString(void *obj, const char *method, const char *text)
{
  typedef signed char (*respondsFunc)(void *, SEL, SEL);
  typedef void (*setFunc)(void *, SEL, const void *);
  const SEL sel = sel_registerName(method);
  if (!obj || !((respondsFunc)objc_msgSend)(obj,sel_registerName("respondsToSelector:"),sel)) return;

  CFStringRef str = CFStringCreateWithCString(NULL,text,kCFStringEncodingUTF8);
  if (!str) return;
  ((setFunc)objc_msgSend)(obj,sel,str);
  CFRelease(str);
}
#endif

// text displayed while an edit control is empty. does nothing on Linux, SWELL doesn't support it there
static void setPlaceholderText(HWND hwnd, const char *text)
{
  if (!hwnd) return;
#ifdef _WIN32
  #ifndef EM_SETCUEBANNER
  #define EM_SETCUEBANNER 0x1501
  #endif
  WCHAR buf[256];
  if (MultiByteToWideChar(CP_UTF8,0,text,-1,buf,sizeof(buf)/sizeof(buf[0])))
    SendMessageW(hwnd,EM_SETCUEBANNER,TRUE,(LPARAM)buf);
#elif defined(__APPLE__)
  setCocoaString(hwnd,"setPlaceholderString:",text); // single line edit controls are NSTextFields
#endif
}

struct controlTooltip { int id; const char *text; };

// does nothing on Linux, SWELL doesn't support it there
static void setTooltips(HWND hwndDlg, const controlTooltip *list, int n)
{
#ifdef _WIN32
  // owned by the dialog, destroyed with it
  HWND tt = CreateWindowEx(WS_EX_TOPMOST,TOOLTIPS_CLASS,NULL,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                           CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,hwndDlg,NULL,g_hInst,NULL);
  if (!tt) return;
  SendMessage(tt,TTM_SETMAXTIPWIDTH,0,300); // allow wrapping
#endif
  for (int x = 0; x < n; x ++)
  {
    HWND h = GetDlgItem(hwndDlg,list[x].id);
    if (!h) continue;
#ifdef _WIN32
    WCHAR buf[512];
    if (!MultiByteToWideChar(CP_UTF8,0,list[x].text,-1,buf,sizeof(buf)/sizeof(buf[0]))) continue;
    TOOLINFOW ti;
    memset(&ti,0,sizeof(ti));
    ti.cbSize = TTTOOLINFOW_V1_SIZE; // works with any version of comctl32
    ti.uFlags = TTF_IDISHWND|TTF_SUBCLASS;
    ti.hwnd = hwndDlg;
    ti.uId = (UINT_PTR)h;
    ti.lpszText = buf;
    SendMessage(tt,TTM_ADDTOOLW,0,(LPARAM)&ti);
#elif defined(__APPLE__)
    setCocoaString(h,"setToolTip:",list[x].text);
#endif
  }
}

static void initListColumnFit(HWND list)
{
#ifdef __APPLE__
  // by default the last column is resized with the list, which would interfere with ListColumnFit
  if (list) ((void (*)(void *, SEL, unsigned long))objc_msgSend)(list,sel_registerName("setColumnAutoresizingStyle:"),0);
#endif
}

void SX_Instance::ListColumnFit::fit(HWND list, const int *minw, int ncols)
{
  if (!list || WDL_NOT_NORMALLY(ncols > MAX_COLS)) return;

  RECT r;
  GetWindowRect(list,&r);
  // always leave room for the scrollbar, so that columns don't move when it appears
  int avail = r.right - r.left - GetSystemMetrics(SM_CXVSCROLL) - 4;

  int x, cur[MAX_COLS];
  bool changed = false;
  for (x = 0; x < ncols; x ++)
  {
    cur[x] = ListView_GetColumnWidth(list,x);
    if (cur[x] != last[x]) changed = true;
  }
  // only use the current widths if the user changed them, otherwise rounding and minimum widths would alter the proportions
  if (changed) memcpy(weight,cur,sizeof(weight[0])*ncols);

  int total = 0;
  for (x = 0; x < ncols; x ++)
  {
#ifdef __APPLE__
    avail -= 3; // SWELL's intercellSpacing
#endif
    if (minw[x]) total += weight[x];
    else avail -= cur[x];
  }

  int pos = 0;
  for (x = 0; x < ncols; x ++)
  {
    int w = cur[x];
    if (minw[x] && total > 0)
    {
      const int start = (int) (avail * (double)pos / total);
      pos += weight[x];
      w = (int) (avail * (double)pos / total) - start;
      const int m = wdl_min(minw[x],weight[x]);
      if (w < m) w = m;
      if (w < 1) w = 1;
      if (w != cur[x]) ListView_SetColumnWidth(list,x,w);
    }
    last[x] = w;
  }
}

struct flowItem
{
  int id;
  bool stretch; // buttons are widened to fill their row, checkboxes and radio buttons are only spread if there are no buttons
};

// places controls from left to right, using as many rows as needed. they must be anchored to the top right, coordinates are
// in sizer units and relative to the original size. returns the top of the last row
static int flowControls(WDL_WndSizer *sizer, const flowItem *items, int n, int left, int right, int top,
                        int row_h, int row_pitch, int gap)
{
  const int avail = wdl_max(right-left,0);
  int x = 0;
  for (;;)
  {
    int used = 0, nstretch = 0, end = x;
    for (; end < n; end ++)
    {
      const WDL_WndSizer__rec *rec = sizer->get_item(items[end].id);
      if (!rec) continue;
      int w = rec->real_orig.right - rec->real_orig.left;
      // checkboxes have some blank space at their right already
      if (end > x && (items[end].stretch || items[end-1].stretch)) w += gap;
      if (end > x && used + w > avail) break;
      used += w;
      if (items[end].stretch) nstretch ++;
    }

    const int extra = avail - used; // negative if a single control doesn't fit
    const int cnt = nstretch ? nstretch : end - x;
    int pos = left, idx = 0;
    for (int i = x; i < end; i ++)
    {
      WDL_WndSizer__rec *rec = sizer->get_item(items[i].id);
      if (!rec) continue;
      int w = rec->real_orig.right - rec->real_orig.left;
      const int h = rec->real_orig.bottom - rec->real_orig.top;
      if (i > x && (items[i].stretch || items[i-1].stretch)) pos += gap;
      if (!nstretch || items[i].stretch)
      {
        w += extra*(idx+1)/cnt - extra*idx/cnt;
        idx ++;
      }
      rec->orig.left = pos;
      rec->orig.right = pos + wdl_max(w,0);
      rec->orig.top = top + (row_h - h)/2;
      rec->orig.bottom = rec->orig.top + h;
      pos += w;
    }

    x = end;
    if (x >= n) return top;
    top += row_pitch;
  }
}

// moves the checkboxes to their own row if there isn't enough room for them at the right of the edit controls
static void memViewUpdateLayout(HWND hwndDlg, WDL_WndSizer *sizer)
{
  WDL_WndSizer__rec *start = sizer->get_item(IDC_MEM_START);
  WDL_WndSizer__rec *length = sizer->get_item(IDC_MEM_LENGTH);
  WDL_WndSizer__rec *list = sizer->get_item(IDC_MEM_LIST);
  if (!start || !length || !list) return;

  RECT r;
  GetClientRect(hwndDlg,&r);
  const int orig_w = sizer->get_orig_rect().right, w = sizer->dpi_to_sizer(r.right);
  const int length_w = length->real_orig.right - length->real_orig.left;
  const bool narrow = length_w + w - orig_w < length_w/2;

  static const flowItem checks[] = { { IDC_MEM_GMEM, false }, { IDC_MEM_HEX, false }, { IDC_MEM_GRAPH, false } };
  const int nchecks = (int) (sizeof(checks)/sizeof(checks[0]));
  start->orig = start->real_orig;
  length->orig = length->real_orig;
  list->orig = list->real_orig;
  if (narrow)
  {
    const int pitch = length->real_orig.top - start->real_orig.top;
    const int h = length->real_orig.bottom - length->real_orig.top;
    start->orig.right = length->orig.right = orig_w;
    const int last = flowControls(sizer,checks,nchecks,orig_w - w,orig_w,length->real_orig.top + pitch,h,pitch,0);
    list->orig.top += last - length->real_orig.top;
  }
  else
  {
    for (int x = 0; x < nchecks; x ++)
    {
      WDL_WndSizer__rec *rec = sizer->get_item(checks[x].id);
      if (rec) rec->orig = rec->real_orig;
    }
  }
}

static const int s_mem_col_min[] = { 40, 40, 0 }; // name, value, address

WDL_DLGRET SX_Instance::MemViewDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  switch (uMsg)
  {
    case WM_INITDIALOG:
      {
        m_memresize.init(hwndDlg);
        m_memresize.init_item(IDC_MEM_START,0,0,1,0);
        m_memresize.init_item(IDC_MEM_LENGTH,0,0,1,0);
        m_memresize.init_item(IDC_MEM_GMEM,1,0,1,0);
        m_memresize.init_item(IDC_MEM_HEX,1,0,1,0);
        m_memresize.init_item(IDC_MEM_GRAPH,1,0,1,0);
        m_memresize.init_item(IDC_MEM_LIST,0,0,1,1);

        int wids[]={ 100,110,50 };
        if (get_ini_file)
        {
          wids[0]=GetPrivateProfileInt("jsfx","watch_mem_c1",wids[0],get_ini_file());
          wids[1]=GetPrivateProfileInt("jsfx","watch_mem_c2",wids[1],get_ini_file());
          wids[2]=GetPrivateProfileInt("jsfx","watch_mem_c3",wids[2],get_ini_file());
          m_mem_hex = GetPrivateProfileInt("jsfx","watch_mem_hex",0,get_ini_file()) > 0;
          m_mem_graph = GetPrivateProfileInt("jsfx","watch_mem_graph",0,get_ini_file()) > 0;
        }

        HWND list = GetDlgItem(hwndDlg,IDC_MEM_LIST);
        WDL_UTF8_HookListView(list);
        initListColumnFit(list);
        ListView_SetExtendedListViewStyleEx(list, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[0],(char*)__LOCALIZE("Name","jsfx_ide")};
          ListView_InsertColumn(list,0,&lvc);
        }
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[1],(char*)__LOCALIZE("Value","jsfx_ide")};
          ListView_InsertColumn(list,1,&lvc);
        }
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[2],(char*)__LOCALIZE("Address","jsfx_ide")};
          ListView_InsertColumn(list,2,&lvc);
        }

        setPlaceholderText(GetDlgItem(hwndDlg,IDC_MEM_START),__LOCALIZE("Address, e.g. buf+16","jsfx_ide"));
        setPlaceholderText(GetDlgItem(hwndDlg,IDC_MEM_LENGTH),__LOCALIZE("Values","jsfx_ide"));
        SetDlgItemText(hwndDlg,IDC_MEM_START,m_mem_expr[0].Get());
        SetDlgItemText(hwndDlg,IDC_MEM_LENGTH,m_mem_expr[1].Get());
        CheckDlgButton(hwndDlg,IDC_MEM_GMEM,m_mem_gmem ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwndDlg,IDC_MEM_HEX,m_mem_hex ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwndDlg,IDC_MEM_GRAPH,m_mem_graph ? BST_CHECKED : BST_UNCHECKED);

        m_mem_rows = 0; // the list is new, have memViewRefresh() set its item count
        m_hwndmem = hwndDlg; // set last, the above can send EN_CHANGE which would overwrite m_mem_expr
        memViewUpdateMode();
      }
    return 0;
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED)
      {
        memViewUpdateLayout(hwndDlg,&m_memresize);
        m_memresize.onResize();
        // there are no columns yet if called by WM_INITDIALOG
        if (m_hwndmem) m_mem_colfit.fit(GetDlgItem(hwndDlg,IDC_MEM_LIST),s_mem_col_min,3);
        if (m_mem_graph && m_hwndmem)
        {
          memViewRefresh(); // the number of peaks depends on the width
          InvalidateRect(hwndDlg,NULL,TRUE);
        }
      }
    return 0;
    case WM_PAINT:
      if (m_mem_graph)
      {
        RECT r;
        PAINTSTRUCT ps;
        if (BeginPaint(hwndDlg,&ps))
        {
          if (memViewGetGraphRect(&r))
          {
#ifdef _WIN32
            // avoid flicker, SWELL is already double-buffered
            const int w = r.right-r.left, h = r.bottom-r.top;
            HDC memdc = CreateCompatibleDC(ps.hdc);
            HBITMAP bm = CreateCompatibleBitmap(ps.hdc,w,h);
            HGDIOBJ oldbm = SelectObject(memdc,bm);
            const RECT r2 = { 0, 0, w, h };
            memViewDrawGraph(memdc,&r2);
            BitBlt(ps.hdc,r.left,r.top,w,h,memdc,0,0,SRCCOPY);
            SelectObject(memdc,oldbm);
            DeleteObject(bm);
            DeleteDC(memdc);
#else
            memViewDrawGraph(ps.hdc,&r);
#endif
          }
          EndPaint(hwndDlg,&ps);
        }
        return 1;
      }
    return 0;
    case WM_COMMAND:
      switch (LOWORD(wParam))
      {
        case IDC_MEM_START:
        case IDC_MEM_LENGTH:
          if (HIWORD(wParam) == EN_CHANGE) memViewRefresh();
        break;
        case IDC_MEM_GMEM:
          m_mem_gmem = IsDlgButtonChecked(hwndDlg,IDC_MEM_GMEM) != 0;
          memViewUpdateMode();
        break;
        case IDC_MEM_HEX:
          m_mem_hex = IsDlgButtonChecked(hwndDlg,IDC_MEM_HEX) != 0;
          if (get_ini_file) WritePrivateProfileString("jsfx","watch_mem_hex",m_mem_hex ? "1" : "0",get_ini_file());
          memViewUpdateMode();
        break;
        case IDC_MEM_GRAPH:
          m_mem_graph = IsDlgButtonChecked(hwndDlg,IDC_MEM_GRAPH) != 0;
          if (get_ini_file) WritePrivateProfileString("jsfx","watch_mem_graph",m_mem_graph ? "1" : "0",get_ini_file());
          memViewUpdateMode();
        break;
      }
    return 0;
    case WM_NOTIFY:
      {
        const NMHDR *hdr = (const NMHDR *)lParam;
        if (hdr->idFrom == IDC_MEM_LIST && hdr->code == LVN_GETDISPINFO)
        {
          LVITEM *item = &((NMLVDISPINFO *)lParam)->item;
          if ((item->mask & LVIF_TEXT) && item->pszText && item->cchTextMax > 0)
            memViewGetText(item->iItem,item->iSubItem,item->pszText,item->cchTextMax);
        }
      }
    return 0;
    case WM_DESTROY:
      if (get_ini_file)
      {
        HWND list = GetDlgItem(hwndDlg,IDC_MEM_LIST);
        for (int x = 0; list && x < 3; x ++)
        {
          char key[64], buf[64];
          snprintf(key,sizeof(key),"watch_mem_c%d",x+1);
          snprintf(buf,sizeof(buf),"%d",ListView_GetColumnWidth(list,x));
          WritePrivateProfileString("jsfx",key,buf,get_ini_file());
        }
      }
      m_memresize.init(NULL);
      m_hwndmem = NULL;
    return 0;
  }
  return 0;
}

WDL_DLGRET SX_Instance::ReplDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  switch (uMsg)
  {
    case WM_INITDIALOG:
      {
        m_replresize.init(hwndDlg);
        m_replresize.init_item(IDC_REPL_LOG,0,0,1,1);
        m_replresize.init_item(IDC_REPL_PROMPT,0,1,0,1);
        m_replresize.init_item(IDC_REPL_INPUT,0,1,1,1);
        setPlaceholderText(GetDlgItem(hwndDlg,IDC_REPL_INPUT),__LOCALIZE("Run code, e.g. slider1 = 0.5","jsfx_ide"));

#ifdef _WIN32
        s_repl_input_oldproc = (WNDPROC)SetWindowLongPtr(GetDlgItem(hwndDlg,IDC_REPL_INPUT),GWLP_WNDPROC,(LONG_PTR)replInputProc);
#endif
        m_repl_history_pos = m_repl_history.GetSize();
        replUpdateLog(hwndDlg,m_repl_log.Get());
        m_hwndrepl = hwndDlg;
      }
    return 0;
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED) m_replresize.onResize();
    return 0;
    case WM_DESTROY:
      m_replresize.init(NULL);
      m_hwndrepl = NULL;
    return 0;
  }
  return 0;
}

#define NUM_PROF_COLS 7 // section, average, average %, peak, peak %, budget, runs
static const int s_prof_col_widths[NUM_PROF_COLS] = { 60, 62, 52, 62, 56, 62, 60 }; // also the minimum when fitting

static void formatDuration(char *buf, int bufsz, double sec)
{
  if (sec < 0.001) snprintf(buf,bufsz,"%.2f us",sec*1000000.0);
  else if (sec < 1.0) snprintf(buf,bufsz,"%.2f ms",sec*1000.0);
  else snprintf(buf,bufsz,"%.2f s",sec);
}

void SX_Instance::profViewRefresh()
{
  if (m_watch_mode != WATCH_MODE_PROF || is_in_gfx()) return; // see memViewRefresh()

  static const char * const names[PROF_NUM_SECTIONS] = { "@init", "@slider", "@block", "@sample", "@gfx" };
  profSection prof[PROF_NUM_SECTIONS];

  m_mutex.Enter();
  if (!m_prof_on)
  {
    memset(m_prof,0,sizeof(m_prof));
    m_prof_on = true;
  }
  memcpy(prof,m_prof,sizeof(prof));
  const double blocklen = m_prof_blocklen;
  m_mutex.Leave();

  const bool has_code[PROF_NUM_SECTIONS] = {
    m_init_ch || m_common_ch.GetSize(), m_slider_ch != NULL, m_onblock_ch != NULL, m_sample_ch != NULL, m_gfx_ch != NULL
  };

  HWND list = GetDlgItem(m_hwndwatch,IDC_PROF_LIST);
  int l = ListView_GetItemCount(list), row = 0;
  for (int x = 0; x < PROF_NUM_SECTIONS; x ++)
  {
    if (!has_code[x]) continue;

    const profSection *p = prof + x;
    char cols[NUM_PROF_COLS][64];
    int c;
    lstrcpyn_safe(cols[0],names[x],sizeof(cols[0]));
    for (c = 1; c < NUM_PROF_COLS; c ++) lstrcpyn_safe(cols[c],"-",sizeof(cols[c]));

    if (p->cnt > 0)
    {
      formatDuration(cols[1],sizeof(cols[1]),p->total / (double)p->cnt);
      formatDuration(cols[3],sizeof(cols[3]),p->peak);
      snprintf(cols[6],sizeof(cols[6]),"%.0f",(double)p->cnt);
    }
    if (p->budget_total > 0.0)
    {
      snprintf(cols[2],sizeof(cols[2]),"%.2f%%",100.0 * p->budget_used / p->budget_total);
      snprintf(cols[4],sizeof(cols[4]),"%.2f%%",100.0 * p->budget_peak);
    }
    const double budget = x == PROF_GFX ? GFX_TIMER_INTERVAL*0.001 : blocklen;
    if (budget > 0.0) formatDuration(cols[5],sizeof(cols[5]),budget);

    if (row >= l)
    {
      LVITEM item={0,};
      item.mask = LVIF_TEXT;
      item.iItem = row;
      item.pszText = cols[0];
      ListView_InsertItem(list,&item);
      l++;
    }
    for (c = 0; c < NUM_PROF_COLS; c ++)
    {
      char old[64];
      old[0] = 0;
      ListView_GetItemText(list,row,c,old,sizeof(old));
      if (strcmp(old,cols[c])) ListView_SetItemText(list,row,c,cols[c]);
    }
    row++;
  }
  while (l > row) ListView_DeleteItem(list,--l);
}

void SX_Instance::watchSetMode(int mode)
{
  if (mode != WATCH_MODE_PROF && (mode != WATCH_MODE_MEM || !m_hwndmem)) mode = WATCH_MODE_VARS;
  m_watch_mode = mode;
  if (mode != WATCH_MODE_PROF) m_prof_on = false; // otherwise started by profViewRefresh()

  CheckDlgButton(m_hwndwatch,IDC_WATCH_MODE_VARS,mode == WATCH_MODE_VARS ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(m_hwndwatch,IDC_WATCH_MODE_MEM,mode == WATCH_MODE_MEM ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(m_hwndwatch,IDC_WATCH_MODE_PROF,mode == WATCH_MODE_PROF ? BST_CHECKED : BST_UNCHECKED);

  // they overlap, so hide the previous one before showing the other
  HWND views[] = {
    GetDlgItem(m_hwndwatch,IDC_LIST1), GetDlgItem(m_hwndwatch,IDC_WATCH_FILTER),
    GetDlgItem(m_hwndwatch,IDC_WATCH_ADD),
    m_hwndmem, GetDlgItem(m_hwndwatch,IDC_PROF_LIST), GetDlgItem(m_hwndwatch,IDC_PROF_CLEAR)
  };
  static const int modes[] = {
    WATCH_MODE_VARS, WATCH_MODE_VARS,
    WATCH_MODE_VARS,
    WATCH_MODE_MEM, WATCH_MODE_PROF, WATCH_MODE_PROF
  };
  size_t x;
  for (x = 0; x < sizeof(views)/sizeof(views[0]); x ++)
    if (views[x] && modes[x] != mode) ShowWindow(views[x],SW_HIDE);
  for (x = 0; x < sizeof(views)/sizeof(views[0]); x ++)
    if (views[x] && modes[x] == mode) ShowWindow(views[x],SW_SHOWNA);

  SendMessage(m_hwndwatch,WM_COMMAND,IDC_BUTTON1,0); // the hidden view isn't kept up to date
}

void SX_Instance::watchTogglePin(int row)
{
  if (row < 0) return;
  const char *pin = m_watch_cache.Get(row*NUM_WATCHLIST_COLS);
  const char *name = m_watch_cache.Get(row*NUM_WATCHLIST_COLS+1);
  if (!pin || !name) return; // header, separator or stats

  if (row < m_watch_exprs.GetSize()) m_watch_exprs.Delete(row,true);
  else if (m_watch_pins.Exists(name)) m_watch_pins.Delete(name);
  else m_watch_pins.Insert(name,true);

  // update the list without reading new values
  SendMessage(m_hwndwatch,WM_COMMAND,IDC_BUTTON1,(LPARAM)GetDlgItem(m_hwndwatch,IDC_WATCH_FILTER));
}

void SX_Instance::watchUpdateExprs()
{
  if (!m_watch_exprs.GetSize() || is_in_gfx()) return; // see memViewRefresh()

  m_mutex.Enter();
  IdeExpr expr(this);
  for (int x = 0; x < m_watch_exprs.GetSize(); x ++)
  {
    watchExpr *w = m_watch_exprs.Get(x);
    double v = 0.0;
    if (!m_vm) w->value.Set(__LOCALIZE("effect not loaded","jsfx_ide"));
    else if (expr.eval(w->expr.Get(),&v))
    {
      char buf[512];
      memViewFormatValue(v,false,buf,sizeof(buf));
      w->value.Set(buf);
    }
    else w->value.SetFormatted(1024,"%s: %s",expr.getErr(),expr.getErrName());
  }
  m_mutex.Leave();
}

void SX_Instance::watchAddFromFilter()
{
  char buf[512], *p = buf;
  buf[0]=0;
  GetDlgItemText(m_hwndwatch,IDC_WATCH_FILTER,buf,sizeof(buf));
  while (*p == ' ' || *p == '\t') p++;
  int l = (int)strlen(p);
  while (l > 0 && (p[l-1] == ' ' || p[l-1] == '\t')) p[--l]=0;
  if (!l) return;

  int x;
  bool done = false;
  for (x = 0; x < m_watchlist.GetSize() && !done; x ++)
  {
    const watchNameValue *w = m_watchlist.Get(x);
    if (w->isreg != WATCH_ISREG_STRINGINDEX && !stricmp(w->name,p)) // string indices look like numbers
    {
      if (!m_watch_pins.Exists(w->name)) m_watch_pins.Insert(w->name,true);
      done = true;
    }
  }
  for (x = 0; x < m_watch_exprs.GetSize() && !done; x ++)
    done = !stricmp(m_watch_exprs.Get(x)->expr.Get(),p);

  if (!done)
  {
    if (m_vm && !is_in_gfx()) // see memViewRefresh()
    {
      IdeExpr expr(this);
      double v;
      m_mutex.Enter();
      const bool ok = expr.eval(p,&v) || expr.isUnknownVar();
      m_mutex.Leave();
      if (!ok)
      {
        // leave the filter as is, so that it can be fixed
        WDL_FastString msg;
        msg.SetFormatted(1024,"%s: %s",expr.getErr(),expr.getErrName());
        MessageBox(m_hwndwatch,msg.Get(),__LOCALIZE("Watch expression","jsfx_ide"),MB_OK);
        return;
      }
    }
    watchExpr *w = new watchExpr;
    w->expr.Set(p);
    m_watch_exprs.Add(w);
    watchUpdateExprs();
  }

  SetDlgItemText(m_hwndwatch,IDC_WATCH_FILTER,"");
  // update the list without reading new values
  SendMessage(m_hwndwatch,WM_COMMAND,IDC_BUTTON1,(LPARAM)GetDlgItem(m_hwndwatch,IDC_WATCH_FILTER));
}

bool SX_Instance::watchGetReplRect(RECT *r) const
{
  if (!m_hwndrepl || !m_hwndwatch) return false;
  GetWindowRect(m_hwndrepl,r);
  ScreenToClient(m_hwndwatch,(LPPOINT)r);
  ScreenToClient(m_hwndwatch,((LPPOINT)r)+1);
  if (r->bottom < r->top)
  {
    const int t = r->top;
    r->top = r->bottom;
    r->bottom = t;
  }
  return true;
}

// blank space at the right and bottom of the side panel, in sizer units
static int watchGetMargin(const WDL_WndSizer *sizer)
{
  const WDL_WndSizer__rec *list = sizer->get_item(IDC_LIST1);
  return list ? wdl_max(sizer->get_orig_rect().right - list->real_orig.right,0) : 0;
}

// the narrowest the side panel can be without cutting any of its controls, in sizer units
static int watchGetMinWidth(const WDL_WndSizer *sizer)
{
  const WDL_WndSizer__rec *l = sizer->get_item(IDC_CHECK2), *r = sizer->get_item(IDC_AUTORELOAD);
  return l && r ? r->real_orig.right - l->real_orig.left : 80;
}

void SX_Instance::watchOnResize()
{
  m_watchresize.onResize(); // the memory view fits its own list
  static const int watch_min[NUM_WATCHLIST_COLS] = { 0, 40, 40, 0 };
  m_watch_colfit.fit(GetDlgItem(m_hwndwatch,IDC_LIST1),watch_min,NUM_WATCHLIST_COLS);
  m_prof_colfit.fit(GetDlgItem(m_hwndwatch,IDC_PROF_LIST),s_prof_col_widths,NUM_PROF_COLS);
}

void SX_Instance::watchUpdateLayout()
{
  WDL_WndSizer__rec *list = m_watchresize.get_item(IDC_LIST1);
  WDL_WndSizer__rec *filter = m_watchresize.get_item(IDC_WATCH_FILTER);
  WDL_WndSizer__rec *repl = m_watchresize.get_itembywnd(m_hwndrepl);
  WDL_WndSizer__rec *mem = m_watchresize.get_itembywnd(m_hwndmem);
  WDL_WndSizer__rec *prof = m_watchresize.get_item(IDC_PROF_LIST);
  if (!list || !filter || !repl) return;

  // controls above the list
  const WDL_WndSizer__rec *btn = m_watchresize.get_item(IDC_BUTTON2);
  const WDL_WndSizer__rec *refresh = m_watchresize.get_item(IDC_BUTTON1);
  const WDL_WndSizer__rec *autorefresh = m_watchresize.get_item(IDC_CHECK2);
  const WDL_WndSizer__rec *mode = m_watchresize.get_item(IDC_WATCH_MODE_VARS);
  if (btn && refresh && autorefresh && mode)
  {
    static const flowItem controls[] = {
      { IDC_BUTTON2, true }, { IDC_BUTTON3, true }, { IDC_BUTTON1, true }, { IDC_CHECK2, false }, { IDC_AUTORELOAD, false }
    };
    static const flowItem modes[] = {
      { IDC_WATCH_MODE_VARS, false }, { IDC_WATCH_MODE_MEM, false }, { IDC_WATCH_MODE_PROF, false }
    };
    const int gap = autorefresh->real_orig.left - refresh->real_orig.right;
    const int mode_pitch = list->real_orig.top - mode->real_orig.top;
    int y = flowControls(&m_watchresize,controls,(int)(sizeof(controls)/sizeof(controls[0])),
                         list->orig.left,list->orig.right,btn->real_orig.top,
                         btn->real_orig.bottom - btn->real_orig.top,
                         refresh->real_orig.top - btn->real_orig.top,gap);
    y += mode->real_orig.top - refresh->real_orig.top;
    y = flowControls(&m_watchresize,modes,(int)(sizeof(modes)/sizeof(modes[0])),
                     list->orig.left,list->orig.right,y,
                     mode->real_orig.bottom - mode->real_orig.top,mode_pitch,gap);
    list->orig.top = y + mode_pitch;
  }

  RECT r;
  GetClientRect(m_hwndwatch,&r);
  const int orig_h = m_watchresize.get_orig_rect().bottom;
  const int avail = m_watchresize.dpi_to_sizer(r.bottom) - list->orig.top;

  int h = (int) (avail * m_repl_split + 0.5); // includes splitter
  const int maxh = avail - (orig_h - list->real_orig.bottom) - WATCH_MIN_LIST_SIZE;
  if (h < REPL_MIN_SIZE) h = REPL_MIN_SIZE;
  if (h > maxh) h = maxh;
  if (h < 0) h = 0;

  // everything below the top of the list is anchored to the bottom of the window, move it up to make room
  list->orig.bottom = list->real_orig.bottom - h;
  static const int ids[] = { IDC_WATCH_FILTER, IDC_WATCH_ADD, IDC_PROF_CLEAR };
  for (size_t x = 0; x < sizeof(ids)/sizeof(ids[0]); x ++)
  {
    WDL_WndSizer__rec *rec = m_watchresize.get_item(ids[x]);
    if (rec)
    {
      rec->orig.top = rec->real_orig.top - h;
      rec->orig.bottom = rec->real_orig.bottom - h;
    }
  }

  // the memory view takes the place of the list and filter, the profiler has a button below
  if (mem)
  {
    mem->orig = list->orig;
    mem->orig.bottom = filter->orig.bottom;
  }
  if (prof)
  {
    prof->orig = list->orig;
  }

  repl->orig.left = list->orig.left;
  repl->orig.right = list->orig.right;
  repl->orig.bottom = orig_h - watchGetMargin(&m_watchresize);
  repl->orig.top = repl->orig.bottom - wdl_max(h - REPL_SPLITTER_SIZE, 0);
}

#define AUTORELOAD_INTERVAL 250

void SX_Instance::autoReloadEditors()
{
  if (m_in_gfx) return; // DoRecompile() would fail, try again later

  WDL_PtrList<SX_Editor> changed;
  bool pending = false;
  int x;
  for (x = 0; x < m_editor_list.GetSize(); x ++)
  {
    SX_Editor *e = m_editor_list.Get(x);
    const int s = e->checkExternalChange();
    if (e->IsDirty()) continue; // the user will be prompted
    if (s == SX_Editor::EXTCHANGE_PENDING) pending = true;
    else if (s == SX_Editor::EXTCHANGE_READY) changed.Add(e);
  }
  if (pending) return; // if multiple files are being saved, recompile once

  SX_Editor *cur = m_editor_list.Get(m_editor_cur);
  if (reloadEditors(&changed) && cur) cur->recompile();
}

bool SX_Instance::reloadEditors(const WDL_PtrList<SX_Editor> *list)
{
  SX_Editor *cur = m_editor_list.Get(m_editor_cur);
  bool rv = false;
  for (int x = 0; x < list->GetSize(); x ++)
  {
    SX_Editor *e = list->Get(x);
    if (e->reload_file(false)) continue; // can't be read, try again later

    rv = true;
    if (e == cur)
    {
      e->draw();
      e->setCursorIfVisible();
    }
    if (plugin_register) plugin_register("jsfx_namecache_remove", (void*)e->GetFileName());
  }

  return rv;
}

void SX_Instance::recompileExternal(int resetFlags)
{
  if (m_in_gfx) return; // DoRecompile() would fail

  // the other program has finished writing, so there is no need to wait like autoReloadEditors()
  WDL_PtrList<SX_Editor> changed;
  for (int x = 0; x < m_editor_list.GetSize(); x ++)
  {
    SX_Editor *e = m_editor_list.Get(x);
    if (!e->IsDirty() && e->checkExternalChange() != SX_Editor::EXTCHANGE_NONE) changed.Add(e);
  }
  reloadEditors(&changed);

  SX_Editor *cur = m_editor_list.Get(m_editor_cur);
  if (cur) cur->recompile(resetFlags); // displays the result
  else
  {
    WDL_FastString str; // prevents a message box
    DoRecompile(m_hwnd,resetFlags,&str);
  }
  if (plugin_register) plugin_register("jsfx_namecache_remove", (void*)m_full_actual_fn_used.Get());
}

WDL_DLGRET SX_Instance::_watchDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  if (uMsg == WM_INITDIALOG) SetWindowLongPtr(hwndDlg,GWLP_USERDATA,lParam);
  SX_Instance *_this = (SX_Instance *)GetWindowLongPtr(hwndDlg,GWLP_USERDATA);
  return _this->WatchDlgProc(hwndDlg,uMsg,wParam,lParam);
}

WDL_DLGRET SX_Instance::WatchDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  static RECT m_lastrect;
  static int m_lastrect_max;
  static int m_nopromptondest;
  static int s_size_offs, s_size_cap;
  switch (uMsg)
  {
    case WM_GETMINMAXINFO:
      {
        LPMINMAXINFO p=(LPMINMAXINFO)lParam;
        p->ptMinTrackSize.x = 400;
        p->ptMinTrackSize.y = 300;
      }
    return 0;
    case WM_INITDIALOG:
      {
#ifndef _WIN32
        if (plugin_register && !s_editorWindows.GetSize()) plugin_register("accelerator",&accelRec);
        if (s_editorWindows.Find(hwndDlg)<0) s_editorWindows.Add(hwndDlg);

        if (Mac_MakeDefaultWindowMenu) Mac_MakeDefaultWindowMenu(hwndDlg);
#endif
        m_hwndwatch=hwndDlg;
        m_watchresize.init(hwndDlg); //
        m_watchresize.init_item(IDC_LIST1,1,0,1,1);
        m_watchresize.init_item(IDC_WATCH_MODE_VARS,1,0,1,0);
        m_watchresize.init_item(IDC_WATCH_MODE_MEM,1,0,1,0);
        m_watchresize.init_item(IDC_WATCH_MODE_PROF,1,0,1,0);
        m_watchresize.init_item(IDC_PROF_LIST,1,0,1,1);
        m_watchresize.init_item(IDC_AUTORELOAD,1,0,1,0);
        m_watchresize.init_item(IDC_BUTTON2,1,0,1,0);
        m_watchresize.init_item(IDC_BUTTON3,1,0,1,0);
        m_watchresize.init_item(IDC_BUTTON1,1,0,1,0);
        m_watchresize.init_item(IDC_CHECK2,1,0,1,0);
        m_watchresize.init_item(IDC_EDIT_RECT,0,0,1,1);
        m_watchresize.init_item(IDC_WATCH_FILTER,1,1,1,1);
        m_watchresize.init_item(IDC_WATCH_ADD,1,1,1,1);
        m_watchresize.init_item(IDC_PROF_CLEAR,1,1,1,1);
        setPlaceholderText(GetDlgItem(hwndDlg,IDC_WATCH_FILTER),__LOCALIZE("Filter, or expression to watch","jsfx_ide"));
        {
          const controlTooltip tips[] = {
            { IDC_CHECK2, __LOCALIZE("Update the variables, memory or profiler view twice per second","jsfx_ide") },
            { IDC_AUTORELOAD, __LOCALIZE("When another program changes an open file, reload it and recompile (unless it has unsaved edits here)","jsfx_ide") },
            { IDC_BUTTON3, __LOCALIZE("Open in external editor","jsfx_ide") },
          };
          setTooltips(hwndDlg,tips,sizeof(tips)/sizeof(tips[0]));
        }
#ifdef _WIN32
        s_watch_filter_oldproc = (WNDPROC)SetWindowLongPtr(GetDlgItem(hwndDlg,IDC_WATCH_FILTER),GWLP_WNDPROC,(LONG_PTR)watchFilterProc);
#endif

        if (get_ini_file)
        {
          const int a = GetPrivateProfileInt("jsfx","watch_replsplit",0,get_ini_file());
          if (a > 0 && a < 1000) m_repl_split = a * 0.001;
        }
        CreateDialogParam(g_hInst,MAKEINTRESOURCE(IDD_JSMEMVIEW),hwndDlg,SX_Instance::_memViewDlgProc,(LPARAM)this);
        if (m_hwndmem) m_watchresize.init_itemhwnd(m_hwndmem,1,0,1,1);
        CreateDialogParam(g_hInst,MAKEINTRESOURCE(IDD_JSREPL),hwndDlg,SX_Instance::_replDlgProc,(LPARAM)this);
        if (m_hwndrepl)
        {
          m_watchresize.init_itemhwnd(m_hwndrepl,1,1,1,1);
          ShowWindow(m_hwndrepl,SW_SHOWNA);
        }
        watchUpdateLayout();
        m_watchresize.onResize();

        int wids[]={
#ifdef _WIN32
          90,72,36,22
#else
          90,100,20,24
#endif
        };
        if (get_ini_file)
        {
          wids[0]=GetPrivateProfileInt("jsfx","watch_c1",wids[0],get_ini_file());
          wids[1]=GetPrivateProfileInt("jsfx","watch_c2",wids[1],get_ini_file());
          wids[2]=GetPrivateProfileInt("jsfx","watch_c3",wids[2],get_ini_file());
          wids[3]=GetPrivateProfileInt("jsfx","watch_cpin",wids[3],get_ini_file());
          WDL_CursesEditor::s_search_mode = GetPrivateProfileInt("jsfx","edit_searchmode",WDL_CursesEditor::s_search_mode,get_ini_file());
        }

        HWND list = GetDlgItem(hwndDlg,IDC_LIST1);
        WDL_UTF8_HookListView(list);
        initListColumnFit(list);
        ListView_SetExtendedListViewStyleEx(list, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[3],(char*)__LOCALIZE("Pin","jsfx_ide")};
          ListView_InsertColumn(list,0,&lvc);
        }
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[0],(char*)__LOCALIZE("Name","jsfx_ide")};
          ListView_InsertColumn(list,1,&lvc);
        }
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[1],(char*)__LOCALIZE("Value","jsfx_ide")};
          ListView_InsertColumn(list,2,&lvc);
        }
        {
          LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,wids[2],(char*)__LOCALIZE("Refs","jsfx_ide")};
          ListView_InsertColumn(list,3,&lvc);
        }
        {
          HWND proflist = GetDlgItem(hwndDlg,IDC_PROF_LIST);
          WDL_UTF8_HookListView(proflist);
          initListColumnFit(proflist);
          ListView_SetExtendedListViewStyleEx(proflist, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
          const char * const names[NUM_PROF_COLS] = {
            __LOCALIZE("Section","jsfx_ide"),
            __LOCALIZE("Average","jsfx_ide"),
            __LOCALIZE("Avg %","jsfx_ide"),
            __LOCALIZE("Peak","jsfx_ide"),
            __LOCALIZE("Peak %","jsfx_ide"),
            __LOCALIZE("Budget","jsfx_ide"),
            __LOCALIZE("Runs","jsfx_ide"),
          };
          for (int x = 0; x < NUM_PROF_COLS; x ++)
          {
            LVCOLUMN lvc={LVCF_TEXT|LVCF_WIDTH,0,s_prof_col_widths[x],(char*)names[x]};
            ListView_InsertColumn(proflist,x,&lvc);
          }
        }
        HWND h=GetDlgItem(hwndDlg,IDC_EDIT_RECT);
        m_editor_cur=0;
        if (h)
        {
          WDL_FastString s;
          s.Set(m_effectdir.Get());
          s.Append("/");
          s.Append(m_fn.Get());

          m_editor_curses.fontsize_ptr = g_config_fontsize_ptr;
          m_editor_curses.want_left_margin = true;

          SX_Editor *ed = new SX_Editor(this,&m_editor_curses);

          ed->init(s.Get());
          ed->draw();

          m_editor_list.Add(ed);

          curses_setWindowContext(h,&m_editor_curses);
        }

        CheckDlgButton(hwndDlg,IDC_CHECK2,BST_CHECKED);
        SetTimer(hwndDlg,1,500,NULL);
        SetTimer(hwndDlg,2,40,NULL);
        watchSetMode(get_ini_file ? GetPrivateProfileInt("jsfx","watch_mode",WATCH_MODE_VARS,get_ini_file()) : WATCH_MODE_VARS);
        if (get_ini_file)
        {
          int x=GetPrivateProfileInt("jsfx","watch_lx",-1,get_ini_file());
          int y=GetPrivateProfileInt("jsfx","watch_ly",-1,get_ini_file());
          int w=GetPrivateProfileInt("jsfx","watch_lw",-1,get_ini_file());
          int h=GetPrivateProfileInt("jsfx","watch_lh",-1,get_ini_file());
          if ((x!=-1 || y!=-1) && w > 0 && h >0)
          {
            m_lastrect.left=x;
            m_lastrect.top=y;
            m_lastrect.right=x+w;
            m_lastrect.bottom=y+h;
          }
          m_lastrect_max = GetPrivateProfileInt("jsfx","watch_lmax",0,get_ini_file());
        }
        if (m_lastrect.right > m_lastrect.left && m_lastrect.bottom != m_lastrect.top)
        {
          if (EnsureNotCompletelyOffscreen) EnsureNotCompletelyOffscreen(&m_lastrect);

          SetWindowPos(hwndDlg,NULL,m_lastrect.left,m_lastrect.top,m_lastrect.right-m_lastrect.left,m_lastrect.bottom-m_lastrect.top,SWP_NOZORDER|SWP_NOACTIVATE);
        }
        if (m_lastrect_max)
        {
          ShowWindow(hwndDlg,SW_SHOWMAXIMIZED);
        }
        if (get_ini_file)
        {
          int a = GetPrivateProfileInt("jsfx","watch_divpos",0,get_ini_file());
          if (a>0)
            SendMessage(hwndDlg,WM_USER+200,(WPARAM)a,0);
        }
        watchOnResize(); // the lists have their columns now, but the size might not have changed since
        SetTimer(hwndDlg,3,1000,NULL);
        if (get_ini_file && GetPrivateProfileInt("jsfx","edit_autoreload",0,get_ini_file()) > 0)
        {
          CheckDlgButton(hwndDlg,IDC_AUTORELOAD,BST_CHECKED);
          SetTimer(hwndDlg,5,AUTORELOAD_INTERVAL,NULL);
        }
        if (h) PostMessage(h,WM_SIZE,0,0);
      }
    return 0;
    case WM_LBUTTONDOWN:
    case WM_SETCURSOR:
      {
        POINT p;
        GetCursorPos(&p);
        RECT r;
        {
          // the gap between the code editor and the side panel
          RECT listr;
          GetWindowRect(GetDlgItem(hwndDlg,IDC_LIST1),&listr);
          GetWindowRect(GetDlgItem(hwndDlg,IDC_EDIT_RECT),&r);
          r.left = r.right;
          r.right = listr.left;
        }
        if (PtInRect(&r,p))
        {
          if (uMsg == WM_SETCURSOR)
          {
            SetCursor(LoadCursor(NULL,IDC_SIZEWE));
            return -1;
          }
          s_size_offs=p.x - r.right;
          s_size_cap=1;
          SetCapture(hwndDlg);
        }
        else if (watchGetReplRect(&r))
        {
          ScreenToClient(hwndDlg,&p);
          r.bottom = r.top;
          r.top -= m_watchresize.sizer_to_dpi(REPL_SPLITTER_SIZE);
          if (PtInRect(&r,p))
          {
            if (uMsg == WM_SETCURSOR)
            {
              SetCursor(LoadCursor(NULL,IDC_SIZENS));
              return -1;
            }
            s_size_offs=p.y - r.top;
            s_size_cap=2;
            SetCapture(hwndDlg);
          }
        }
      }
    break;
    case WM_MOUSEMOVE:
      if (GetCapture()==hwndDlg && s_size_cap == 2)
      {
        RECT r;
        GetClientRect(hwndDlg,&r);
        const WDL_WndSizer__rec *list = m_watchresize.get_item(IDC_LIST1);
        const int avail = list ? r.bottom - m_watchresize.sizer_to_dpi(list->orig.top) : 0;
        if (avail > 0)
        {
          const double v = (r.bottom - m_watchresize.sizer_to_dpi(watchGetMargin(&m_watchresize)) -
                            (GET_Y_LPARAM(lParam) - s_size_offs)) / (double)avail;
          m_repl_split = wdl_clamp(v,0.001,0.999);
          watchUpdateLayout();
          watchOnResize();
        }
      }
      else if (GetCapture()==hwndDlg && s_size_cap)
      {
        RECT r;
        GetClientRect(hwndDlg,&r);
        SendMessage(hwndDlg,WM_USER+200,(WPARAM)wdl_max(r.right - m_watchresize.sizer_to_dpi(watchGetMargin(&m_watchresize)) -
                                                          (GET_X_LPARAM(lParam) - s_size_offs),0),0);
      }
    break;
    case WM_LBUTTONUP:
      if (GetCapture() == hwndDlg)
      {
        ReleaseCapture();
        if (s_size_cap == 2)
        {
          s_size_cap=0;
          if (get_ini_file)
          {
            char buf[64];
            snprintf(buf,sizeof(buf),"%d",(int)(m_repl_split*1000.0 + 0.5));
            WritePrivateProfileString("jsfx","watch_replsplit",buf,get_ini_file());
          }
        }
        else if (s_size_cap)
        {
          s_size_cap=0;
          if (get_ini_file)
          {
            RECT r;
            GetWindowRect(GetDlgItem(hwndDlg,IDC_LIST1),&r);
            char buf[512];
            sprintf(buf,"%d",(int)(r.right-r.left));
            WritePrivateProfileString("jsfx","watch_divpos",buf,get_ini_file());
          }

        }
      }
    break;
    case WM_TIMER:
      if (is_in_gfx()) m_prof_gfx_modal = true;

      if (wParam==1)
      {
        if (IsDlgButtonChecked(hwndDlg,IDC_CHECK2))
        {
          SendMessage(hwndDlg,WM_COMMAND,IDC_BUTTON1,0);
        }
      }
      else if (wParam==2)
      {
        if (g_config_maxsug_ptr)
        {
          g_eel_editor_max_vis_suggestions = *g_config_maxsug_ptr;
        }
        if (g_config_editflag_ptr)
        {
          g_eel_editor_flags = *g_config_editflag_ptr;
        }
        SX_Editor *e=m_editor_list.Get(m_editor_cur);
        if (!e) e=m_editor_list.Get(m_editor_cur=0);

        if (e) e->RunEditor();
      }
      else if (wParam==3)
      {
        SX_Editor *e=m_editor_list.Get(m_editor_cur);
        const bool autoreload = IsDlgButtonChecked(hwndDlg,IDC_AUTORELOAD) != 0;

        HWND foc = GetFocus();
        if (e && (!autoreload || e->IsDirty()) && // otherwise handled by autoReloadEditors()
            foc && (foc == hwndDlg || IsChild(hwndDlg,foc)))
        {
          time_t lastextmod=0;
          struct stat extstat;
          if (!statUTF8(e->GetFileName(), &extstat))
          {
#ifndef __APPLE__
            lastextmod = extstat.st_mtime;
#else

            lastextmod = extstat.st_mtimespec.tv_sec;
#endif
          }
          time_t editor_time = e->GetLastModTime();
          if (!editor_time) e->SetLastModTime(lastextmod);
          else if (lastextmod && lastextmod != editor_time)
          {
            KillTimer(hwndDlg,2);
            KillTimer(hwndDlg,3);

            WDL_DestroyCheck chk(&e->destroy_check);
            WDL_FastString msg;
            msg.SetFormatted(512,__LOCALIZE_VERFMT("The effect %s has been modified externally.\r\nDo you want to reload it?","jsfx_ide"),
                             WDL_get_filepart(e->GetFileName()));
            bool want_recompile = false;
            if (MessageBox(hwndDlg, msg.Get(), __LOCALIZE("Reload JS Effect?","jsfx_ide"), MB_YESNO) == IDYES)
            {
              if (!chk.isOK()) return 0;
              // keep edit cursor. unless live reload is enabled, keep running old until save is hit
              want_recompile = !e->reload_file(false) && autoreload;
            }
            else
            {
              if (!chk.isOK()) return 0;
              e->SetDirty();
              e->SetLastModTime(lastextmod);
            }
            e->draw();
            e->setCursor();
            if (want_recompile)
            {
              e->recompile();
              if (plugin_register) plugin_register("jsfx_namecache_remove", (void*)e->GetFileName());
            }
            SetTimer(hwndDlg,3,1000,NULL);
            SetTimer(hwndDlg,2,40,NULL);
          }
        }
      }
      else if (wParam == 4)
      {
        KillTimer(hwndDlg,4);
        SendMessage(hwndDlg,WM_COMMAND,IDC_BUTTON1,(LPARAM)GetDlgItem(hwndDlg,IDC_WATCH_FILTER));
      }
      else if (wParam == 5)
      {
        autoReloadEditors();
      }
    return 0;

    case WM_NOTIFY:
      {
        const NMLISTVIEW *nm = (const NMLISTVIEW *)lParam;
        // double clicks are ignored, since the first click can move another variable below the mouse
        if (nm->hdr.idFrom == IDC_LIST1 && nm->hdr.code == NM_CLICK && nm->iSubItem == 0)
          watchTogglePin(nm->iItem);
      }
    return 0;

    case WM_COMMAND:
      switch (LOWORD(wParam))
      {
        case IDC_WATCH_FILTER:
          if (HIWORD(wParam) == EN_CHANGE)
          {
            KillTimer(hwndDlg,4);
            SetTimer(hwndDlg,4,100,NULL);
          }
        break;
        case IDC_WATCH_ADD:
          watchAddFromFilter();
        return 0;
        case IDC_PROF_CLEAR:
          m_prof_on = false; // profViewRefresh() clears when starting
          profViewRefresh();
        return 0;
        case IDC_AUTORELOAD:
          {
            const bool en = IsDlgButtonChecked(hwndDlg,IDC_AUTORELOAD) != 0;
            if (en) SetTimer(hwndDlg,5,AUTORELOAD_INTERVAL,NULL);
            else KillTimer(hwndDlg,5);
            if (get_ini_file) WritePrivateProfileString("jsfx","edit_autoreload",en ? "1" : "0",get_ini_file());
          }
        break;
        case IDC_WATCH_MODE_VARS:
        case IDC_WATCH_MODE_MEM:
        case IDC_WATCH_MODE_PROF:
          {
            const int mode = LOWORD(wParam) == IDC_WATCH_MODE_MEM ? WATCH_MODE_MEM :
                             LOWORD(wParam) == IDC_WATCH_MODE_PROF ? WATCH_MODE_PROF : WATCH_MODE_VARS;
            if (mode == m_watch_mode) break;
            watchSetMode(mode);
            if (get_ini_file)
            {
              char buf[32];
              snprintf(buf,sizeof(buf),"%d",m_watch_mode);
              WritePrivateProfileString("jsfx","watch_mode",buf,get_ini_file());
            }
          }
        break;
        case IDC_BUTTON1:
        {
          if (m_watch_mode == WATCH_MODE_MEM)
          {
            memViewRefresh();
            return 0;
          }
          if (m_watch_mode == WATCH_MODE_PROF)
          {
            profViewRefresh();
            return 0;
          }

          if (!m_vm)
          {
            m_watchlist.Empty(true);
            watchUpdateExprs();
          }
          else if (lParam != (LPARAM)GetDlgItem(hwndDlg,IDC_WATCH_FILTER) && !is_in_gfx())
          {
            int row_pos=0;
            m_mutex.Enter();
            compileContext *ctx=(compileContext *)m_vm;

            int wb;
            const int ni = EEL_GROWBUF_GET_SIZE(&ctx->varNameList);
            varNameRec **hh = EEL_GROWBUF_GET(&ctx->varNameList);
            for (wb = 0; wb < ni; wb ++)
            {
              varNameRec *h = hh[wb];
              SetNameValPair(row_pos++,h->str, h->value[0], h->refcnt,h->isreg?WATCH_ISREG_SYSTEM:WATCH_ISREG_NORMAL,h->value,NULL);
            }

            m_mutex.Leave();

            int in_pins = m_in_pinnames.GetSize();
            if (!in_pins && !m_has_no_inputs) in_pins = m_last_nch;
            int out_pins = m_out_pinnames.GetSize();
            if (!out_pins && !m_has_no_outputs) out_pins = m_last_nch;

            int maxs = wdl_max(in_pins,out_pins);
            if (maxs > MAX_NCH) maxs=MAX_NCH;
            for (int x = 0; x < maxs; x ++)
            {
              char tmp[64];
              snprintf(tmp,sizeof(tmp),"spl%d",x);
              SetNameValPair(row_pos++,tmp, m_spls[x], -1,WATCH_ISREG_SYSTEM,m_spls,NULL);
            }

            {
              NSEEL_HOSTSTUB_EnterMutex();
              nseel_globalVarItem *p = nseel_globalreg_list;
              while (p)
              {
                char tmp[512];
                snprintf(tmp,sizeof(tmp),"_global.%s",p->name);
                SetNameValPair(row_pos++,tmp,p->data,-1,WATCH_ISREG_GLOBAL,&p->data,NULL);
                p=p->_next;
              }
              NSEEL_HOSTSTUB_LeaveMutex();
            }

            // enumerate (isreg=5) named strings
            // enumerate (isreg=6) 0-63
            m_string_sermutex.Enter();
            int x;
            for (x=0;x<1024;x++)
            {
              const char *name=NULL;
              const char *ptr = EnumerateNamedStrings(x,&name);
              if (ptr && name)
                SetNameValPair(row_pos++,name,0.0,0,WATCH_ISREG_NAMEDSTRING,NULL,ptr);
              else break;
            }

            SetNameValPair(row_pos++,"#dbg_desc",0.0,0,WATCH_ISREG_SYSTEM,NULL,m_description.Get());
            for(x=0;x<64;x++)
            {
              const char *ptr=GetStringForIndex(x,NULL);
              if (ptr && *ptr)
              {
                char buf[64];
                sprintf(buf,"%d",x);
                SetNameValPair(row_pos++,buf,0.0,0,WATCH_ISREG_STRINGINDEX,NULL,ptr);
              }
            }

            m_string_sermutex.Leave();

            while (m_watchlist.GetSize()>row_pos)
            {
              m_watchlist.Delete(m_watchlist.GetSize()-1, true);
            }
            watchUpdateExprs();
            qsort(m_watchlist.GetList(),m_watchlist.GetSize(),sizeof(void *),watchlistsortfunc);
          }

          char filtstr[512];
          LineParser filtlp;
          filtstr[0]=0;
          GetDlgItemText(hwndDlg,IDC_WATCH_FILTER,filtstr,sizeof(filtstr));
          if (filtstr[0]) WDL_makeSearchFilter(filtstr,&filtlp);

          HWND list = GetDlgItem(hwndDlg, IDC_LIST1);
          int l=ListView_GetItemCount(list);
          int outcnt=0;
          int i;
          int hadreg=0;
          const int nwatch = m_watchlist.GetSize();
          for(i=0;i<m_watch_exprs.GetSize();i++)
          {
            const watchExpr *w = m_watch_exprs.Get(i);
            SetListViewRowPin(list,l,outcnt++,true,w->expr.Get(),w->value.Get(),-1);
          }
          for(i=m_watch_pins.GetSize() ? 0 : nwatch;i<nwatch*2;i++) // pinned first, then the others
          {
            const bool pinned = i < nwatch;
            watchNameValue *p = m_watchlist.Get(pinned ? i : i-nwatch);
            if (m_watch_pins.Exists(p->name) != pinned) continue;
            const int isreg = p->isreg;
            int use_refcnt = p->refcnt;

            char buf[512];
            const char *use_buf = buf;
            if (isreg == WATCH_ISREG_NAMEDSTRING ||
                isreg == WATCH_ISREG_STRINGINDEX ||
                (isreg == WATCH_ISREG_SYSTEM && p->name[0] == '#'))
            {
              use_buf = p->str_val.Get();
              use_refcnt=-1;
            }
            else
            {
              snprintf(buf,sizeof(buf),"%.14f",p->val);
              WDL_remove_trailing_decimal_zeros(buf,0);
              if (0)
              {
                // useful for debugging generated output
                snprintf_append(buf,sizeof(buf)," - %p",p->valptr);
              }
            }

            if (pinned)
            {
              SetListViewRowPin(list,l,outcnt++,true,p->name,use_buf,use_refcnt);
              continue;
            }

            const char *srchp[2] = { p->name,use_buf };
            if (WDL_hasStringsEx2(srchp,2,&filtlp,use_refcnt, use_buf == buf ? &p->val : NULL))
            {
              if (hadreg < isreg)
              {
                hadreg=isreg;
                if (outcnt) SetListViewRow(list,l,outcnt++,"","",-1);
                if (isreg == WATCH_ISREG_NAMEDSTRING)
                  SetListViewRow(list,l,outcnt++,"Named strings:","--------------",-1);
                else if (isreg == WATCH_ISREG_STRINGINDEX)
                  SetListViewRow(list,l,outcnt++,"Strings 0-63:","--------------",-1);
                else if (isreg == WATCH_ISREG_SYSTEM)
                  SetListViewRow(list,l,outcnt++,"System variables:","--------------",-1);
                else if (isreg == WATCH_ISREG_GLOBAL)
                  SetListViewRow(list,l,outcnt++,"Globals:","--------------",-1);
              }

              SetListViewRowPin(list,l,outcnt++,false,p->name,use_buf,use_refcnt);
            }
          }
          {
            char buf[512];
            int *stats;
            int didhdr=0;

#define STATS_DISP_SUB(a) { const char *srchp[2] = { (a), buf }; if (WDL_hasStringsEx2(srchp,2,&filtlp,-1,NULL)) { \
            if (!didhdr++) { \
                if (outcnt) SetListViewRow(list,l,outcnt++,"","",-1); \
                SetListViewRow(list,l,outcnt++,"Stats:","-----------",-1); \
            } \
             SetListViewRow(list,l,outcnt++,a,buf,-1);  \
            } }

  #define STATS_DISP(x,y) \
            stats=get_##x##_code_stats(); \
            if (stats) { \
              sprintf(buf,"%d",*stats++); STATS_DISP_SUB("@" #y "-src") \
              sprintf(buf,"%d+%d",*stats,stats[1]); stats+=2; STATS_DISP_SUB("@" #y "-code") \
              sprintf(buf,"%d",*stats++); STATS_DISP_SUB("@" #y "-data") \
            }
            STATS_DISP(init,init)
            STATS_DISP(slider,slider)
            STATS_DISP(sample,sample)
            STATS_DISP(onblock,block)
            STATS_DISP(gfx,gfx)

            // todo: common code list
          }
#undef STATS_DISP
#undef STATS_DISP_SUB
          while (l > outcnt)
          {
            --l;
            ListView_DeleteItem(list,l);
          }
          while (m_watch_cache.GetSize() > outcnt*NUM_WATCHLIST_COLS)
          {
            m_watch_cache.Delete(m_watch_cache.GetSize()-1,true,free);
          }

          // repopulate list

        }
        return 0;

        case IDC_BUTTON2:
          DoRecompile(hwndDlg,LOADEFFECT_RESETFLAG_CONFIGITEMS|LOADEFFECT_RESETFLAG_VARS|LOADEFFECT_RESETFLAG_SLIDERS);
        return 0;

        case IDC_BUTTON3:
          OpenExternal(hwndDlg);
        return 0;

        case IDCANCEL:
          PostMessage(hwndDlg,WM_CLOSE,0,0);
        return 0;
      }
    return 0;

    case WM_USER+200:
      {
        RECT r;
        GetClientRect(hwndDlg,&r);
        int widpos = (int)wParam;
        const int minw = m_watchresize.sizer_to_dpi(watchGetMinWidth(&m_watchresize));
        if (widpos < minw) widpos=minw;
        if (widpos > r.right-80) widpos=r.right-80;

        GetWindowRect(GetDlgItem(hwndDlg,IDC_LIST1),&r);
        WDL_WndSizer__rec *r1 = m_watchresize.get_item(IDC_LIST1);
        WDL_WndSizer__rec *edit1 = m_watchresize.get_item(IDC_WATCH_FILTER);
        WDL_WndSizer__rec *addbtn = m_watchresize.get_item(IDC_WATCH_ADD);

        widpos = m_watchresize.dpi_to_sizer(widpos);
        int curw = m_watchresize.dpi_to_sizer(r.right-r.left);

        if (widpos != curw && r1)
        {
          r1->orig=r1->real_orig;
          r1->orig.left = r1->orig.right - widpos;
          int dx = r1->orig.left - r1->real_orig.left;
          int x;

          WDL_WndSizer__rec *r2 = m_watchresize.get_item(IDC_EDIT_RECT);
          WDL_WndSizer__rec *p;
          for(x=0;(p=m_watchresize.get_itembyindex(x));x++)
          {
            if (p == r1)
            {
            }
            else if (p==edit1)
            {
              p->orig.left=r1->orig.left;
            }
            else if (p==addbtn)
            {
              // stays at the right of the filter
            }
            else if (p==r2)
            {
              p->orig.right = p->real_orig.right + dx;
            }
            else
            {
              p->orig = p->real_orig;
              p->orig.right += dx;
              p->orig.left += dx;
            }
          }
          watchUpdateLayout(); // the above resets vertical positions
          if (!lParam) watchOnResize();
        }
      }
    break;
    case WM_SIZE:
      if (wParam != SIZE_MINIMIZED)
      {
        RECT r;
        GetWindowRect(GetDlgItem(hwndDlg,IDC_LIST1),&r);
        SendMessage(hwndDlg,WM_USER+200,r.right-r.left,1);
        watchUpdateLayout();
        watchOnResize();
      }
    return 0;

    case WM_CLOSE:
      {
        int x;
        for (x=0;x<m_editor_list.GetSize();x++)
        {
          SX_Editor *e = m_editor_list.Get(x);
          if (e && e->IsDirty())
          {
            char s[2000];
            snprintf(s,sizeof(s), __LOCALIZE_VERFMT("Save unsaved changes to:\r\n\r\n%s\r\n\r\nbefore closing?","jsfx_ide"),
               e->GetFileName());

            WDL_DestroyCheck chk(&e->destroy_check);
            int a=MessageBox(m_hwnd,s,__LOCALIZE("Save JS modifications?","jsfx_ide"),MB_YESNOCANCEL);
            if (!chk.isOK()) return 0;
            if (a==IDCANCEL) return 1;
            if (a==IDYES)
            {
              e->updateFile();
            }
          }
        }
      }
      m_nopromptondest++;
      DestroyWindow(hwndDlg);
      m_nopromptondest--;
    return 0;

    case WM_DESTROY:

      {
#ifdef _WIN32
      WINDOWPLACEMENT wp={sizeof(wp)};
      GetWindowPlacement(hwndDlg,&wp);
      m_lastrect_max = (wp.showCmd == SW_SHOWMAXIMIZED);
      m_lastrect = wp.rcNormalPosition;
#else
      GetWindowRect(hwndDlg,&m_lastrect);
#endif
      }
      if (get_ini_file)
      {
        char buf[512];
        sprintf(buf,"%d",m_lastrect_max);
        WritePrivateProfileString("jsfx","watch_lmax",buf,get_ini_file());
        sprintf(buf,"%d",(int)m_lastrect.left);
        WritePrivateProfileString("jsfx","watch_lx",buf,get_ini_file());
        sprintf(buf,"%d",(int)wdl_min(m_lastrect.top,m_lastrect.bottom));
        WritePrivateProfileString("jsfx","watch_ly",buf,get_ini_file());
        sprintf(buf,"%d",(int)(m_lastrect.right-m_lastrect.left));
        WritePrivateProfileString("jsfx","watch_lw",buf,get_ini_file());
        sprintf(buf,"%d",m_lastrect.bottom>  m_lastrect.top ? (int)(m_lastrect.bottom-m_lastrect.top) : (int)(m_lastrect.top-m_lastrect.bottom));
        WritePrivateProfileString("jsfx","watch_lh",buf,get_ini_file());


        HWND hlist=GetDlgItem(hwndDlg,IDC_LIST1);
        sprintf(buf,"%d",ListView_GetColumnWidth(hlist, 0));
        WritePrivateProfileString("jsfx","watch_cpin",buf,get_ini_file());
        sprintf(buf,"%d",ListView_GetColumnWidth(hlist, 1));
        WritePrivateProfileString("jsfx","watch_c1",buf,get_ini_file());
        sprintf(buf,"%d",ListView_GetColumnWidth(hlist, 2));
        WritePrivateProfileString("jsfx","watch_c2",buf,get_ini_file());
        sprintf(buf,"%d",ListView_GetColumnWidth(hlist, 3));
        WritePrivateProfileString("jsfx","watch_c3",buf,get_ini_file());
        if (g_config_fontsize_ptr)
        {
          snprintf(buf,sizeof(buf),"%d",*g_config_fontsize_ptr);
          WritePrivateProfileString("reaper","edit_fontsize",buf,get_ini_file());
        }
        sprintf(buf,"%d",WDL_CursesEditor::s_search_mode);
        WritePrivateProfileString("jsfx","edit_searchmode",buf,get_ini_file());
      }

      if (!m_nopromptondest)
      {
        int x;
        for (x=0;x<m_editor_list.GetSize();x++)
        {
          SX_Editor *e = m_editor_list.Get(x);
          if (e && e->IsDirty())
          {
            WDL_FastString s;
            s.Set("Save unsaved changes to:\r\n\r\n");
            s.Append(e->GetFileName());
            s.Append("\r\n\r\nbefore closing?");
            WDL_DestroyCheck chk(&e->destroy_check);
            if (MessageBox(hwndDlg,s.Get(),"Save JS modifications?",MB_YESNO)==IDYES)
            {
              if (!chk.isOK()) return 0;
              e->updateFile();
            }
            if (!chk.isOK()) return 0;
          }
        }
      }
      m_editor_list.Empty(true);
      m_watchresize.init(NULL);
      m_hwndwatch=0;
      m_watch_cache.Empty(true,free);
      m_prof_on = false;
      #ifndef _WIN32
      s_editorWindows.DeletePtr(hwndDlg);
      if (plugin_register && !s_editorWindows.GetSize()) plugin_register("-accelerator",&accelRec);
      #endif
    return 0;
  }
  return 0;
}

void SX_Instance::switchToEditor(int which)
{
  SX_Editor *e = m_editor_list.Get(m_editor_cur);
  if (e)
  {
    if (e->m_suggestion_hwnd) DestroyWindow(e->m_suggestion_hwnd);
    e->m_cursesCtx=NULL;
  }

  if (which<0) which=0;
  else if (which >= m_editor_list.GetSize()) which=m_editor_list.GetSize()-1;

  m_editor_cur=which;
  e = m_editor_list.Get(which);
  m_editor_curses.user_data = e;
  if (e)
  {
    e->m_top_margin=m_editor_list.GetSize()>1 ? 2 : 1;
    e->m_cursesCtx=&m_editor_curses;
    e->onActivate();
    e->draw();
    e->setCursor();
  }
}
