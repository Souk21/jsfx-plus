#ifdef _WIN32
#include <windows.h>
#else
#include "../swell/swell.h"
#endif
#include <stdlib.h>
#include <string.h>
#ifndef CURSES_INSTANCE
#define CURSES_INSTANCE ((win32CursesCtx*)m_cursesCtx)
#endif

#include "curses_editor.h"
#include "../wdlutf8.h"
#include "../win32_utf8.h"
#include "../wdlcstring.h"

#ifndef VALIDATE_TEXT_CHAR
#define VALIDATE_TEXT_CHAR(thischar) ((thischar) >= 0 && (thischar >= 128 || isspace_safe(thischar) || isgraph_safe(thischar)) && !(thischar >= KEY_DOWN && thischar <= KEY_F12) && (thischar) < KEY_EDITCMD_FIRST)
#endif



#ifdef __APPLE__
#define CONTROL_KEY_NAME "Cmd"
#else
#define CONTROL_KEY_NAME "Ctrl"
#endif

WDL_FastString WDL_CursesEditor::s_fake_clipboard;
int WDL_CursesEditor::s_overwrite=0;
int WDL_CursesEditor::s_search_mode; // &1=case sensitive, &2=word. 5/6 = token matching

static WDL_FastString s_goto_line_buf;

static const char *searchmode_desc(int mode) // for appending to a prompt
{
  switch (mode)
  {
    case 1: return " [match case]";
    case 2: return " [whole word]";
    case 3: return " [whole word, match case]";
    case 4: return " [tokens]";
    case 5: return " [tokens, match case]";
  }
  return "";
}


#ifndef WM_MOUSEWHEEL
#define WM_MOUSEWHEEL 0x20A
#endif
#ifndef WM_MOUSEHWHEEL
#define WM_MOUSEHWHEEL 0x20E
#endif

static void __curses_onresize(win32CursesCtx *ctx)
{
  WDL_CursesEditor *p = (WDL_CursesEditor *)ctx->user_data;
  if (p)
  {
    p->draw();
    p->setCursorIfVisible();
  }
}
WDL_CursesEditor::WDL_CursesEditor(void *cursesCtx)
{ 
  m_newline_mode=0;
  m_write_leading_tabs=0;
  m_max_undo_states = 500;
  m_indent_size=2;
  m_cursesCtx = cursesCtx;

  m_top_margin=1;
  m_bottom_margin=1;

  m_selecting=0;
  m_select_x1=m_select_y1=m_select_x2=m_select_y2=0;
  m_ui_state=UI_STATE_NORMAL;
  m_offs_x=0;
  m_curs_x=m_curs_y=0;
  m_want_x=-1;
  m_undoStack_pos=-1;
  m_clean_undopos=0;
  m_nav_cnt=m_nav_pos=m_nav_numlines=0;

  m_match_idx=-1;
  m_search_anchor_x=m_search_anchor_y=0;
  m_line_editor_edited=0;

  m_curpane=0;
  m_pane_div=1.0;
  m_paneoffs_y[0]=m_paneoffs_y[1]=0;

  m_curpane=0;
  m_scrollcap=0;
  m_scrollcap_yoffs=0;
  m_occur_word=false;
  m_wheel_lasttime=0;
  m_wheel_amt[0]=m_wheel_amt[1]=0.0;
  m_wheel_xremain=m_wheel_yremain=0;

  m_topline_offs=m_message_offs=0;
  m_info_expanded=INFO_NONE;
  m_info_expanded_y=m_info_expanded_h=0;
  
  m_filelastmod=0;
  m_status_lastlen=0;

#ifdef WDL_IS_FAKE_CURSES
  if (m_cursesCtx)
  {
    CURSES_INSTANCE->user_data = this;
    CURSES_INSTANCE->onMouseMessage = _onMouseMessage;
    CURSES_INSTANCE->want_scrollbar=1; // 1 or 2 chars wide
    CURSES_INSTANCE->do_update = __curses_onresize;
  }
#endif

  initscr();
  cbreak();
  noecho();
  nonl();
  intrflush(stdscr,FALSE);
  keypad(stdscr,TRUE);
  nodelay(stdscr,TRUE);
  raw(); // disable ctrl+C etc. no way to kill if allow quit isn't defined, yay.
  start_color();

#ifdef WDL_IS_FAKE_CURSES
  if (!curses_win32_global_user_colortab && (!m_cursesCtx || !CURSES_INSTANCE->user_colortab))
#endif
  {
  init_pair(1, COLOR_WHITE, COLOR_BLUE);     // COLOR_BOTTOMLINE
  init_pair(2, COLOR_BLACK, COLOR_CYAN);     // COLOR_SELECTION
  init_pair(3, RGB(0,255,255),COLOR_BLACK);  // SYNTAX_HIGHLIGHT1
  init_pair(4, RGB(0,255,0),COLOR_BLACK);    // SYNTAX_HIGHLIGHT2
  init_pair(5, RGB(96,128,192),COLOR_BLACK); // SYNTAX_COMMENT
  init_pair(6, COLOR_WHITE, COLOR_RED);      // SYNTAX_ERROR
  init_pair(7, RGB(255,255,0), COLOR_BLACK); // SYNTAX_FUNC

#ifdef WDL_IS_FAKE_CURSES
  init_pair(8, RGB(255,128,128), COLOR_BLACK);  // SYNTAX_REGVAR
  init_pair(9, RGB(0,192,255), COLOR_BLACK);    // SYNTAX_KEYWORD
  init_pair(10, RGB(255,192,192), COLOR_BLACK); // SYNTAX_STRING
  init_pair(11, RGB(192,255,128), COLOR_BLACK); // SYNTAX_STRINGVAR
  init_pair(12, COLOR_BLACK, COLOR_CYAN);       // COLOR_MESSAGE (maps to COLOR_SELECTION)
  init_pair(13, COLOR_WHITE, COLOR_RED);        // COLOR_TOPLINE (maps to SYNTAX_ERROR)
  init_pair(14, RGB(192,192,0), COLOR_BLACK);   // SYNTAX_FUNC2
#endif
  }

  erase();
  refresh();
}

int  WDL_CursesEditor::GetPaneDims(int* paney, int* paneh) // returns ypos of divider
{
  const int pane_divy=(int)(m_pane_div*(double)(LINES-m_top_margin-m_bottom_margin-1));
  if (paney)
  {
    paney[0]=m_top_margin;
    paney[1]=m_top_margin+pane_divy+1;
  }
  if (paneh)
  {
    paneh[0]=pane_divy+(m_pane_div >= 1.0 ? 1 : 0);
    paneh[1]=LINES-pane_divy-m_top_margin-m_bottom_margin-1;
    
  }
  return pane_divy;
}


int WDL_CursesEditor::getVisibleLines() const { return LINES-m_bottom_margin-m_top_margin; }


int WDL_CursesEditor::getCursorColumn() const
{
  if (m_info_expanded) return COLS;
  const int col = m_curs_x-m_offs_x;
  return col >= 0 && col < COLS ? col : COLS; // move() would clamp negative values to the first column
}

#ifdef WDL_IS_FAKE_CURSES
bool WDL_CursesEditor::updateWheelAxis(int axis, int amt)
{
  // trackpads send both axes for most gestures, follow whichever has moved more recently
  const int decay_ms = 200;
  const DWORD now = GetTickCount(), elapsed = now - m_wheel_lasttime;
  m_wheel_lasttime = now;

  const double decay = elapsed < (DWORD)decay_ms ? (decay_ms - (int)elapsed) / (double)decay_ms : 0.0;
  m_wheel_amt[0] *= decay;
  m_wheel_amt[1] *= decay;
  if (decay <= 0.0) m_wheel_xremain = 0;

  m_wheel_amt[axis] += abs(amt);
  return axis ? m_wheel_amt[1] > m_wheel_amt[0] : m_wheel_amt[0] >= m_wheel_amt[1];
}

void WDL_CursesEditor::scrollHorizontally(int amt)
{
  int maxlen = 0;
  for (int i = 0; i < m_text.GetSize(); i ++)
  {
    const WDL_FastString *s = m_text.Get(i);
    if (s && s->GetLength() > maxlen) // byte length is never less than the character length
    {
      const int l = WDL_utf8_get_charlen(s->Get());
      if (l > maxlen) maxlen = l;
    }
  }

  // same margin as setCursor() uses for a cursor at the end of the longest line
  int maxscroll = wdl_max(maxlen - (COLS-3) + 1, 0);
  if (maxscroll < m_offs_x) maxscroll = m_offs_x; // already further right, don't jump back

  const int offs = wdl_clamp(m_offs_x + amt, 0, maxscroll);
  if (offs == m_offs_x) return;

  m_offs_x = offs;
  draw();
  draw_status_state(); // moves the terminal cursor, without scrolling back to it
}

bool WDL_CursesEditor::onInfoMouseMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  if (!CURSES_INSTANCE || CURSES_INSTANCE->m_font_h < 1) return false;

  POINT p = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
  switch (uMsg)
  {
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
      if (GetCapture() == hwnd || (GetAsyncKeyState(VK_CONTROL)&0x8000)) return false;
      GetCursorPos(&p);
      ScreenToClient(hwnd,&p);
    break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    break;
    default:
    return false;
  }

  const int y = p.y < 0 ? -1 : p.y / CURSES_INSTANCE->m_font_h;
  int which = INFO_NONE;
  if (m_info_expanded)
  {
    if (y >= m_info_expanded_y && y < m_info_expanded_y + m_info_expanded_h) which = m_info_expanded;
  }
  else if (m_top_margin > 0 && y == m_top_margin-1) which = INFO_TOPLINE;
  else if (isMessageVisible() && y == getMessageLine() && isInfoTooLong(INFO_MESSAGE)) which = INFO_MESSAGE;

  switch (uMsg)
  {
    case WM_LBUTTONDOWN:
      if (m_info_expanded) setInfoExpanded(INFO_NONE);
      else if (which && isInfoTooLong(which)) setInfoExpanded(which);
    return which != INFO_NONE;

    case WM_LBUTTONDBLCLK:
    return which != INFO_NONE; // the first click already toggled it

    case WM_RBUTTONDOWN:
      if (m_info_expanded) setInfoExpanded(INFO_NONE);
    return false;
  }

  // mouse wheel, either direction
  if (!which) return false;
  if (m_info_expanded) return true;
  if (!isInfoTooLong(which)) return false;

  int amt = (short)HIWORD(wParam);
  const int axis = uMsg == WM_MOUSEHWHEEL ? 1 : 0;
#ifdef _WIN32
  if (!axis)
#endif
    amt = -amt; // wheel down scrolls right. for horizontal, SWELL: positive is left
  if (!updateWheelAxis(axis,amt)) return true;

  m_wheel_xremain += amt;
  const int cols = m_wheel_xremain/20;
  m_wheel_xremain -= cols*20;
  if (cols)
  {
    int *offs = which == INFO_TOPLINE ? &m_topline_offs : &m_message_offs;
    const int len = WDL_utf8_get_charlen((which == INFO_TOPLINE ? &m_topline_text : &m_message)->Get());
    const int maxoffs = wdl_max(len-COLS,0);
    *offs = wdl_clamp(wdl_min(*offs,maxoffs) + cols,0,maxoffs);
    drawInfoLine(which);
    draw_status_state(); // moves the terminal cursor back
  }
  return true;
}

