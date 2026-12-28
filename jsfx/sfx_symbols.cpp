/*
 * JSFX
 * Copyright (C) 2004 and onwards, Cockos Incorporated
 * License: LGPL
 *
 * IDE: finds functions and variables defined in JSFX files, following import lines
 */

#ifdef _WIN32
#include <windows.h>
#else
#include "../WDL/swell/swell.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "../WDL/win32_utf8.h"
#include "../WDL/wdlcstring.h"
#include "../WDL/eel2/ns-eel-int.h"
#include "sfx_symbols.h"

// effectload.cpp
FILE *scanForEffect(const char *fn, WDL_FastString *actualfn, const char *config_effectdir, WDL_PtrList<char> *files=NULL);
FILE *openImportFromSamePath(const char *name, const char *importing_fn, WDL_FastString *fnout, WDL_PtrList<char> *files=NULL);
int get_slider_from_name(const char *str, char endc, int *outlen);

static bool is_ident_start(char c) { return c == '_' || c == '#' || isalpha_safe(c); }

// quick check to avoid most calls to strnicmp(), can return true for characters which differ
static bool maybe_same_char(char a, char b) { return !((a^b)&~0x20); }

static bool tok_is(const char *tok, int toklen, const char *str)
{
  return maybe_same_char(*tok,*str) && toklen == (int)strlen(str) && !strnicmp(tok,str,toklen);
}

// returns true if at the start of a section. name is set to NULL if not a valid section
static bool is_section_line(const char *p, const char **name)
{
  if (*p != '@') return false;
  static const char * const list[] = { "init", "slider", "block", "sample", "serialize", "gfx" };
  *name = NULL;
  for (int x = 0; x < (int)(sizeof(list)/sizeof(list[0])); x ++)
  {
    const int l = (int) strlen(list[x]);
    if (!strncmp(p+1,list[x],l) && (!p[1+l] || isspace_safe(p[1+l]))) *name = list[x];
  }
  return true;
}

// returns length of filename (which can be 0), or -1 if not an import line
static int parse_import_line(const char *line, int linelen, const char **name)
{
  if (linelen < 6 || strncmp(line,"import",6)) return -1;
  if (linelen > 6 && line[6] != ' ' && line[6] != '\t') return -1;
  const char *p = line+6, *ep = line+linelen;
  while (p < ep && (*p == ' ' || *p == '\t')) p++;
  while (ep > p && (ep[-1] == ' ' || ep[-1] == '\t')) ep--;
  *name = p;
  return (int)(ep-p);
}

void SX_FileSymbols::addVar(const char *name, int len, int line, int kind)
{
  char buf[NSEEL_MAX_VARIABLE_NAMELEN+1];
  if (len < 1 || len >= (int)sizeof(buf)) return;
  lstrcpyn_safe(buf,name,len+1);

  varRec *r = m_vars.GetPtr(buf);
  if (r && r->kind >= kind) return;

  varRec rec;
  rec.line = line;
  rec.kind = kind;
  m_vars.Insert(buf,rec);
}

