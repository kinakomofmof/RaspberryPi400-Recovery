/* Recovery tools use the existing logical viewport and window manager. */
#include "tool-data.h"
#include "tool-editor.h"
#include "tool-backup.h"
#define RP_LOGS 64
#define RP_BROWSER 256
struct rp_logs {
 int count,error;char paths[RP_LOGS][512];
 char text[RP_LOG_BYTES+1];
};
struct rp_browser {
 int count,error;struct {char name[NAME_MAX+1];int dir;} entry[RP_BROWSER];
};
static struct rp_logs logs;
static struct rp_browser browsers[2];
static void rp_log_list_dir(const char *path,int depth) {
 if(depth>2||logs.count>=RP_LOGS) return;
 DIR *d=opendir(path);if(!d) return;
 struct dirent *e;
 while((e=readdir(d))&&logs.count<RP_LOGS) {
  if(e->d_name[0]=='.') continue;
  char p[512];struct stat st;
  if(snprintf(p,sizeof p,"%s/%s",path,e->d_name)>=(int)sizeof p||lstat(p,&st)) continue;
  if(S_ISDIR(st.st_mode)) rp_log_list_dir(p,depth+1);
  else if(S_ISREG(st.st_mode)) strcpy(logs.paths[logs.count++],p);
 }
 closedir(d);
}
static void rp_logs_read(int index) {
 if(index<0) {
  memset(&logs,0,sizeof logs);strcpy(logs.paths[logs.count++],"dmesg");
  rp_log_list_dir("/var/log",0);
  const char *extra[]={"/run/log/boot.log","/run/initramfs/initramfs.debug","/var/log/boot.log"};
  for(size_t i=0;i<sizeof extra/sizeof extra[0]&&logs.count<RP_LOGS;i++) {
   struct stat st;if(lstat(extra[i],&st)||!S_ISREG(st.st_mode)) continue;
   int dup=0;for(int j=0;j<logs.count;j++) if(!strcmp(logs.paths[j],extra[i])) dup=1;
   if(!dup) strcpy(logs.paths[logs.count++],extra[i]);
  }
  return;
 }
 logs.text[0]=0;logs.error=0;
 if(index>=logs.count) {logs.error=ENOENT;return;}
 if(!index) {
  int n=klogctl(3,logs.text,RP_LOG_BYTES);
  if(n<0) {logs.error=errno;return;}
  logs.text[n]=0;return;
 }
 int fd=open(logs.paths[index],O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
 if(fd<0) {logs.error=errno;return;}
 struct stat st;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)) {logs.error=EINVAL;close(fd);return;}
 if(st.st_size>RP_LOG_BYTES) lseek(fd,st.st_size-RP_LOG_BYTES,SEEK_SET);
 size_t at=0;
 while(at<RP_LOG_BYTES) {
  ssize_t n=read(fd,logs.text+at,RP_LOG_BYTES-at);
  if(n<0&&errno==EINTR) continue;
  if(n<=0) {if(n<0) logs.error=errno;break;}at+=(size_t)n;
 }
 logs.text[at]=0;close(fd);
}
static int rp_browser_cmp(const void *a,const void *b) {
 const typeof(browsers[0].entry[0]) *x=a,*y=b;
 if(x->dir!=y->dir) return y->dir-x->dir;
 return strcmp(x->name,y->name);
}
static void rp_browser_read(int side,const char *path) {
 struct rp_browser *b=&browsers[side];memset(b,0,sizeof *b);
 DIR *d=opendir(path);if(!d) {b->error=errno;return;}
 struct dirent *e;
 while((e=readdir(d))&&b->count<RP_BROWSER) {
  if(!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")) continue;
  struct stat st;
  if(fstatat(dirfd(d),e->d_name,&st,AT_SYMLINK_NOFOLLOW)) continue;
  if(!S_ISREG(st.st_mode)&&!S_ISDIR(st.st_mode)) continue;
  strcpy(b->entry[b->count].name,e->d_name);
  b->entry[b->count++].dir=S_ISDIR(st.st_mode);
 }
 closedir(d);qsort(b->entry,b->count,sizeof b->entry[0],rp_browser_cmp);
}
#include "tool-ui.h"