LRESULT WDL_CursesEditor::onMouseMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
  static int s_mousedown[2];

  switch (uMsg)
  {
    case WM_CAPTURECHANGED:
    break;

    case WM_MOUSEMOVE:
      if (GetCapture()==hwnd && CURSES_INSTANCE->m_font_w && CURSES_INSTANCE->m_font_h)
      {
        POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
        int cx=pt.x/CURSES_INSTANCE->m_font_w;
        int cy=pt.y/CURSES_INSTANCE->m_font_h;

        int paney[2], paneh[2];
        const int pane_divy=GetPaneDims(paney, paneh);

        if (m_scrollcap)
        {
          int i=m_scrollcap-1;

          if (i == 2) // divider
          {
            int divy=cy-paney[0];
            if (divy != pane_divy)
            {
              if (divy <= 0 || divy >= LINES-m_top_margin-m_bottom_margin-1)
              {
                if (divy <= 0.0) m_paneoffs_y[0]=m_paneoffs_y[1];
                m_curpane=0;
                m_pane_div=1.0;
              }
              else
              {
                m_pane_div=(double)divy/(double)(LINES-m_top_margin-m_bottom_margin-1);
              }
              draw();
              draw_status_state();
            }
          }
          else
          {
            int prevoffs=m_paneoffs_y[i];
            int pxy=paney[i]*CURSES_INSTANCE->m_font_h;
            int pxh=paneh[i]*CURSES_INSTANCE->m_font_h;

            if (pxh > CURSES_INSTANCE->scroll_h[i])
            {
              m_paneoffs_y[i]=(m_text.GetSize()-paneh[i])*(pt.y-m_scrollcap_yoffs-pxy)/(pxh-CURSES_INSTANCE->scroll_h[i]);
              int maxscroll=m_text.GetSize()-paneh[i]+4;
              if (m_paneoffs_y[i] > maxscroll) m_paneoffs_y[i]=maxscroll;
              if (m_paneoffs_y[i] < 0) m_paneoffs_y[i]=0;
            }

            if (m_paneoffs_y[i] != prevoffs)
            {
              draw();
              draw_status_state();
              
              const int col=getCursorColumn();
              int line=m_curs_y+paney[m_curpane]-m_paneoffs_y[m_curpane];
              if (line >= paney[m_curpane] && line < paney[m_curpane]+paneh[m_curpane]) move(line, col);
            }
          }

          return 0;
        }

        if (!m_selecting && (cx != s_mousedown[0] || cy != s_mousedown[1]))
        {
          m_select_x2=m_select_x1=m_curs_x;
          m_select_y2=m_select_y1=m_curs_y;
          m_selecting=1;
        }

        int x=cx+m_offs_x;
        int y=cy+m_paneoffs_y[m_curpane]-paney[m_curpane];
        if (m_selecting && (m_select_x2!=x || m_select_y2 != y))
        {
          if (y < m_paneoffs_y[m_curpane] && m_paneoffs_y[m_curpane] > 0)
          {
            m_paneoffs_y[m_curpane]--;
          }
          else if (y >= m_paneoffs_y[m_curpane]+paneh[m_curpane] && m_paneoffs_y[m_curpane]+paneh[m_curpane] < m_text.GetSize())
          {
            m_paneoffs_y[m_curpane]++;
          }
          if (x < m_offs_x && m_offs_x > 0)
          {
            m_offs_x--;
          }
          else if (x > m_offs_x+COLS)
          {
            int maxlen=0;
            int a;
            for (a=0; a < paneh[m_curpane]; a++)
            {
              WDL_FastString* s=m_text.Get(m_paneoffs_y[m_curpane]+a);
              if (s)
              {
                const int l = WDL_utf8_get_charlen(s->Get());
                if (l > maxlen) maxlen=l;
              }
            }
            if (maxlen > m_offs_x+COLS-8) m_offs_x++;
          }

          m_select_y2=y;
          m_select_x2=x;
          if (m_select_y2<0) m_select_y2=0;
          else if (m_select_y2>=m_text.GetSize())
          {
            m_select_y2=m_text.GetSize()-1;
            WDL_FastString *s=m_text.Get(m_select_y2);
            if (s) m_select_x2 = WDL_utf8_get_charlen(s->Get());
          }
          if (m_select_x2<0)m_select_x2=0;
          WDL_FastString *s=m_text.Get(m_select_y2);
          if (s)
          {
            const int l = WDL_utf8_get_charlen(s->Get());
            if (m_select_x2>l) m_select_x2 = l;
          }
          draw();

          draw_status_state(); // not setCursor(), which would scroll back to the start of the selection
        }
      }
      break;
    case WM_LBUTTONDBLCLK:
      if (CURSES_INSTANCE && CURSES_INSTANCE->m_font_w && CURSES_INSTANCE->m_font_h)
      {
        const int y = ((short)HIWORD(lParam)) / CURSES_INSTANCE->m_font_h - m_top_margin;
        const int x = ((short)LOWORD(lParam)) / CURSES_INSTANCE->m_font_w + m_offs_x;
        WDL_FastString *fs=m_text.Get(y + m_paneoffs_y[m_curpane]);
        if (fs && y >= 0)
        {
          const char *url=fs->Get();
          
          while (NULL != (url = strstr(url,"http://")))
          {
            if (url != fs->Get() && url[-1] > 0 && isalnum_safe(url[-1]))
            {
              url+=7;
            }
            else
            {
              const int soffs = (int) (url - fs->Get());
              char tmp[512];
              char *p=tmp;
              while (p < (tmp+sizeof(tmp)-1) &&
                    *url && *url != ' ' && *url != ')' && *url != '\t' && *url != '"' && *url != '\'' )
              {
                *p++ = *url++;
              }
              *p=0;
              if (strlen(tmp) >= 10 && x >= soffs && x<(url-fs->Get()))
              {
                ShellExecute(hwnd,"open",tmp,"","",0);
                return 1;
              }
            }
          }
        }
      }
      WDL_FALLTHROUGH;

    case WM_LBUTTONDOWN:
      if (CURSES_INSTANCE && CURSES_INSTANCE->m_font_w && CURSES_INSTANCE->m_font_h)
      {
        int x = ((short)LOWORD(lParam)) / CURSES_INSTANCE->m_font_w;
        int y = ((short)HIWORD(lParam)) / CURSES_INSTANCE->m_font_h;
        const int tabcnt=GetTabCount();
        if (y==0 && tabcnt>1)
        {
          int tsz=COLS/tabcnt;
          // this is duplicated in draw_top_line
          if (tsz>128)tsz=128;
          if (tsz<12) tsz=12;
          SwitchTab(x/tsz,false);

          return 1;
        }
      }

      WDL_FALLTHROUGH;
    case WM_RBUTTONDOWN:

    if (CURSES_INSTANCE->m_font_w && CURSES_INSTANCE->m_font_h)
    {
      int mousex=(short)LOWORD(lParam);
      int mousey=(short)HIWORD(lParam);

      int cx=mousex/CURSES_INSTANCE->m_font_w;
      int cy=mousey/CURSES_INSTANCE->m_font_h;
      if (cx > COLS) cx=COLS;
      if (cx < 0) cx=0;
      if (cy > LINES) cy=LINES;
      if (cy < 0) cy=0;

      if (isLineEditing())
      {
        if (cy >= LINES-1) return 0; // clicked the prompt
      }
      else m_ui_state=UI_STATE_NORMAL; // any click clears the state

      s_mousedown[0]=cx;
      s_mousedown[1]=cy;

      int paney[2], paneh[2];
      const int pane_divy=GetPaneDims(paney, paneh);

      if (uMsg == WM_LBUTTONDOWN && m_pane_div > 0.0 && m_pane_div < 1.0 && cy == m_top_margin+pane_divy)
      {
        SetCapture(hwnd);
        m_scrollcap=3;
        return 0;
      }

      int pane=-1;
      if (cy >= paney[0] && cy < paney[0]+paneh[0]) pane=0;
      else if (cy >= paney[1] && cy < paney[1]+paneh[1]) pane=1;

      if ((uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONDBLCLK) && pane >= 0 &&
          cx >= COLS-CURSES_INSTANCE->drew_scrollbar[pane])
      {
        const int st=paney[pane]*CURSES_INSTANCE->m_font_h+CURSES_INSTANCE->scroll_y[pane];
        const int sb=st+CURSES_INSTANCE->scroll_h[pane];

        int prevoffs=m_paneoffs_y[pane];

        if (mousey < st)
        {
          m_paneoffs_y[pane] -= paneh[pane];
          if (m_paneoffs_y[pane] < 0) m_paneoffs_y[pane]=0;
        }
        else if (mousey < sb)
        {
          if (uMsg == WM_LBUTTONDOWN)
          {
            SetCapture(hwnd);
            m_scrollcap=pane+1;
            m_scrollcap_yoffs=mousey-st;
          }
        }
        else
        {
          m_paneoffs_y[pane] += paneh[pane];
          int maxscroll=m_text.GetSize()-paneh[pane]+4;
          if (maxscroll < 0) maxscroll = 0;
          if (m_paneoffs_y[pane] > maxscroll) m_paneoffs_y[pane]=maxscroll;
        }
        
        if (prevoffs != m_paneoffs_y[pane])
        {
          draw();
          draw_status_state();
        }
        return 0;
      }

      m_ui_state=UI_STATE_NORMAL; // scrolling leaves prompts open, other clicks close them

      int ox=m_curs_x , oy=m_curs_y;
      if (m_selecting && ox == m_select_x2 && oy == m_select_y2)
      {
        ox = m_select_x1;
        oy = m_select_y1;
      }

      if (uMsg == WM_LBUTTONDOWN) m_selecting=0;

      if (pane >= 0) m_curpane=pane;           

      m_curs_x=cx+m_offs_x;
      m_curs_y=cy+m_paneoffs_y[m_curpane]-paney[m_curpane];

      bool end = (m_curs_y > m_text.GetSize()-1);
      if (end) m_curs_y=m_text.GetSize()-1;
      if (m_curs_y < 0) m_curs_y = 0;

      WDL_FastString *s=m_text.Get(m_curs_y); 
      if (m_curs_x < 0) m_curs_x = 0;
      const int slen = s ? WDL_utf8_get_charlen(s->Get()) : 0;

      if (s && (end || m_curs_x > slen)) m_curs_x=slen;
      
      if (uMsg == WM_LBUTTONDOWN && !!(GetAsyncKeyState(VK_SHIFT)&0x8000) && 
        (m_curs_x != ox || m_curs_y != oy))
      {
        m_select_x1=ox;
        m_select_y1=oy;
        m_select_x2=m_curs_x;
        m_select_y2=m_curs_y;
        m_selecting=1;
      }
      else if (uMsg == WM_LBUTTONDBLCLK && s && slen)
      {
        if (m_curs_x < slen)
        {     
          int x1=WDL_utf8_charpos_to_bytepos(s->Get(),m_curs_x);
          int x2=x1+1;
          const char* p=s->Get();
          while (x1 > 0 && p[x1-1] > 0 && (isalnum_safe(p[x1-1]) || p[x1-1] == '_')) --x1;
          while (x2 < s->GetLength() && p[x2] > 0 && (isalnum_safe(p[x2]) || p[x2] == '_')) ++x2;
          if (x2 > x1)
          {
            m_select_x1=WDL_utf8_bytepos_to_charpos(s->Get(),x1);
            m_curs_x=m_select_x2=WDL_utf8_bytepos_to_charpos(s->Get(),x2);
            m_select_y1=m_select_y2=m_curs_y;
            m_selecting=1;
          }
        }
      }

      onChar('L'-'A'+1); // refresh, update suggestions

      if (uMsg == WM_LBUTTONDOWN) 
      {
        SetCapture(hwnd);
      }
      else if (uMsg == WM_RBUTTONDOWN)
      {
        onRightClick(hwnd);
      }
    }
    return 0;

    case WM_LBUTTONUP:
      ReleaseCapture();
      m_scrollcap=0;
      m_scrollcap_yoffs=0;
    return 0;

    case WM_MOUSEHWHEEL:
      {
        int amt = (short)HIWORD(wParam);
#ifndef _WIN32
        amt = -amt; // SWELL: positive is left
#endif
        if (GetAsyncKeyState(VK_CONTROL)&0x8000) break; // changing font size
        if (!updateWheelAxis(1,amt))
        {
          m_wheel_xremain = 0;
          break;
        }

        m_wheel_xremain += amt;
        const int cols = m_wheel_xremain/20;
        m_wheel_xremain -= cols*20;
        if (cols) scrollHorizontally(cols);
      }
    break;

    case WM_MOUSEWHEEL:
      if (!updateWheelAxis(0,(short)HIWORD(wParam))) break;
      if (CURSES_INSTANCE->m_font_h)
      {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        p.y /= CURSES_INSTANCE->m_font_h;

        int paney[2], paneh[2];
        GetPaneDims(paney, paneh);
        int pane=-1;
        if (p.y >= paney[0] && p.y < paney[0]+paneh[0]) pane=0;
        else if (p.y >= paney[1] && p.y < paney[1]+paneh[1]) pane=1;
        if (pane < 0) pane=m_curpane;

        m_wheel_yremain += (short)HIWORD(wParam);
        const int rows = m_wheel_yremain/20;
        m_wheel_yremain -= rows*20;
        if (!rows) break;

        m_paneoffs_y[pane] -= rows;

        int maxscroll=m_text.GetSize()-paneh[pane]+4;
        if (m_paneoffs_y[pane] > maxscroll) m_paneoffs_y[pane]=maxscroll;
        if (m_paneoffs_y[pane] < 0) m_paneoffs_y[pane]=0;

        draw();
        draw_status_state();
      }
    break;
  }
  return 0;
}
#endif


WDL_CursesEditor::~WDL_CursesEditor()
{
  endwin();
  m_text.Empty(true);
  m_undoStack.Empty(true);
}

int WDL_CursesEditor::init(const char *fn, const char *init_if_empty)
{
  m_filename.Set(fn);
  FILE *fh=fopenUTF8(fn,"rb");

  if (!fh) 
  {
    if (init_if_empty)
    {
      fh=fopenUTF8(fn,"w+b");
      if (fh)
      {
        fwrite(init_if_empty,1,strlen(init_if_empty),fh);

        fseek(fh,0,SEEK_SET);
      }
    }
    if (!fh)
    {
      saveUndoState();
      m_clean_undopos=m_undoStack_pos;
      return 1;
    }
  }
  
  loadLines(fh);
  fclose(fh);

  return 0;  
}

int WDL_CursesEditor::reload_file(bool clearundo)
{
  FILE *fh=fopenUTF8(m_filename.Get(),"rb");
  if (fh)
  {
    if (!clearundo)
    {
      preSaveUndoState();
    }
    else
    {
      m_undoStack.Empty(true);
      m_undoStack_pos=-1;
    }

    m_text.Empty(true);
    loadLines(fh);
    fclose(fh);

    m_selecting=0;
    navLinesChanged();

    return 0;
  }
  return 1;
}

static void ReplaceTabs(WDL_FastString *str, int tabsz)
{
  int x;
  char s[128];
  // replace any \t with spaces
  int insert_sz=tabsz - 1;
  if (insert_sz<0) insert_sz=0;
  else if (insert_sz>128) insert_sz=128;

  if (insert_sz>0) memset(s,' ',insert_sz);
  for(x=0;x<str->GetLength();x++)
  {
    char *p = (char *)str->Get();
    if (p[x] == '\t')
    {
      p[x] = ' ';
      str->Insert(s,x+1,insert_sz);
      x+=insert_sz;
    }
  }
}

void WDL_CursesEditor::loadLines(FILE *fh)
{
  int crcnt = 0;
  int tabstate = 0;
  int tab_cnv_size=5;
  int rdcnt=0;
  for (;;)
  {
    WDL_FastString *fs = NULL;

    for (;;)
    {
      char line[4096];
      line[0]=0;
      if (!fgets(line,sizeof(line),fh) || !line[0]) break;

      if (!fs) fs = new WDL_FastString(line);
      else fs->Append(line);

      if (fs->Get()[fs->GetLength()-1] == '\n' || fs->GetLength() > 32*1024*1024) break;
    }
    if (!fs) break;

    if (!rdcnt++)
    {
      if ((unsigned char)fs->Get()[0] == 0xef && 
          (unsigned char)fs->Get()[1] == 0xbb && 
          (unsigned char)fs->Get()[2] == 0xbf)
      {
        // remove BOM (could track it, but currently EEL/etc don't support reading it anyway)
        fs->DeleteSub(0,3);
        if (!fs->GetLength()) break;
      }
    }

    while (fs->GetLength()>0)
    {
      char c = fs->Get()[fs->GetLength()-1];
      if (c == '\r') crcnt++;
      else if (c != '\n') break;
      fs->DeleteSub(fs->GetLength()-1,1);
    }
    m_text.Add(fs);

    if (tabstate>=0)
    {
      const char *p = fs->Get();
      if (*p == '\t' && !tabstate) tabstate=1; 
      while (*p == '\t') p++;

      int spacecnt=0;
      while (*p == ' ') { p++; spacecnt++; }
      if (*p == '\t' || spacecnt>7) tabstate=-1; // tab after space, or more than 7 spaces = dont try to preserve tabs
      else if (spacecnt+1 > tab_cnv_size) tab_cnv_size = spacecnt+1;
    }
  }
  if (tabstate>0)
  {
    m_indent_size=tab_cnv_size;
    m_write_leading_tabs=tab_cnv_size;
  }
  else
  {
    m_write_leading_tabs=0;
  }

  int x;
  for (x=0;x<m_text.GetSize();x++)
  {
    WDL_FastString *s = m_text.Get(x);
    if (s)
      ReplaceTabs(s,m_indent_size);
  }
  m_newline_mode=crcnt > m_text.GetSize()/2; // more than half of lines have crlf, then use crlf

  // when reloading, the file might have become shorter
  const int last_line = wdl_max(m_text.GetSize()-1,0);
  if (m_curs_y > last_line) m_curs_y = last_line;
  for (x=0;x<2;x++)
    if (m_paneoffs_y[x] > last_line) m_paneoffs_y[x] = last_line;

  saveUndoState();
  m_clean_undopos=m_undoStack_pos;
  updateLastModTime();
}

void WDL_CursesEditor::draw_status_state()
{
  int paney[2], paneh[2];
  const int pane_divy=GetPaneDims(paney, paneh);

  attrset(COLOR_BOTTOMLINE);
  bkgdset(COLOR_BOTTOMLINE);

  int line=LINES-1;
  const char* whichpane="";
  if (m_pane_div > 0.0 && m_pane_div < 1.0)
  {
    whichpane=(!m_curpane ? "Upper pane: " : "Lower pane: ");
    line=m_top_margin+pane_divy;
    move(line, 0);
    clrtoeol();
  }

  char str[512];
  const int pane_offs = m_paneoffs_y[!!m_curpane];
  snprintf(str, sizeof(str), "%sLine %d/%d [%d-%d] Col %d [%s]%s",
    whichpane,
    m_curs_y+1, m_text.GetSize(),
    pane_offs+1, wdl_min(pane_offs+1+paneh[!!m_curpane],m_text.GetSize()),
    m_curs_x+1,
    (s_overwrite ? "OVR" : "INS"), (m_clean_undopos == m_undoStack_pos ? "" : "*"));

  int len=strlen(str);
  int x=COLS-len-1;
  if (line == LINES-1 && isLineEditing())
  {
    m_status_lastlen=0;
    len=0;
  }
  else if (line == getMessageLine() && isMessageVisible() &&
      (m_info_expanded == INFO_MESSAGE || WDL_utf8_get_charlen(m_message.Get()) >= x))
  {
    // don't draw over the message
    m_status_lastlen=0;
    len=0;
  }
  else if (!*whichpane)
  {
    if (len < m_status_lastlen)
    {
      int xpos = COLS-m_status_lastlen-1;
      if (xpos<0) xpos=0;
      move(line,xpos);
      while (xpos++ < x) addstr(" ");
    }
    m_status_lastlen = len;
  }
  else 
  {
    m_status_lastlen=0;
  }

  if (len>0)
  {
    mvaddnstr(line, x, str, len);
    clrtoeol();
  }

  attrset(0);
  bkgdset(0);  

  if (isLineEditing())
  {
    drawLineEditor();
    return;
  }

  const int col=getCursorColumn();
  line=m_curs_y+paney[m_curpane]-m_paneoffs_y[m_curpane];
  if (line >= paney[m_curpane] && line < paney[m_curpane]+paneh[m_curpane]) move(line, col);
}

void WDL_CursesEditor::setCursor(int isVscroll, double ycenter)
{
  int maxx=m_text.Get(m_curs_y) ? m_text.Get(m_curs_y)->GetLength() : 0;

  if (isVscroll)
  {
    if (m_want_x >= 0) m_curs_x=m_want_x;
  }
  else
  {
    if (m_curs_x < maxx) m_want_x=-1;
  }

  if(m_curs_x>maxx)
  {
    if (isVscroll) m_want_x=m_curs_x;
    m_curs_x=maxx;
  }

  int redraw=0;
  const int mw = COLS-3;

  if (m_curs_x < m_offs_x) 
  { 
    redraw=1; 
    // when returning from further away, also show what's before the cursor
    if (m_curs_x < m_offs_x-1) m_offs_x=wdl_max(m_curs_x-wdl_max(mw,0)/2,0);
    else m_offs_x=m_curs_x;
  }
  else 
  {
    if (m_curs_x >= m_offs_x + mw)
    { 
      m_offs_x=m_curs_x-mw+1; 
      redraw=1; 
    }
  }

  int paney[2], paneh[2];
  GetPaneDims(paney, paneh);
  int y;
  if (ycenter >= 0.0 && ycenter < 1.0)
  {
    y=(int)((double)paneh[m_curpane]*ycenter);
    m_paneoffs_y[m_curpane]=m_curs_y-y;
    if (m_paneoffs_y[m_curpane] < 0)
    {
      y += m_paneoffs_y[m_curpane];
      m_paneoffs_y[m_curpane]=0;
    }
    redraw=1;
  }
  else
  {
    y=m_curs_y-m_paneoffs_y[m_curpane];
    if (y < 0) 
    {
      m_paneoffs_y[m_curpane] += y;
      y=0;
      redraw=1;
    }
    else if (y >= paneh[m_curpane]) 
    {
      m_paneoffs_y[m_curpane] += y-paneh[m_curpane]+1;
      y=paneh[m_curpane]-1;
      redraw=1;
    }
  }

  if (redraw) draw();

  draw_status_state();
  if (isLineEditing()) return; // the terminal cursor is in the prompt

  y += paney[m_curpane];
  move(y, getCursorColumn());
}