void SX_FileSymbols::parse(const char *text, int cursor_line, int cursor_bytepos)
{
  m_funcs.Empty(true);
  m_imports.Empty(true,free);
  m_vars.DeleteAll();
  m_usage.clear();
  m_local_line = -1;

  // blank out preprocessor code. symbols that it generates won't be found
  WDL_FastString tmp;
  if (strstr(text,"<?"))
  {
    tmp.Set(text);
    char *p = (char *)tmp.Get();
    while ((p = strstr(p,"<?")))
    {
      const char *ep = strstr(p+2,"?>");
      ep = ep ? ep+2 : p+strlen(p);
      for (const char *s = p; s < ep && !m_usage.m_generated; s ++)
        if (!strnicmp(s,"printf",6) || !strnicmp(s,"include",7)) m_usage.m_generated = true;
      for (; p < ep; p ++) if (*p != '\n' && *p != '\r') *p = ' ';
    }
    text = tmp.Get();
  }

  const char *section = NULL, *section_start = NULL;
  int section_line = 0, line = 0;
  for (const char *p = text; ; line ++)
  {
    const char *name;
    const bool at_end = !*p;
    if (at_end || is_section_line(p,&name))
    {
      if (section)
      {
        parseSection(section_start,p,section_line,!strcmp(section,"init"),cursor_line,cursor_bytepos);
        m_usage.parseSection(section_start,p,section_line);
      }
      if (at_end) break;
      section = name;
    }
    else if (!section)
    {
      int len = 0, offs = 0;
      while (p[len] && p[len] != '\n' && p[len] != '\r') len++;

      const int namelen = parse_import_line(p,len,&name);
      if (namelen > 0)
      {
        char *s = (char *)malloc(namelen+1);
        if (WDL_NORMALLY(s))
        {
          lstrcpyn_safe(s,name,namelen+1);
          m_imports.Add(s);
        }
      }
      else if (namelen < 0 && get_slider_from_name(p,':',&offs) > 0)
      {
        addVar(p,offs,line,VARDEF_SLIDER);

        // sliderX:variable=
        int s = offs+1;
        while (s < len && p[s] == ' ') s++;
        int e = s;
        while (e < len && p[e] != ',' && p[e] != '<' && p[e] != '=') e++;
        if (p[s] != '/' && e < len && p[e] == '=')
        {
          while (e > s && p[e-1] == ' ') e--;
          addVar(p+s,e-s,line,VARDEF_SLIDER);
          m_usage.addName(p+s,e-s,SX_VarUsage::READWRITE);
        }
      }
    }

    const bool new_section = *p == '@';
    while (*p && *p != '\n') p++;
    if (*p) p++;
    if (new_section)
    {
      section_start = p;
      section_line = line+1;
    }
  }
}

void SX_FileSymbols::parseSection(const char *code, const char *endptr, int line, bool is_init, int cursor_line, int cursor_bytepos)
{
  WDL_TypedBuf<localRec> locals;
  bool in_func = false;
  int depth = 0, toklen;
  const char *p = code, *tok, *linepos = code, *linestart = code;

// updates line/linestart to those of x
#define UPDATE_LINE(x) for (; linepos < (x); linepos ++) if (*linepos == '\n') { line++; linestart = linepos+1; }
#define IS_AT_CURSOR() (line == cursor_line && cursor_bytepos >= (int)(tok-linestart) && cursor_bytepos <= (int)(tok-linestart)+toklen)

  while (NULL != (tok = nseel_simple_tokenizer(&p,endptr,&toklen,NULL)))
  {
    if (*tok == '(' || *tok == '[') depth++;
    else if (*tok == ')' || *tok == ']') { if (depth > 0) depth--; }
    else if (*tok == ';') { if (!depth) in_func = false; }

    if (!is_ident_start(*tok) || (*tok == '#' && toklen < 2)) continue;

    UPDATE_LINE(tok)

    if (!depth && tok_is(tok,toklen,"function"))
    {
      const char *fp = p;
      int namelen;
      const char *name = nseel_simple_tokenizer(&fp,endptr,&namelen,NULL);
      if (!name || *name == '#' || !is_ident_start(*name)) continue;
      p = fp;
      UPDATE_LINE(name)

      in_func = true;
      locals.Resize(0,false);

      funcRec *rec = NULL;
      if (is_init)
      {
        rec = new funcRec;
        rec->name.Set(name,namelen);
        rec->desc.Set(name,namelen);
        rec->line = line;
        m_funcs.Add(rec);
      }

      // parameters, followed by any of local() static() instance() global() globals(), followed by code
      const char *desc_end = p;
      bool had_list = false, had_parms = false;
      while (NULL != (tok = nseel_simple_tokenizer(&fp,endptr,&toklen,NULL)))
      {
        const bool is_parms = *tok == '(';
        bool is_local = true;
        if (is_parms)
        {
          if (had_list) break; // start of code, leave p here
        }
        else
        {
          if (tok_is(tok,toklen,"global") || tok_is(tok,toklen,"globals")) is_local = false;
          else if (!tok_is(tok,toklen,"local") && !tok_is(tok,toklen,"static") && !tok_is(tok,toklen,"instance")) break;
          tok = nseel_simple_tokenizer(&fp,endptr,&toklen,NULL);
          if (!tok || *tok != '(') break;
        }
        had_list = true;
        if (is_parms) had_parms = true;

        const char *list_start = tok;
        while (NULL != (tok = nseel_simple_tokenizer(&fp,endptr,&toklen,NULL)) && *tok != ')')
        {
          if (!is_local || !is_ident_start(*tok)) continue;
          UPDATE_LINE(tok)
          localRec r;
          r.name = tok;
          r.len = toklen;
          r.line = line;
          locals.Add(r);
          if (IS_AT_CURSOR()) m_local_line = line;
        }
        p = fp;

        if (is_parms)
        {
          desc_end = p;
          if (rec)
          {
            // parameters can be on multiple lines
            bool sp = false;
            for (const char *s = list_start; s < p; s ++)
            {
              if (isspace_safe(*s)) sp = true;
              else
              {
                if (sp) rec->desc.Append(" ");
                sp = false;
                rec->desc.Append(s,1);
              }
            }
          }
        }
        if (!tok) break;
      }

      if (rec)
      {
        if (!had_parms) rec->desc.Append("()");
        rec->parms_end = rec->desc.GetLength();
        while (desc_end < endptr && (*desc_end == ' ' || *desc_end == '\t')) desc_end++;
        int l = 0;
        while (desc_end+l < endptr && desc_end[l] != '\r' && desc_end[l] != '\n') l++;
        if (l > 0)
        {
          rec->desc.Append(" ");
          rec->desc.Append(desc_end,l);
        }
      }
      continue;
    }

    const localRec *local = NULL;
    if (in_func) for (int x = 0; x < locals.GetSize(); x ++)
    {
      const localRec *r = locals.Get()+x;
      if (toklen >= r->len && maybe_same_char(*tok,*r->name) && !strnicmp(tok,r->name,r->len) && (toklen == r->len || tok[r->len] == '.'))
      {
        local = r;
        break;
      }
    }
    if (local)
    {
      if (IS_AT_CURSOR()) m_local_line = local->line;
      continue;
    }

    if (toklen >= 4 && !strnicmp(tok,"this",4) && (toklen == 4 || tok[4] == '.')) continue;

    const char *np = p;
    int nlen;
    const char *next = nseel_simple_tokenizer(&np,endptr,&nlen,NULL);
    if (!next || nlen != 1) continue;

    const bool followed_by_eq = np < endptr && *np == '=';
    if (*next == '=')
    {
      if (!followed_by_eq) addVar(tok,toklen,line,is_init && !in_func ? VARDEF_INIT : VARDEF_ASSIGN);
    }
    else if (followed_by_eq && strchr("+-*/%|&^~",*next)) addVar(tok,toklen,line,VARDEF_MODIFY);
  }
#undef UPDATE_LINE
#undef IS_AT_CURSOR
}


