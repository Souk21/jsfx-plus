/*
 * JSFX
 * Copyright (C) 2004 and onwards, Cockos Incorporated
 * License: LGPL
 *
 * extend EEL_Editor with JSFX-specific stuff
 */
#ifndef __EEL_EDIT_H_
#define __EEL_EDIT_H_

#include "../WDL/win32_curses/eel_edit.h"

#include "sfx_symbols.h"

// identifies a version of a file on disk
struct SX_FileStamp
{
  SX_FileStamp() : m_size(-1), m_mtime(0), m_mtime_ns(0) { }

  void get(const char *fn);
  bool exists() const { return m_size >= 0; }
  bool operator==(const SX_FileStamp &o) const
  {
    return m_size == o.m_size && m_mtime == o.m_mtime && m_mtime_ns == o.m_mtime_ns;
  }

  WDL_INT64 m_size; // -1 if the file doesn't exist
  time_t m_mtime;
  long m_mtime_ns; // 0 if not supported
};

class SX_Editor : public EEL_Editor
{
  public:
    SX_Editor(SX_Instance *parentinst, void *cursesCtx) :
      EEL_Editor(cursesCtx), m_parent(parentinst), m_unused_updatecnt(-1), m_draw_text(NULL), m_draw_line(-1)
    {
    }

    virtual int init(const char *fn, const char *init_if_empty=0);
    virtual int reload_file(bool clearUndo=false);
    virtual int updateFile();  // overrides for recompile
    void recompile(int resetFlags=0); // resetFlags=LOADEFFECT_RESETFLAG_VARS etc, 0 preserves everything. uses the files on disk, displays the result in this editor

    enum { EXTCHANGE_NONE=0, EXTCHANGE_PENDING, EXTCHANGE_READY };
    int checkExternalChange(); // call periodically. PENDING if the file might still be being written

    virtual void draw(int lineidx=-1);
    virtual void draw_line_highlight(int y, const char *p, int *c_comment_state, int line_n);
    virtual bool is_unused_token(const char *tok, int toklen);
    void onActivate() { m_imported.forceUpdate(); } // imported files might have been edited in other tabs

    virtual int overrideSyntaxDrawingForLine(int *skipcnt, const char **p, int *c_comment_state, int *last_attr);
    virtual int namedTokenHighlight(const char *tokStart, int len, int state);

    virtual int GetTabCount();
    virtual WDL_CursesEditor *GetTab(int idx);
    virtual bool AddTab(const char *fn);
    virtual void SwitchTab(int idx, bool rel);
    virtual void CloseCurrentTab();

    virtual int is_code_start_line(const char *p);

    virtual void *peek_get_VM(const char *forCode);
    virtual int peek_get_named_string_value(const char *name, char *sstr, size_t sstr_sz);
    virtual bool peek_get_numbered_string_value(double idx, char *sstr, size_t sstr_sz);
    virtual void peek_lock();
    virtual void peek_unlock();
    virtual void on_help(const char *str, int curChar); // curChar is current character if str is NULL
    virtual bool line_has_openable_file(const char *line, int cursor_pos, char *fnout, size_t fnout_sz);

    FILE *tryToFindOrCreateFile(const char *fnp, WDL_FastString *s); // called by line_has_openable_file

    virtual bool LineCanAffectOtherLines(const char *txt, int spos, int slen) // if multiline comment etc
    {
      return *txt == '@' || EEL_Editor::LineCanAffectOtherLines(txt,spos,slen);
    }

    virtual void get_extra_filepos_names(WDL_LogicalSortStringKeyedArray<int> * list, int pass);

    virtual int peek_get_token_info(const char *name, char *sstr, size_t sstr_sz, int chkmask, int ignoreline);
    virtual int get_func_parms_flags(const char *name, bool is_user);
    virtual void get_suggested_token_names(const char *fname, int chkmask, suggested_matchlist *list);
    virtual bool goto_external_function(const char *name);
    virtual bool goto_variable(const char *name, int bytepos);
    virtual void get_external_functions(WDL_PtrList<externalFunc> *list);
    virtual void goto_external(const externalFunc *f);

    SX_Instance *m_parent;

  private:
    SX_FileStamp m_disk_stamp; // as of last load or save
    SX_FileStamp m_disk_stamp_seen; // as of last checkExternalChange()

    SX_ImportedSymbols m_imported; // call update_imported() before using
    void update_imported();

    // variables which are only read or only written
    bool update_unused(); // returns true if changed
    WDL_TypedBuf<SX_VarUsage::tokenPos> m_unused;
    WDL_FastString m_unused_text; // what m_unused was generated from
    int m_unused_updatecnt; // m_imported.getUpdateCount() when m_unused was generated
    const char *m_draw_text; // line being drawn
    int m_draw_line;

    void get_text(WDL_FastString *out) const;
    static bool get_open_file_text(void *ctx, const char *fn, WDL_FastString *out);
    bool goto_file_definition(const char *fn, int line, const char *name, bool is_func);
};

#endif