void WDL_CursesEditor::setCursorIfVisible()
{
  if (WDL_NOT_NORMALLY(m_curpane != 0 && m_curpane != 1)) return;
  int paney[2], paneh[2];
  GetPaneDims(paney, paneh);
  int y=m_curs_y-m_paneoffs_y[m_curpane];
  if (y >= 0 && y < paneh[m_curpane])
  {
    if (m_curs_x >= m_offs_x && m_curs_x < m_offs_x + COLS-3) setCursor();
    else draw_status_state(); // scrolled horizontally, stay there
  }
}

void WDL_CursesEditor::draw_message(const char *str)
{
  if (!CURSES_INSTANCE) return;
  
  int l=strlen(str);
  if (l && m_ui_state == UI_STATE_NORMAL) m_ui_state=UI_STATE_MESSAGE;
  m_message.Set(str);
  m_message_offs=0;
  drawInfoLine(INFO_MESSAGE);

  int paney[2], paneh[2];
  GetPaneDims(paney, paneh);

  const int col=getCursorColumn();
  int line=m_curs_y+paney[m_curpane]-m_paneoffs_y[m_curpane];
  if (line >= paney[m_curpane] && line < paney[m_curpane]+paneh[m_curpane]) move(line, col);
}


int WDL_CursesEditor::getMessageLine() const { return LINES-(m_bottom_margin>1?2:1); }

bool WDL_CursesEditor::isInfoTooLong(int which) const
{
  const char *str = (which == INFO_TOPLINE ? &m_topline_text : &m_message)->Get();
  return strchr(str,'\n') || WDL_utf8_get_charlen(str) > COLS;
}

void WDL_CursesEditor::drawInfoLine(int which)
{
  const bool top = which == INFO_TOPLINE;
  const char *str = (top ? &m_topline_text : &m_message)->Get();

  if (top || *str)
  {
    attrset(top ? (COLOR_TOPLINE|A_BOLD) : COLOR_MESSAGE);
    bkgdset(top ? COLOR_TOPLINE : COLOR_MESSAGE);
  }
  move(top ? wdl_max(m_top_margin-1,0) : getMessageLine(),0);

  const int len = WDL_utf8_get_charlen(str), w = COLS;
  int start = wdl_clamp(top ? m_topline_offs : m_message_offs,0,wdl_max(len-w,0));
  int end = wdl_min(start+w,len);
  const bool more_left = w >= 8 && start > 0, more_right = w >= 8 && end < len;
  if (more_left)
  {
    addstr("...");
    start += 3;
  }
  if (more_right) end -= 3;

  const int startb = WDL_utf8_charpos_to_bytepos(str,start);
  addnstr(str+startb,WDL_utf8_charpos_to_bytepos(str,end)-startb);
  if (more_right) addstr("...");
  clrtoeol();

  attrset(0);
  bkgdset(0);
}

// returns length in bytes of the next line of wrapped text
static int getWrappedLineLen(const char *str, int maxw)
{
  int i = 0, cnt = 0, brk = 0;
  while (str[i] && str[i] != '\r' && str[i] != '\n')
  {
    if (cnt++ >= maxw) return brk > 0 && str[i] != ' ' ? brk : i;
    const char c = str[i];
    i += wdl_utf8_parsechar(str+i,NULL);
    if (c == ' ' || c == ',' || c == '/' || c == '\\') brk = i;
  }
  return i;
}

static const char *skipWrappedLine(const char *str, int len)
{
  str += len;
  if (*str == '\r' || *str == '\n')
  {
    if (*str == '\r' && str[1] == '\n') str++;
    return str+1;
  }
  while (*str == ' ') str++;
  return str;
}

void WDL_CursesEditor::drawInfoExpanded()
{
  if (!m_info_expanded) return;

  const bool top = m_info_expanded == INFO_TOPLINE;
  if ((!top && !isMessageVisible()) || !isInfoTooLong(m_info_expanded))
  {
    m_info_expanded = INFO_NONE;
    return;
  }

  const char *str = (top ? &m_topline_text : &m_message)->Get();
  const int w = wdl_max(COLS-2,1); // scrollbar is drawn over the last columns
  const int topy = wdl_max(m_top_margin-1,0), msgy = getMessageLine();
  const int maxh = wdl_max(top ? msgy-topy : msgy-m_top_margin+1,1);

  int h = 0;
  const char *p;
  for (p = str; *p; p = skipWrappedLine(p,getWrappedLineLen(p,w))) h++;
  const bool cut = h > maxh;
  if (cut) h = maxh;

  m_info_expanded_y = top ? topy : msgy-h+1;
  m_info_expanded_h = h;

  attrset(top ? (COLOR_TOPLINE|A_BOLD) : COLOR_MESSAGE);
  bkgdset(top ? COLOR_TOPLINE : COLOR_MESSAGE);
  p = str;
  for (int i = 0; i < h; i ++)
  {
    const int len = getWrappedLineLen(p,w);
    move(m_info_expanded_y+i,0);
    addnstr(p,len);
    clrtoeol();
    if (cut && i == h-1)
    {
      const int l = WDL_utf8_bytepos_to_charpos(p,len);
      move(m_info_expanded_y+i,wdl_max(wdl_min(l,w-3),0));
      addstr("...");
    }
    p = skipWrappedLine(p,len);
  }
  attrset(0);
  bkgdset(0);
}

void WDL_CursesEditor::setInfoExpanded(int which)
{
  if (which == m_info_expanded) return;
  m_info_expanded = which;
  draw();
  draw_status_state();
}

void WDL_CursesEditor::setTopLineText(const char *str, bool show_end)
{
  if (strcmp(str,m_topline_text.Get()))
  {
    m_topline_text.Set(str);
    m_topline_offs = show_end ? 0x7fffffff : 0;
  }
  drawInfoLine(INFO_TOPLINE);
}

void WDL_CursesEditor::draw_line_highlight(int y, const char *p, int *c_comment_state, int line_n)
{
  attrset(A_NORMAL);
  mvaddstr(y,0,p + WDL_utf8_charpos_to_bytepos(p,m_offs_x));
  clrtoeol();
}

void WDL_CursesEditor::getselectregion(int &minx, int &miny, int &maxx, int &maxy)
{
    if (m_select_y2 < m_select_y1)
    {
      miny=m_select_y2; maxy=m_select_y1;
      minx=m_select_x2; maxx=m_select_x1;
    }
    else if (m_select_y1 < m_select_y2)
    {
      miny=m_select_y1; maxy=m_select_y2;
      minx=m_select_x1; maxx=m_select_x2;
    }
    else
    {
      miny=maxy=m_select_y1;
      minx=wdl_min(m_select_x1,m_select_x2);
      maxx=wdl_max(m_select_x1,m_select_x2);
    }
}

void WDL_CursesEditor::drawLineMatches(int y, int line_n, const char *p)
{
  if (m_ui_state != UI_STATE_SEARCH && m_ui_state != UI_STATE_REPLACE) return;

  WDL_TypedBuf<searchMatch> list;
  getLineMatches(line_n,&list);
  attrset(COLOR_SEARCHMATCH);
  for (int i = 0; i < list.GetSize(); i ++)
  {
    const int x1 = wdl_max(list.Get()[i].x1,m_offs_x), x2 = wdl_min(list.Get()[i].x2,m_offs_x+COLS);
    if (x1 >= m_offs_x+COLS) break;
    if (x2 <= x1) continue;
    const char *str = p + WDL_utf8_charpos_to_bytepos(p,x1);
    mvaddnstr(y,x1-m_offs_x,str,WDL_utf8_charpos_to_bytepos(str,x2-x1));
  }
  attrset(A_NORMAL);
}

static bool isOccurWordChar(char c)
{
  return c > 0 && (isalnum_safe(c) || c == '_' || c == '.');
}

// finds the next identifier (including any namespace, and # or $ prefix) or number, returns false if none
static bool nextOccurWord(const char *p, int *pos, int *start, int *end)
{
  int x = *pos;
  while (p[x])
  {
    const int st = x;
    if (p[x] == '#' || p[x] == '$') x++;
    const int body = x;
    while (isOccurWordChar(p[x])) x++;

    int e = x;
    while (e > body && p[e-1] == '.') e--; // end of a sentence in a comment
    if (e > body)
    {
      *start = st;
      *end = e;
      *pos = x;
      return true;
    }
    if (x == st) x++;
  }
  return false;
}

bool WDL_CursesEditor::updateOccurrences()
{
  WDL_FastString str;
  bool word = false;

  if (m_ui_state != UI_STATE_SEARCH && m_ui_state != UI_STATE_REPLACE) // these draw their own matches
  {
    if (m_selecting && (m_select_x1 != m_select_x2 || m_select_y1 != m_select_y2))
    {
      const WDL_FastString *s = m_select_y1 == m_select_y2 ? m_text.Get(m_select_y1) : NULL;
      if (s)
      {
        const char *p = s->Get();
        const int x1 = WDL_utf8_charpos_to_bytepos(p,wdl_min(m_select_x1,m_select_x2));
        const int x2 = WDL_utf8_charpos_to_bytepos(p,wdl_max(m_select_x1,m_select_x2));
        int x = x1;
        while (x < x2 && (p[x] == ' ' || p[x] == '\t')) x++;
        if (x < x2) str.Set(p+x1,x2-x1); // not only whitespace
      }
    }
    else
    {
      const WDL_FastString *s = m_text.Get(m_curs_y);
      if (s)
      {
        const char *p = s->Get();
        const int curs = WDL_utf8_charpos_to_bytepos(p,m_curs_x);
        int pos = 0, st, end;
        while (nextOccurWord(p,&pos,&st,&end) && st <= curs) // if between two words (a#b), use the second
        {
          if (curs > end) continue;
          const char c = p[st];
          str.Set("");
          if (c != '$' && c != '.' && (c < '0' || c > '9')) str.Set(p+st,end-st); // not numbers
        }
        word = str.GetLength() > 0;
      }
    }
  }

  if (word == m_occur_word && !strcmp(str.Get(),m_occur_string.Get())) return false;
  m_occur_word = word;
  m_occur_string.Set(str.Get());
  return true;
}

void WDL_CursesEditor::drawLineOccurrences(int y, const char *p)
{
#ifdef WDL_IS_FAKE_CURSES
  const int len = m_occur_string.GetLength(), cols = COLS;
  if (!len || !CURSES_INSTANCE->m_framebuffer || y < 0 || y >= LINES) return;

  win32CursesFB *row = CURSES_INSTANCE->m_framebuffer + y*cols;
  const char *str = m_occur_string.Get();
  const int plen = (int)strlen(p);
  int pos = 0, bpos = 0, cpos = 0;
  while (pos <= plen-len)
  {
    int st = pos, end = pos+len;
    if (m_occur_word)
    {
      if (!nextOccurWord(p,&pos,&st,&end)) break;
      if (end-st != len || strnicmp(p+st,str,len)) continue;
    }
    else
    {
      if (strnicmp(p+st,str,len)) { pos++; continue; }
      pos = end;
    }

    const int x1 = cpos + WDL_utf8_bytepos_to_charpos(p+bpos,st-bpos);
    const int x2 = x1 + WDL_utf8_bytepos_to_charpos(p+st,len);
    bpos = end;
    cpos = x2;

    if (x1 >= m_offs_x+cols) break;
    // the line was just drawn, so this area is already invalidated
    for (int x = wdl_max(x1-m_offs_x,0); x < x2-m_offs_x && x < cols; x ++)
      row[x] |= ((win32CursesFB)ATTR_OCCURRENCE) << 24;
  }
#endif
}

void WDL_CursesEditor::doDrawString(int y, int line_n, const char *p, int *c_comment_state)
{
  draw_line_highlight(y,p,c_comment_state, line_n);
  drawLineOccurrences(y,p);
  drawLineMatches(y,line_n,p);

  if (m_selecting)
  {
    int miny,maxy,minx,maxx;
    getselectregion(minx,miny,maxx,maxy);
   
    if (line_n >= miny && line_n <= maxy && (miny != maxy || minx < maxx))
    {
      minx-=m_offs_x;
      maxx-=m_offs_x;

      const int cols = COLS;

      if (line_n > miny) minx=0;
      if (line_n < maxy) maxx=cols;

      if (minx<0)minx=0;
      if (minx > cols) minx=cols;
      if (maxx > cols) maxx=cols;

      if (maxx > minx)
      {
        attrset(COLOR_SELECTION);
        p += WDL_utf8_charpos_to_bytepos(p,m_offs_x+minx);
        mvaddnstr(y,minx, p, WDL_utf8_charpos_to_bytepos(p,maxx-minx));
        attrset(A_NORMAL);
      }
      else if (maxx==minx && !*p)
      {
        attrset(COLOR_SELECTION);
        mvaddstr(y,minx," ");
        attrset(A_NORMAL);
      }
    }
  }
}

int WDL_CursesEditor::GetCommentStateForLineStart(int line) // pass current line/col, updates with previous interesting point, returns true if start of comment, or false if end of previous comment
{
  return 0;
}


void WDL_CursesEditor::draw(int lineidx)
{
  if (m_top_margin != 0) m_top_margin = GetTabCount()>1 ? 2 : 1;

  int paney[2], paneh[2];
  const int pane_divy=GetPaneDims(paney, paneh);

#ifdef WDL_IS_FAKE_CURSES
  if (!m_cursesCtx) return;

  CURSES_INSTANCE->offs_y[0]=m_paneoffs_y[0];
  CURSES_INSTANCE->offs_y[1]=m_paneoffs_y[1];
  CURSES_INSTANCE->div_y=pane_divy;
  CURSES_INSTANCE->tot_y=m_text.GetSize();

  CURSES_INSTANCE->scrollbar_topmargin = m_top_margin;
  CURSES_INSTANCE->scrollbar_botmargin = m_bottom_margin;

  {
    // normal text, with a background between the normal and selection backgrounds
    const int fg = CURSES_INSTANCE->colortab[A_NORMAL][0], bg = CURSES_INSTANCE->colortab[A_NORMAL][1];
    const int sel = CURSES_INSTANCE->colortab[COLOR_SELECTION][1];
    init_pair(COLOR_SEARCHMATCH>>NUM_ATTRBITS,fg,
      RGB((GetRValue(bg)*3+GetRValue(sel)*2)/5,
          (GetGValue(bg)*3+GetGValue(sel)*2)/5,
          (GetBValue(bg)*3+GetBValue(sel)*2)/5));

    // move each background slightly towards the text color: lighter for dark themes, darker for light themes
    for (int x = 0; x < ATTR_OCCURRENCE; x ++)
    {
      const int *src = CURSES_INSTANCE->colortab[x];
      int *dest = CURSES_INSTANCE->colortab[x|ATTR_OCCURRENCE];
      dest[0] = src[0];
      dest[1] = RGB((GetRValue(src[1])*4+GetRValue(fg))/5,
                    (GetGValue(src[1])*4+GetGValue(fg))/5,
                    (GetBValue(src[1])*4+GetBValue(fg))/5);
    }
  }
#endif

  if (updateOccurrences()) lineidx = -1; // other lines can be affected

  attrset(A_NORMAL);

  if (lineidx >= 0)
  {
    int comment_state = GetCommentStateForLineStart(lineidx);
    WDL_FastString *s=m_text.Get(lineidx);
    if (s)
    {
      int y=lineidx-m_paneoffs_y[0];
      if (y >= 0 && y < paneh[0])
      {
        doDrawString(paney[0]+y, lineidx, s->Get(), &comment_state);
      } 
      y=lineidx-m_paneoffs_y[1];
      if (y >= 0 && y < paneh[1])
      {
        doDrawString(paney[1]+y, lineidx, s->Get(), &comment_state);
      }
    }
    return;
  }

  __curses_invalidatefull((win32CursesCtx*)m_cursesCtx,false);

  draw_top_line();

  attrset(A_NORMAL);
  bkgdset(A_NORMAL);

  move(m_top_margin,0);
  clrtoeol();

  m_status_lastlen=0;

  int pane, i;
  for (pane=0; pane < 2; ++pane)
  {
    int ln=m_paneoffs_y[pane];
    int y=paney[pane];
    int h=paneh[pane];

    int comment_state=GetCommentStateForLineStart(ln);
 
    for(i=0; i < h; ++i, ++ln, ++y)
    { 
      WDL_FastString *s=m_text.Get(ln);
      if (!s) 
      {
        move(y,0);
        clrtoeol();
      }
      else
      {
        doDrawString(y,ln,s->Get(),&comment_state);
      }
    }
  }

  attrset(COLOR_BOTTOMLINE);
  bkgdset(COLOR_BOTTOMLINE);

  if (isLineEditing())
  {
    drawLineEditor();
  }
  else if (m_bottom_margin>0)
  {
    move(LINES-1, 0);
#define BOLD(x) { attrset(COLOR_BOTTOMLINE|A_BOLD); addstr(x); attrset(COLOR_BOTTOMLINE&~A_BOLD); }
    if (m_selecting) 
    {
      mvaddstr(LINES-1,0,"SELECTING  ESC:cancel " CONTROL_KEY_NAME "+(");
      BOLD("C"); addstr("opy ");
      BOLD("X"); addstr(":cut ");
      BOLD("V"); addstr(":paste)");
    }
    else 
    {
      mvaddstr(LINES-1, 0, CONTROL_KEY_NAME "+(");

      if (m_pane_div <= 0.0 || m_pane_div >= 1.0) 
      {
        BOLD("P"); addstr("ane ");
      }
      else
      {
        BOLD("O"); addstr("therpane ");
        addstr("no"); BOLD("P"); addstr("anes ");
      }
      BOLD("F"); addstr("ind/");
      BOLD("R"); addstr("eplace ");
      draw_bottom_line();
      addstr(")");
    }
#undef BOLD
    clrtoeol();
    if (isMessageVisible()) drawInfoLine(INFO_MESSAGE); // stays until the next key or click
  }

  attrset(0);
  bkgdset(0);

  drawInfoExpanded();

  __curses_invalidatefull((win32CursesCtx*)m_cursesCtx,true);
}

