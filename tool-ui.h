/* Tool jobs return bounded snapshots through pipes. No filesystem or DNS waits
   occur in the input loop. Each tool has its own state and worker. */
static struct rp_ui {
 int cursor,top,bar,detail,loading,side,prompt,confirm,shift,ctrl,opened,restart,edit_next;
 char input[PATH_MAX],message[160],source[PATH_MAX],dest[PATH_MAX],host[256];
 int port,last_row;uint64_t last_click;
} tu[PAGE_COUNT];
static struct rp_ime_state prompt_ime[PAGE_COUNT];
static int prompt_target;
static void rp_prompt_cp(uint32_t cp) {
 struct rp_ui *u=&tu[prompt_target];unsigned char b[4];
 size_t n=rp_encode_cp(cp,b),at=strlen(u->input);
 if(n&&at+n<sizeof u->input) {memcpy(u->input+at,b,n);u->input[at+n]=0;}
}
static struct rp_job {pid_t pid;int fd;unsigned char *buf;size_t got,need;int side;} jobs[PAGE_COUNT+1];
static int jobs_init, net_test, selected_count;
static char selections[RP_SELECTION][NAME_MAX+1];
static struct rp_copy_event copy_status;
enum { E_LOAD=1,E_PROBE,E_SAVE,E_REPLACE };
enum { C_NONE,C_CLOSE,C_REPLACE,C_NEW,C_COPY,C_OPEN };
struct rp_edit_result {
 int action,error,exists;size_t len;
 char path[PATH_MAX],text[RP_EDIT_MAX+1];
};
static unsigned char copy_partial[sizeof(struct rp_copy_event)];
static size_t copy_partial_n;
static uint64_t rp_now_ms(void) {
 struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t)) return 0;
 return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static void rp_jobs_init(void) {
 if(jobs_init) return;
 for(int i=0;i<=PAGE_COUNT;i++) jobs[i].fd=-1;
 jobs_init=1;
}
/* Pack and unpack exactly the same snapshot layout in child and parent. */
static size_t rp_pack(int id,unsigned char *p,int unpack) {
 size_t n=0;
#define RP_PART(obj) do {size_t z=sizeof(obj);if(p) {if(unpack) memcpy(&(obj),p+n,z);else memcpy(p+n,&(obj),z);}n+=z;} while(0)
 if(id==MONITOR) RP_PART(mon);
 if(id==LOGS) RP_PART(logs);
 if(id==NETWORK) {RP_PART(net_lines);RP_PART(nnet);RP_PART(net_available);}
 if(id==PARTITIONS) {RP_PART(blocks);RP_PART(nblocks);RP_PART(blocks_available);}
 if(id==BACKUP) {RP_PART(browsers[tu[BACKUP].side]);}
#undef RP_PART
 return n;
}
static int rp_write_all(int fd,const void *data,size_t n) {
 const unsigned char *p=data;
 while(n) {ssize_t w=write(fd,p,n);if(w<0&&errno==EINTR) continue;
  if(w<=0) return -1;
  p+=w;n-=(size_t)w;}
 return 0;
}
static void rp_worker_close_fds(void);
static void rp_editor_job(int action,const char *path) {
 rp_jobs_init();struct rp_job *j=&jobs[EDITOR];
 if(j->pid>0) return;
 int p[2];if(pipe2(p,O_CLOEXEC)) {strcpy(tu[EDITOR].message,"Cannot start worker");return;}
 struct rp_edit_result *result=calloc(1,sizeof *result);
 if(!result) {close(p[0]);close(p[1]);strcpy(tu[EDITOR].message,"Out of memory");return;}
 result->action=action;snprintf(result->path,sizeof result->path,"%s",path);
 pid_t pid=fork();
 if(!pid) {
  close(p[0]);rp_worker_close_fds();
  if(action==E_LOAD) {
   if(rp_editor_load(result->path)) result->error=errno;
   else {result->len=ed.len;memcpy(result->text,ed.text,ed.len+1);}
  } else if(action==E_PROBE) {
   struct stat st;
   if(!lstat(result->path,&st)) {
    if(S_ISREG(st.st_mode)) result->exists=1;else result->error=EINVAL;
   } else if(errno!=ENOENT) result->error=errno;
  } else if(rp_editor_save(result->path,action==E_REPLACE)) result->error=errno;
  int r=rp_write_all(p[1],result,sizeof *result);close(p[1]);_exit(r?1:0);
 }
 close(p[1]);
 if(pid<0) {close(p[0]);free(result);strcpy(tu[EDITOR].message,"Cannot start worker");return;}
 fcntl(p[0],F_SETFL,fcntl(p[0],F_GETFL)|O_NONBLOCK);
 *j=(struct rp_job){pid,p[0],(unsigned char *)result,0,sizeof *result,0};
 tu[EDITOR].loading=1;
}
static void rp_editor_result(const struct rp_edit_result *r) {
 struct rp_ui *u=&tu[EDITOR];
 if(r->error) {snprintf(u->message,sizeof u->message,"File operation failed: %s",strerror(r->error));return;}
 if(r->action==E_LOAD) {
  if(!ed.text||r->len>RP_EDIT_MAX) {strcpy(u->message,"Out of memory");return;}
  memcpy(ed.text,r->text,r->len+1);ed.len=r->len;ed.pos=ed.top=0;ed.dirty=0;
  snprintf(ed.path,sizeof ed.path,"%s",r->path);strcpy(u->message,"Opened");
 } else if(r->action==E_PROBE) {
  if(r->exists) {snprintf(u->input,sizeof u->input,"%s",r->path);u->confirm=C_REPLACE;}
  else {snprintf(u->input,sizeof u->input,"%s",r->path);u->edit_next=E_SAVE;}
 } else {
  snprintf(ed.path,sizeof ed.path,"%s",r->path);ed.dirty=0;strcpy(u->message,"Saved");
 }
}
static void rp_worker_close_fds(void) {
 for(int i=0;i<=PAGE_COUNT;i++) if(jobs[i].fd>=0) close(jobs[i].fd);
}
static void rp_refresh(int id);
static void rp_after_job(int id) {
 if(id>=PAGE_COUNT) return;
 if(tu[id].restart&&tu[id].opened) {tu[id].restart=0;rp_refresh(id);}
 if(id==EDITOR&&tu[id].edit_next) {
  int action=tu[id].edit_next;tu[id].edit_next=0;rp_editor_job(action,tu[id].input);
 }
}
static void rp_refresh(int id) {
 rp_jobs_init();struct rp_job *j=&jobs[id];
 if(j->pid>0) return;
 int fds2[2];if(pipe2(fds2,O_CLOEXEC)) {strcpy(tu[id].message,"Cannot start worker");return;}
 size_t need=rp_pack(id,NULL,0);
 unsigned char *buf=malloc(need);
 if(!buf) {close(fds2[0]);close(fds2[1]);strcpy(tu[id].message,"Out of memory");return;}
 pid_t pid=fork();
 if(pid==0) {
  close(fds2[0]);rp_worker_close_fds();
  if(id==MONITOR) rp_monitor_read();
  if(id==LOGS) rp_logs_read(tu[id].detail);
  if(id==NETWORK) {
   rp_network_read();
   if(net_test) {
    char msg[256];int r=net_test==1?rp_dns(tu[id].host,&(struct sockaddr_storage){0}):
      rp_connect(tu[id].host,tu[id].port);
    snprintf(msg,sizeof msg,"%s: %s",net_test==1?"DNS":"TCP",r?"failed or unavailable":"OK");
    rp_net_line(msg);
   }
  }
  if(id==PARTITIONS) rp_blocks_read();
  if(id==BACKUP) rp_browser_read(tu[id].side,tu[id].side?tu[id].dest:tu[id].source);
  rp_pack(id,buf,0);int r=rp_write_all(fds2[1],buf,need);
  close(fds2[1]);_exit(r?1:0);
 }
 close(fds2[1]);
 if(pid<0) {close(fds2[0]);free(buf);strcpy(tu[id].message,"Cannot start worker");return;}
 fcntl(fds2[0],F_SETFL,fcntl(fds2[0],F_GETFL)|O_NONBLOCK);
 *j=(struct rp_job){pid,fds2[0],buf,0,need,tu[id].side};tu[id].loading=1;
}
static void rp_copy_start(void) {
 rp_jobs_init();struct rp_job *j=&jobs[PAGE_COUNT];
 if(j->pid>0||!selected_count) return;
 int p[2];if(pipe2(p,O_CLOEXEC)) {strcpy(tu[BACKUP].message,"Cannot start copy");return;}
 pid_t pid=fork();
 if(!pid) {
  close(p[0]);rp_worker_close_fds();rp_copy_fd=p[1];signal(SIGPIPE,SIG_IGN);
  rp_copy_run(tu[BACKUP].source,tu[BACKUP].dest,selections,selected_count);
  close(p[1]);_exit(0);
 }
 close(p[1]);
 if(pid<0) {close(p[0]);strcpy(tu[BACKUP].message,"Cannot start copy");return;}
 fcntl(p[0],F_SETFL,fcntl(p[0],F_GETFL)|O_NONBLOCK);
 *j=(struct rp_job){pid,p[0],NULL,0,0,0};memset(&copy_status,0,sizeof copy_status);
 copy_partial_n=0;strcpy(tu[BACKUP].message,"Copying");
}
static int rp_tick(void) {
 rp_jobs_init();int changed=0;
 for(int id=MONITOR;id<=PAGE_COUNT;id++) {
  struct rp_job *j=&jobs[id];if(j->pid<=0) continue;
  if(j->fd<0) {
   int status;if(waitpid(j->pid,&status,WNOHANG)!=0) {
    j->pid=0;changed=1;
    rp_after_job(id);
   }
   continue;
  }
  int eof=0;
  if(id==PAGE_COUNT) {
   for(;;) {
    ssize_t n=read(j->fd,copy_partial+copy_partial_n,sizeof copy_partial-copy_partial_n);
    if(n<0&&errno==EINTR) continue;
    if(n<=0) {if(!n||errno!=EAGAIN) eof=1;break;}
    copy_partial_n+=(size_t)n;
    if(copy_partial_n==sizeof copy_partial) {
     memcpy(&copy_status,copy_partial,sizeof copy_status);copy_partial_n=0;
     snprintf(tu[BACKUP].message,sizeof tu[BACKUP].message,"%s",copy_status.message);changed=1;
    }
   }
  } else {
   while(j->got<j->need) {
    ssize_t n=read(j->fd,j->buf+j->got,j->need-j->got);
    if(n<0&&errno==EINTR) continue;
    if(n<=0) {if(!n||errno!=EAGAIN) eof=1;break;}
    j->got+=(size_t)n;
   }
   if(j->got==j->need) eof=1;
  }
  if(!eof) continue;
  if(id!=PAGE_COUNT) {
   if(j->got==j->need) {
    tu[id].message[0]=0;
    if(id==EDITOR) rp_editor_result((const struct rp_edit_result *)j->buf);
    else {
     int side=tu[id].side;
     if(id==BACKUP) tu[id].side=j->side;
     rp_pack(id,j->buf,1);tu[id].side=side;
    }
   }
   else strcpy(tu[id].message,"Information unavailable");
   tu[id].loading=0;free(j->buf);j->buf=NULL;
   if(id==NETWORK) net_test=0;
  }
  close(j->fd);j->fd=-1;
  /* Child has finished writing. Reap without blocking the GUI. */
  int status;pid_t r=waitpid(j->pid,&status,WNOHANG);
  if(!r) {j->fd=-1;j->need=j->got=0;continue;}
  j->pid=0;changed=1;
  rp_after_job(id);
 }
 static uint64_t last;
 uint64_t now=rp_now_ms();
 if(now-last>=2000) {
  last=now;
  if(tu[MONITOR].opened) rp_refresh(MONITOR);
 }
 return changed;
}

