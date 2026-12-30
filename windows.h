/* Desktop window manager. Application views use a 960x485 logical viewport. */
enum { WIN_COUNT=PAGE_COUNT, VIEW_TOP=55, TITLE_H=26 };
struct window {int x,y,w,h,open,focus;};
static struct window wins[WIN_COUNT]={
 {70,55,800,432,1,0},{95,65,800,432,0,0},{110,70,780,420,0,0},
 {125,75,760,410,0,0},{100,65,800,432,0,0},{160,90,640,350,0,0},
 {30,48,900,450,0,0},
 {75,50,820,445,0,0},{85,55,810,440,0,0},{90,60,805,435,0,0},
 {100,65,795,430,0,0},{65,45,840,455,0,0},{80,55,825,440,0,0}
};
static int order[WIN_COUNT]={HOME},nwin=1,active_win=HOME;
static int wm_dragging,wm_dx,wm_dy,wm_x,wm_y,wm_w,wm_h;
static int exit_pending;
static int hovered(void);
static const char *win_names[]={"Home","Files","Storage","System","Recovery","Power","Terminal",
 "System monitor","Log viewer","Network diagnostics","Partition manager","Text editor","File rescue"};
static int wm_hit(int x,int y) {
 for(int i=nwin-1;i>=0;i--) {
  int id=order[i];struct window *w=&wins[id];
  if(x>=w->x&&x<w->x+w->w&&y>=w->y&&y<w->y+w->h) return id;
 }
 return -1;
}
static void wm_viewport(int id,int *x,int *y,int *w,int *h) {
 struct window *win=&wins[id];
 int cw=win->w-4,ch=win->h-TITLE_H-2;
 int vw=cw,vh=cw*(H-VIEW_TOP)/W;
 if(vh>ch) {vh=ch;vw=ch*W/(H-VIEW_TOP);}
 *x=win->x+(win->w-vw)/2;*y=win->y+TITLE_H+(ch-vh)/2;
 *w=vw;*h=vh;
}
static void wm_focus(int id) {
 if(id<0||id>=WIN_COUNT||!wins[id].open) return;
 if(active_win>=0) wins[active_win].focus=focus;
 int at=0;while(at<nwin&&order[at]!=id) at++;
 if(at<nwin) {
  for(int i=at;i<nwin-1;i++) order[i]=order[i+1];
  order[nwin-1]=id;
 }
 active_win=id;page=id;focus=wins[id].focus;
}
static void wm_open(int id) {
 if(id<0||id>=WIN_COUNT) return;
 if(!wins[id].open) {
  wins[id].open=1;wins[id].focus=0;
  order[nwin++]=id;
  if(id>=MONITOR) tool_open(id);
 }
 wm_focus(id);
 if(id==TERMINAL) term_fit_window(wins[id].w,wins[id].h);
}
static void wm_close(void) {
 if(active_win<0) return;
 if(modal) {modal=0;return;}
 int id=active_win;
 if(id>=MONITOR&&!tool_can_close(id)) return;
 if(id>=MONITOR) tool_close(id);
 if(id==TERMINAL) term_stop();
 if(id==FILES) clear_files();
 wins[id].open=0;
 int at=0;while(at<nwin&&order[at]!=id) at++;
 for(int i=at;i<nwin-1;i++) order[i]=order[i+1];
 if(at<nwin) nwin--;
 active_win=-1;focus=0;page=HOME;notice[0]=0;
 if(nwin) wm_focus(order[nwin-1]);
}
static void wm_terminal_done(void) {
 int previous=active_win, saved_modal=modal;
 if(!wins[TERMINAL].open) return;
 modal=0;wm_focus(TERMINAL);wm_close();
 if(previous>=0&&wins[previous].open) wm_focus(previous);
 modal=saved_modal;
}
static int wm_local(int id,int sx,int sy,int *lx,int *ly) {
 int x,y,w,h;wm_viewport(id,&x,&y,&w,&h);
 if(sx<x||sx>=x+w||sy<y||sy>=y+h) return 0;
 *lx=(sx-x)*W/w;
 *ly=VIEW_TOP+(sy-y)*(H-VIEW_TOP)/h;
 return 1;
}
static int wm_hover(void) {
 if(active_win<0||wm_hit(mx,my)!=active_win) return -1;
 int x,y;if(!wm_local(active_win,mx,my,&x,&y)) return -1;
 int ox=mx,oy=my;mx=x;my=y;
 int h=hovered();mx=ox;my=oy;return h;
}
static void render(void) {
 int saved_page=page,saved_focus=focus,saved_modal=modal;
 int sx=mx,sy=my,under=wm_hit(sx,sy);
 canvas=desktop_canvas;
 rect(0,0,W,H,0x000000);
 rect(0,0,W,28,0x171b20);
 label(14,5,"RECOVERYPANEL",2,white,24);
 rect(650,3,82,22,0x30363d);label(660,6,"Home",2,white,10);
 rect(740,3,105,22,0x30363d);label(750,6,ui_ja?"English":"日本語",2,white,10);
 rect(853,3,98,22,0x30363d);label(862,6,"Exit panel",2,white,12);
 for(int i=0;i<nwin;i++) {
  int id=order[i];struct window *w=&wins[id];
  int lx=-1000,ly=-1000;
  if(under==id) wm_local(id,sx,sy,&lx,&ly);
  page=id;focus=id==active_win?saved_focus:w->focus;
  modal=id==active_win?saved_modal:0;mx=lx;my=ly;
  canvas=view_canvas;draw_view();
  canvas=desktop_canvas;
  rect(w->x-1,w->y-1,w->w+2,w->h+2,0x46515e);
  rect(w->x,w->y,w->w,w->h,0x20262d);
  rect(w->x,w->y,w->w,TITLE_H,id==active_win?0x174b76:0x30363d);
  if(id>=MONITOR) tl(w->x+10,w->y+4,win_names[id],2,white,32);
  else label(w->x+10,w->y+4,win_names[id],2,white,24);
  rect(w->x+w->w-27,w->y+3,23,20,0x60353a);
  label(w->x+w->w-22,w->y+4,"x",2,white,1);
  int vx,vy,cw,ch;wm_viewport(id,&vx,&vy,&cw,&ch);
  rect(w->x+2,w->y+TITLE_H,w->w-4,w->h-TITLE_H-2,0x101318);
  for(int y=0;y<ch;y++) {
   int source_y=VIEW_TOP+y*(H-VIEW_TOP)/ch;
   for(int x=0;x<cw;x++)
    desktop_canvas[vy+y][vx+x]=view_canvas[source_y][x*W/cw];
  }
  for(int j=0;j<3;j++) rect(w->x+w->w-4-j*4,w->y+w->h-3,2,2,pale);
 }
 page=saved_page;focus=saved_focus;modal=saved_modal;mx=sx;my=sy;
 canvas=desktop_canvas;
 if(exit_pending) {
  rect(290,205,380,128,0x30363d);
  label(310,220,"Exit RecoveryPanel?",3,white,30);
  rect(310,278,155,36,0x174b76);label(326,286,"Exit panel",2,white,12);
  rect(482,278,155,36,0x174b76);label(498,286,"Cancel",2,white,12);
 }
 present();
}
static int wm_motion(void) {
 if(!wm_dragging) return 0;
 struct window *w=&wins[active_win];
 int dx=mx-wm_dx,dy=my-wm_dy;
 if(wm_dragging==1) {
  w->x=wm_x+dx;w->y=wm_y+dy;
  if(w->x<0) w->x=0;
  if(w->y<30) w->y=30;
  if(w->x+w->w>W) w->x=W-w->w;
  if(w->y+w->h>H) w->y=H-w->h;
 } else {
  w->w=wm_w+dx;w->h=wm_h+dy;
  if(w->w<360) w->w=360;
  if(w->h<220) w->h=220;
  if(w->x+w->w>W) w->w=W-w->x;
  if(w->y+w->h>H) w->h=H-w->y;
  if(active_win==TERMINAL) term_fit_window(w->w,w->h);
 }
 return 1;
}
static void wm_button(int pressed) {
 if(exit_pending) {
  if(pressed&&my>=278&&my<314) {
   if(mx>=310&&mx<465) page=-1;
   if(mx>=482&&mx<637) exit_pending=0;
  }
  return;
 }
 if(!pressed) {
  wm_dragging=0;
  if(active_win==TERMINAL) {
   int x,y;
   if(wm_local(TERMINAL,mx,my,&x,&y)) {
    int ox=mx,oy=my;mx=x;my=y;term_button(0);mx=ox;my=oy;
   }
  }
  return;
 }
 if(my<28) {
  if(mx>=650&&mx<732) wm_open(HOME);
  else if(mx>=740&&mx<845) ui_ja=!ui_ja;
  else if(mx>=853&&mx<951) exit_pending=1;
  return;
 }
 int id=wm_hit(mx,my);
 if(id<0) return;
 if(modal&&id!=active_win) return;
 wm_focus(id);
 struct window *w=&wins[id];
 if(my<w->y+TITLE_H&&mx>=w->x+w->w-30) {wm_close();return;}
 if(modal&&my<w->y+TITLE_H) return;
 if(my<w->y+TITLE_H || (mx>=w->x+w->w-16&&my>=w->y+w->h-16)) {
  wm_dragging=my<w->y+TITLE_H?1:2;
  wm_dx=mx;wm_dy=my;wm_x=w->x;wm_y=w->y;wm_w=w->w;wm_h=w->h;
  return;
 }
 int x,y;
 if(wm_local(id,mx,my,&x,&y)) {
  int ox=mx,oy=my;mx=x;my=y;click();mx=ox;my=oy;
 }
}
static int wm_pointer_event(int code,int value) {
 if(wm_motion()) return 1;
 if(code==REL_WHEEL&&active_win>=MONITOR) {
  int x,y;
  if(wm_local(active_win,mx,my,&x,&y)) {
   if(active_win==EDITOR) rp_editor_scroll(-value);
   else rp_select_move(active_win,value>0?-3:3);
   return 1;
  }
 }
 if(active_win==TERMINAL) {
  int x,y;
  if(wm_local(TERMINAL,mx,my,&x,&y)) {
   if(code==REL_WHEEL) {term_wheel(value);return 1;}
   if(vt&&x>=wx+18&&x<wx+ww-18&&y>=wy+40&&y<wy+wh-8)
    vterm_mouse_move(vt,term_row_at(y),term_col_at(x),term_mod());
  }
 }
 return 0;
}