void WDL_CursesEditor::draw_bottom_line()
{
  // implementers add key commands here
}

static const char *countLeadingTabs(const char *p, int *ntabs, int tabsz)
{
  if (tabsz>0) while (*p)
  {
    int i;
    for (i=0;i<tabsz;i++) if (p[i]!=' ') return p;
    p+=tabsz;
    (*ntabs) += 1;
  }
  return p;
}

int WDL_CursesEditor::updateFile()
{
  FILE *fp=fopenUTF8(m_filename.Get(),"wb");
  if (!fp) return 1;
  int x;
  for (x = 0; x < m_text.GetSize(); x ++)
  {
    WDL_FastString *s = m_text.Get(x);
    if (s)
    {
      int tabcnt=0;
      const char *p = countLeadingTabs(s->Get(),&tabcnt,m_write_leading_tabs);
      while (tabcnt-->0) fputc('\t',fp);
      fwrite(p,1,strlen(p),fp);
      if (m_newline_mode==1) fputc('\r',fp);
      fputc('\n',fp);
    }
  }
  fclose(fp);
  sync();

  updateLastModTime();
  m_clean_undopos = m_undoStack_pos;

  return 0;
}

void WDL_CursesEditor::updateLastModTime()
{
  struct stat srcstat;
  if (!statUTF8(m_filename.Get(), &srcstat))
  {
#ifndef __APPLE__
    m_filelastmod = srcstat.st_mtime;
#else
    m_filelastmod = srcstat.st_mtimespec.tv_sec;
#endif
  }
  else
  {
    m_filelastmod = 0;
  }
}

void WDL_CursesEditor::indentSelect(int amt)
{
  if (m_selecting)  // remove selected text
  {
    int miny,maxy,minx,maxx;
    int x;
    getselectregion(minx,miny,maxx,maxy);
    if (maxy >= miny)
    {
      m_select_x1 = 0;
      m_select_y1 = miny;
      m_select_y2 = maxy;
      m_select_x2 = maxx;
      if (maxx<1 && maxy>miny) maxy--; // exclude empty final line

      if (m_curs_y >= miny && m_curs_y <=maxy)
      {
        m_curs_x += amt;
        if (m_curs_x<0)m_curs_x=0;
      }

      if (amt<0)
      {
        int minspc=-amt;
        for (x = miny; x <= maxy; x ++)
        {
          WDL_FastString *s=m_text.Get(x);
          if (s)
          {
            int a=0;
            while (a<minspc && s->Get()[a]== ' ') a++;
            minspc = a;
          }
        }
        if (minspc>0 && minspc < -amt) amt = -minspc;
      }

      for (x = miny; x <= maxy; x ++)
      {
        WDL_FastString *s=m_text.Get(x);
        if (s)
        {
          if (amt>0)
          {
            int a;
            for(a=0;a<amt;a+=16)
              s->Insert("                  ",0,wdl_min(amt-a,16));
          }
          else if (amt<0)
          {
            int a=0;
            while (a<-amt && s->Get()[a]== ' ') a++;
            s->DeleteSub(0,a);
          }
        }
        if (x==m_select_y2) m_select_x2 = s ? s->GetLength() : 0;
      }
    }
  }
}

void WDL_CursesEditor::removeSelect()
{
  if (m_selecting)  // remove selected text
  {
    int miny,maxy,minx,maxx;
    int x;
    getselectregion(minx,miny,maxx,maxy);
    m_curs_x = minx;
    m_curs_y = miny;
    if (m_curs_y < 0) m_curs_y=0;
          
      if (minx != maxx|| miny != maxy) 
      {
        int fht=0,lht=0;
        for (x = miny; x <= maxy; x ++)
        {
          WDL_FastString *s=m_text.Get(x);
          if (s)
          {
            const int sx=x == miny ? WDL_utf8_charpos_to_bytepos(s->Get(),minx) : 0;
            const int ex=x == maxy ? WDL_utf8_charpos_to_bytepos(s->Get(),maxx) : s->GetLength();

            if (x != maxy && sx == 0 && ex == s->GetLength()) // remove entire line
            {
              m_text.Delete(x,true);
              if (x==miny) miny--;
              x--;
              maxy--;
            }
            else { if (x==miny) fht=1; if (x == maxy) lht=1; s->DeleteSub(sx,ex-sx); }
          }
        }
        if (fht && lht && miny+1 == maxy)
        {
          m_text.Get(miny)->Append(m_text.Get(maxy)->Get());
          m_text.Delete(maxy,true);
        }

      }
      m_selecting=0;
      if (m_curs_y >= m_text.GetSize())
      {
        m_curs_y = m_text.GetSize();
        m_text.Add(new WDL_FastString);
      }
    }

}

static const char *skip_indent(const char *tstr, int skipsz)
{
  while (*tstr == ' ' && skipsz-->0) tstr++;
  return tstr;
}

static WDL_FastString *newIndentedFastString(const char *tstr, int indent_to_pos)
{
  WDL_FastString *s=new WDL_FastString;
  if (indent_to_pos>=0) 
  {
    int x;
    for (x=0;x<indent_to_pos;x++) s->Append(" ");
  }
  s->Append(tstr);
  return s;

}

void WDL_CursesEditor::highlight_line(int line)
{ 
  if (line >= 0 && line <= m_text.GetSize())
  {
    bool nosel=false;
    if (line == m_text.GetSize()) { line--; nosel=true; }

    m_curs_x=0;
    m_curs_y=line;

    WDL_FastString* s=m_text.Get(line);
    if (s && s->GetLength())
    {
      if (nosel) m_curs_x = WDL_utf8_get_charlen(s->Get());
      else
      {
        m_select_x1=0;
        m_select_x2=WDL_utf8_get_charlen(s->Get());
        m_select_y1=m_select_y2=m_curs_y;
        m_selecting=1;
      }
      draw();
    }

    setCursor();
  }
}

void WDL_CursesEditor::GoToLine(int line, bool dosel)
{
  WDL_FastString *fs = m_text.Get(line);
  m_curs_y=line;
  m_select_x1=0;
  m_curs_x = m_select_x2 = WDL_NORMALLY(fs) ? WDL_utf8_get_charlen(fs->Get()) : 0;
  m_select_y1=m_select_y2=line;
  m_selecting=dosel?1:0;
  setCursor(0,0.25);
}

// tweak tokens to make them more useful in searching
static void tweak_tok(const char *tok, const char **np, int *len)
{
  int l = *len;
  if (WDL_NOT_NORMALLY(*np != tok+l)) return;
  if (WDL_NOT_NORMALLY(l < 1)) return;

  if (l == 1)
  {
    if ((tok[0] == '=' || tok[0] == '!' || tok[0] == '<' || tok[0] == '>') && tok[1] == '=')
    {
      l = (tok[0] == '=' || tok[0] == '!') && tok[2] == '=' ? 3 : 2;
      *np = tok + l;
      *len = l;
    }
  }
  else if (*tok == '.')
  {
    *len = 1;
    *np = tok + 1;
  }
  else
  {
    const char *p = tok;
    while (++p < tok+l)
    {
      if (*p == '.')
      {
        *len = (int) (p-tok);
        *np = p;
        break;
      }
    }
  }
}

int WDL_CursesEditor::search_line(const char *str, const WDL_FastString *line, int startx, bool backwards, int *match_len) // returns offset of next match, or -1 if none
{
  const char *p = line->Get();
  const int linelen = line->GetLength();
  const int srchlen = (int) strlen(str);

  if (s_search_mode == 4 || s_search_mode == 5)
  {
    const char *lptr = p;
    int best_match = -1, best_match_len = 0, lstate = 0;
    for (;;)
    {
      int llen=0;
      const char *ltok = sh_tokenize(&lptr, p + linelen, &llen,&lstate);
      if (!ltok) break;
      if (!lstate) tweak_tok(ltok,&lptr,&llen);
      const int ltok_offs = (int) (ltok - p);
      if (backwards && ltok_offs > startx) break;

      // see if the sequence of tokens at ltok matches
      const char *aptr = str, *bptr = ltok;
      int astate=0, bstate=lstate;
      int last_endtok_offs = ltok_offs;
      for (;;)
      {
        int alen=0, blen=0;
        const char *atok = sh_tokenize(&aptr, str+srchlen, &alen,&astate);

        if (!atok) // end of search term
        {
          if (backwards || ltok_offs >= startx)
          {
            best_match = ltok_offs;
            best_match_len = last_endtok_offs - ltok_offs;
          }
          break;
        }

        const char *btok = sh_tokenize(&bptr, p+linelen, &blen, &bstate);
        if (!btok) break; // end of line without match

        if (!astate) tweak_tok(atok,&aptr,&alen);
        if (!bstate) tweak_tok(btok,&bptr,&blen);

        if (alen != blen ||
            ((s_search_mode&1) ? strncmp(atok,btok,alen) : strnicmp(atok,btok,alen)))
          break;

        last_endtok_offs = (int) (btok + blen - p);
      }
      if (!backwards && best_match>=0) break;
    }
    if (match_len) *match_len = best_match_len;
    return best_match;
  }
  if (match_len) *match_len = srchlen;

  const int dstartx = backwards?-1:1;
  for (; backwards ? (startx>=0) : (startx <= linelen-srchlen); startx+=dstartx)
    if ((s_search_mode&1) ? !strncmp(p+startx,str,srchlen) : !strnicmp(p+startx,str,srchlen))
    {
      if (!(s_search_mode&2)) return startx;
      if ((startx==0 || p[startx-1]<0 || !isalnum_safe(p[startx-1])) &&
          (p[startx+srchlen]<=0 || !isalnum_safe(p[startx+srchlen]))) return startx;
    }
  return -1;
}

static const char *ellipsify(const char *str, char *buf, int bufsz)
{
  int str_len = (int) strlen(str);
  if (str_len < bufsz-8 || bufsz < 8) return str;
  int l1 = 0;
  while (l1 < bufsz/2)
  {
    if (WDL_NOT_NORMALLY(!str[l1])) return str;
    int sz=wdl_utf8_parsechar(str+l1,NULL);
    l1+=sz;
  }
  int l2 = l1;
  while (l1 + (str_len - l2) > bufsz-4)
  {
    if (WDL_NOT_NORMALLY(!str[l2])) return str;
    int sz=wdl_utf8_parsechar(str+l2,NULL);
    l2+=sz;
  }
  snprintf(buf,bufsz,"%.*s...%s",l1,str,str+l2);
  return buf;
}

void WDL_CursesEditor::getLineMatches(int line, WDL_TypedBuf<searchMatch> *list)
{
  const WDL_FastString *tl = m_text.Get(line);
  if (!tl || !m_search_string.GetLength()) return;

  const char *p = tl->Get();
  int startx = 0, bpos = 0, cpos = 0;
  while (startx < tl->GetLength())
  {
    int matchlen = 0;
    const int bytepos = search_line(m_search_string.Get(),tl,startx,false,&matchlen);
    if (bytepos < 0 || matchlen < 1) break;

    searchMatch m;
    m.y = line;
    m.x1 = cpos + WDL_utf8_bytepos_to_charpos(p+bpos,bytepos-bpos);
    m.x2 = m.x1 + WDL_utf8_bytepos_to_charpos(p+bytepos,matchlen);
    list->Add(m);

    startx = bpos = bytepos + matchlen;
    cpos = m.x2;
  }
}

void WDL_CursesEditor::updateMatches()
{
  m_matches.Resize(0,false);
  for (int line = 0; line < m_text.GetSize(); line ++) getLineMatches(line,&m_matches);

  m_match_idx = -1;
  if (m_selecting && m_select_y1 == m_select_y2)
  {
    const int x1 = wdl_min(m_select_x1,m_select_x2), x2 = wdl_max(m_select_x1,m_select_x2);
    for (int i = 0; i < m_matches.GetSize() && m_match_idx < 0; i ++)
    {
      const searchMatch *m = m_matches.Get()+i;
      if (m->y == m_select_y1 && m->x1 == x1 && m->x2 == x2) m_match_idx = i;
    }
  }
}

void WDL_CursesEditor::selectMatch(int idx)
{
  if (WDL_NOT_NORMALLY(idx < 0 || idx >= m_matches.GetSize())) return;
  const searchMatch m = m_matches.Get()[idx];
  m_match_idx = idx;

  m_select_y1=m_select_y2=m_curs_y=m.y;
  m_select_x1=m.x1;
  m_select_x2=m.x2;
  m_selecting=1;
  m_want_x=-1;

  int paney[2], paneh[2];
  GetPaneDims(paney, paneh);
  const int y = m_curs_y-m_paneoffs_y[m_curpane];

  // make sure the end is on screen
  m_offs_x = 0;
  m_curs_x = m_select_x2 + COLS/4;
  setCursor(0,y >= 0 && y < paneh[m_curpane] ? -1.0 : 0.5);

  m_curs_x = m_select_x1;
}

void WDL_CursesEditor::onSearchChanged()
{
  updateMatches();

  const int cnt = m_matches.GetSize();
  if (cnt)
  {
    const searchMatch *list = m_matches.Get();
    int idx = 0;
    while (idx < cnt && (list[idx].y < m_search_anchor_y ||
                         (list[idx].y == m_search_anchor_y && list[idx].x1 < m_search_anchor_x))) idx++;
    selectMatch(idx < cnt ? idx : 0);
  }
  else
  {
    // go back to where the search started
    m_selecting = 0;
    m_curs_x = m_search_anchor_x;
    m_curs_y = m_search_anchor_y;
  }
  draw();
  setCursor();
}

void WDL_CursesEditor::openSearch(uiState state)
{
  m_ui_state = state;
  m_search_anchor_x = m_curs_x;
  m_search_anchor_y = m_curs_y;
  if (m_selecting)
  {
    int maxx, maxy;
    getselectregion(m_search_anchor_x,m_search_anchor_y,maxx,maxy);
  }
  updateMatches();
  run_line_editor(0,state == UI_STATE_REPLACE ? &m_replace_string : &m_search_string);
  draw(); // highlights matches
  draw_status_state();
}