///////////////////////////////////////////////////////////////////////////

void SX_VarUsage::clear()
{
  m_names.DeleteAll();
  m_flags.Resize(0);
  m_locals.Resize(0);
  m_localrefs.Resize(0);
  clearPositions();
  m_generated = false;
}

int SX_VarUsage::getIndex(const char *name, int len)
{
  char buf[NSEEL_MAX_VARIABLE_NAMELEN+1];
  if (len < 1 || len >= (int)sizeof(buf)) return -1;
  lstrcpyn_safe(buf,name,len+1);

  const int *p = m_names.GetPtr(buf);
  if (p) return *p;

  const int idx = m_flags.GetSize();
  m_flags.Add(0);
  m_names.Insert(buf,idx);
  return idx;
}

void SX_VarUsage::use(const char *name, int len, int flags, const tokenPos *pos)
{
  const bool is_str = *name == '#';
  const char *sname = is_str ? name+1 : name; // without #
  const int slen = is_str ? len-1 : len;

  if (slen < 1 || tok_is(name,len,"_") || tok_is(name,len,"gmem") || tok_is(sname,slen,"this")) return;
  if (slen >= 8 && !strnicmp(sname,"_global.",8)) return; // shared with other effects

  // reading a string can also be to get its index, in order to modify it later
  if (is_str && (flags & READ)) flags = READWRITE;

  bool relative = slen >= 5 && !strnicmp(sname,"this.",5);
  for (int x = 0; !relative && x < m_locals.GetSize(); x ++)
  {
    localRec *r = m_locals.Get()+x;
    const bool is_inst = r->type == localRec::INSTANCE;
    if (!is_inst && r->type != localRec::NAMESPACE && is_str) continue;

    const char *n = is_inst ? name : sname;
    const int nl = is_inst ? len : slen;
    if (nl < r->len || !maybe_same_char(*n,*r->name) || strnicmp(n,r->name,r->len)) continue;
    if (nl > r->len && (r->type == localRec::LOCAL || n[r->len] != '.')) continue;

    if (is_inst || nl > r->len) relative = true;
    if (!is_inst)
    {
      r->flags |= r->type == localRec::NAMESPACE ? READWRITE : flags;
      if (nl == r->len)
      {
        if (pos)
        {
          localRef ref;
          ref.pos = *pos;
          ref.idx = x;
          m_localrefs.Add(ref);
        }
        return;
      }
    }
  }

  // the namespace can depend on the caller, so only the last part of the name matters
  int last = slen;
  while (last > 0 && sname[last-1] != '.') last--;
  if (last == slen) last = 0;

  char buf[NSEEL_MAX_VARIABLE_NAMELEN+8];
  if (slen-last > NSEEL_MAX_VARIABLE_NAMELEN) return;
  char *wr = buf;
  if (is_str) *wr++ = '#';
  if (relative)
  {
    // the namespace could also be the root
    lstrcpyn_safe(wr,sname+last,slen-last+1);
    addName(buf,(int)strlen(buf),flags);
  }
  if (relative || last > 0) *wr++ = '.';
  lstrcpyn_safe(wr,sname+last,slen-last+1);

  const int idx = getIndex(buf,(int)strlen(buf));
  addFlags(idx,flags);
  if (pos && idx >= 0)
  {
    globalRef ref;
    ref.pos = *pos;
    ref.idx = idx;
    m_refs.Add(ref);
  }
}