enum { P_NONE,P_OPEN,P_SAVEAS,P_SEARCH,P_DNS,P_CONNECT,P_BROWSE };
static const char *const tool_titles[]={"System monitor","Log viewer","Network diagnostics",
 "Partition manager","Text editor","File rescue"};
static const char *const buttons[][7]={
 {"Refresh",NULL},{"List","Reload","Search",NULL},{"Refresh","DNS","Connect",NULL},
 {"Refresh","Mounts",NULL},{"Open","Save","Save as","New",NULL},
 {"Source","Destination","Select","Copy","Cancel","Path",NULL}
};
static const struct {const char *en,*ja;} tool_words[]={
 {"System monitor","システムモニター"},{"Log viewer","ログビューア"},
 {"Network diagnostics","ネットワーク診断"},{"Partition manager","パーティション管理"},
 {"Text editor","テキストエディタ"},{"File rescue","ファイル救出"},
 {"Refresh","更新"},{"List","一覧"},{"Reload","再読込"},{"Search","検索"},
 {"DNS","DNS"},{"Connect","接続"},{"Open","開く"},{"Save","保存"},
 {"Save as","名前を付けて保存"},{"New","新規"},{"Source","コピー元"},
 {"Destination","コピー先"},{"Copy","コピー"},{"Cancel","取消"},
 {"Confirm","確認"},{"Discard changes?","変更を破棄しますか？"},
 {"Select","選択"},{"Path","パス"},{"Mounts","マウント一覧"},
 {"Replace existing file?","既存ファイルを上書きしますか？"},
 {"Start copy without overwriting?","上書きせずコピーを開始しますか？"},
 {"Enter path","パスを入力"},{"Search text","検索文字列"},
 {"Host or IPv4 address","ホスト名または IPv4"},{"Host and port (e.g. example.org 80)","ホストとポート"},
 {"Loading","読込中"},{"Unavailable","利用できません"},{"Processes","プロセス"},
 {"CPU","CPU"},{"Memory","メモリ"},{"Uptime","稼働時間"},
 {"Source directory","コピー元ディレクトリ"},{"Destination directory","コピー先ディレクトリ"},
 {"No entries","項目なし"},{"Read only","読み取り専用"},{"Selected","選択"},
 {"Unsaved","未保存"},{"Use arrows to select, Enter to open","矢印で選択、Enter で開く"},
 {"Tab: actions  Arrows: navigate  Esc: close","Tab: 操作  矢印: 移動  Esc: 閉じる"},
 {"Space: select  Enter: enter directory  Backspace: parent","Space: 選択  Enter: 開く  Backspace: 親"},
 {"Enter: confirm  Esc: cancel","Enter: 確認  Esc: 取消"}
};
static const char *rp_tr(const char *s) {
 if(ui_ja) for(size_t i=0;i<sizeof tool_words/sizeof tool_words[0];i++)
  if(!strcmp(s,tool_words[i].en)) return tool_words[i].ja;
 return s;
}
static void tl(int x,int y,const char *s,int scale,uint32_t color,int limit) {
 label(x,y,rp_tr(s),scale,color,limit);
}
static int rp_button_count(int id) {
 int n=0;while(n<7&&buttons[id-MONITOR][n]) n++;return n;
}
static void rp_button_box(int id,int i,int *x,int *w) {
 int n=rp_button_count(id);*w=(880-(n-1)*10)/n;*x=40+i*(*w+10);
}
static void tool_open(int id) {
 rp_jobs_init();int pending=jobs[id].pid>0;
 memset(&tu[id],0,sizeof tu[id]);tu[id].opened=1;tu[id].bar=-1;tu[id].detail=-1;
 if(id==EDITOR) {
  if(!ed.text) ed.text=malloc(RP_EDIT_MAX+1);
  if(ed.text) ed.text[0]=0;
  ed.len=ed.pos=ed.top=ed.dirty=ed.discard=0;ed.path[0]=0;memset(&ed_ime,0,sizeof ed_ime);
 } else if(id==BACKUP) {
  strcpy(tu[id].source,"/");strcpy(tu[id].dest,"/");selected_count=0;
  rp_refresh(id);
 } else rp_refresh(id);
 if(pending) {tu[id].restart=1;tu[id].loading=1;}
}
static int tool_can_close(int id) {
 if(id==EDITOR&&(tu[id].loading||jobs[id].pid>0)) return 0;
 if(id==EDITOR&&ed.dirty) {tu[id].confirm=C_CLOSE;return 0;}
 return 1;
}
static void tool_close(int id) {
 if(id<MONITOR) return;
 tu[id].opened=0;
 if(id==EDITOR) {free(ed.text);memset(&ed,0,sizeof ed);}
 if(id==BACKUP&&jobs[PAGE_COUNT].pid>0) kill(jobs[PAGE_COUNT].pid,SIGTERM);
}
static void tool_shutdown(void) {
 rp_jobs_init();
 for(int i=MONITOR;i<=PAGE_COUNT;i++) if(jobs[i].pid>0) {
  kill(jobs[i].pid,SIGTERM);
  if(jobs[i].fd>=0) close(jobs[i].fd);
  free(jobs[i].buf);
 }
 free(ed.text);ed.text=NULL;
}
static void rp_browser_select(void);
static void rp_prompt(int id,int kind,const char *initial) {
 tu[id].prompt=kind;tu[id].confirm=0;
 memset(&prompt_ime[id],0,sizeof prompt_ime[id]);
 if(initial) {
  size_t n=strlen(initial);
  if(n>=sizeof tu[id].input) n=sizeof tu[id].input-1;
  memmove(tu[id].input,initial,n);tu[id].input[n]=0;
 } else tu[id].input[0]=0;
}
static void rp_save_request(const char *path) {
 if(!path[0]) {strcpy(tu[EDITOR].message,"No file path");return;}
 rp_editor_job(E_PROBE,path);
}
static void rp_action(int id,int a) {
 struct rp_ui *u=&tu[id];u->message[0]=0;
 if(u->loading) return;
 if(id==MONITOR) {rp_refresh(id);return;}
 if(id==PARTITIONS) {
  if(a==0) rp_refresh(id);
  else if(a==1) {storage_offset=0;wm_open(STORAGE);}
  return;
 }
 if(id==LOGS) {
  if(a==0) {u->detail=-1;u->cursor=u->top=0;rp_refresh(id);}
  if(a==1) {rp_refresh(id);}
  if(a==2) rp_prompt(id,P_SEARCH,"");
 } else if(id==NETWORK) {
  if(a==0) {net_test=0;rp_refresh(id);}
  if(a==1) rp_prompt(id,P_DNS,u->host);
  if(a==2) {char b[300];snprintf(b,sizeof b,"%.255s %d",u->host,u->port?u->port:80);rp_prompt(id,P_CONNECT,b);}
 } else if(id==EDITOR) {
  u->bar=-1;
  if(a==0) {if(ed.dirty) u->confirm=C_OPEN;else rp_prompt(id,P_OPEN,ed.path);}
  if(a==1) {if(ed.path[0]) rp_save_request(ed.path);else rp_prompt(id,P_SAVEAS,"");}
  if(a==2) rp_prompt(id,P_SAVEAS,ed.path);
  if(a==3) {
   if(ed.dirty) u->confirm=C_NEW;
   else {if(ed.text) ed.text[0]=0;ed.len=ed.pos=ed.top=0;ed.path[0]=0;}
  }
 } else if(id==BACKUP) {
  if(a==0||a==1) {u->side=a;u->cursor=u->top=0;rp_refresh(id);}
  if(a==2) rp_browser_select();
  if(a==3) {
   if(jobs[PAGE_COUNT].pid>0) return;
   if(!selected_count) strcpy(u->message,"Select source entries first");
   else u->confirm=C_COPY;
  }
  if(a==4&&jobs[PAGE_COUNT].pid>0) kill(jobs[PAGE_COUNT].pid,SIGTERM);
  if(a==5) rp_prompt(id,P_BROWSE,u->side?u->dest:u->source);
 }
}
static void rp_confirm(int id,int yes) {
 struct rp_ui *u=&tu[id];int c=u->confirm;u->confirm=0;
 if(!yes) return;
 if(c==C_CLOSE) {ed.dirty=0;wm_close();}
 else if(c==C_REPLACE) {
  rp_editor_job(E_REPLACE,u->input);
 } else if(c==C_NEW) {
  if(ed.text) ed.text[0]=0;
  ed.len=ed.pos=ed.top=ed.dirty=0;ed.path[0]=0;
 } else if(c==C_OPEN) rp_prompt(id,P_OPEN,ed.path);
 else if(c==C_COPY) rp_copy_start();
}
static void rp_submit(int id) {
 struct rp_ui *u=&tu[id];int p=u->prompt;u->prompt=0;
 if(p==P_OPEN) {
  rp_editor_job(E_LOAD,u->input);
 } else if(p==P_SAVEAS) rp_save_request(u->input);
 else if(p==P_SEARCH) {
  if(!u->input[0]||u->detail<0) return;
  char *found=strstr(logs.text,u->input);
  if(!found) {strcpy(u->message,"No match");return;}
  int line=0;for(char *s=logs.text;s<found;s++) if(*s=='\n') line++;
  u->top=u->cursor=line;
 } else if(p==P_BROWSE) {
  if(u->input[0]!='/') {strcpy(u->message,"Enter an absolute path");return;}
  snprintf(u->side?u->dest:u->source,PATH_MAX,"%s",u->input);
  u->cursor=u->top=0;if(!u->side) selected_count=0;
  rp_refresh(BACKUP);
 } else if(p==P_DNS||p==P_CONNECT) {
  char host[256],extra;int port=80;
  int n=sscanf(u->input,"%255s %d %c",host,&port,&extra);
  if(n<1||n>2||port<1||port>65535) {strcpy(u->message,"Invalid host or port");return;}
  strcpy(u->host,host);u->port=port;net_test=p==P_DNS?1:2;rp_refresh(id);
 }
}
static char rp_keychar(unsigned code,int shift) {
 static const char letters[KEY_MAX+1]={
  [KEY_A]='a',[KEY_B]='b',[KEY_C]='c',[KEY_D]='d',[KEY_E]='e',[KEY_F]='f',
  [KEY_G]='g',[KEY_H]='h',[KEY_I]='i',[KEY_J]='j',[KEY_K]='k',[KEY_L]='l',
  [KEY_M]='m',[KEY_N]='n',[KEY_O]='o',[KEY_P]='p',[KEY_Q]='q',[KEY_R]='r',
  [KEY_S]='s',[KEY_T]='t',[KEY_U]='u',[KEY_V]='v',[KEY_W]='w',[KEY_X]='x',
  [KEY_Y]='y',[KEY_Z]='z',[KEY_1]='1',[KEY_2]='2',[KEY_3]='3',[KEY_4]='4',
  [KEY_5]='5',[KEY_6]='6',[KEY_7]='7',[KEY_8]='8',[KEY_9]='9',[KEY_0]='0',
  [KEY_SPACE]=' ',[KEY_MINUS]='-',[KEY_EQUAL]='=',[KEY_LEFTBRACE]='[',
  [KEY_RIGHTBRACE]=']',[KEY_BACKSLASH]='\\',[KEY_SEMICOLON]=';',
  [KEY_APOSTROPHE]='\'',[KEY_GRAVE]='`',[KEY_COMMA]=',',[KEY_DOT]='.',[KEY_SLASH]='/'
 };
 char c=code<=KEY_MAX?letters[code]:0;
 if(shift&&c>='a'&&c<='z') return c-'a'+'A';
 if(shift&&c) {
  const char *a="1234567890-=[]\\;',./`",*b="!@#$%^&*()_+{}|:\"<>?~",*p=strchr(a,c);
  if(p) return b[p-a];
 }
 return c;
}

