/*
 * JSFX
 * Copyright (C) 2004 and onwards, Cockos Incorporated
 * License: LGPL
 *
 * IDE: finds functions and variables defined in JSFX files, following import lines
 */

#ifndef _SFX_SYMBOLS_H_
#define _SFX_SYMBOLS_H_

#include <time.h>
#include "../WDL/wdlstring.h"
#include "../WDL/ptrlist.h"
#include "../WDL/assocarray.h"

// finds variables which are only read or only written. errs on the side of considering variables to be used
class SX_VarUsage
{
public:
  SX_VarUsage() : m_generated(false), m_names(false) { }

  enum { READ=1, WRITE=2, READWRITE=READ|WRITE };

  struct tokenPos { int line, pos, len; }; // 0-based, pos/len in bytes

  void clear();
  void addName(const char *name, int len, int flags) { addFlags(getIndex(name,len),flags); }
  void parseSection(const char *code, const char *endptr, int line);

  void merge(const SX_VarUsage *other); // adds the usage of variables in another file

  // sorted by position. if !want_globals, only parameters and variables declared by local()/static()
  void getUnused(WDL_TypedBuf<tokenPos> *out, bool want_globals) const;

  void clearPositions() { m_refs.Resize(0); m_unused_locals.Resize(0); } // if only going to be passed to merge()

  bool m_generated; // preprocessor code might generate code, which can use anything

private:
  struct token { const char *p; int len; };
  struct globalRef { tokenPos pos; int idx; };
  struct localRef { tokenPos pos; int idx; };
  struct localRec
  {
    const char *name;
    int len, flags;
    enum { LOCAL, NAMESPACE, INSTANCE } type; // NAMESPACE is a parameter declared as name*
  };

  int getIndex(const char *name, int len);
  void addFlags(int idx, int flags) { if (idx >= 0 && idx < m_flags.GetSize()) m_flags.Get()[idx] |= flags; }
  void use(const char *name, int len, int flags, const tokenPos *pos);
  void endFunction();

  WDL_StringKeyedArray<int> m_names; // index into m_flags. anything in a namespace is .name, regardless of which
  WDL_TypedBuf<int> m_flags;
  WDL_TypedBuf<globalRef> m_refs;
  WDL_TypedBuf<tokenPos> m_unused_locals;

  // current function
  WDL_TypedBuf<localRec> m_locals;
  WDL_TypedBuf<localRef> m_localrefs;
};


// symbols defined in a single file
class SX_FileSymbols
{
public:
  struct funcRec
  {
    WDL_FastString name;
    WDL_FastString desc; // name(parameters) and whatever else is on that line
    int parms_end; // length of name(parameters) in desc
    int line; // 0-based
  };

  // a variable is considered to be defined by the first assignment of the best available kind
  enum
  {
    VARDEF_MODIFY=1, // += etc
    VARDEF_ASSIGN, // = in a function, or not in @init
    VARDEF_INIT, // = in @init
    VARDEF_SLIDER, // sliderX: line
  };
  struct varRec { int line, kind; };

  SX_FileSymbols() : m_vars(false), m_local_line(-1), m_mtime(0), m_size(0), m_from_editor(false) { }
  ~SX_FileSymbols()
  {
    m_funcs.Empty(true);
    m_imports.Empty(true,free);
  }

  // if cursor_line>=0 and the symbol at that position is local to a function, m_local_line will be where it is declared
  void parse(const char *text, int cursor_line=-1, int cursor_bytepos=0);

  WDL_FastString m_fn;
  WDL_PtrList<funcRec> m_funcs; // @init only, functions in other sections are not visible to other files
  WDL_StringKeyedArray<varRec> m_vars; // includes #strings
  WDL_PtrList<char> m_imports; // as specified, not resolved
  SX_VarUsage m_usage;
  int m_local_line;

  // used by SX_ImportedSymbols to see if the file needs to be parsed again
  time_t m_mtime;
  WDL_INT64 m_size;
  bool m_from_editor;

private:
  struct localRec { const char *name; int len, line; };
  void parseSection(const char *code, const char *endptr, int line, bool is_init, int cursor_line, int cursor_bytepos);
  void addVar(const char *name, int len, int line, int kind);
};


// symbols defined in the files that a file imports, directly or not
class SX_ImportedSymbols
{
public:
  SX_ImportedSymbols() : m_paths(true,freeCharPtr), m_valid(false), m_incomplete(false), m_lastcheck(0), m_update_cnt(0) { }
  ~SX_ImportedSymbols()
  {
    m_files.Empty(true);
    m_own_imports.Empty(true,free);
  }

  // provides the text of files which are open in the editor (and might have unsaved changes), returns false if not open
  typedef bool (*getOpenFileTextFunc)(void *ctx, const char *fn, WDL_FastString *out);

  // call before using. text is the text of fn, root_fn is the effect which might be importing fn.
  // an import on cursor_line is ignored until the cursor leaves it, as it is likely still being typed.
  void update(const char *fn, const char *text, int cursor_line, const char *root_fn, const char *effectdir,
              getOpenFileTextFunc getText, void *getTextCtx);

  bool needsUpdate() const; // files are checked for changes at most every couple of seconds
  void forceUpdate() { m_valid = false; }
  void reset() { m_valid = false; m_paths.DeleteAll(); } // also look for missing files again

  const SX_FileSymbols::funcRec *findFunction(const char *name, const char **fnOut) const;
  const SX_FileSymbols::varRec *findVariable(const char *name, const char **fnOut) const;

  bool isIncomplete() const { return m_incomplete; } // true if an import was ignored, or couldn't be loaded
  int getUpdateCount() const { return m_update_cnt; } // changes whenever the files might have

  int getFileCount() const { return m_files.GetSize(); }
  const SX_FileSymbols *getFile(int idx) const { return m_files.Get(idx); }

private:
  static void freeCharPtr(char *p) { free(p); }

  struct loadContext
  {
    WDL_PtrList<char> stack; // same as includestack when loading an effect
    WDL_PtrList<SX_FileSymbols> *old_files;
    const char *effectdir;
    getOpenFileTextFunc getText;
    void *getTextCtx;
  };
  void loadImports(const WDL_PtrList<char> *names, loadContext *ctx, WDL_PtrList<SX_FileSymbols> *out);
  SX_FileSymbols *loadFile(const char *fn, loadContext *ctx);
  const char *resolve(const char *name, const char *importing_fn, const char *effectdir);

  WDL_PtrList<SX_FileSymbols> m_files; // in the order they are compiled, last has priority
  WDL_StringKeyedArray<char *> m_paths; // "importing filename\nimport name" to full path, or empty if not found
  WDL_PtrList<char> m_own_imports; // import lines of the file itself, as of the last update
  bool m_valid, m_incomplete;
  unsigned int m_lastcheck;
  int m_update_cnt;
};

#endif
