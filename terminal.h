/* Embedded PTY terminal using libvterm. */
#include <vterm.h>
#include "mono-typeface.h"
#ifndef RP_SHELL
#define RP_SHELL "/bin/ash"
#endif
enum { TERM_BG=0x142331, TERM_FG=0xe4edf7, CELL_W=10, CELL_H=19 };
static int termfd=-1, term_shift, term_ctrl, term_alt, term_visible=1, term_mouse_mode;
static pid_t termpid=-1;
static int wx=40,wy=138,ww=880,wh=342;
static VTerm *vt;
static VTermScreen *vs;
static VTermState *vstate;
#include "ime.h"
enum { HISTORY_LINES=300, HISTORY_COLS=92 };
static VTermScreenCell history[HISTORY_LINES][HISTORY_COLS];
static int history_width[HISTORY_LINES], history_head, history_count, history_offset;
static int term_pushline(int cols,const VTermScreenCell *cells,void *unused) {
 (void)unused;
 int slot=history_head;
 int n=cols<HISTORY_COLS?cols:HISTORY_COLS;
 memcpy(history[slot],cells,(size_t)n*sizeof *cells);
 history_width[slot]=n;
 history_head=(history_head+1)%HISTORY_LINES;
 if(history_count<HISTORY_LINES) history_count++;
 if(history_offset&&history_offset<history_count) history_offset++;
 return 1;
}
static int term_popline(int cols,VTermScreenCell *cells,void *unused) {
 (void)unused;
 if(!history_count) return 0;
 history_head=(history_head+HISTORY_LINES-1)%HISTORY_LINES;
 int n=cols<history_width[history_head]?cols:history_width[history_head];
 memset(cells,0,(size_t)cols*sizeof *cells);
 memcpy(cells,history[history_head],(size_t)n*sizeof *cells);
 history_count--;
 if(history_offset>history_count) history_offset=history_count;
 return 1;
}
static int tcols=84,trows=15;
static int term_cols(void) {return tcols;}
static int term_rows(void) {return trows;}
static int term_col_at(int x) {return (x-wx-18)*tcols/(ww-36);}
static int term_row_at(int y) {return (y-wy-40)*trows/(wh-48);}
static void term_fit_window(int w,int h) {
 int cols=w*84/900,rows=h*15/450;
 if(cols<24) cols=24;
 if(cols>HISTORY_COLS) cols=HISTORY_COLS;
 if(rows<6) rows=6;
 if(rows>21) rows=21;
 if(cols==tcols&&rows==trows) return;
 tcols=cols;trows=rows;
 if(vt) vterm_set_size(vt,rows,cols);
 if(termfd>=0) {
  struct winsize ws={.ws_row=rows,.ws_col=cols};
  ioctl(termfd,TIOCSWINSZ,&ws);
 }
}
static void term_output(const char *s,size_t n,void *unused) {
 (void)unused;
 if(termfd>=0) {ssize_t ignored=write(termfd,s,n);(void)ignored;}
}
static int term_prop(VTermProp prop,VTermValue *val,void *unused) {
 (void)unused;
 if(prop==VTERM_PROP_CURSORVISIBLE) term_visible=val->boolean;
 if(prop==VTERM_PROP_MOUSE) term_mouse_mode=val->number;
 return 1;
}
static const VTermScreenCallbacks term_callbacks={
 .settermprop=term_prop,.sb_pushline=term_pushline,.sb_popline=term_popline
};
static void term_stop(void) {
 if(termfd>=0) {close(termfd);termfd=-1;}
 if(termpid>0) {
  int status;
  if(waitpid(termpid,&status,WNOHANG)==0) {
   kill(-termpid,SIGHUP);kill(termpid,SIGHUP);
   if(waitpid(termpid,&status,WNOHANG)==0) {
    kill(-termpid,SIGKILL);kill(termpid,SIGKILL);
    while(waitpid(termpid,&status,0)<0&&errno==EINTR) {}
   }
  }
  termpid=-1;
 }
 if(vt) vterm_free(vt);
 vt=NULL;vs=NULL;vstate=NULL;
 term_shift=term_ctrl=term_alt=0;
 term_mouse_mode=0;
 history_head=history_count=history_offset=0;
 ime_on=0;ime_reset();
}
static int term_start(void) {
 term_stop();
 int fd=posix_openpt(O_RDWR|O_NOCTTY|O_CLOEXEC);
 if(fd<0||grantpt(fd)||unlockpt(fd)) {if(fd>=0) close(fd);return -1;}
 char *name=ptsname(fd);
 if(!name) {close(fd);return -1;}
 struct winsize ws={.ws_row=term_rows(),.ws_col=term_cols()};
 pid_t pid=fork();
 if(pid<0) {close(fd);return -1;}
 if(pid==0) {
  if(setsid()<0) _exit(1);
  int slave=open(name,O_RDWR);
  if(slave<0||ioctl(slave,TIOCSCTTY,0)<0) _exit(1);
  ioctl(slave,TIOCSWINSZ,&ws);
  for(int i=0;i<3;i++) if(dup2(slave,i)<0) _exit(1);
  if(slave>2) close(slave);
  close(fd);
  setenv("TERM","xterm-256color",1);
  execl(RP_SHELL,"ash","-i",(char *)NULL);
  _exit(127);
 }
 termpid=pid;termfd=fd;
 int flags=fcntl(fd,F_GETFL);
 if(flags>=0) fcntl(fd,F_SETFL,flags|O_NONBLOCK);
 vt=vterm_new(term_rows(),term_cols());
 if(!vt) {term_stop();return -1;}
 vterm_set_utf8(vt,1);
 vterm_output_set_callback(vt,term_output,NULL);
 vs=vterm_obtain_screen(vt);vstate=vterm_obtain_state(vt);
 vterm_screen_set_callbacks(vs,&term_callbacks,NULL);
 vterm_screen_enable_altscreen(vs,1);
 vterm_screen_enable_reflow(vs,true);
 vterm_screen_reset(vs,1);term_visible=1;
 return 0;
}
static int term_read(void) {
 char buf[4096];int changed=0;ssize_t n;
 while((n=read(termfd,buf,sizeof buf))>0) {
  vterm_input_write(vt,buf,(size_t)n);changed=1;
 }
 if(n==0||(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)) {
  term_stop();wm_terminal_done();changed=1;
 }
 return changed;
}
static VTermModifier term_mod(void) {
 return (VTermModifier)((term_shift?VTERM_MOD_SHIFT:0)|
  (term_ctrl?VTERM_MOD_CTRL:0)|(term_alt?VTERM_MOD_ALT:0));
}
static void term_key(unsigned code,int value) {
 if(code==KEY_LEFTSHIFT||code==KEY_RIGHTSHIFT) {term_shift=value!=0;return;}
 if(code==KEY_LEFTCTRL||code==KEY_RIGHTCTRL) {term_ctrl=value!=0;return;}
 if(code==KEY_LEFTALT||code==KEY_RIGHTALT) {term_alt=value!=0;return;}
 if(!vt||(value!=1&&value!=2)) return;
 if(term_shift&&(code==KEY_PAGEUP||code==KEY_PAGEDOWN)) {
  history_offset+=code==KEY_PAGEUP?term_rows():-term_rows();
  if(history_offset<0) history_offset=0;
  if(history_offset>history_count) history_offset=history_count;
  return;
 }
 history_offset=0;
 static const VTermKey keys[KEY_MAX+1]={
  [KEY_ENTER]=VTERM_KEY_ENTER,[KEY_KPENTER]=VTERM_KEY_KP_ENTER,
  [KEY_BACKSPACE]=VTERM_KEY_BACKSPACE,[KEY_ESC]=VTERM_KEY_ESCAPE,
  [KEY_TAB]=VTERM_KEY_TAB,[KEY_UP]=VTERM_KEY_UP,[KEY_DOWN]=VTERM_KEY_DOWN,
  [KEY_LEFT]=VTERM_KEY_LEFT,[KEY_RIGHT]=VTERM_KEY_RIGHT,
  [KEY_HOME]=VTERM_KEY_HOME,[KEY_END]=VTERM_KEY_END,[KEY_DELETE]=VTERM_KEY_DEL,
  [KEY_INSERT]=VTERM_KEY_INS,[KEY_PAGEUP]=VTERM_KEY_PAGEUP,
  [KEY_PAGEDOWN]=VTERM_KEY_PAGEDOWN,
  [KEY_F1]=VTERM_KEY_FUNCTION(1),[KEY_F2]=VTERM_KEY_FUNCTION(2),
  [KEY_F3]=VTERM_KEY_FUNCTION(3),[KEY_F4]=VTERM_KEY_FUNCTION(4),
  [KEY_F5]=VTERM_KEY_FUNCTION(5),[KEY_F6]=VTERM_KEY_FUNCTION(6),
  [KEY_F7]=VTERM_KEY_FUNCTION(7),[KEY_F8]=VTERM_KEY_FUNCTION(8),
  [KEY_F9]=VTERM_KEY_FUNCTION(9),[KEY_F10]=VTERM_KEY_FUNCTION(10),
  [KEY_F11]=VTERM_KEY_FUNCTION(11),[KEY_F12]=VTERM_KEY_FUNCTION(12)
 };
 static const char letters[KEY_MAX+1]={
  [KEY_A]='a',[KEY_B]='b',[KEY_C]='c',[KEY_D]='d',[KEY_E]='e',
  [KEY_F]='f',[KEY_G]='g',[KEY_H]='h',[KEY_I]='i',[KEY_J]='j',
  [KEY_K]='k',[KEY_L]='l',[KEY_M]='m',[KEY_N]='n',[KEY_O]='o',
  [KEY_P]='p',[KEY_Q]='q',[KEY_R]='r',[KEY_S]='s',[KEY_T]='t',
  [KEY_U]='u',[KEY_V]='v',[KEY_W]='w',[KEY_X]='x',[KEY_Y]='y',[KEY_Z]='z',
  [KEY_1]='1',[KEY_2]='2',[KEY_3]='3',[KEY_4]='4',[KEY_5]='5',
  [KEY_6]='6',[KEY_7]='7',[KEY_8]='8',[KEY_9]='9',[KEY_0]='0',
  [KEY_SPACE]=' ',[KEY_MINUS]='-',[KEY_EQUAL]='=',[KEY_LEFTBRACE]='[',
  [KEY_RIGHTBRACE]=']',[KEY_BACKSLASH]='\\',[KEY_SEMICOLON]=';',
  [KEY_APOSTROPHE]='\'',[KEY_GRAVE]='`',[KEY_COMMA]=',',
  [KEY_DOT]='.',[KEY_SLASH]='/'
 };
 char ch=code<=KEY_MAX?letters[code]:0;
 if(ime_input(code,value,ch,term_ctrl,term_alt)) return;
 if(code<=KEY_MAX&&keys[code]) {vterm_keyboard_key(vt,keys[code],term_mod());return;}
 if(!ch) return;
 if(term_shift) {
  if(ch>='a'&&ch<='z') ch=(char)(ch-'a'+'A');
  else {
   const char *plain="1234567890-=[]\\;',./`";
   const char *shift="!@#$%^&*()_+{}|:\"<>?~";
   const char *p=strchr(plain,ch);
   if(p) ch=shift[p-plain];
  }
 }
 /* Shift is already represented by the resulting character. */
 VTermModifier mod=(VTermModifier)((term_ctrl?VTERM_MOD_CTRL:0)|(term_alt?VTERM_MOD_ALT:0));
 vterm_keyboard_unichar(vt,(unsigned char)ch,mod);
}
static int term_button(int pressed) {
 if(mx<wx||mx>=wx+ww||my<wy||my>=wy+wh) return 0;
 if(vt&&my>=wy+38) {
  int r=term_row_at(my),c=term_col_at(mx);
  if(r>=0&&r<term_rows()&&c>=0&&c<term_cols()) {
   vterm_mouse_move(vt,r,c,term_mod());
   vterm_mouse_button(vt,1,pressed,term_mod());
  }
 }
 return 1;
}
static void term_wheel(int delta) {
 if(!vt||!delta) return;
 if(term_mouse_mode!=VTERM_PROP_MOUSE_NONE) {
  int button=delta>0?4:5;
  vterm_mouse_button(vt,button,true,term_mod());
  vterm_mouse_button(vt,button,false,term_mod());
 } else {
  history_offset+=delta>0?3:-3;
  if(history_offset<0) history_offset=0;
  if(history_offset>history_count) history_offset=history_count;
 }
}
static uint32_t term_color(VTermColor col,uint32_t fallback) {
 if(VTERM_COLOR_IS_DEFAULT_FG(&col)||VTERM_COLOR_IS_DEFAULT_BG(&col)) return fallback;
 vterm_screen_convert_color_to_rgb(vs,&col);
 return ((uint32_t)col.rgb.red<<16)|((uint32_t)col.rgb.green<<8)|col.rgb.blue;
}
static void term_render(void) {
 static unsigned char masks[95][18][CELL_W];
 static int ready;
 if(!ready) {
  double factor=15.0/44.0;
  for(int ch=0;ch<95;ch++) for(int y=0;y<18;y++) for(int x=0;x<CELL_W;x++) {
   int a=0;
   for(int sy=0;sy<4;sy++) for(int sx=0;sx<4;sx++) {
    int gy=(int)(48+(y+(sy+0.5)/4.0-14)/factor);
    int gx=(int)(8+(x+(sx+0.5)/4.0)/factor);
    if(gy>=0&&gy<64&&gx>=0&&gx<64) a+=mono_typeface[ch][gy][gx];
   }
   masks[ch][y][x]=(unsigned char)((a+8)/16);
  }
  ready=1;
 }
 rect(wx-2,wy-2,ww+4,wh+4,dark);
 rect(wx,wy,ww,wh,TERM_BG);
 label(wx+16,wy+9,"ash  /  Terminal",2,pale,30);
 if(ime_on) {
  label(wx+150,wy+9,"JP",2,pale,2);
  int maxchars=(ww-260)/17;
  if(maxchars>24) maxchars=24;
  label(wx+180,wy+9,ime_display(),2,white,maxchars);
 }
 if(!vs) return;
 VTermPos cursor={0};vterm_state_get_cursorpos(vstate,&cursor);
 for(int r=0;r<term_rows();r++) for(int c=0;c<term_cols();c++) {
  VTermScreenCell cell;
  if(history_offset>r) {
   int back=history_offset-r;
   int slot=(history_head+HISTORY_LINES-back)%HISTORY_LINES;
   memset(&cell,0,sizeof cell);
   if(c<history_width[slot]) cell=history[slot][c];
   else {cell.width=1;vterm_color_rgb(&cell.fg,0xe4,0xed,0xf7);
         vterm_color_rgb(&cell.bg,0x14,0x23,0x31);}
  } else if(!vterm_screen_get_cell(vs,(VTermPos){r-history_offset,c},&cell)) continue;
  /* libvterm marks the second half of a wide glyph with UINT32_MAX. */
  if(cell.width==0||cell.chars[0]==UINT32_MAX) continue;
  uint32_t fg=term_color(cell.fg,TERM_FG),b=term_color(cell.bg,TERM_BG);
  if(cell.attrs.reverse) {uint32_t t=fg;fg=b;b=t;}
  if(!history_offset&&term_visible&&r==cursor.row&&c==cursor.col) {uint32_t t=fg;fg=b;b=t;}
  int x=wx+18+c*(ww-36)/tcols,y=wy+40+r*(wh-48)/trows;
  int cw=wx+18+(c+1)*(ww-36)/tcols-x;
  int chh=wy+40+(r+1)*(wh-48)/trows-y;
  int span=cell.width==2?2:1;
  rect(x,y,cw*span,chh,b);
  uint32_t ch=cell.chars[0];
  if(!ch||cell.attrs.conceal) continue;
  if(ch>126) {
   int size=chh<cw*2?chh:cw*2;
   if(span==2&&jp_draw(x,y,ch,size,fg)) continue;
   ch='?';
  }
  if(ch<32) ch='?';
  for(int dy=0;dy<chh;dy++) for(int dx=0;dx<cw;dx++) {
   int a=masks[ch-32][dy*18/chh][dx*CELL_W/cw];
   if(a) canvas[y+dy][x+dx]=blend(b,fg,a);
  }
  if(cell.attrs.underline) rect(x,y+chh-2,cw,1,fg);
  if(cell.attrs.strike) rect(x,y+chh/2,cw,1,fg);
 }
}