static size_t rp_edit_top(void) {
 if(!ed.text) return 0;
 if(ed.pos<ed.top) ed.top=rp_line_start(ed.pos);
 size_t p=ed.top;
 for(int i=0;i<12&&p<ed.len;i++) {p=rp_line_end(p);if(p<ed.len) p++;}
 if(ed.pos>=p&&p<ed.len) {
  p=rp_line_start(ed.pos);
  for(int i=0;i<11&&p;i++) p=rp_line_start(p-1);
  ed.top=p;
 }
 return ed.top;
}
static void rp_editor_scroll(int direction) {
 if(!ed.text) return;
 if(direction>0) {
  for(int i=0;i<3&&ed.top<ed.len;i++) {
   size_t end=rp_line_end(ed.top);ed.top=end<ed.len?end+1:end;
  }
  if(ed.pos<ed.top) ed.pos=ed.top;
 } else {
  for(int i=0;i<3&&ed.top;i++) ed.top=rp_line_start(ed.top-1);
  size_t p=ed.top,last=p;
  for(int i=0;i<12&&p<ed.len;i++) {
   last=p;size_t end=rp_line_end(p);p=end<ed.len?end+1:end;
  }
  if(ed.pos>=p&&p<ed.len) ed.pos=last;
 }
}
static int rp_cell_width(uint32_t cp) {return cp>127?18:10;}
static void rp_edit_draw(void) {
 rect(40,174,880,307,0x073968);
 if(!ed.text) {tl(52,185,"Unavailable",2,white,30);return;}
 size_t p=rp_edit_top();
 for(int row=0;row<12;row++) {
  int x=50,y=181+row*22;
  size_t end=rp_line_end(p),start=p;
  /* Horizontally scroll the cursor line when it exceeds the viewport. */
  if(ed.pos>=p&&ed.pos<=end) {
   int width=0;const char *s=ed.text+p;
   while((size_t)(s-ed.text)<ed.pos) {uint32_t cp=utf8_next(&s);width+=rp_cell_width(cp);}
   while(width>835&&start<ed.pos) {
    const char *q=ed.text+start;uint32_t cp=utf8_next(&q);
    width-=rp_cell_width(cp);start=(size_t)(q-ed.text);
   }
  }
  const char *s=ed.text+start;
  while((size_t)(s-ed.text)<end&&x<900) {
   if((size_t)(s-ed.text)==ed.pos) rect(x,y,2,19,white);
   const char *old=s;uint32_t cp=utf8_next(&s);int w=rp_cell_width(cp);
   if(cp=='\t') {x+=40;continue;}
   char glyph[8]={0};size_t n=(size_t)(s-old);if(n<sizeof glyph) memcpy(glyph,old,n);
   label(x,y,glyph,2,white,1);x+=w;
  }
  if(ed.pos==end) rect(x,y,2,19,white);
  if(end==ed.len) break;
  p=end+1;
 }
 if(ed_ime.on) {
  tl(50,459,"日本語",2,pale,8);
  label(125,459,ed_ime.choice>=0?ed_ime.candidates[ed_ime.choice]:ed_ime.kana,2,white,60);
 }
}
static int rp_text_lines(const char *text,int target,char *out,size_t cap) {
 const char *p=text;int line=0;
 while(*p&&line<target) if(*p++=='\n') line++;
 if(line<target) {out[0]=0;return 0;}
 size_t n=0;
 while(*p&&*p!='\n'&&n+1<cap) {
  unsigned char c=(unsigned char)*p++;
  if(c=='\t') {for(int i=0;i<4&&n+1<cap;i++) out[n++]=' ';}
  else if(c>=32&&c!=127) out[n++]=(char)c;
 }
 out[n]=0;return *p=='\n'||n>0;
}
static int rp_rows(int id) {
 struct rp_ui *u=&tu[id];
 if(id==MONITOR) return mon.nproc;
 if(id==LOGS) {
  if(u->detail<0) return logs.count;
  int n=1;for(const char *p=logs.text;*p;p++) if(*p=='\n') n++;
  return n;
 }
 if(id==NETWORK) return nnet;
 if(id==PARTITIONS) return nblocks;
 if(id==BACKUP) return browsers[u->side].count;
 return 0;
}
static int rp_row_y(int id) {return id==MONITOR?224:177;}
static int rp_visible(int id) {return (480-rp_row_y(id))/23;}
static void tool_draw(int id) {
 struct rp_ui *u=&tu[id];
 tl(40,61,tool_titles[id-MONITOR],5,white,32);
 for(int i=0;i<rp_button_count(id);i++) {
  int x,w;rp_button_box(id,i,&x,&w);
  rect(x,119,w,34,u->bar==i?hover:panel);
  tl(x+10,127,buttons[id-MONITOR][i],2,white,26);
 }
 if(id==EDITOR) {
  rp_edit_draw();
  if(ed.path[0]) label(40,155,ed.path,2,pale,65);
  if(ed.dirty) tl(770,155,"Unsaved",2,pale,15);
 } else {
  if(id==MONITOR) {
   char b[256];
   snprintf(b,sizeof b,ui_ja?"CPU %.1f%%   コア %d   稼働時間 %.0f秒":
    "CPU %.1f%%   Cores %d   Uptime %.0fs",mon.cpu,mon.cores,mon.uptime);
   tl(40,163,b,2,white,78);
   unsigned long used=mon.memtotal>=mon.available?mon.memtotal-mon.available:0;
   snprintf(b,sizeof b,ui_ja?"メモリ %lu / %lu KiB   空き %lu KiB   利用可能 %lu KiB   %.1f%%":
    "Memory %lu / %lu KiB   Free %lu KiB   Available %lu KiB   %.1f%%",
    used,mon.memtotal,mon.memfree,mon.available,mon.memtotal?100.0*used/mon.memtotal:0);
   label(40,190,b,2,pale,85);
  } else if(id==LOGS) {
   label(40,155,u->detail<0?"Log files":logs.paths[u->detail],2,pale,75);
  } else if(id==PARTITIONS) tl(40,155,"Read only",2,pale,30);
  else if(id==BACKUP) {
   tl(40,157,u->side?"Destination directory":"Source directory",2,pale,32);
   label(320,157,u->side?u->dest:u->source,2,pale,48);
  }
  int count=rp_rows(id),y=rp_row_y(id),vis=rp_visible(id);
  if(u->cursor>=count) u->cursor=count?count-1:0;
  if(u->top>=count) u->top=0;
  if(u->top>u->cursor) u->top=u->cursor;
  if(u->cursor>=u->top+vis) u->top=u->cursor-vis+1;
  for(int row=0;row<vis&&row+u->top<count;row++) {
   int i=row+u->top,py=y+row*23;char b[512]="";
   rect(40,py,880,22,i==u->cursor&&u->bar<0?hover:panel);
   if(id==MONITOR) snprintf(b,sizeof b,"%d   %c   %s",mon.proc[i].pid,mon.proc[i].state,mon.proc[i].name);
   if(id==LOGS) {
    if(u->detail<0) snprintf(b,sizeof b,"%s",logs.paths[i]);
    else rp_text_lines(logs.text,i,b,sizeof b);
   }
   if(id==NETWORK) snprintf(b,sizeof b,"%s",net_lines[i]);
   if(id==PARTITIONS) {
    struct rp_block *v=&blocks[i];
    snprintf(b,sizeof b,"%s  %s  %llu MiB  %s  %s  free %llu MiB",
     v->part?"  part":"disk",v->name,v->bytes/1048576,v->fs,
     v->mounted?v->mount:"unmounted",v->avail/1048576);
   }
   if(id==BACKUP) {
    struct rp_browser *br=&browsers[u->side];
    int sel=0;
    if(!u->side) for(int k=0;k<selected_count;k++) if(!strcmp(selections[k],br->entry[i].name)) sel=1;
    snprintf(b,sizeof b,"%s  %s  %s",sel?"[x]":"[ ]",br->entry[i].dir?"DIR":"FILE",br->entry[i].name);
   }
   label(49,py+4,b,2,white,100);
  }
  if(!count) tl(49,y+6,"No entries",2,pale,30);
  if((id==MONITOR&&!mon.available_proc)||(id==PARTITIONS&&!blocks_available)||
     (id==NETWORK&&!net_available&&!count)) tl(49,y+6,"Unavailable",2,white,30);
  if(id==BACKUP&&browsers[u->side].error)
   label(49,y+6,strerror(browsers[u->side].error),2,white,60);
  if(id==LOGS&&u->detail>=0&&logs.error) label(50,y+6,strerror(logs.error),2,white,60);
  if(id==BACKUP&&jobs[PAGE_COUNT].pid>0) {
   int width=copy_status.total?(int)(850.0*copy_status.bytes/copy_status.total):0;
   if(width>850) width=850;
   rect(40,478,850,5,panel);rect(40,478,width,5,pale);
  }
 }
 if(u->loading) tl(40,490,"Loading",2,pale,30);
 else if(u->message[0]) label(40,490,u->message,2,white,80);
 else tl(40,505,id==BACKUP?"Space: select  Enter: enter directory  Backspace: parent":
   "Tab: actions  Arrows: navigate  Esc: close",2,pale,75);
 if(u->prompt||u->confirm) {
  rect(185,196,590,128,0x063f79);rect(187,198,586,124,panel);
  const char *title="Enter path";
  if(u->prompt==P_SEARCH) title="Search text";
  if(u->prompt==P_DNS) title="Host or IPv4 address";
  if(u->prompt==P_CONNECT) title="Host and port (e.g. example.org 80)";
  if(u->confirm==C_CLOSE||u->confirm==C_NEW||u->confirm==C_OPEN) title="Discard changes?";
  if(u->confirm==C_REPLACE) title="Replace existing file?";
  if(u->confirm==C_COPY) title="Start copy without overwriting?";
  tl(207,210,title,3,white,45);
  if(u->prompt) {
   rect(207,243,546,30,0x073968);label(214,249,u->input,2,white,72);
   if(prompt_ime[id].on) label(214,264,prompt_ime[id].choice>=0?
    prompt_ime[id].candidates[prompt_ime[id].choice]:prompt_ime[id].kana,1,pale,65);
  }
  rect(207,280,170,32,0x174b76);tl(218,286,"Confirm",2,white,20);
  rect(390,280,170,32,0x174b76);tl(401,286,"Cancel",2,white,20);
 }
}
static void rp_select_move(int id,int delta) {
 struct rp_ui *u=&tu[id];int count=rp_rows(id);u->bar=-1;
 u->cursor+=delta;if(u->cursor<0) u->cursor=0;
 if(u->cursor>=count) u->cursor=count?count-1:0;
}
static void rp_parent(char *path) {
 if(!strcmp(path,"/")) return;
 char *p=strrchr(path,'/');
 if(p==path) path[1]=0;else if(p) *p=0;
}
static void rp_browser_enter(void) {
 struct rp_ui *u=&tu[BACKUP];struct rp_browser *b=&browsers[u->side];
 if(u->loading||u->cursor>=b->count||!b->entry[u->cursor].dir) return;
 char *path=u->side?u->dest:u->source,tmp[PATH_MAX];
 if(snprintf(tmp,sizeof tmp,"%s%s%s",path,strcmp(path,"/")?"/":"",b->entry[u->cursor].name)>=(int)sizeof tmp) return;
 strcpy(path,tmp);u->cursor=u->top=0;
 if(!u->side) selected_count=0;
 rp_refresh(BACKUP);
}
static void rp_browser_select(void) {
 struct rp_ui *u=&tu[BACKUP];struct rp_browser *b=&browsers[0];
 if(u->side||u->loading||u->cursor>=b->count) return;
 const char *name=b->entry[u->cursor].name;
 for(int i=0;i<selected_count;i++) if(!strcmp(selections[i],name)) {
  memmove(selections+i,selections+i+1,(size_t)(selected_count-i-1)*sizeof selections[0]);selected_count--;return;
 }
 if(selected_count<RP_SELECTION) strcpy(selections[selected_count++],name);
}
static void tool_key(int id,unsigned code,int value) {
 struct rp_ui *u=&tu[id];
 if(code==KEY_LEFTSHIFT||code==KEY_RIGHTSHIFT) {u->shift=value!=0;return;}
 if(code==KEY_LEFTCTRL||code==KEY_RIGHTCTRL) {u->ctrl=value!=0;return;}
 if(value!=1&&value!=2) return;
 if(u->loading) return;
 if(u->confirm) {
  if(code==KEY_ENTER||code==KEY_KPENTER) rp_confirm(id,1);
  else if(code==KEY_ESC||code==KEY_N) rp_confirm(id,0);
  return;
 }
 if(u->prompt) {
  struct rp_ime_state previous;rp_ime_get(&previous);rp_ime_set(&prompt_ime[id]);
  prompt_target=id;ime_sink=rp_prompt_cp;
  int consumed=ime_input(code,value,rp_keychar(code,u->shift),u->ctrl,0);
  ime_sink=NULL;rp_ime_get(&prompt_ime[id]);rp_ime_set(&previous);
  if(consumed) return;
  if(code==KEY_ESC) {u->prompt=0;return;}
  if(code==KEY_ENTER||code==KEY_KPENTER) {rp_submit(id);return;}
  size_t n=strlen(u->input);
  if(code==KEY_BACKSPACE&&n) {
   n--;while(n&&((unsigned char)u->input[n]&192)==128) n--;
   u->input[n]=0;
  }
  else {char c=rp_keychar(code,u->shift);if(c&&n+1<sizeof u->input) {u->input[n]=c;u->input[n+1]=0;}}
  return;
 }
 if(id==EDITOR&&u->bar<0) {
  struct rp_ime_state terminal_ime;rp_ime_get(&terminal_ime);rp_ime_set(&ed_ime);
  ime_sink=rp_insert_cp;
  char ch=rp_keychar(code,u->shift);
  int consumed=ime_input(code,value,ch,u->ctrl,0);
  ime_sink=NULL;rp_ime_get(&ed_ime);rp_ime_set(&terminal_ime);
  if(consumed) return;
  if(code==KEY_ESC) {wm_close();return;}
  if(code==KEY_TAB) {u->bar=0;return;}
  if(u->ctrl&&code==KEY_S) {rp_action(id,1);return;}
  if(u->ctrl&&code==KEY_O) {rp_action(id,0);return;}
  if(u->ctrl) return;
  if(code==KEY_BACKSPACE&&ed.pos&&ed.text) {
   size_t prev=rp_prev(ed.pos);memmove(ed.text+prev,ed.text+ed.pos,ed.len-ed.pos+1);
   ed.len-=ed.pos-prev;ed.pos=prev;ed.dirty=1;
  } else if(code==KEY_DELETE&&ed.pos<ed.len&&ed.text) {
   size_t next=rp_next(ed.pos);memmove(ed.text+ed.pos,ed.text+next,ed.len-next+1);
   ed.len-=next-ed.pos;ed.dirty=1;
  } else if(code==KEY_ENTER||code==KEY_KPENTER) rp_insert_bytes("\n",1);
  else if(code==KEY_LEFT||code==KEY_RIGHT||code==KEY_UP||code==KEY_DOWN||code==KEY_HOME||code==KEY_END) rp_edit_move(code);
  else if(ch) rp_insert_bytes(&ch,1);
  return;
 }
 if(code==KEY_ESC) {wm_close();return;}
 if(code==KEY_TAB) {u->bar++;if(u->bar>=rp_button_count(id)) u->bar=-1;return;}
 if(u->loading) return;
 if(code==KEY_UP) rp_select_move(id,-1);
 else if(code==KEY_DOWN) rp_select_move(id,1);
 else if(code==KEY_PAGEUP) rp_select_move(id,-rp_visible(id));
 else if(code==KEY_PAGEDOWN) rp_select_move(id,rp_visible(id));
 else if((code==KEY_ENTER||code==KEY_KPENTER)&&u->bar>=0) rp_action(id,u->bar);
 else if(code==KEY_ENTER&&id==LOGS&&u->detail<0) {
  u->detail=u->cursor;u->cursor=u->top=0;rp_refresh(id);
 } else if(code==KEY_ENTER&&id==BACKUP) rp_browser_enter();
 else if(code==KEY_SPACE&&id==BACKUP) rp_browser_select();
 else if(code==KEY_BACKSPACE&&id==BACKUP) {
  rp_parent(u->side?u->dest:u->source);u->cursor=u->top=0;
  if(!u->side) selected_count=0;
  rp_refresh(id);
 } else if(code==KEY_ENTER&&id==EDITOR) u->bar=-1;
}
static void tool_click(int id) {
 struct rp_ui *u=&tu[id];
 if(u->prompt||u->confirm) {
  if(my>=280&&my<314&&mx>=207&&mx<377) {
   if(u->confirm) rp_confirm(id,1);else rp_submit(id);
  } else if(my>=280&&my<314&&mx>=390&&mx<560) {
   if(u->confirm) rp_confirm(id,0);else u->prompt=0;
  }
  return;
 }
 if(u->loading) return;
 if(my>=119&&my<153) {
  for(int i=0;i<rp_button_count(id);i++) {
   int x,w;rp_button_box(id,i,&x,&w);
   if(mx>=x&&mx<x+w) {u->bar=i;rp_action(id,i);return;}
  }
 }
 if(id==EDITOR&&my>=181&&my<467&&ed.text) {
  u->bar=-1;size_t p=ed.top;
  int row=(my-181)/22;
  while(row--&&p<ed.len) {size_t e=rp_line_end(p);p=e<ed.len?e+1:e;}
  size_t end=rp_line_end(p);int x=50;
  while(p<end) {
   const char *s=ed.text+p;uint32_t cp=utf8_next(&s);int w=rp_cell_width(cp);
   if(x+w/2>=mx) break;
   x+=w;p=(size_t)(s-ed.text);
  }
  ed.pos=p;return;
 }
 int y=rp_row_y(id);
 if(id!=EDITOR&&my>=y&&my<480) {
  int i=u->top+(my-y)/23;
  if(i>=rp_rows(id)) return;
  uint64_t now=rp_now_ms();
  int same=i==u->last_row&&u->last_click&&now-u->last_click<400;
  u->last_row=i;u->last_click=now;u->cursor=i;u->bar=-1;
  if(id==LOGS&&u->detail<0) {u->detail=i;u->cursor=u->top=0;rp_refresh(id);}
  else if(id==BACKUP&&same&&browsers[u->side].entry[i].dir) rp_browser_enter();
 }
}
