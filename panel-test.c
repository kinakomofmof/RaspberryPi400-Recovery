/* Host-side checks, built statically by make test. */
#define RP_SKK_PATH "SKK-JISYO.L.utf8"
#define RP_SHELL "../recovery-complete-stage/bin/ash"
#define main panel_program_main
#include "panel.c"
#undef main
#include <assert.h>
int main(void) {
 int x,y;
 wm_open(FILES);
 assert(active_win==FILES&&nwin==2);
 assert(wm_local(FILES,wins[FILES].x+wins[FILES].w/2,
                 wins[FILES].y+wins[FILES].h/2,&x,&y));
 assert(x>400&&x<560&&y>250&&y<340);
 wm_close();
 assert(active_win==HOME&&nwin==1);
 strcpy(ime_roman,"nihon");ime_compose(1);
 assert(!strcmp(ime_kana,"にほん"));
 ime_lookup();
 assert(ime_count>0&&ime_choice==0);
 strcpy(ime_roman,"gakkou");ime_compose(1);
 assert(!strcmp(ime_kana,"がっこう"));
 const char *p="日本語";
 assert(utf8_next(&p)==0x65e5&&utf8_next(&p)==0x672c);
 assert(jp_draw(0,0,0x65e5,19,white));
 vt=vterm_new(15,84);assert(vt);
 vterm_set_utf8(vt,1);
 vs=vterm_obtain_screen(vt);vstate=vterm_obtain_state(vt);
 vterm_screen_reset(vs,1);
 const char sample[]="日本語\033[31mA";
 vterm_input_write(vt,sample,sizeof sample-1);
 VTermScreenCell cell;
 assert(vterm_screen_get_cell(vs,(VTermPos){0,0},&cell));
 assert(cell.chars[0]==0x65e5&&cell.width==2);
 assert(vterm_screen_get_cell(vs,(VTermPos){0,1},&cell));
 assert(cell.chars[0]==UINT32_MAX);
 vterm_set_size(vt,10,50);
 vterm_free(vt);vt=NULL;
 /* The staged BusyBox ash runs on a real PTY and exits cleanly. */
 assert(term_start()==0);
 term_output("exit\n",5,NULL);
 for(int i=0;i<20&&termfd>=0;i++) {
  struct pollfd pfd={.fd=termfd,.events=POLLIN};
  if(poll(&pfd,1,250)>0) term_read();
 }
 assert(termfd<0);
 puts("RecoveryPanel tests passed");
 return 0;
}