void WDL_CursesEditor::runSearch(bool backwards, bool replaceAll)
{
  char buf[512];
  buf[0]=0;
  if (replaceAll && m_search_string.GetLength())
  {
    preSaveUndoState();
    int cnt = 0, linecnt = 0;
    const int numlines = m_text.GetSize();
    for (int line = 0; line < numlines; line ++)
    {
      WDL_FastString *tl = m_text.Get(line);
      if (WDL_NOT_NORMALLY(!tl)) continue;

      bool repl = false;
      int startx = 0;

      while (startx < tl->GetLength())
      {
        int matchlen=0;
        int bytepos = search_line(m_search_string.Get(),tl, startx, false, &matchlen);
        if (bytepos < 0 || matchlen < 1) break;

        int tbp, cursx_bytepos = -1, selx1_bytepos=-1, selx2_bytepos=-1;
#define PRECHK_PAIR(py, px, bpv) \
        if ((py) == line && (tbp=WDL_utf8_charpos_to_bytepos(tl->Get(),(px))) >= bytepos) { \
          if (tbp < bytepos + matchlen) (px) = WDL_utf8_bytepos_to_charpos(tl->Get(),bytepos); \
          else (bpv) = tbp; \
        }

        PRECHK_PAIR(m_curs_y,m_curs_x,cursx_bytepos)
        PRECHK_PAIR(m_select_y1,m_select_x1,selx1_bytepos)
        PRECHK_PAIR(m_select_y2,m_select_x2,selx2_bytepos)

        tl->DeleteSub(bytepos,matchlen);
        tl->Insert(m_replace_string.Get(),bytepos);

#define POSTCHK_PAIR(px, bpv) \
        if ((bpv) >= 0) (px) = WDL_utf8_bytepos_to_charpos(tl->Get(),(bpv) - matchlen + m_replace_string.GetLength());
        POSTCHK_PAIR(m_curs_x,cursx_bytepos)
        POSTCHK_PAIR(m_select_x1,selx1_bytepos);
        POSTCHK_PAIR(m_select_x2,selx2_bytepos);
#undef PRECHK_PAIR
#undef POSTCHK_PAIR

        startx = bytepos + m_replace_string.GetLength();
        repl = true;
        cnt++;
      }
      if (repl) linecnt++;
    }
    if (cnt)
      snprintf(buf,sizeof(buf),"Replaced %d instance%s on %d line%s",cnt, cnt==1?"":"s", linecnt, linecnt==1?"":"s");
    saveUndoState();
  }
  else if (m_search_string.GetLength())
  {
    updateMatches();
    const int cnt = m_matches.GetSize();
    const searchMatch *list = m_matches.Get();
    char elbuf[50];
    const char *str = ellipsify(m_search_string.Get(),elbuf,sizeof(elbuf));
    if (cnt)
    {
      int minx = m_curs_x, miny = m_curs_y, maxx = m_curs_x, maxy = m_curs_y;
      if (m_selecting) getselectregion(minx,miny,maxx,maxy);

      int idx;
      bool wrapped = false;
      if (backwards)
      {
        // last match ending before the cursor or selection
        idx = cnt-1;
        while (idx >= 0 && (list[idx].y > miny || (list[idx].y == miny && list[idx].x2 > minx))) idx--;
        if (idx < 0) { idx = cnt-1; wrapped = true; }
      }
      else
      {
        // first match starting after the cursor or selection
        idx = 0;
        while (idx < cnt && (list[idx].y < maxy || (list[idx].y == maxy && list[idx].x1 < maxx))) idx++;
        if (idx >= cnt) { idx = 0; wrapped = true; }
      }
      selectMatch(idx);
      m_search_anchor_x = m_curs_x;
      m_search_anchor_y = m_curs_y;
      snprintf(buf,sizeof(buf),"'%s' %d of %d%s  (Shift+)F3|" CONTROL_KEY_NAME "+G:(prev)next",str,idx+1,cnt,wrapped?" (wrapped)":"");
    }
    else
      snprintf(buf,sizeof(buf),"'%s'%s not found",str,searchmode_desc(s_search_mode));

    if (isLineEditing()) buf[0]=0; // the prompt displays the results
  }

  draw();
  setCursor();
  if (buf[0])
    draw_message(buf);
}

static int categorizeCharForWordNess(int c)
{
  if (c >= 0 && c < 256)
  {
    if (isspace_safe(c)) return 0;
    if (isalnum_safe(c) || c == '_') return 1;
    if (c == ';') return 2; // I prefer this, since semicolons are somewhat special
  }
  return 3;
}

#define CTRL_KEY_DOWN (GetAsyncKeyState(VK_CONTROL)&0x8000)
#define SHIFT_KEY_DOWN (GetAsyncKeyState(VK_SHIFT)&0x8000)
#define ALT_KEY_DOWN (GetAsyncKeyState(VK_MENU)&0x8000)


static bool isWordByte(char c)
{
  return (c & 0x80) || isalnum_safe(c) || c == '_'; // treat all non-ASCII as word characters
}

void WDL_CursesEditor::moveCursorWord(int dir)
{
  const WDL_FastString *s = m_text.Get(m_curs_y);
  const char *p = s ? s->Get() : "";
  const int len = s ? s->GetLength() : 0;
  int pos = WDL_utf8_charpos_to_bytepos(p,m_curs_x);
  if (dir < 0)
  {
    if (pos == 0)
    {
      if (m_curs_y > 0)
      {
        s = m_text.Get(--m_curs_y);
        m_curs_x = s ? WDL_utf8_get_charlen(s->Get()) : 0;
      }
      return;
    }
    while (pos > 0 && !isWordByte(p[pos-1])) pos--;
    while (pos > 0 && isWordByte(p[pos-1])) pos--;
  }
  else
  {
    if (pos >= len)
    {
      if (m_curs_y < m_text.GetSize()-1)
      {
        m_curs_y++;
        m_curs_x = 0;
      }
      return;
    }
    while (pos < len && !isWordByte(p[pos])) pos++;
    while (pos < len && isWordByte(p[pos])) pos++;
  }
  m_curs_x = WDL_utf8_bytepos_to_charpos(p,pos);
}

void WDL_CursesEditor::onMoveCommand(int c)
{
  if (SHIFT_KEY_DOWN)
  {
    if (!m_selecting)
    {
      m_select_x2=m_select_x1=m_curs_x; m_select_y2=m_select_y1=m_curs_y;
      m_selecting=1;
    }
  }
  else if (m_selecting)
  {
    // movement is relative to the edge of the selection
    int miny,maxy,minx,maxx;
    getselectregion(minx,miny,maxx,maxy);
    const bool back = c == KEY_WORD_LEFT || c == KEY_LINE_START || c == KEY_PARA_UP || c == KEY_DOC_START;
    m_curs_x = back ? minx : maxx;
    m_curs_y = wdl_max(back ? miny : maxy,0);
    m_selecting=0;
    draw();
  }

  const WDL_FastString *s = m_text.Get(m_curs_y);
  int linelen = s ? WDL_utf8_get_charlen(s->Get()) : 0;
  if (m_curs_x > linelen) m_curs_x = linelen;

  switch (c)
  {
    case KEY_WORD_LEFT: moveCursorWord(-1); break;
    case KEY_WORD_RIGHT: moveCursorWord(1); break;
    case KEY_LINE_START:
      {
        const char *p = s ? s->Get() : "";
        int i = 0;
        while (p[i] == ' ' || p[i] == '\t') i++;
        m_curs_x = p[i] && i != m_curs_x ? i : 0;
      }
    break;
    case KEY_LINE_END: m_curs_x = linelen; break;
    case KEY_PARA_UP:
      if (m_curs_x == 0 && m_curs_y > 0) m_curs_y--;
      m_curs_x = 0;
    break;
    case KEY_PARA_DOWN:
      if (m_curs_x >= linelen && m_curs_y < m_text.GetSize()-1)
      {
        s = m_text.Get(++m_curs_y);
        linelen = s ? WDL_utf8_get_charlen(s->Get()) : 0;
      }
      m_curs_x = linelen;
    break;
    case KEY_DOC_START: m_curs_x = m_curs_y = 0; break;
    case KEY_DOC_END:
      m_curs_y = wdl_max(m_text.GetSize()-1,0);
      s = m_text.Get(m_curs_y);
      m_curs_x = s ? WDL_utf8_get_charlen(s->Get()) : 0;
    break;
  }

  m_want_x=-1;
  if (m_selecting) { setCursor(); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
  setCursor();
}

void WDL_CursesEditor::onDeleteCommand(int c)
{
  const bool back = c == KEY_DEL_WORD_LEFT || c == KEY_DEL_LINE_START;

  if (m_selecting && m_select_x1 == m_select_x2 && m_select_y1 == m_select_y2) m_selecting=0; // empty selection

  if (!m_selecting)
  {
    const WDL_FastString *s = m_text.Get(m_curs_y);
    if (!s) return;
    const int linelen = WDL_utf8_get_charlen(s->Get());
    if (m_curs_x > linelen) m_curs_x = linelen;

    // at the edge of the line: join with the previous/next line
    if (back && m_curs_x == 0)
    {
      if (m_curs_y > 0) WDL_CursesEditor::onChar(KEY_BACKSPACE);
      return;
    }

    const int old_x = m_curs_x;
    m_select_x1 = m_curs_x;
    m_select_y1 = m_select_y2 = m_curs_y;
    if (!back && m_curs_x == linelen)
    {
      const WDL_FastString *nl = m_text.Get(m_curs_y+1);
      if (!nl) return;

      // remove indentation of the next line, except for one space (same as KEY_DC)
      const char *p = nl->Get();
      int i = 0;
      while ((p[i] == ' ' || p[i] == '\t') && (p[i+1] == ' ' || p[i+1] == '\t')) i++;
      m_select_x2 = i;
      m_select_y2++;
    }
    else
    {
      if (c == KEY_DEL_LINE_START) m_curs_x = 0;
      else if (c == KEY_DEL_LINE_END) m_curs_x = linelen;
      else moveCursorWord(back ? -1 : 1);
      m_select_x2 = m_curs_x;
      m_curs_x = old_x; // so that undo restores the cursor position
    }
    m_selecting = 1;
  }

  preSaveUndoState();
  removeSelect();
  m_want_x=-1;
  draw();
  saveUndoState();
  setCursor();
}

bool WDL_CursesEditor::getSelectedLines(int *first, int *last)
{
  int y1 = m_curs_y, y2 = m_curs_y;
  if (m_selecting)
  {
    int minx,maxx;
    getselectregion(minx,y1,maxx,y2);
    if (y2 > y1 && maxx <= 0) y2--; // selection ends before the first character of the last line
  }
  if (y1 < 0) y1 = 0;
  if (y2 >= m_text.GetSize()) y2 = m_text.GetSize()-1;
  *first = y1;
  *last = y2;
  return y1 <= y2;
}

void WDL_CursesEditor::deleteLines()
{
  int y1,y2;
  if (!getSelectedLines(&y1,&y2)) return;

  preSaveUndoState();
  for (int y = y2; y >= y1; y --) m_text.Delete(y,true);
  if (!m_text.GetSize()) m_text.Add(new WDL_FastString);

  m_selecting=0;
  m_curs_y = wdl_min(y1,m_text.GetSize()-1);
  const WDL_FastString *s = m_text.Get(m_curs_y);
  const int linelen = s ? WDL_utf8_get_charlen(s->Get()) : 0;
  if (m_curs_x > linelen) m_curs_x = linelen;
  draw();
  saveUndoState();
  setCursor();
}

void WDL_CursesEditor::moveLines(int dir)
{
  int y1,y2;
  if (!getSelectedLines(&y1,&y2)) return;
  if (dir < 0 ? y1 < 1 : y2 >= m_text.GetSize()-1) return;

  preSaveUndoState();

  // move the adjacent line to the other side
  const int src = dir < 0 ? y1-1 : y2+1;
  WDL_FastString *s = m_text.Get(src);
  m_text.Delete(src);
  m_text.Insert(dir < 0 ? y2 : y1,s);

  m_curs_y += dir;
  if (m_selecting)
  {
    m_select_y1 += dir;
    m_select_y2 += dir;
  }

  // a selection ending at the start of the line after the moved lines can end up past the last line
  const int lasty = m_text.GetSize()-1;
  s = m_text.Get(lasty);
  const int lastlen = s ? WDL_utf8_get_charlen(s->Get()) : 0;
  if (m_curs_y > lasty) { m_curs_y = lasty; m_curs_x = lastlen; }
  if (m_curs_y < 0) m_curs_y = 0;
  if (m_selecting)
  {
    if (m_select_y1 > lasty) { m_select_y1 = lasty; m_select_x1 = lastlen; }
    if (m_select_y2 > lasty) { m_select_y2 = lasty; m_select_x2 = lastlen; }
  }

  draw();
  saveUndoState();
  setCursor();
}

void WDL_CursesEditor::navUpdate()
{
  if (m_ui_state == UI_STATE_SEARCH) return; // only add where the search ended up

#ifdef WDL_IS_FAKE_CURSES
  // wait for mouse selection to finish
  if (CURSES_INSTANCE && CURSES_INSTANCE->m_hwnd && GetCapture() == CURSES_INSTANCE->m_hwnd) return;
#endif

  if (m_nav_cnt > 0)
  {
    navPos *cur = m_nav + m_nav_pos;
    if (cur->x == m_curs_x && cur->y == m_curs_y) return;

    const bool jumped = abs(m_curs_y - cur->y) > 1;
    if (!jumped && abs(m_curs_y - cur->start_y) < NAV_LINE_DIST)
    {
      cur->x = m_curs_x;
      cur->y = m_curs_y;
      if (m_curs_y == cur->start_y) cur->start_x = m_curs_x;
      return;
    }

    if (!jumped)
    {
      // gradually moved away, go back to where that started
      cur->x = cur->start_x;
      cur->y = cur->start_y;
    }

    m_nav_cnt = m_nav_pos+1;
    if (m_nav_cnt >= NAV_MAX)
    {
      m_nav_cnt = NAV_MAX-1;
      memmove(m_nav,m_nav+1,m_nav_cnt*sizeof(m_nav[0]));
    }
  }

  m_nav_pos = m_nav_cnt++;
  navPos *p = m_nav + m_nav_pos;
  p->x = p->start_x = m_curs_x;
  p->y = p->start_y = m_curs_y;
}

static void adjustNavLine(int *y, int curs_y, int delta)
{
  // after inserting lines the cursor is at the end of them, after removing lines it is where they were
  if (delta > 0)
  {
    if (*y > curs_y - delta) *y += delta;
  }
  else if (*y > curs_y) *y = wdl_max(*y + delta, curs_y);
}

void WDL_CursesEditor::navLinesChanged()
{
  const int delta = m_text.GetSize() - m_nav_numlines;
  m_nav_numlines = m_text.GetSize();
  if (delta) for (int i = 0; i < m_nav_cnt; i ++)
  {
    adjustNavLine(&m_nav[i].y,m_curs_y,delta);
    adjustNavLine(&m_nav[i].start_y,m_curs_y,delta);
  }
}

void WDL_CursesEditor::navigate(int dir)
{
  navUpdate();

  const int pos = m_nav_pos + dir;
  if (pos < 0 || pos >= m_nav_cnt)
  {
    draw_message(dir < 0 ? "No previous cursor position" : "No next cursor position");
    return;
  }

  m_nav_pos = pos;
  navPos *p = m_nav + pos;
  m_curs_y = wdl_clamp(p->y,0,wdl_max(m_text.GetSize()-1,0));
  const WDL_FastString *s = m_text.Get(m_curs_y);
  m_curs_x = wdl_clamp(p->x,0,s ? WDL_utf8_get_charlen(s->Get()) : 0);
  p->x = p->start_x = m_curs_x;
  p->y = p->start_y = m_curs_y;

  m_selecting=0;
  m_want_x=-1;
  draw();

  int paney[2], paneh[2];
  GetPaneDims(paney, paneh);
  const int y = m_curs_y-m_paneoffs_y[m_curpane];
  setCursor(0,y >= 0 && y < paneh[m_curpane] ? -1.0 : 0.5);
}

void WDL_CursesEditor::getLinesFromClipboard(WDL_FastString &buf, WDL_PtrList<const char> &lines)
{
#ifdef WDL_IS_FAKE_CURSES
  if (CURSES_INSTANCE)
  {
    HANDLE h;
    OpenClipboard(CURSES_INSTANCE->m_hwnd);
#ifdef CF_UNICODETEXT
    h=GetClipboardData(CF_UNICODETEXT);
    if (h)
    {
      wchar_t *t=(wchar_t *)GlobalLock(h);
      int s=(int)(GlobalSize(h)/2);
      while (s-- > 0)
      {
        char b[32];
        if (!*t) break;
        int ch = *t++;
        if (ch >= 0xD800 && ch <= 0xD800 + 0x3FF && s>0 && *t >= 0xDC00 && *t <= 0xDC00 + 0x3FF)
        {
          ch = 0x10000 + ((ch-0xD800)<<10) + (*t++ - 0xDC00);
          s--;
        }
        WDL_MakeUTFChar(b,ch,sizeof(b));
        buf.Append(b);
      }

      GlobalUnlock(t);
    }

#endif
    if (!buf.GetLength())
    {
      h=GetClipboardData(CF_TEXT);
      if (h)
      {
        char *t=(char *)GlobalLock(h);
        int s=(int)(GlobalSize(h));
        buf.Set(t,s);
        GlobalUnlock(t);
      }
    }
    CloseClipboard();
  }
  else
#endif
  {
    buf.Set(s_fake_clipboard.Get());
  }

  if (buf.Get() && buf.Get()[0])
  {
    ReplaceTabs(&buf,m_indent_size);

    char *src=(char*)buf.Get();
    while (*src)
    {
      char *seek=src;
      while (*seek && *seek != '\r' && *seek != '\n') seek++;
      char hadclr=*seek;
      if (*seek) *seek++=0;
      lines.Add(src);

      if (hadclr == '\r' && *seek == '\n') seek++;

      if (hadclr && !*seek)
      {
        lines.Add("");
      }
      src=seek;
    }
  }
}

void WDL_CursesEditor::run_line_editor(int c, WDL_FastString *fs)
{
  char tmp[512];
  switch (c)
  {
    case -1: break;
    case 0:
      m_line_editor_edited=false;
      draw_top_line();
    break;
    case 27:
      m_ui_state=UI_STATE_NORMAL;
      draw();
      setCursor();
    return;
    case '\r': case '\n':
      m_ui_state=UI_STATE_NORMAL;
    return;
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_END:
    case KEY_LINE_END:
      m_line_editor_edited=true; // deselect, to add to the existing text
    break;
    case 'A'-'A'+1:
      m_line_editor_edited=false;
    break;
    case KEY_BACKSPACE:
      if (!fs->GetLength()) return;

      if (!m_line_editor_edited)
      {
        fs->Set("");
        m_line_editor_edited=true;
      }
      else
      {
        const char *p = fs->Get();
        for (int x = 0;;)
        {
          int sz=wdl_utf8_parsechar(p+x,NULL);
          if (!p[x+sz])
          {
            fs->SetLen(x);
            m_line_editor_edited=true;
            break;
          }
          x+=sz;
        }
      }
    break;
    case KEY_DEL_WORD_LEFT:
    case KEY_DEL_LINE_START:
      if (!fs->GetLength()) return;
      {
        int x = 0;
        if (c == KEY_DEL_WORD_LEFT && m_line_editor_edited)
        {
          const char *p = fs->Get();
          x = fs->GetLength();
          while (x > 0 && !isWordByte(p[x-1])) x--;
          while (x > 0 && isWordByte(p[x-1])) x--;
        }
        fs->SetLen(x);
        m_line_editor_edited=true;
      }
    break;
    case KEY_IC:
      if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN) return;
      WDL_FALLTHROUGH;
    case 'V'-'A'+1:
      {
        WDL_PtrList<const char> lines;
        WDL_FastString buf;
        getLinesFromClipboard(buf,lines);
        if (!lines.Get(0)) return;
        if (!m_line_editor_edited)
        {
          fs->Set("");
          m_line_editor_edited=true;
        }
        fs->Append(lines.Get(0));
      }
    break;
    case KEY_UP:
      if (m_ui_state == UI_STATE_REPLACE || m_ui_state == UI_STATE_SEARCH)
      {
        if (--s_search_mode<0) s_search_mode=5;
      }
    break;
    case KEY_DOWN:
      if (m_ui_state == UI_STATE_REPLACE || m_ui_state == UI_STATE_SEARCH)
      {
        if (++s_search_mode>5) s_search_mode=0;
      }
    break;
    default:
      if (!VALIDATE_TEXT_CHAR(c) || c < 32) return;

      if (!m_line_editor_edited) fs->Set("");
      m_line_editor_edited=true;
      WDL_MakeUTFChar(tmp,c,sizeof(tmp));
      fs->Append(tmp);
    break;
  }

  drawLineEditor();
}

