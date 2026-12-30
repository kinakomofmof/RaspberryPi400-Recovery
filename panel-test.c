/* Host-side checks, built statically by make test. */
#define RP_SKK_PATH "SKK-JISYO.L.utf8"
#define RP_SHELL "../recovery-complete-stage/bin/ash"
#define main panel_program_main
#include "panel.c"
#undef main
#include <assert.h>
static void wait_editor_job(void) {
 for(int i=0;i<1500&&jobs[EDITOR].pid>0;i++) {rp_tick();usleep(10000);}
 assert(jobs[EDITOR].pid==0&&!tu[EDITOR].loading);
}
static void test_recovery_tools(void) {
 char root[]="/tmp/recoverypanel-test-XXXXXX";assert(mkdtemp(root));
 char src[PATH_MAX],dst[PATH_MAX],file[PATH_MAX],out[PATH_MAX],bad[PATH_MAX];
 snprintf(src,sizeof src,"%s/src",root);snprintf(dst,sizeof dst,"%s/dst",root);
 assert(!mkdir(src,0700)&&!mkdir(dst,0700));
 snprintf(file,sizeof file,"%s/src/example",root);
 snprintf(out,sizeof out,"%s/dst/example",root);
 snprintf(bad,sizeof bad,"%s/src/link",root);
 int fd=open(file,O_WRONLY|O_CREAT|O_EXCL,0600);assert(fd>=0);
 const char sample[]="日本語\n";assert(write(fd,sample,sizeof sample-1)==sizeof sample-1);close(fd);
 assert(rp_utf_valid((const unsigned char *)sample,sizeof sample-1));
 assert(!rp_utf_valid((const unsigned char *)"a\0b",3));
 assert(!rp_utf_valid((const unsigned char *)"\xc0\x80",2));
 wm_open(EDITOR);assert(!rp_editor_load(file));assert(ed.len==sizeof sample-1);
 ed.pos=ed.len;rp_insert_cp(0x3042);assert(ed.dirty);
 wm_close();assert(active_win==EDITOR&&tu[EDITOR].confirm==C_CLOSE);
 rp_confirm(EDITOR,0);assert(ed.dirty);
 assert(rp_editor_save(file,0)<0);
 assert(!rp_editor_save(file,1)&&!ed.dirty);
 rp_editor_job(E_LOAD,file);wait_editor_job();assert(!ed.dirty&&ed.len>0);
 ed.pos=ed.len;
 tool_key(EDITOR,KEY_LEFTCTRL,1);tool_key(EDITOR,KEY_SPACE,1);
 tool_key(EDITOR,KEY_LEFTCTRL,0);tool_key(EDITOR,KEY_A,1);
 tool_key(EDITOR,KEY_ENTER,1);assert(ed.dirty);
 rp_save_request(file);wait_editor_job();assert(tu[EDITOR].confirm==C_REPLACE);
 rp_confirm(EDITOR,1);wait_editor_job();assert(!ed.dirty);
 wm_close();
 char names[RP_SELECTION][NAME_MAX+1]={{0}};strcpy(names[0],"example");
 rp_copy_fd=-1;rp_copy_run(src,dst,names,1);
 assert(copy_status.done==0&&ce.done&&ce.errors==0&&ce.bytes==ce.total);
 struct stat st;assert(!stat(file,&st)&&!stat(out,&st));
 rp_copy_run(src,dst,names,1);assert(ce.errors>0); /* Existing target is preserved. */
 assert(!symlink(file,bad));strcpy(names[0],"link");
 rp_copy_run(src,dst,names,1);assert(ce.errors>0);
 rp_browser_read(0,src);assert(browsers[0].count==1);
 for(int id=MONITOR;id<PAGE_COUNT;id++) wm_open(id);
 for(int i=0;i<1500;i++) {
  rp_tick();int busy=0;
  for(int id=MONITOR;id<PAGE_COUNT;id++) if(jobs[id].pid>0) busy=1;
  if(!busy) break;
  usleep(10000);
 }
 for(int id=MONITOR;id<PAGE_COUNT;id++) assert(wins[id].open);
 for(int id=MONITOR;id<PAGE_COUNT;id++) assert(!tu[id].loading);
 while(active_win>=MONITOR) wm_close();
 wm_focus(HOME);mx=50;my=250;click();assert(active_win==RECOVERY);
 mx=50;my=345;click();assert(active_win==EDITOR);
 wm_close();assert(active_win==RECOVERY);wm_close();
 wm_open(SYSTEM);mx=50;my=425;click();assert(active_win==MONITOR);
 wm_close();wm_close();
 assert(!unlink(bad)&&!unlink(out)&&!unlink(file));
 assert(!rmdir(src)&&!rmdir(dst)&&!rmdir(root));
}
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
 test_recovery_tools();
 puts("RecoveryPanel tests passed");
 return 0;
}
