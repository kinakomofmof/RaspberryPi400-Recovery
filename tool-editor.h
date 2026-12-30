/* UTF-8 editor with bounded storage. The terminal and editor keep separate IME state. */
#define RP_EDIT_MAX (1024*1024)
static struct {
 char *text;size_t len,pos,top;int dirty,discard;
 char path[PATH_MAX];
} ed;
struct rp_ime_state {
 int on,choice,count;
 char roman[128],kana[512],candidates[32][256];
};
static struct rp_ime_state ed_ime;
static void rp_ime_get(struct rp_ime_state *s) {
 s->on=ime_on;s->choice=ime_choice;s->count=ime_count;
 memcpy(s->roman,ime_roman,sizeof s->roman);memcpy(s->kana,ime_kana,sizeof s->kana);
 memcpy(s->candidates,ime_candidates,sizeof s->candidates);
}
static void rp_ime_set(const struct rp_ime_state *s) {
 ime_on=s->on;ime_choice=s->choice;ime_count=s->count;
 memcpy(ime_roman,s->roman,sizeof s->roman);memcpy(ime_kana,s->kana,sizeof s->kana);
 memcpy(ime_candidates,s->candidates,sizeof s->candidates);
}
static int rp_utf_valid(const unsigned char *s,size_t n) {
 for(size_t i=0;i<n;) {
  unsigned c=s[i++],v,min;int k;
  if(c<128) {if(!c||(c<32&&c!='\n'&&c!='\r'&&c!='\t')) return 0;continue;}
  if(c>=0xc2&&c<=0xdf) {k=1;v=c&31;min=128;}
  else if(c>=0xe0&&c<=0xef) {k=2;v=c&15;min=2048;}
  else if(c>=0xf0&&c<=0xf4) {k=3;v=c&7;min=65536;}
  else return 0;
  if(i+(size_t)k>n) return 0;
  while(k--) {unsigned t=s[i++];if((t&192)!=128) return 0;v=(v<<6)|(t&63);}
  if(v<min||v>0x10ffff||(v>=0xd800&&v<=0xdfff)) return 0;
 }
 return 1;
}
static size_t rp_prev(size_t pos) {
 if(!pos) return 0;
 pos--;while(pos&&((unsigned char)ed.text[pos]&192)==128) pos--;
 return pos;
}
static size_t rp_next(size_t pos) {
 if(pos>=ed.len) return ed.len;
 pos++;while(pos<ed.len&&((unsigned char)ed.text[pos]&192)==128) pos++;
 return pos;
}
static void rp_insert_bytes(const char *s,size_t n) {
 if(!ed.text||ed.len+n>RP_EDIT_MAX) return;
 memmove(ed.text+ed.pos+n,ed.text+ed.pos,ed.len-ed.pos+1);
 memcpy(ed.text+ed.pos,s,n);ed.pos+=n;ed.len+=n;ed.dirty=1;
}
static size_t rp_encode_cp(uint32_t c,unsigned char b[4]) {
 size_t n;
 if(c<128) {b[0]=c;n=1;}
 else if(c<2048) {b[0]=0xc0|(c>>6);b[1]=0x80|(c&63);n=2;}
 else if(c<65536) {b[0]=0xe0|(c>>12);b[1]=0x80|((c>>6)&63);b[2]=0x80|(c&63);n=3;}
 else if(c<=0x10ffff) {b[0]=0xf0|(c>>18);b[1]=0x80|((c>>12)&63);b[2]=0x80|((c>>6)&63);b[3]=0x80|(c&63);n=4;}
 else return 0;
 return n;
}
static void rp_insert_cp(uint32_t c) {
 unsigned char b[4];size_t n=rp_encode_cp(c,b);
 if(n) rp_insert_bytes((const char *)b,n);
}
static int rp_editor_load(const char *path) {
 int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);struct stat st;
 if(fd<0) return -1;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<0||st.st_size>RP_EDIT_MAX) {
  close(fd);errno=EINVAL;return -1;
 }
 size_t len=(size_t)st.st_size;char *tmp=malloc(len+1);
 if(!tmp) {close(fd);return -1;}
 size_t at=0;
 while(at<len) {ssize_t n=read(fd,tmp+at,len-at);if(n<0&&errno==EINTR) continue;if(n<=0) break;at+=(size_t)n;}
 close(fd);tmp[at]=0;
 if(at!=len||!rp_utf_valid((unsigned char *)tmp,at)) {free(tmp);errno=EINVAL;return -1;}
 if(!ed.text) ed.text=malloc(RP_EDIT_MAX+1);
 if(!ed.text) {free(tmp);return -1;}
 memcpy(ed.text,tmp,at+1);free(tmp);
 ed.len=at;ed.pos=ed.top=0;ed.dirty=0;
 snprintf(ed.path,sizeof ed.path,"%s",path);return 0;
}
/* Atomic replacement in the same directory. Caller must confirm an existing target. */
static int rp_editor_save(const char *path,int replace) {
 struct stat st;int exists=lstat(path,&st)==0;
 if(exists&&(!replace||!S_ISREG(st.st_mode))) {errno=EEXIST;return -1;}
 if(!exists&&errno!=ENOENT) return -1;
 char tmp[PATH_MAX];
 if(snprintf(tmp,sizeof tmp,"%s.rp-XXXXXX",path)>=(int)sizeof tmp) {errno=ENAMETOOLONG;return -1;}
 int fd=mkstemp(tmp);if(fd<0) return -1;
 int failed=0;size_t at=0;
 if(fchmod(fd,exists?(st.st_mode&0777):0600)) failed=1;
 while(!failed&&at<ed.len) {
  ssize_t n=write(fd,ed.text+at,ed.len-at);
  if(n<0&&errno==EINTR) continue;
  if(n<=0) failed=1;else at+=(size_t)n;
 }
 if(!failed&&fsync(fd)) failed=1;
 if(close(fd)) failed=1;
 if(!failed) {
  if(replace&&exists) failed=rename(tmp,path)!=0;
  else {failed=link(tmp,path)!=0;if(!failed) unlink(tmp);}
 }
 if(failed) {int e=errno;unlink(tmp);errno=e;return -1;}
 snprintf(ed.path,sizeof ed.path,"%s",path);ed.dirty=0;return 0;
}
static size_t rp_line_start(size_t p) {
 while(p&&ed.text[p-1]!='\n') p--;
 return p;
}
static size_t rp_line_end(size_t p) {
 while(p<ed.len&&ed.text[p]!='\n') p++;
 return p;
}
static void rp_edit_move(unsigned code) {
 if(!ed.text) return;
 if(code==KEY_LEFT) ed.pos=rp_prev(ed.pos);
 else if(code==KEY_RIGHT) ed.pos=rp_next(ed.pos);
 else if(code==KEY_HOME) ed.pos=rp_line_start(ed.pos);
 else if(code==KEY_END) ed.pos=rp_line_end(ed.pos);
 else if(code==KEY_UP||code==KEY_DOWN) {
  size_t start=rp_line_start(ed.pos),col=ed.pos-start,dest;
  if(code==KEY_UP) {if(!start) return;dest=rp_line_start(start-1);}
  else {size_t end=rp_line_end(ed.pos);if(end==ed.len) return;dest=end+1;}
  size_t end=rp_line_end(dest);
  size_t target=dest+col;if(target>end) target=end;
  while(target>dest&&target<ed.len&&((unsigned char)ed.text[target]&192)==128) target--;
  ed.pos=target;
 }
}