void WDL_CursesEditor::drawLineEditor()
{
  char prompt[256], count[64], elbuf[50];
  const char *help = "";
  const WDL_FastString *fs = &m_search_string;
  count[0]=0;
  switch (m_ui_state)
  {
    case UI_STATE_REPLACE:
      snprintf(prompt,sizeof(prompt),"Replace all '%s'%s with: ",ellipsify(m_search_string.Get(),elbuf,sizeof(elbuf)),searchmode_desc(s_search_mode));
      help = "Enter:replace all Up/Down:mode ESC:cancel";
      fs = &m_replace_string;
    break;
    case UI_STATE_SEARCH:
      snprintf(prompt,sizeof(prompt),"Find%s: ",searchmode_desc(s_search_mode));
      help = "(Shift+)Enter:(prev)next Up/Down:mode " CONTROL_KEY_NAME "+R:replace ESC:close";
    break;
    case UI_STATE_GOTO_LINE:
      lstrcpyn_safe(prompt,"Go to line (ESC:cancel): ",sizeof(prompt));
      fs = &s_goto_line_buf;
    break;
    default:
    return;
  }

  const int cnt = m_matches.GetSize();
  if (m_ui_state != UI_STATE_GOTO_LINE && m_search_string.GetLength())
  {
    if (!cnt) lstrcpyn_safe(count,"No results",sizeof(count));
    else if (m_ui_state == UI_STATE_REPLACE) snprintf(count,sizeof(count),"%d match%s",cnt,cnt==1?"":"es");
    else if (m_match_idx >= 0) snprintf(count,sizeof(count),"%d of %d",m_match_idx+1,cnt);
    else snprintf(count,sizeof(count),"? of %d",cnt);
  }

  const int line = LINES-1, w = COLS;
  const int prompt_len = WDL_utf8_get_charlen(prompt), text_len = WDL_utf8_get_charlen(fs->Get());
  const int count_len = (int)strlen(count), help_len = (int)strlen(help);

  attrset(COLOR_MESSAGE);
  bkgdset(COLOR_MESSAGE);
  move(line,0);
  clrtoeol();

  // right side, whatever there's room for
  int right = w-1;
  if (help_len && prompt_len + text_len + count_len + help_len + 6 <= right)
  {
    right -= help_len;
    mvaddstr(line,right,help);
    right -= 2;
  }
  if (count_len && prompt_len + count_len + 10 <= right)
  {
    right -= count_len;
    if (!cnt) attrset(SYNTAX_ERROR);
    mvaddstr(line,right,count);
    attrset(COLOR_MESSAGE);
    right -= 2;
  }

  mvaddstr(line,0,prompt);

  // if the text is too long, show the end of it
  const int maxlen = wdl_max(right-prompt_len,1);
  const char *text = fs->Get();
  if (text_len > maxlen) text += WDL_utf8_charpos_to_bytepos(text,text_len-maxlen);
  if (!m_line_editor_edited) attrset(COLOR_BOTTOMLINE); // selected, typing replaces it
  addstr(text);

  attrset(0);
  bkgdset(0);
}