void SX_VarUsage::endFunction()
{
  for (int x = 0; x < m_localrefs.GetSize(); x ++)
  {
    const localRef *r = m_localrefs.Get()+x;
    if (m_locals.Get()[r->idx].flags != READWRITE) m_unused_locals.Add(r->pos);
  }
  m_localrefs.Resize(0,false);
  m_locals.Resize(0,false);
}

// functions can modify their parameters, except for these
static bool is_byvalue_function(const char *tok, int toklen)
{
  static const char * const list[] = {
    "abs", "acos", "asin", "atan", "atan2", "ceil", "cos", "exp", "floor", "invsqrt", "log", "log10",
    "loop", "max", "min", "pow", "rand", "sign", "sin", "sqr", "sqrt", "tan", "while",
    "freembuf", "memcpy", "memset", "midisend",
  };
  for (int x = 0; x < (int)(sizeof(list)/sizeof(list[0])); x ++)
    if (tok_is(tok,toklen,list[x])) return true;
  return false;
}

void SX_VarUsage::parseSection(const char *code, const char *endptr, int line)
{
  WDL_TypedBuf<token> toks;
  const char *p = code;
  token t;
  while (NULL != (t.p = nseel_simple_tokenizer(&p,endptr,&t.len,NULL))) toks.Add(t);

  const token *list = toks.Get();
  const int n = toks.GetSize();
  const char *linepos = code, *linestart = code;
  WDL_TypedBuf<int> stack; // indices of open ( and [
  bool in_func = false;

#define TOK_CHAR(i) ((i) >= 0 && (i) < n ? *list[i].p : 0)
#define TOK_IS_IDENT(i) (is_ident_start(TOK_CHAR(i)))
#define TOK_ADJACENT(i,c) ((i)+1 < n && list[(i)+1].p == list[i].p+1 && *list[(i)+1].p == (c))
#define GET_POS(i) \
    for (; linepos < list[i].p; linepos ++) if (*linepos == '\n') { line++; linestart = linepos+1; } \
    tokenPos pos; \
    pos.line = line; \
    pos.pos = (int)(list[i].p-linestart); \
    pos.len = list[i].len;

  for (int i = 0; i < n; i ++)
  {
    const char *tok = list[i].p;
    const int toklen = list[i].len;

    if (*tok == '(' || *tok == '[')
    {
      stack.Add(i);
      continue;
    }

    // operator following this token, if an assignment
    int assign = 0;
    if (TOK_CHAR(i+1) == '=')
    {
      if (!TOK_ADJACENT(i+1,'=')) assign = WRITE;
    }
    else if (i+1 < n && strchr("+-*/%|&^~",TOK_CHAR(i+1)) && TOK_ADJACENT(i+1,'=')) assign = READWRITE;

    if (*tok == ')' || *tok == ']')
    {
      if (stack.GetSize())
      {
        const int start = stack.Get()[stack.GetSize()-1];
        stack.Resize(stack.GetSize()-1,false);
        if (assign && *tok == ')')
        {
          // (a ? b : c) = x; etc
          for (int x = start+1; x < i; x ++)
            if (TOK_IS_IDENT(x)) use(list[x].p,list[x].len,READWRITE,NULL);
        }
      }
      continue;
    }

    if (*tok == ';')
    {
      if (in_func && !stack.GetSize())
      {
        endFunction();
        in_func = false;
      }
      continue;
    }

    if (*tok == '"' || *tok == '\'')
    {
      // format strings can have %{variable}s, and match() can write to them
      const char *s = tok, *e = tok+toklen;
      while (s < e)
      {
        if (*s++ != '{') continue;
        int l = 0;
        while (s+l < e && (isalnum_safe(s[l]) || s[l] == '_' || s[l] == '.' || s[l] == '#')) l++;
        if (l > 0 && s+l < e && s[l] == '}' && is_ident_start(*s)) use(s,l,READWRITE,NULL);
      }
      continue;
    }

    if (!is_ident_start(*tok)) continue;

    if (!stack.GetSize() && tok_is(tok,toklen,"function") && TOK_IS_IDENT(i+1) && TOK_CHAR(i+1) != '#')
    {
      if (in_func) endFunction();
      in_func = true;
      i++;

      // same as SX_FileSymbols::parseSection()
      bool had_list = false;
      while (i+1 < n)
      {
        int type = 0; // 1=local/static, 2=instance, 3=globals
        int x = i+1;
        if (*list[x].p == '(')
        {
          if (had_list) break;
        }
        else
        {
          if (tok_is(list[x].p,list[x].len,"local") || tok_is(list[x].p,list[x].len,"static")) type = 1;
          else if (tok_is(list[x].p,list[x].len,"instance")) type = 2;
          else if (tok_is(list[x].p,list[x].len,"global") || tok_is(list[x].p,list[x].len,"globals")) type = 3;
          else break;
          x++;
          if (TOK_CHAR(x) != '(') break;
        }
        had_list = true;

        for (x ++; x < n && *list[x].p != ')'; x ++)
        {
          if (!TOK_IS_IDENT(x)) continue;
          const bool is_ns = TOK_CHAR(x+1) == '*';
          if (type != 3)
          {
            localRec r;
            r.name = list[x].p;
            r.len = list[x].len;
            r.flags = type ? 0 : WRITE; // parameters are written by the caller
            r.type = type == 2 ? localRec::INSTANCE : is_ns ? localRec::NAMESPACE : localRec::LOCAL;
            m_locals.Add(r);
          }
          else if (is_ns) continue;

          // use() considers any use of a namespace to be reading and writing
          if (is_ns && type != 2) continue;

          GET_POS(x)
          use(list[x].p,list[x].len,0,&pos);
        }
        i = wdl_min(x,n-1);
      }
      continue;
    }

    if (TOK_CHAR(i+1) == '(')
    {
      // function call. this can be used by the function to access name, and this.x to access name.x
      int l = toklen;
      while (l > 0 && tok[l-1] != '.') l--;
      if (l > 1) use(tok,l-1,READWRITE,NULL);
      use(tok+l,toklen-l,READWRITE,NULL);
      if (l > 0) use(tok,toklen,READWRITE,NULL); // globals() can also list functions
      continue;
    }

    int flags = assign ? assign : READ;
    if (stack.GetSize())
    {
      // passed directly to a function
      const int start = stack.Get()[stack.GetSize()-1];
      const char prev = TOK_CHAR(i-1), next = TOK_CHAR(i+1);
      if (*list[start].p == '(' && TOK_IS_IDENT(start-1) &&
          (prev == '(' || prev == ',') && (next == ')' || next == ',') &&
          !is_byvalue_function(list[start-1].p,list[start-1].len)) flags = READWRITE;
    }

    GET_POS(i)
    use(tok,toklen,flags,&pos);
  }
  endFunction();

#undef TOK_CHAR
#undef TOK_IS_IDENT
#undef TOK_ADJACENT
#undef GET_POS
}

