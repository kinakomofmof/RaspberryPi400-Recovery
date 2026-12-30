/* Copy only regular files and directories. Never follow source links or overwrite. */
struct rp_copy_event {uint64_t bytes,total;int done,errors;char message[160];};
static volatile sig_atomic_t rp_cancel;
static void rp_cancel_signal(int sig) {(void)sig;rp_cancel=1;}
static int rp_copy_fd=-1;
static struct rp_copy_event ce;
static void rp_copy_report(const char *msg,int done) {
 ce.done=done;snprintf(ce.message,sizeof ce.message,"%s",msg);
 if(rp_copy_fd>=0) {
  const char *p=(const char *)&ce;size_t n=sizeof ce;
  while(n) {ssize_t w=write(rp_copy_fd,p,n);if(w<0&&errno==EINTR) continue;
   if(w<=0) break;
   p+=w;n-=(size_t)w;}
 }
}
static int rp_copy_walk(int src,int dst,const char *name,int depth,int measure) {
 if(rp_cancel||depth>32) return -1;
 struct stat st;
 if(fstatat(src,name,&st,AT_SYMLINK_NOFOLLOW)) return -1;
 if(S_ISREG(st.st_mode)) {
  if(measure) {
   if(st.st_size<0||UINT64_MAX-ce.total<(uint64_t)st.st_size) return -1;
   ce.total+=(uint64_t)st.st_size;return 0;
  }
  int in=openat(src,name,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
  if(in<0) return -1;
  struct stat actual;
  if(fstat(in,&actual)||!S_ISREG(actual.st_mode)) {close(in);return -1;}
  int out=openat(dst,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
  if(out<0) {close(in);return -1;}
  char b[65536];int failed=0;uint64_t copied=0,reported=ce.bytes;
  while(!rp_cancel) {
   ssize_t n=read(in,b,sizeof b);if(n<0&&errno==EINTR) continue;
   if(n<0) {failed=1;break;}if(!n) break;
   size_t at=0;while(at<(size_t)n) {
    ssize_t w=write(out,b+at,(size_t)n-at);
    if(w<0&&errno==EINTR) continue;
    if(w<=0) {failed=1;break;}at+=(size_t)w;
   }
   ce.bytes+=at;copied+=at;if(failed) break;
   if(ce.bytes-reported>=262144) {rp_copy_report(name,0);reported=ce.bytes;}
  }
  if(rp_cancel||copied!=(uint64_t)actual.st_size) failed=1;
  if(!failed&&fchmod(out,actual.st_mode&0777)) failed=1;
  if(close(out)) failed=1;
  close(in);
  if(failed) unlinkat(dst,name,0);
  return failed?-1:0;
 }
 if(!S_ISDIR(st.st_mode)) return 1; /* Skip links and special files. */
 int in=openat(src,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(in<0) return -1;
 int out=-1;
 if(!measure) {
  if(mkdirat(dst,name,0700)) {close(in);return -1;}
  out=openat(dst,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
  if(out<0) {close(in);return -1;}
 }
 DIR *d=fdopendir(in);if(!d) {close(in);if(out>=0) close(out);return -1;}
 struct dirent *de;int failed=0;
 while(!rp_cancel&&(de=readdir(d))) {
  if(!strcmp(de->d_name,".")||!strcmp(de->d_name,"..")) continue;
  int r=rp_copy_walk(dirfd(d),out,de->d_name,depth+1,measure);
  if(r<0||(!measure&&r>0)) {
   failed=1;if(!measure) {ce.errors++;rp_copy_report(de->d_name,0);}
  }
 }
 closedir(d);
 if(out>=0) {fchmod(out,st.st_mode&0777);close(out);}
 return failed||rp_cancel?-1:0;
}
#define RP_SELECTION 64
static void rp_copy_run(const char *source,const char *dest,char names[RP_SELECTION][NAME_MAX+1],int count) {
 memset(&ce,0,sizeof ce);rp_cancel=0;
 signal(SIGTERM,rp_cancel_signal);
 int src=open(source,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 int dst=open(dest,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
 if(src<0||dst<0) {rp_copy_report("Cannot open source or destination",1);goto finish;}
 char sr[PATH_MAX],dr[PATH_MAX];
 if(!realpath(source,sr)||!realpath(dest,dr)) {rp_copy_report("Cannot resolve paths",1);goto finish;}
 for(int i=0;i<count;i++) {
  char full[PATH_MAX];struct stat st;
  if(fstatat(src,names[i],&st,AT_SYMLINK_NOFOLLOW)) {ce.errors++;continue;}
  if(!S_ISDIR(st.st_mode)) continue;
  if(snprintf(full,sizeof full,"%s%s%s",sr,strcmp(sr,"/")?"/":"",names[i])>=(int)sizeof full) {ce.errors++;continue;}
  size_t sl=strlen(full);
  if(!strcmp(full,dr)||(!strncmp(full,dr,sl)&&dr[sl]=='/')) {
   rp_copy_report("Destination is inside a selected directory",1);goto finish;
  }
 }
 for(int i=0;i<count;i++) if(rp_copy_walk(src,-1,names[i],0,1)<0) ce.errors++;
 struct statvfs v;
 if(ce.errors||fstatvfs(dst,&v)||ce.total>(uint64_t)v.f_bavail*v.f_frsize) {
  rp_copy_report("Preflight failed or insufficient space",1);goto finish;
 }
 rp_copy_report("Copying",0);
 for(int i=0;i<count&&!rp_cancel;i++) {
  int r=rp_copy_walk(src,dst,names[i],0,0);
  if(r) {
   ce.errors++;char msg[160];
   snprintf(msg,sizeof msg,"%.90s: %.55s",names[i],r>0?"link or special file skipped":strerror(errno));
   rp_copy_report(msg,0);
  }
 }
 char summary[160];
 if(rp_cancel) strcpy(summary,"Cancelled");
 else if(ce.errors) snprintf(summary,sizeof summary,"Copy completed with %d error(s)",ce.errors);
 else snprintf(summary,sizeof summary,"Copy complete: %llu bytes",(unsigned long long)ce.bytes);
 rp_copy_report(summary,1);
finish:
 if(src>=0) close(src);
 if(dst>=0) close(dst);
}