int WDL_CursesEditor::onChar(int c)
{
  switch (m_ui_state)
  {
    case UI_STATE_MESSAGE:
      m_ui_state=UI_STATE_NORMAL;
      draw();
      setCursor();
    break;
    case UI_STATE_SAVE_ON_CLOSE:
      if (c>=0 && (isalnum_safe(c) || isprint_safe(c) || c==27))
      {
        if (c == 27)
        {
          m_ui_state=UI_STATE_NORMAL;
          draw();
          draw_message("Cancelled close of file.");
          setCursor();
          return 0;
        }
        if (toupper_safe(c) == 'N' || toupper_safe(c) == 'Y')
        {
          if (toupper_safe(c) == 'Y')
          {
            if(updateFile())
            {
              m_ui_state=UI_STATE_NORMAL;
              draw();
              draw_message("Error writing file, changes not saved!");
              setCursor();
              return 0;
            }
          }
          CloseCurrentTab();

          delete this;
          // this no longer valid, return 1 to avoid future calls in onChar()

          return 1;
        }
      }
    return 0;
    case UI_STATE_SAVE_AS_NEW:
      if (c>=0 && (isalnum_safe(c) || isprint_safe(c) || c==27 || c == '\r' || c=='\n'))
      {
        m_ui_state=UI_STATE_NORMAL;
        if (toupper_safe(c) == 'N' || c == 27)
        {
          draw();
          draw_message("Cancelled create new file.");
          setCursor();
          return 0;
        }

        AddTab(m_newfn.Get());
      }
    return 0;
    case UI_STATE_SEARCH:
    case UI_STATE_REPLACE:
      {
        if (c == KEY_F3 || c == 1+'G'-'A' || (m_ui_state == UI_STATE_SEARCH && (c == '\r' || c == '\n')))
        {
          if (m_search_string.GetLength()) runSearch(SHIFT_KEY_DOWN != 0, false);
          return 0;
        }

        const int old_mode = s_search_mode;
        WDL_FastString old_search(m_search_string.Get());

        if (c == 1+'F'-'A')
        {
          m_ui_state = UI_STATE_SEARCH;
          c = 0;
        }
        else if (c == 1+'R'-'A')
        {
          if (!m_search_string.GetLength()) return 0;
          c = m_ui_state == UI_STATE_REPLACE ? 27 : 0;
          m_ui_state = UI_STATE_REPLACE;
        }
        else if (c == KEY_FIND_TOGGLE_CASE)
        {
          s_search_mode ^= 1;
          c = -1;
        }
        else if (c == KEY_FIND_TOGGLE_WORD)
        {
          s_search_mode = s_search_mode >= 4 ? ((s_search_mode&1)|2) : (s_search_mode^2);
          c = -1;
        }

        const bool is_replace = m_ui_state == UI_STATE_REPLACE;
        run_line_editor(c,is_replace ? &m_replace_string : &m_search_string);
        if (c == '\r' || c == '\n') runSearch(false, is_replace);
        else if (s_search_mode != old_mode || strcmp(old_search.Get(),m_search_string.Get())) onSearchChanged();
      }
    return 0;
    case UI_STATE_GOTO_LINE:
      if (c == 1+'J'-'A') c=27;
      run_line_editor(c,&s_goto_line_buf);
      if (c == '\r' || c == '\n')
      {
        const char *p = s_goto_line_buf.Get();
        while (*p == ' ' || *p == '\t') p++;
        int rel = 0;
        if (*p == '+') rel=1;
        else if (*p == '-') rel=-1;
        if (rel) p++;
        while (*p == ' ' || *p == '\t') p++;
        int a = atoi(p);
        if (a > 0)
        {
          if (rel) a = m_curs_y + a*rel;
          else a--;

          m_curs_y = wdl_clamp(a,0,m_text.GetSize());
          WDL_FastString *fs = m_text.Get(m_curs_y);
          m_curs_x = fs ? WDL_utf8_get_charlen(fs->Get()) : 0;
          m_selecting=0;
          draw();
          setCursor(0,-1.0);
        }
        else
        {
          draw();
          setCursor();
        }
      }
    return 0;
    case UI_STATE_NORMAL:
    break;
  }

  // UI_STATE_NORMAL
  WDL_ASSERT(m_ui_state == UI_STATE_NORMAL /* unhandled state? */);

  if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN && c =='W'-'A'+1)
  {
    if (GetTab(0) == this) return 0; // first in list = do nothing

    if (IsDirty())
    {
      m_ui_state=UI_STATE_SAVE_ON_CLOSE;
      attrset(COLOR_MESSAGE);
      bkgdset(COLOR_MESSAGE);
      mvaddstr(LINES-1,0,"Save file before closing (y/N)? ");
      clrtoeol();
      attrset(0);
      bkgdset(0);
    }
    else
    {
      CloseCurrentTab();

      delete this;
      // context no longer valid!
      return 1;
    }
    return 0;
  }
  if ((c==27 || c==29 || (c >= KEY_F1 && c<=KEY_F10)) && CTRL_KEY_DOWN)
  {
    int idx=c-KEY_F1;
    bool rel=true;
    if (c==27) idx=-1;
    else if (c==29) idx=1;
    else rel=false;
    SwitchTab(idx,rel);
    return 1;
  }
  if (c == KEY_NEXT_TAB || c == KEY_PREV_TAB)
  {
    const int cnt = GetTabCount();
    int idx = 0;
    while (idx < cnt && GetTab(idx) != this) idx++;
    if (cnt < 2 || idx >= cnt) return 0;
    SwitchTab((idx + (c == KEY_NEXT_TAB ? 1 : cnt-1)) % cnt,false);
    return 1;
  }

  if (c >= KEY_WORD_LEFT && c <= KEY_DOC_END)
  {
    onMoveCommand(c);
    return 0;
  }
  if (c >= KEY_DEL_WORD_LEFT && c <= KEY_DEL_LINE_END)
  {
    onDeleteCommand(c);
    return 0;
  }
  switch (c)
  {
    case KEY_DELETE_LINES: deleteLines(); return 0;
    case KEY_MOVE_LINES_UP: moveLines(-1); return 0;
    case KEY_MOVE_LINES_DOWN: moveLines(1); return 0;
    case KEY_NAV_BACK: navigate(-1); return 0;
    case KEY_NAV_FORWARD: navigate(1); return 0;
  }

  if (c==KEY_DOWN || c==KEY_UP || c==KEY_PPAGE||c==KEY_NPAGE || c==KEY_RIGHT||c==KEY_LEFT||c==KEY_HOME||c==KEY_END)
  {
    if (SHIFT_KEY_DOWN)
    {
      if (!m_selecting)
      {
        m_select_x2=m_select_x1=m_curs_x; m_select_y2=m_select_y1=m_curs_y;
        m_selecting=1;
      }
    }
    else if (m_selecting)
    {
      m_selecting=0;
      if (c == KEY_LEFT || c == KEY_RIGHT || c == KEY_UP || c == KEY_DOWN)
      {
        int miny,maxy,minx,maxx;
        getselectregion(minx,miny,maxx,maxy);
        if ((m_curs_y > miny || (m_curs_y == miny && m_curs_x >= minx)) &&
            (m_curs_y < maxy || (m_curs_y == maxy && m_curs_x <= maxx)))
        {
          m_curs_x = c == KEY_LEFT || c == KEY_UP ? minx : maxx;
          m_curs_y = c == KEY_LEFT || c == KEY_UP ? miny : maxy;
          draw();
          setCursor();
          return 0;
        }
      }
      draw();
    }
  }

  switch(c)
  {
    case 'O'-'A'+1:
      if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
      {
        if (m_pane_div <= 0.0 || m_pane_div >= 1.0)
        {
          onChar('P'-'A'+1);
        }
        if (m_pane_div > 0.0 && m_pane_div < 1.0) 
        {
          m_curpane=!m_curpane;
          draw();
          draw_status_state();
          int paney[2], paneh[2];
          GetPaneDims(paney, paneh);
          if (m_curs_y-m_paneoffs_y[m_curpane] < 0) m_curs_y=m_paneoffs_y[m_curpane];
          else if (m_curs_y-m_paneoffs_y[m_curpane] >= paneh[m_curpane]) m_curs_y=paneh[m_curpane]+m_paneoffs_y[m_curpane]-1;
          setCursor();
        }
      }
    break;
    case 'P'-'A'+1:
      if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
      {
        if (m_pane_div <= 0.0 || m_pane_div >= 1.0) 
        {
          m_pane_div=0.5;
          m_paneoffs_y[1]=m_paneoffs_y[0];
        }
        else 
        {
          m_pane_div=1.0;
          if (m_curpane) m_paneoffs_y[0]=m_paneoffs_y[1];
          m_curpane=0;
        }
        draw();
        draw_status_state();

        int paney[2], paneh[2];
        GetPaneDims(paney, paneh);
        setCursor();
      }
    break;
    
    case 407:
    case 'Z'-'A'+1:
      if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
      {
        if (m_undoStack_pos > 0)
        {
           m_undoStack_pos--;
           loadUndoState(m_undoStack.Get(m_undoStack_pos),1);
           draw();
           setCursor();
           char buf[512];
           snprintf(buf,sizeof(buf),"Undid action - %d items in undo buffer",m_undoStack_pos);
           draw_message(buf);
        }
        else 
        {
          draw_message("Can't Undo");
        }   
        break;
      }
    // fall through
    case 'Y'-'A'+1:
      if ((c == 'Z'-'A'+1 || !SHIFT_KEY_DOWN) && !ALT_KEY_DOWN)
      {
        if (m_undoStack_pos < m_undoStack.GetSize()-1)
        {
          m_undoStack_pos++;
          loadUndoState(m_undoStack.Get(m_undoStack_pos),0);
          draw();
          setCursor();
          char buf[512];
          snprintf(buf,sizeof(buf),"Redid action - %d items in redo buffer",m_undoStack.GetSize()-m_undoStack_pos-1);
          draw_message(buf);
        }
        else 
        {
          draw_message("Can't Redo");  
        }
      }
    break;
    case KEY_IC:
      if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
      {
        s_overwrite=!s_overwrite;
        setCursor();
        break;
      }
      // fall through
    case 'V'-'A'+1:
      if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
      {
        // generate a m_clipboard using win32 clipboard data
        WDL_PtrList<const char> lines;
        WDL_FastString buf;
        getLinesFromClipboard(buf,lines);

        if (lines.GetSize())
        {
          removeSelect();
          // insert lines at m_curs_y,m_curs_x
          if (m_curs_y > m_text.GetSize()) m_curs_y=m_text.GetSize();
          if (m_curs_y < 0) m_curs_y=0;

          preSaveUndoState();

          do_paste_lines(lines);
          draw();
          setCursor();
          draw_message("Pasted");
          saveUndoState();
        }
        else 
        {
          setCursor();
          draw_message("Clipboard empty");
        }
      }
  break;

  case KEY_DC:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
    {
      WDL_FastString *s;
      if (m_selecting)
      {
        preSaveUndoState();
        removeSelect();
        draw();
        saveUndoState();
        setCursor();
      }
      else if ((s=m_text.Get(m_curs_y)))
      {
        const int xbyte = WDL_utf8_charpos_to_bytepos(s->Get(),m_curs_x);
        if (xbyte < s->GetLength())
        {
          preSaveUndoState();

          const int xbytesz=WDL_utf8_charpos_to_bytepos(s->Get()+xbyte,1);
          bool hadCom = LineCanAffectOtherLines(s->Get(),xbyte,xbytesz); 
          s->DeleteSub(xbyte,xbytesz);
          if (!hadCom) hadCom = LineCanAffectOtherLines(s->Get(),xbyte,0);
          draw(hadCom ? -1 : m_curs_y);
          saveUndoState();
          setCursor();
        }
        else // append next line to us
        {
          if (m_curs_y < m_text.GetSize()-1)
          {
            preSaveUndoState();

            WDL_FastString *nl=m_text.Get(m_curs_y+1);
            if (nl)
            {
              const char *p = nl->Get();
              while ((*p == ' ' || *p == '\t') && (p[1] == ' ' || p[1] == '\t')) p++;
              s->Append(p);
            }
            m_text.Delete(m_curs_y+1,true);

            draw();
            saveUndoState();
            setCursor();
          }
        }
      }
      break;
    }
    WDL_FALLTHROUGH;
  case 'C'-'A'+1:
  case 'X'-'A'+1:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN && m_selecting)
    {
      if (c!= 'C'-'A'+1) m_selecting=0;
      int miny,maxy,minx,maxx;
      int x;
      getselectregion(minx,miny,maxx,maxy);
      const char *status="";
      char statusbuf[512];

      if (minx != maxx|| miny != maxy) 
      {
        s_fake_clipboard.Set("");

        int lht=0,fht=0;
        if (c != 'C'-'A'+1) preSaveUndoState();

        for (x = miny; x <= maxy; x ++)
        {
          WDL_FastString *s=m_text.Get(x);
          if (s) 
          {
            const char *str=s->Get();
            int sx=x == miny ? WDL_utf8_charpos_to_bytepos(s->Get(),minx) : 0;
            const int ex=x == maxy ? WDL_utf8_charpos_to_bytepos(s->Get(),maxx) : s->GetLength();
      
            if (x != miny) s_fake_clipboard.Append("\r\n");

            const int oldlen = s_fake_clipboard.GetLength();
            if (x == miny && maxy > miny && sx > 0)
            {
              // first line of multi-line copy, not starting at first byte of line
              int icnt = 0;
              while (str[icnt] == ' ') icnt++;

              for (int nl = x+1; icnt > 0 && nl <= maxy; nl ++)
              {
                WDL_FastString *cs = m_text.Get(nl);
                if (cs)
                {
                  int c = 0;
                  while (c < icnt && cs->Get()[c] == ' ') c++;
                  if (c < icnt && cs->Get()[c])
                  {
                    if (nl == maxy && c >= WDL_utf8_charpos_to_bytepos(cs->Get(),maxx)) break; // last line, ignore if whitespace exceeds what we're copying anyway
                    icnt = 0;
                  }
                }
              }

              // if all later copied lines do not have non-whitespace in the first line's indentation
              if (icnt > 0)
              {
                // then we'll copy that line's indentation
                s_fake_clipboard.Append(str,icnt);
                // and skip any whitespace in our selection
                while (str[sx] == ' ') sx++;
              }
            }

            if (ex>sx) s_fake_clipboard.Append(str+sx,ex-sx);

            if (m_write_leading_tabs>0 && sx==0 && oldlen < s_fake_clipboard.GetLength())
            {
              const char *p = s_fake_clipboard.Get() + oldlen;
              int nt=0;
              const char *sp = countLeadingTabs(p,&nt,m_write_leading_tabs);
              if (nt && sp > p)
              {
                s_fake_clipboard.DeleteSub(oldlen,(int)(sp-p));
                while (nt>0) 
                {
                  int c = nt;
                  if (c > 8) c=8;
                  nt -= c;
                  s_fake_clipboard.Insert("\t\t\t\t\t\t\t\t",oldlen,c);
                }
              }
            }

            if (c != 'C'-'A'+1)
            {
              if (sx == 0 && ex == s->GetLength()) // remove entire line
              {
                m_text.Delete(x,true);
                if (x==miny) miny--;
                x--;
                maxy--;
              }
              else { if (x==miny) fht=1; if (x == maxy) lht=1; s->DeleteSub(sx,ex-sx); }
            }
          }
        }
        if (fht && lht && miny+1 == maxy)
        {
          m_text.Get(miny)->Append(m_text.Get(maxy)->Get());
          m_text.Delete(maxy,true);
        }
        if (c != 'C'-'A'+1)
        {
          m_curs_y=miny;
          if (m_curs_y < 0) m_curs_y=0;
          m_curs_x=minx;
          saveUndoState();
          snprintf(statusbuf,sizeof(statusbuf),"Cut %d bytes",s_fake_clipboard.GetLength());
        }
        else
          snprintf(statusbuf,sizeof(statusbuf),"Copied %d bytes",s_fake_clipboard.GetLength());

#ifdef WDL_IS_FAKE_CURSES
        if (CURSES_INSTANCE)
        {
#ifdef CF_UNICODETEXT
          WCHAR tmpbuf[256];
          WCHAR *p = WDL_utf8_to_utf16((const char *)s_fake_clipboard.Get(),tmpbuf,sizeof(tmpbuf),1);
          if (WDL_NORMALLY(p))
          {
            const int l=(wcslen(p)+1)*sizeof(WCHAR);
            HANDLE h=GlobalAlloc(GMEM_MOVEABLE,l);
            WCHAR *t=(WCHAR *)GlobalLock(h);
            if (t)
            {
              memcpy(t,p,l);
              GlobalUnlock(h);
            }
            OpenClipboard(CURSES_INSTANCE->m_hwnd);
            EmptyClipboard();
            SetClipboardData(CF_UNICODETEXT,h);
            if (p != tmpbuf) free(p);
          }
#else
          int l=s_fake_clipboard.GetLength()+1;
          HANDLE h=GlobalAlloc(GMEM_MOVEABLE,l);
          void *t=GlobalLock(h);
          if (t)
          {
            memcpy(t,s_fake_clipboard.Get(),l);
            GlobalUnlock(h);
          }
          OpenClipboard(CURSES_INSTANCE->m_hwnd);
          EmptyClipboard();
          SetClipboardData(CF_TEXT,h);
#endif
          CloseClipboard();
        }
#endif

        status=statusbuf;
      }
      else status="No selection";

      draw();
      setCursor();
      draw_message(status);
    }
  break;
  case 'D'-'A'+1:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
    {
      if (m_selecting)
      {
        int miny,maxy,minx,maxx;
        getselectregion(minx,miny,maxx,maxy);

        if (minx != maxx|| miny != maxy) 
        {
          WDL_FastString dup;

          int x;
          for (x = miny; x <= maxy; x ++)
          {
            WDL_FastString *s=m_text.Get(x);
            if (s) 
            {
              const char *str=s->Get();
              const int sx=x == miny ? WDL_utf8_charpos_to_bytepos(str,minx) : 0;
              const int ex=x == maxy ? WDL_utf8_charpos_to_bytepos(str,maxx) : s->GetLength();
              if (dup.GetLength()) dup.Append("\n");
              dup.Append(ex-sx?str+sx:"",ex-sx);
            }
          }

          if (dup.GetLength())
          {
            preSaveUndoState();
            WDL_PtrList<const char> lines;
            char *p = (char *)dup.Get();
            for (;;)
            {
              const char *basep = p;
              while (*p && *p != '\n') p++;
              lines.Add(basep);
              if (!*p) break;
              *p++=0;
            }
            m_curs_x=maxx;
            m_curs_y=maxy;
            do_paste_lines(lines);
            m_curs_x=maxx;
            m_curs_y=maxy;

            draw();
            setCursor();
            draw_message("Duplicated selection");
            saveUndoState();
          }
        }
      }
      else if (m_text.Get(m_curs_y))
      {
        preSaveUndoState();
        m_text.Insert(m_curs_y, new WDL_FastString(m_text.Get(m_curs_y)));
        draw();
        setCursor();
        draw_message("Duplicated line");
        saveUndoState();
      }
    }
  break;

  case 'A'-'A'+1:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
    {
      m_selecting=1;
      m_select_x1=0;
      m_select_y1=0;
      m_select_y2=m_text.GetSize()-1;
      m_select_x2=0;
      if (m_text.Get(m_select_y2))
        m_select_x2=m_text.Get(m_select_y2)->GetLength();
      draw();
      setCursor();
    }
  break;
  case 27:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN && m_selecting)
    {
      m_selecting=0;
      draw();
      setCursor();
      break;
    }
  break;
  case KEY_F3:
  case 'G'-'A'+1:
    if (!ALT_KEY_DOWN && m_search_string.GetLength())
    {
      runSearch(SHIFT_KEY_DOWN != 0, false);
      return 0;
    }
  WDL_FALLTHROUGH; // fall through
  case 'R'-'A'+1:
  case 'F'-'A'+1:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
    {
      if (m_selecting && m_select_y1==m_select_y2)
      {
        WDL_FastString* s=m_text.Get(m_select_y1);
        if (s)
        {
          const char* p=s->Get();
          int xlo=wdl_min(m_select_x1, m_select_x2);
          int xhi=wdl_max(m_select_x1, m_select_x2);
          xlo = WDL_utf8_charpos_to_bytepos(p,xlo);
          xhi = WDL_utf8_charpos_to_bytepos(p,xhi);
          if (xhi > xlo)
          {
            m_search_string.Set(p+xlo, xhi-xlo);
          }
        }
      }
      if (c == 'R'-'A'+1 && !m_search_string.GetLength())
      {
        draw_message("Use " CONTROL_KEY_NAME "+F first, or run " CONTROL_KEY_NAME "+R from Find prompt");
      }
      else
      {
        openSearch(c == 'R'-'A'+1 ? UI_STATE_REPLACE : UI_STATE_SEARCH);
      }
    }
  break;
  case KEY_DOWN:
    {
      if (CTRL_KEY_DOWN)
      {
        int paney[2], paneh[2];
        GetPaneDims(paney, paneh);
        int maxscroll=m_text.GetSize()-paneh[m_curpane]+4;
        if (m_paneoffs_y[m_curpane] < maxscroll-1)
        {
          m_paneoffs_y[m_curpane]++;
          if (m_curs_y < m_paneoffs_y[m_curpane]) m_curs_y=m_paneoffs_y[m_curpane];
          draw();
        }
      }
      else
      {
        m_curs_y++;
        if (m_curs_y>=m_text.GetSize()) m_curs_y=m_text.GetSize()-1;
        if (m_curs_y < 0) m_curs_y=0;
      }
      if (m_selecting) { setCursor(1); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
      setCursor(1);
    }
  break;
  case KEY_UP:
    {
      if (CTRL_KEY_DOWN)
      {
        if (m_paneoffs_y[m_curpane] > 0)
        {
          int paney[2], paneh[2];
          GetPaneDims(paney, paneh);
          m_paneoffs_y[m_curpane]--;
          if (m_curs_y >  m_paneoffs_y[m_curpane]+paneh[m_curpane]-1) m_curs_y = m_paneoffs_y[m_curpane]+paneh[m_curpane]-1;
          if (m_curs_y < 0) m_curs_y=0;
          draw();
        }
      }
      else
      {
        if(m_curs_y>0) m_curs_y--;
      }
      if (m_selecting) { setCursor(1); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
      setCursor(1);
    }
  break;
  case KEY_PPAGE:
    {
      if (m_curs_y > m_paneoffs_y[m_curpane])
      {
        m_curs_y=m_paneoffs_y[m_curpane];
        if (m_curs_y < 0) m_curs_y=0;
      }
      else 
      {
        int paney[2], paneh[2];
        GetPaneDims(paney, paneh);
        m_curs_y -= paneh[m_curpane];
        if (m_curs_y < 0) m_curs_y=0;
        m_paneoffs_y[m_curpane]=m_curs_y;
      }
      if (m_selecting) { setCursor(1); m_select_x2=m_curs_x; m_select_y2=m_curs_y; }
      draw();
      setCursor(1);
    }
  break; 
  case KEY_NPAGE:
    {
      int paney[2], paneh[2]; 
      GetPaneDims(paney, paneh);
      if (m_curs_y >= m_paneoffs_y[m_curpane]+paneh[m_curpane]-1) m_paneoffs_y[m_curpane]=m_curs_y-1;
      m_curs_y = m_paneoffs_y[m_curpane]+paneh[m_curpane]-1;
      if (m_curs_y >= m_text.GetSize()) m_curs_y=m_text.GetSize()-1;
      if (m_curs_y < 0) m_curs_y=0;
      if (m_selecting) { setCursor(1); m_select_x2=m_curs_x; m_select_y2=m_curs_y; }
      draw();
      setCursor(1);
    }
  break;
  case KEY_RIGHT:
    {
      if (1) // wrap across lines
      {
        WDL_FastString *s = m_text.Get(m_curs_y);
        if (s && m_curs_x >= WDL_utf8_get_charlen(s->Get()) && m_curs_y < m_text.GetSize()) { m_curs_y++; m_curs_x = -1; }
      }

      if(m_curs_x<0) 
      {
        m_curs_x=0;
      }
      else
      {
        if (CTRL_KEY_DOWN)
        {
          WDL_FastString *s = m_text.Get(m_curs_y);
          if (!s) break;
          int bytepos = WDL_utf8_charpos_to_bytepos(s->Get(),m_curs_x);

          if (bytepos >= s->GetLength()) break;
          int lastType = categorizeCharForWordNess(s->Get()[bytepos++]);
          while (bytepos < s->GetLength())
          {
            int thisType = categorizeCharForWordNess(s->Get()[bytepos]);
            if (thisType != lastType && thisType != 0) break;
            lastType=thisType;
            bytepos++;
          }
          m_curs_x = WDL_utf8_bytepos_to_charpos(s->Get(),bytepos);
        }
        else 
        {
          m_curs_x++;
        }
      }
      if (m_selecting) { setCursor(); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
      setCursor();
    }
  break;
  case KEY_LEFT:
    {
      bool doMove=true;
      if (1) // wrap across lines
      {
        WDL_FastString *s = m_text.Get(m_curs_y);
        if (s && m_curs_y>0 && m_curs_x == 0) 
        { 
          s = m_text.Get(--m_curs_y);
          if (s) 
          {
            m_curs_x = WDL_utf8_get_charlen(s->Get());
            doMove=false;
          }
        }
      }

      if(m_curs_x>0 && doMove) 
      {
        if (CTRL_KEY_DOWN)
        {
          WDL_FastString *s = m_text.Get(m_curs_y);
          if (!s) break;
          int bytepos = WDL_utf8_charpos_to_bytepos(s->Get(),m_curs_x);
          if (bytepos > s->GetLength()) bytepos = s->GetLength();
          bytepos--;

          int lastType = categorizeCharForWordNess(s->Get()[bytepos--]);
          while (bytepos >= 0)
          {
            int thisType = categorizeCharForWordNess(s->Get()[bytepos]);
            if (thisType != lastType && lastType != 0) break;
            lastType=thisType;
            bytepos--;
          }
          m_curs_x = WDL_utf8_bytepos_to_charpos(s->Get(),bytepos+1);
        }
        else 
        {
          m_curs_x--;
        }
      }
      if (m_selecting) { setCursor(); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
      setCursor();
    }
  break;
  case KEY_HOME:
    {
      const int old_x = m_curs_x;
      m_curs_x=0;
      if (!CTRL_KEY_DOWN)
      {
        const WDL_FastString *ln = m_text.Get(m_curs_y);
        if (ln)
        {
          int i = 0;
          while (ln->Get()[i] == ' ' || ln->Get()[i] == '\t') i++;
          if (ln->Get()[i] && i != old_x) m_curs_x = i;
        }
      }
      else m_curs_y=0;

      if (m_selecting) { setCursor(); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
      m_want_x=-1; // clear in case we're already at the start of the line
      setCursor();
    }
  break;
  case KEY_END:
    {
      if (CTRL_KEY_DOWN) m_curs_y=wdl_max(m_text.GetSize()-1,0);
      const WDL_FastString *ln = m_text.Get(m_curs_y);
      if (ln) m_curs_x=WDL_utf8_get_charlen(ln->Get());
      if (m_selecting) { setCursor(); m_select_x2=m_curs_x; m_select_y2=m_curs_y; draw(); }
      m_want_x=-1; // clear in case we're already at the end of the line
      setCursor();
    }
  break;
  case KEY_BACKSPACE: // backspace, baby
    if (m_selecting)
    {
      preSaveUndoState();
      removeSelect();
      draw();
      saveUndoState();
      setCursor();
    }
    else if (m_curs_x > 0)
    {
      WDL_FastString *tl=m_text.Get(m_curs_y);
      if (tl)
      {
        preSaveUndoState();

        int del_sz=1;
        if (m_indent_size > 0 && !(m_curs_x % m_indent_size))
        {
          const char *p = tl->Get();
          int i=0;
          while (i<m_curs_x && p[i]== ' ') i++;
          if (i == m_curs_x && m_curs_x>=m_indent_size)
          {
            del_sz=m_indent_size;
          }
        }

        const int xbyte = WDL_utf8_charpos_to_bytepos(tl->Get(),m_curs_x - del_sz);
        const int xbytesz=WDL_utf8_charpos_to_bytepos(tl->Get()+xbyte,del_sz);

        bool hadCom = LineCanAffectOtherLines(tl->Get(), xbyte,xbytesz);
        tl->DeleteSub(xbyte,xbytesz);
        m_curs_x-=del_sz;

        if (!hadCom) hadCom = LineCanAffectOtherLines(tl->Get(),xbyte,0);
        draw(hadCom?-1:m_curs_y);
        saveUndoState();
        setCursor();
      }
    }
    else // append current line to previous line
    {
      WDL_FastString *fl=m_text.Get(m_curs_y-1), *tl=m_text.Get(m_curs_y);
      if (!tl) 
      {
        m_curs_y--;
        if (fl) m_curs_x=WDL_utf8_get_charlen(fl->Get());
        draw();
        saveUndoState();
        setCursor();
      }
      else if (fl)
      {
        preSaveUndoState();
        m_curs_x=WDL_utf8_get_charlen(fl->Get());

        // if tl is all whitespace, don't bother appending to the previous line
        const char *p = tl->Get();
        while (*p == ' ' || *p == '\t') p++;
        if (*p) fl->Append(tl->Get());

        m_text.Delete(m_curs_y--,true);
        draw();
        saveUndoState();
        setCursor();
      }
    }
  break;
  case 'L'-'A'+1:
    draw();
    setCursor();
  break;
  case 'J'-'A'+1:
    if (!SHIFT_KEY_DOWN && !ALT_KEY_DOWN)
    {
      s_goto_line_buf.Set("");
      m_ui_state=UI_STATE_GOTO_LINE;
      run_line_editor(0,&s_goto_line_buf);
    }
  break;
  case '\r': //KEY_ENTER:
    //insert newline
    preSaveUndoState();

    if (m_selecting) { removeSelect(); draw(); setCursor(); }
    if (m_curs_y >= m_text.GetSize())
    {
      m_curs_y=m_text.GetSize();
      m_text.Add(new WDL_FastString);
    }
    if (s_overwrite)
    {
      WDL_FastString *s = m_text.Get(m_curs_y);
      int plen=0;
      const char *pb=NULL;
      if (s)
      {
        pb = s->Get();
        while (plen < m_curs_x && (pb[plen]== ' ' || pb[plen] == '\t')) plen++;
      }
      if (++m_curs_y >= m_text.GetSize())
      {
        m_curs_y = m_text.GetSize();
        WDL_FastString *ns=new WDL_FastString;
        if (plen>0) ns->Set(pb,plen);
        m_text.Insert(m_curs_y,ns);
      }
      s = m_text.Get(m_curs_y);
      if (s && plen > s->GetLength()) plen=s->GetLength();
      m_curs_x=s ? WDL_utf8_bytepos_to_charpos(s->Get(),plen) : plen;
    }
    else 
    {
      WDL_FastString *s = m_text.Get(m_curs_y);
      if (s)
      {
        int bytepos = WDL_utf8_charpos_to_bytepos(s->Get(),m_curs_x);
        if (CTRL_KEY_DOWN || bytepos > s->GetLength()) bytepos = s->GetLength();
        WDL_FastString *nl = new WDL_FastString();
        int plen=0;
        const char *pb = s->Get();
        while (pb[plen]== ' ' || pb[plen] == '\t') plen++;

        if (plen>0) nl->Set(pb,plen);

        const char *insert = pb+bytepos;
        while (*insert == ' ' || *insert == '\t') insert++;
        nl->Append(insert);
        m_text.Insert(++m_curs_y,nl);
        s->SetLen(bytepos);
        m_curs_x=WDL_utf8_bytepos_to_charpos(nl->Get(),plen);
      }
    }
    m_offs_x=0;

    draw();
    saveUndoState();
    setCursor();
  break;
  case '\t':
    if (m_selecting)
    {
      preSaveUndoState();

      bool isRev = !!(GetAsyncKeyState(VK_SHIFT)&0x8000);
      indentSelect(isRev?-m_indent_size:m_indent_size);
      // indent selection:
      draw();
      setCursor();
      saveUndoState();
      break;
    }
    else if (GetAsyncKeyState(VK_SHIFT)&0x8000)
    {
      if (m_curs_x > 0)
      {
        WDL_FastString *tl=m_text.Get(m_curs_y);
        if (tl)
        {
          int del_pos = m_curs_x, del_sz;

          for (del_sz = 0; del_sz < m_curs_x && tl->Get()[del_sz] == ' '; del_sz++);

          if (del_sz < m_curs_x && tl->Get()[WDL_utf8_charpos_to_bytepos(tl->Get(),m_curs_x - 1)] == ' ')
          {
            // spaces before cursor but not at start of line
            for (del_sz = 1;
                m_curs_x - del_sz - 1 >= 0 &&
                del_sz < wdl_max(m_indent_size,1) &&
                tl->Get()[WDL_utf8_charpos_to_bytepos(tl->Get(),m_curs_x - del_sz - 1)] == ' ';
                del_sz++);
          }
          else if (del_sz > 0)
          {
            // adjust leading indentation
            int rem = 1;
            if (m_indent_size > 0)
            {
              rem = del_sz % m_indent_size;
              if (!rem) rem = m_indent_size;
            }
            if (del_sz > rem) del_sz = rem;
            del_pos = del_sz;
          }

          if (del_sz > 0)
          {
            preSaveUndoState();
            const int xbyte = WDL_utf8_charpos_to_bytepos(tl->Get(),del_pos - del_sz);
            const int xbytesz=WDL_utf8_charpos_to_bytepos(tl->Get()+xbyte,del_sz);

            bool hadCom = LineCanAffectOtherLines(tl->Get(), xbyte,xbytesz);
            tl->DeleteSub(xbyte,xbytesz);
            m_curs_x-=del_sz;

            if (!hadCom) hadCom = LineCanAffectOtherLines(tl->Get(),xbyte,0);
            draw(hadCom?-1:m_curs_y);
            saveUndoState();
            setCursor();
          }
        }
      }
      break;
    }
    WDL_FALLTHROUGH;
  default:
    //insert char
    if(VALIDATE_TEXT_CHAR(c))
    { 
      preSaveUndoState();

      if (m_selecting) { removeSelect(); draw(); setCursor(); }
      if (!m_text.Get(m_curs_y)) m_text.Insert(m_curs_y,new WDL_FastString);

      WDL_FastString *ss;
      if ((ss=m_text.Get(m_curs_y)))
      {
        char str[64];
        int slen=1,slen_bytes=1;
        if (c == '\t') 
        {
          slen = wdl_min(m_indent_size,64);
          if (slen<1) slen=1;
          
          const int partial = m_curs_x % slen;
          if (partial) slen -= partial;

          int x; 
          for(x=0;x<slen;x++) str[x]=' ';
          slen_bytes=slen;
        }
#ifdef __APPLE__
        else if (c == 'n' && !SHIFT_KEY_DOWN && ALT_KEY_DOWN) 
        {
          str[0]='~';
        }
#endif
        else
        {
          slen_bytes = WDL_MakeUTFChar(str,c,32);
          str[slen_bytes]=0;
        }


        const int xbyte = WDL_utf8_charpos_to_bytepos(ss->Get(),m_curs_x);

        bool hadCom = LineCanAffectOtherLines(ss->Get(),xbyte,0);
        if (s_overwrite)
        {
          const int xbytesz_del=WDL_utf8_charpos_to_bytepos(ss->Get()+xbyte,slen);
          if (!hadCom) hadCom = LineCanAffectOtherLines(ss->Get(),xbyte,xbytesz_del);
          ss->DeleteSub(xbyte,xbytesz_del);
        }

        ss->Insert(str,xbyte,slen_bytes);
        if (!hadCom) hadCom = LineCanAffectOtherLines(ss->Get(),xbyte,slen_bytes);

        m_curs_x += slen;

        draw(hadCom ? -1 : m_curs_y);
      }
      saveUndoState();
      setCursor();
    }
    break;
  }
  return 0;
}

void WDL_CursesEditor::preSaveUndoState() 
{
  editUndoRec *rec= m_undoStack.Get(m_undoStack_pos);
  if (rec)
  {
    rec->m_offs_x[1]=m_offs_x;
    rec->m_curs_x[1]=m_curs_x;
    rec->m_curs_y[1]=m_curs_y;
    rec->m_curpaneoffs_y[1]=m_paneoffs_y[m_curpane];
  }
}
void WDL_CursesEditor::saveUndoState() 
{
  editUndoRec *rec=new editUndoRec;
  rec->m_offs_x[1]=rec->m_offs_x[0]=m_offs_x;
  rec->m_curs_x[1]=rec->m_curs_x[0]=m_curs_x;
  rec->m_curs_y[1]=rec->m_curs_y[0]=m_curs_y;
  rec->m_curpaneoffs_y[1]=rec->m_curpaneoffs_y[0]=m_paneoffs_y[m_curpane];

  editUndoRec *lrec[5];
  lrec[0] = m_undoStack.Get(m_undoStack_pos);
  lrec[1] = m_undoStack.Get(m_undoStack_pos+1);
  lrec[2] = m_undoStack.Get(m_undoStack_pos-1);
  lrec[3] = m_undoStack.Get(m_undoStack_pos-2);
  lrec[4] = m_undoStack.Get(m_undoStack_pos-3);

  int x;
  for (x = 0; x < m_text.GetSize(); x ++)
  {
    refcntString *ns = NULL;

    const WDL_FastString *s=m_text.Get(x);
    const int s_len=s?s->GetLength():0;
    
    if (s_len>0)
    {
      const char *cs=s?s->Get():"";
      int w;
      for(w=0;w<5 && !ns;w++)
      {
        if (lrec[w])
        {
          int y;
          for (y=0; y<15; y ++)
          {
            refcntString *a = lrec[w]->m_htext.Get(x + ((y&1) ? -(y+1)/2 : y/2));
            if (a && a->getStrLen() == s_len && !strcmp(a->getStr(),cs))
            {
              ns = a;
              break;
            }
          }
        }
      }

      if (!ns) ns = new refcntString(cs,s_len);

      ns->AddRef();
    }
    else
    {
      // ns is NULL, blank line
    }

    rec->m_htext.Add(ns);
  }

  for (x = m_undoStack.GetSize()-1; x > m_undoStack_pos; x --)
  {
    m_undoStack.Delete(x,true);
  }
  if (m_clean_undopos > m_undoStack_pos) 
    m_clean_undopos=-1;
  
  if (m_undoStack.GetSize() > m_max_undo_states) 
  {
    for (x = 1; x < m_undoStack.GetSize()/2; x += 2)
    {
      if (x != m_clean_undopos)// don't delete our preferred special (last saved) one
      {
        m_undoStack.Delete(x,true);
        if (m_clean_undopos > x) m_clean_undopos--;
        x--;
      }
    }

    m_undoStack_pos = m_undoStack.GetSize()-1;
  }
  m_undoStack_pos++;
  m_undoStack.Add(rec);
  navLinesChanged();
}

void WDL_CursesEditor::loadUndoState(editUndoRec *rec, int idx)
{
  int x;
  m_text.Empty(true);
  for (x = 0; x < rec->m_htext.GetSize(); x ++)
  {
    refcntString *s=rec->m_htext.Get(x);
    m_text.Add(new WDL_FastString(s?s->getStr():""));
  }

  m_offs_x=rec->m_offs_x[idx];
  m_curs_x=rec->m_curs_x[idx];
  m_curs_y=rec->m_curs_y[idx];

  m_paneoffs_y[m_curpane]=rec->m_curpaneoffs_y[idx];
  m_selecting=false;
  navLinesChanged();
}


void WDL_CursesEditor::RunEditor()
{
  WDL_DestroyCheck chk(&destroy_check);

  navUpdate(); // mouse clicks etc

  int x;
  for(x=0;x<16;x++)
  {
    if (!chk.isOK() || !CURSES_INSTANCE) break;

    int thischar = getch();
    if (thischar==ERR) break;

    if (m_info_expanded)
    {
      setInfoExpanded(INFO_NONE);
      if (thischar==27) continue;
    }

    if (onChar(thischar)) break;
    if (chk.isOK()) navUpdate();
  }

  if (!chk.isOK() || !CURSES_INSTANCE) return;
  if (m_ui_state == UI_STATE_SAVE_AS_NEW || m_ui_state == UI_STATE_SAVE_ON_CLOSE) return; // don't draw over the prompt
  if (updateOccurrences()) // cursor or selection moved
  {
    draw();
    draw_status_state(); // also restores the terminal cursor
  }
}

void WDL_CursesEditor::draw_tabs()
{
  if (m_top_margin > 1)
  {
    int xpos=0;
    int x;
    move(0,0);
    const int cnt= GetTabCount();
    int tsz=16;
    // this is duplicated in onMouseMessage
    if (cnt>0) tsz=COLS/cnt;
    if (tsz>128)tsz=128;
    if (tsz<12) tsz=12;

    for (x= 0; x < cnt && xpos < COLS; x ++)
    {
      WDL_CursesEditor *ed = GetTab(x);
      if (ed)
      {
        char buf[128 + 8];
        memset(buf,' ',tsz);
        const char *p = WDL_get_filepart(ed->GetFileName());
        const int lp=strlen(p);
        int skip=0;        
        if (x<9) 
        { 
          if (tsz>16)
          {
            const char *s = "<" CONTROL_KEY_NAME "+";
            memcpy(buf,s,skip = (int)strlen(s));
          }
          buf[skip++]='F'; 
          buf[skip++] = '1'+x; 
          buf[skip++] = '>';
          skip++;
        }
        memcpy(buf+skip,p,wdl_min(tsz-1-skip,lp));
        buf[tsz]=0;
        int l = tsz;
        if (l > COLS-xpos) l = COLS-xpos;
        if (ed == this)
        {
          attrset(SYNTAX_HIGHLIGHT2|A_BOLD);
        }
        else
        {
          attrset(A_NORMAL);
        }
        addnstr(buf,l);
        xpos += l;
      }
    }
    if (xpos < COLS) clrtoeol();
  }
}

void WDL_CursesEditor::draw_top_line()
{
  draw_tabs();
  setTopLineText(GetFileName(),true);
}

void WDL_CursesEditor::OpenFileInTab(const char *fnp)
{
  if (!fnp[0]) return;

  FILE *fp = fopen(fnp,"rb");
  if (!fp)
  {
    WDL_FastString s(fnp);
    m_newfn.Set(fnp);

    if (COLS > 25)
    {
      int allowed = COLS-25;
      if (s.GetLength()>allowed)
      {
        s.DeleteSub(0,s.GetLength() - allowed + 3);
        s.Insert("...",0);
      }
      s.Insert("Create new file '",0);
      s.Append("' (Y/n)? ");
    }
    else
      s.Set("Create new file (Y/n)? ");

    m_ui_state=UI_STATE_SAVE_AS_NEW;
    attrset(COLOR_MESSAGE);
    bkgdset(COLOR_MESSAGE);
    mvaddstr(LINES-1,0,s.Get());
    clrtoeol();
    attrset(0);
    bkgdset(0);
  }
  else
  {
    fclose(fp);
    int x;
    for (x=0;x<GetTabCount();x++)
    {
      WDL_CursesEditor *e = GetTab(x);
      if (e && !stricmp(e->GetFileName(),fnp))
      {
        SwitchTab(x,false);
        return;
      }
    }
    AddTab(fnp);
  }
}

void WDL_CursesEditor::do_paste_lines(WDL_PtrList<const char> &lines)
{
  WDL_FastString poststr;
  int x;
  int indent_to_pos = 0;
  int skip_source_indent=0; // number of characters of whitespace to (potentially) ignore when pasting

  for (x = 0; x < lines.GetSize(); x ++)
  {
    WDL_FastString *str=m_text.Get(m_curs_y);
    const char *tstr=lines.Get(x);
    if (!tstr) tstr="";
    if (!x)
    {
      if (str)
      {
        int bytepos = WDL_utf8_charpos_to_bytepos(str->Get(),m_curs_x);

        if (bytepos < 0) bytepos=0;
        int tmp=str->GetLength();
        if (bytepos > tmp) bytepos=tmp;

        poststr.Set(str->Get()+bytepos);
        str->SetLen(bytepos);

        if (bytepos > 0 && lines.GetSize()>1)
        {
          indent_to_pos = 0;
          while (str->Get()[indent_to_pos] == ' ') indent_to_pos++;

          skip_source_indent=1024;
          for (int i = 0; skip_source_indent > 0 && i < lines.GetSize(); i ++)
          {
            int a=0;
            const char *p = lines.Get(i);
            while (a < skip_source_indent && p[a] == ' ') a++;
            if (a < skip_source_indent && p[a]) skip_source_indent=a;
          }
        }

        str->Append(skip_indent(tstr,skip_source_indent));
      }
      else
      {
        m_text.Insert(m_curs_y,(str=new WDL_FastString(skip_indent(tstr,skip_source_indent))));
      }

      if (lines.GetSize() > 1)
      {
        m_curs_y++;
      }
      else
      {
        m_curs_x = WDL_utf8_get_charlen(str->Get());
        str->Append(poststr.Get());
      }
    }
    else if (x == lines.GetSize()-1)
    {
      WDL_FastString *s=newIndentedFastString(skip_indent(tstr,skip_source_indent),indent_to_pos);
      m_curs_x = WDL_utf8_get_charlen(s->Get());
      s->Append(poststr.Get());
      m_text.Insert(m_curs_y,s);
    }
    else
    {
      m_text.Insert(m_curs_y,newIndentedFastString(skip_indent(tstr,skip_source_indent),indent_to_pos));
      m_curs_y++;
    }
  }
}