void SX_VarUsage::merge(const SX_VarUsage *other)
{
  if (other->m_generated) m_generated = true;
  for (int x = 0; x < other->m_names.GetSize(); x ++)
  {
    const char *name = NULL;
    const int idx = other->m_names.Enumerate(x,&name);
    if (name) addName(name,(int)strlen(name),other->m_flags.Get()[idx]);
  }
}

static int cmp_tokenpos(const void *a, const void *b)
{
  const SX_VarUsage::tokenPos *l = (const SX_VarUsage::tokenPos *)a, *r = (const SX_VarUsage::tokenPos *)b;
  return l->line != r->line ? l->line - r->line : l->pos - r->pos;
}

void SX_VarUsage::getUnused(WDL_TypedBuf<tokenPos> *out, bool want_globals) const
{
  out->Resize(0,false);
  if (m_generated) return;

  out->Add(m_unused_locals.Get(),m_unused_locals.GetSize());
  if (want_globals) for (int x = 0; x < m_refs.GetSize(); x ++)
  {
    const globalRef *r = m_refs.Get()+x;
    if (m_flags.Get()[r->idx] != READWRITE) out->Add(r->pos);
  }
  if (out->GetSize() > 1) qsort(out->Get(),out->GetSize(),sizeof(tokenPos),cmp_tokenpos);
}


///////////////////////////////////////////////////////////////////////////

bool SX_ImportedSymbols::needsUpdate() const
{
  return !m_valid || (unsigned int)GetTickCount() - m_lastcheck >= 2000;
}

const char *SX_ImportedSymbols::resolve(const char *name, const char *importing_fn, const char *effectdir)
{
  // finding a file can require scanning the whole effects directory, so remember the results
  WDL_FastString key(importing_fn);
  key.Append("\n");
  key.Append(name);

  struct stat st;
  const char *path = m_paths.Get(key.Get());
  if (path && (!*path || !statUTF8(path,&st))) return path;

  WDL_FastString s;
  FILE *fp = openImportFromSamePath(name,importing_fn,&s);
  if (!fp) fp = scanForEffect(name,&s,effectdir);
  if (fp) fclose(fp);
  else s.Set("");

  m_paths.Insert(key.Get(),strdup(s.Get()));
  return m_paths.Get(key.Get());
}

SX_FileSymbols *SX_ImportedSymbols::loadFile(const char *fn, loadContext *ctx)
{
  WDL_FastString text;
  time_t mtime = 0;
  WDL_INT64 size = 0;
  const bool from_editor = ctx->getText && ctx->getText(ctx->getTextCtx,fn,&text);
  if (!from_editor)
  {
    struct stat st;
    if (statUTF8(fn,&st)) return NULL;
    mtime = st.st_mtime;
    size = (WDL_INT64) st.st_size;

    for (int x = 0; x < ctx->old_files->GetSize(); x ++)
    {
      SX_FileSymbols *f = ctx->old_files->Get(x);
      if (!f->m_from_editor && f->m_mtime == mtime && f->m_size == size && !strcmp(f->m_fn.Get(),fn))
      {
        ctx->old_files->Delete(x);
        return f;
      }
    }

    FILE *fp = fopenUTF8(fn,"rb");
    if (!fp) return NULL;
    char buf[4096];
    size_t l;
    while (text.GetLength() < (16<<20) && (l = fread(buf,1,sizeof(buf),fp)) > 0) text.AppendRaw(buf,(int)l);
    fclose(fp);
  }

  SX_FileSymbols *f = new SX_FileSymbols;
  f->m_fn.Set(fn);
  f->m_mtime = mtime;
  f->m_size = size;
  f->m_from_editor = from_editor;
  f->parse(text.Get());
  f->m_usage.clearPositions();
  return f;
}

void SX_ImportedSymbols::loadImports(const WDL_PtrList<char> *names, loadContext *ctx, WDL_PtrList<SX_FileSymbols> *out)
{
  // same logic as effectLoadState::load()
  for (int x = 0; x < names->GetSize(); x ++)
  {
    const char *path = resolve(names->Get(x),ctx->stack.Get(ctx->stack.GetSize()-1),ctx->effectdir);
    if (!path || !*path)
    {
      m_incomplete = true;
      continue;
    }

    int i;
    for (i = 0; i < ctx->stack.GetSize() && stricmp(ctx->stack.Get(i),path); i ++);
    if (i < ctx->stack.GetSize()) continue; // already imported

    SX_FileSymbols *f = loadFile(path,ctx);
    if (!f)
    {
      m_incomplete = true;
      continue;
    }

    ctx->stack.Add(strdup(path));
    loadImports(&f->m_imports,ctx,out);
    out->Add(f);
  }
}

void SX_ImportedSymbols::update(const char *fn, const char *text, int cursor_line, const char *root_fn, const char *effectdir,
                                getOpenFileTextFunc getText, void *getTextCtx)
{
  WDL_PtrList<SX_FileSymbols> old_files;
  for (int x = 0; x < m_files.GetSize(); x ++) old_files.Add(m_files.Get(x));
  m_files.Empty();
  m_incomplete = false;

  SX_FileSymbols self;
  self.parse(text);

  // ignore the import being typed, unless it's what was there last time
  int line = 0;
  for (const char *p = text; *p && *p != '@' && line <= cursor_line; line ++)
  {
    int len = 0;
    while (p[len] && p[len] != '\n' && p[len] != '\r') len++;
    const char *name;
    int namelen;
    if (line == cursor_line && (namelen = parse_import_line(p,len,&name)) > 0)
    {
      const WDL_FastString typed(name,namelen);
      int x;
      for (x = 0; x < m_own_imports.GetSize() && strcmp(m_own_imports.Get(x),typed.Get()); x ++);
      if (x >= m_own_imports.GetSize())
      {
        for (x = self.m_imports.GetSize()-1; x >= 0; x --)
        {
          if (strcmp(self.m_imports.Get(x),typed.Get())) continue;
          self.m_imports.Delete(x,true,free);
          m_incomplete = true;
        }
      }
    }
    p += len;
    while (*p && *p != '\n') p++;
    if (*p) p++;
  }

  m_own_imports.Empty(true,free);
  for (int x = 0; x < self.m_imports.GetSize(); x ++) m_own_imports.Add(strdup(self.m_imports.Get(x)));

  loadContext ctx;
  ctx.old_files = &old_files;
  ctx.effectdir = effectdir;
  ctx.getText = getText;
  ctx.getTextCtx = getTextCtx;

  ctx.stack.Add(strdup(fn));
  loadImports(&self.m_imports,&ctx,&m_files);
  ctx.stack.Empty(true,free);

  if (root_fn && *root_fn && stricmp(root_fn,fn))
  {
    // if this file is imported by the effect, it can also use whatever else the effect imports
    WDL_PtrList<SX_FileSymbols> list;
    SX_FileSymbols *root = loadFile(root_fn,&ctx);
    if (root)
    {
      ctx.stack.Add(strdup(root_fn));
      loadImports(&root->m_imports,&ctx,&list);
      ctx.stack.Empty(true,free);
      delete root;
    }

    int x;
    for (x = 0; x < list.GetSize() && stricmp(list.Get(x)->m_fn.Get(),fn); x ++);
    const bool is_imported = x < list.GetSize();

    int ins = 0;
    for (x = 0; x < list.GetSize(); x ++)
    {
      SX_FileSymbols *f = list.Get(x);
      bool want = is_imported && stricmp(f->m_fn.Get(),fn);
      for (int i = 0; want && i < m_files.GetSize(); i ++)
        if (!stricmp(m_files.Get(i)->m_fn.Get(),f->m_fn.Get())) want = false;

      if (want) m_files.Insert(ins++,f); // lower priority than files imported directly
      else delete f;
    }
  }

  old_files.Empty(true);
  m_valid = true;
  m_update_cnt++;
  m_lastcheck = (unsigned int)GetTickCount();
}

const SX_FileSymbols::funcRec *SX_ImportedSymbols::findFunction(const char *name, const char **fnOut) const
{
  for (int x = m_files.GetSize()-1; x >= 0; x --)
  {
    const SX_FileSymbols *f = m_files.Get(x);
    for (int i = f->m_funcs.GetSize()-1; i >= 0; i --)
    {
      const SX_FileSymbols::funcRec *r = f->m_funcs.Get(i);
      if (!stricmp(r->name.Get(),name))
      {
        if (fnOut) *fnOut = f->m_fn.Get();
        return r;
      }
    }
  }
  return NULL;
}

const SX_FileSymbols::varRec *SX_ImportedSymbols::findVariable(const char *name, const char **fnOut) const
{
  const SX_FileSymbols::varRec *best = NULL;
  for (int x = m_files.GetSize()-1; x >= 0; x --)
  {
    const SX_FileSymbols *f = m_files.Get(x);
    const SX_FileSymbols::varRec *r = f->m_vars.GetPtr(name);
    // sliders of imported files are ignored when loading
    if (r && r->kind != SX_FileSymbols::VARDEF_SLIDER && (!best || r->kind > best->kind))
    {
      best = r;
      if (fnOut) *fnOut = f->m_fn.Get();
    }
  }
  return best;
}
