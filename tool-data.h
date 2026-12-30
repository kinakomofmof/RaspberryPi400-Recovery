/* Bounded Linux information readers. All paths are optional in initramfs. */
#include <sys/socket.h>
#include <sys/klog.h>
#include <sys/statfs.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <sys/param.h>
#include <sys/un.h>
#include <sys/vfs.h>
#include <sys/mount.h>
#include <mntent.h>
#include <sys/sysinfo.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <net/if.h>
#include <time.h>
#include <stdint.h>

#define RP_ROWS 256
#define RP_LOG_BYTES (128*1024)
static int rp_readlinefile(const char *path,char *buf,size_t cap) {
 int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK);
 if(fd<0) return -1;
 ssize_t n=read(fd,buf,cap-1);int e=errno;close(fd);errno=e;
 if(n<0) return -1;
 buf[n]=0;return 0;
}
static unsigned long long rp_number(const char *path) {
 char b[80];return rp_readlinefile(path,b,sizeof b)?0:strtoull(b,NULL,10);
}
struct rp_proc {int pid;char name[64],state;};
struct rp_monitor {
 unsigned long long total, idle;double cpu,uptime;
 unsigned long memtotal,memfree,available;int cores,nproc;
 struct rp_proc proc[RP_ROWS];int available_proc;
};
static struct rp_monitor mon;
static void rp_monitor_read(void) {
 char b[4096];FILE *f=fopen("/proc/stat","r");
 mon.cores=0;
 if(f) {
  unsigned long long a[8]={0};
  if(fgets(b,sizeof b,f)&&sscanf(b,"cpu %llu %llu %llu %llu %llu %llu %llu %llu",
    &a[0],&a[1],&a[2],&a[3],&a[4],&a[5],&a[6],&a[7])>=4) {
   unsigned long long total=0,idle=a[3]+a[4];
   for(int i=0;i<8;i++) total+=a[i];
   if(mon.total&&total>mon.total&&idle>=mon.idle)
    mon.cpu=100.0*(1.0-(double)(idle-mon.idle)/(total-mon.total));
   mon.total=total;mon.idle=idle;
  }
  while(fgets(b,sizeof b,f)) if(!strncmp(b,"cpu",3)&&isdigit((unsigned char)b[3])) mon.cores++;
  fclose(f);
 } else {mon.total=0;mon.cpu=0;}
 mon.memtotal=mon.memfree=mon.available=0;
 f=fopen("/proc/meminfo","r");
 if(f) {while(fgets(b,sizeof b,f)) {
  if(sscanf(b,"MemTotal: %lu",&mon.memtotal)==1) continue;
  if(sscanf(b,"MemFree: %lu",&mon.memfree)==1) continue;
  if(sscanf(b,"MemAvailable: %lu",&mon.available)==1) continue;
 } fclose(f);}
 mon.uptime=-1;
 if(!rp_readlinefile("/proc/uptime",b,sizeof b)) mon.uptime=strtod(b,NULL);
 mon.nproc=0;mon.available_proc=0;
 DIR *d=opendir("/proc");
 if(!d) return;
 mon.available_proc=1;struct dirent *de;
 while((de=readdir(d))&&mon.nproc<RP_ROWS) {
  if(!isdigit((unsigned char)de->d_name[0])) continue;
  char *end;long pid=strtol(de->d_name,&end,10);
  if(*end||pid<=0||pid>INT_MAX) continue;
  char path[80];snprintf(path,sizeof path,"/proc/%ld/stat",pid);
  if(rp_readlinefile(path,b,sizeof b)) continue;
  char *l=strchr(b,'('),*r=strrchr(b,')');
  if(!l||!r||r<=l||r[1]!=' '||!r[2]) continue;
  struct rp_proc *p=&mon.proc[mon.nproc++];p->pid=(int)pid;p->state=r[2];
  size_t len=(size_t)(r-l-1);if(len>=sizeof p->name) len=sizeof p->name-1;
  memcpy(p->name,l+1,len);p->name[len]=0;
 }
 closedir(d);
}

struct rp_block {char name[64],fs[32],mount[PATH_MAX];unsigned long long bytes,avail;int part,mounted;};
static struct rp_block blocks[RP_ROWS];static int nblocks,blocks_available;
static void rp_probe_fs(struct rp_block *b) {
 char path[80];unsigned char data[2048];struct stat st;
 snprintf(path,sizeof path,"/dev/%.63s",b->name);
 int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
 if(fd<0) return;
 ssize_t n=0;
 if(!fstat(fd,&st)&&S_ISBLK(st.st_mode)) n=pread(fd,data,sizeof data,0);
 close(fd);
 if(n>=1082&&data[1080]==0x53&&data[1081]==0xef) strcpy(b->fs,"ext");
 else if(n>=11&&!memcmp(data+3,"NTFS    ",8)) strcpy(b->fs,"ntfs");
 else if(n>=11&&!memcmp(data+3,"EXFAT   ",8)) strcpy(b->fs,"exfat");
 else if(n>=4&&!memcmp(data,"XFSB",4)) strcpy(b->fs,"xfs");
 else if(n>=90&&(!memcmp(data+54,"FAT",3)||!memcmp(data+82,"FAT",3))) strcpy(b->fs,"fat");
}
static void rp_blocks_read(void) {
 nblocks=0;blocks_available=0;
 DIR *d=opendir("/sys/class/block");if(!d) return;
 blocks_available=1;struct dirent *de;char path[PATH_MAX],buf[128];
 while((de=readdir(d))&&nblocks<RP_ROWS) {
  if(de->d_name[0]=='.'||strlen(de->d_name)>=sizeof blocks[0].name) continue;
  struct rp_block *b=&blocks[nblocks++];memset(b,0,sizeof *b);
  strcpy(b->name,de->d_name);strcpy(b->fs,"unknown");
  snprintf(path,sizeof path,"/sys/class/block/%s/size",b->name);
  unsigned long long sectors=rp_number(path);
  b->bytes=sectors<=UINT64_MAX/512?sectors*512:0;
  snprintf(path,sizeof path,"/sys/class/block/%s/partition",b->name);
  b->part=rp_readlinefile(path,buf,sizeof buf)==0;
  rp_probe_fs(b);
 }
 closedir(d);
 FILE *f=setmntent("/proc/mounts","r");
 if(!f) return;
 struct mntent *m;
 while((m=getmntent(f))) for(int i=0;i<nblocks;i++) {
  struct rp_block *b=&blocks[i];
  snprintf(path,sizeof path,"/dev/%.63s",b->name);
  if(strcmp(path,m->mnt_fsname)) continue;
  b->mounted=1;snprintf(b->fs,sizeof b->fs,"%s",m->mnt_type);
  snprintf(b->mount,sizeof b->mount,"%s",m->mnt_dir);
  struct statvfs st;
  if(!statvfs(b->mount,&st)) b->avail=(unsigned long long)st.f_bavail*st.f_frsize;
 }
 endmntent(f);
}

static char net_lines[RP_ROWS][256];static int nnet,net_available;
static void rp_net_line(const char *s) {
 if(nnet<RP_ROWS) snprintf(net_lines[nnet++],256,"%.255s",s);
}
static void rp_network_read(void) {
 nnet=0;net_available=0;
 struct ifaddrs *all=NULL;
 if(!getifaddrs(&all)) {
  net_available=1;
  for(struct ifaddrs *p=all;p&&nnet<RP_ROWS;p=p->ifa_next) {
   if(!p->ifa_addr) continue;
   char b[256],addr[INET6_ADDRSTRLEN];int family=p->ifa_addr->sa_family;
   if(family==AF_PACKET) {
    struct sockaddr_ll *s=(struct sockaddr_ll *)p->ifa_addr;
    char mac[64]="";size_t pos=0;
    for(int i=0;i<s->sll_halen&&i<8;i++)
     pos+=(size_t)snprintf(mac+pos,sizeof mac-pos,"%s%02x",i?":":"",s->sll_addr[i]);
    snprintf(b,sizeof b,"%s  %s  %s",p->ifa_name,(p->ifa_flags&IFF_UP)?"UP":"DOWN",mac);
   } else if(family==AF_INET||family==AF_INET6) {
    void *a=family==AF_INET?(void *)&((struct sockaddr_in *)p->ifa_addr)->sin_addr:
      (void *)&((struct sockaddr_in6 *)p->ifa_addr)->sin6_addr;
    if(!inet_ntop(family,a,addr,sizeof addr)) continue;
    snprintf(b,sizeof b,"  %s  %s",p->ifa_name,addr);
   } else continue;
   rp_net_line(b);
  }
  freeifaddrs(all);
 }
 FILE *f=fopen("/proc/net/route","r");char line[512],dev[64];unsigned long dest,gw;
 if(f) {
  while(fgets(line,sizeof line,f)) if(sscanf(line,"%63s %lx %lx",dev,&dest,&gw)==3&&!dest&&gw) {
   struct in_addr a={.s_addr=(uint32_t)gw};char ip[INET_ADDRSTRLEN],out[256];
   if(inet_ntop(AF_INET,&a,ip,sizeof ip)) {
    snprintf(out,sizeof out,"Gateway  %s  %s",dev,ip);rp_net_line(out);
   }
  }
  fclose(f);
 }
 f=fopen("/etc/resolv.conf","r");
 if(f) {while(fgets(line,sizeof line,f)) if(!strncmp(line,"nameserver",10)) {
  line[strcspn(line,"\r\n")]=0;rp_net_line(line);
 } fclose(f);}
}

/* Resolve one requested name using the configured DNS server, with bounded wait.
   No NSS modules or external commands are needed. */
static int rp_dns(const char *host,struct sockaddr_storage *out) {
 struct sockaddr_in *v4=(struct sockaddr_in *)out;
 memset(out,0,sizeof *out);v4->sin_family=AF_INET;
 if(inet_pton(AF_INET,host,&v4->sin_addr)==1) return 0;
 if(!host[0]||strlen(host)>253) return -1;
 char server[128]="",line[256];FILE *f=fopen("/etc/resolv.conf","r");
 if(f) {while(fgets(line,sizeof line,f)) if(sscanf(line,"nameserver %127s",server)==1) break;fclose(f);}
 struct sockaddr_storage ns={0};socklen_t sl;int family;
 struct sockaddr_in *s4=(struct sockaddr_in *)&ns;
 struct sockaddr_in6 *s6=(struct sockaddr_in6 *)&ns;
 if(inet_pton(AF_INET,server,&s4->sin_addr)==1) {
  family=AF_INET;s4->sin_family=family;s4->sin_port=htons(53);sl=sizeof *s4;
 } else if(inet_pton(AF_INET6,server,&s6->sin6_addr)==1) {
  family=AF_INET6;s6->sin6_family=family;s6->sin6_port=htons(53);sl=sizeof *s6;
 } else return -1;
 unsigned char q[512]={0x52,0x50,1,0,0,1},ans[2048];size_t n=12;
 const char *p=host;
 while(*p) {
  const char *end=strchr(p,'.');size_t len=end?(size_t)(end-p):strlen(p);
  if(!len||len>63||n+len+6>sizeof q) return -1;
  q[n++]=(unsigned char)len;
  for(size_t i=0;i<len;i++) {
   if(!isalnum((unsigned char)p[i])&&p[i]!='-'&&p[i]!='_') return -1;
   q[n++]=(unsigned char)p[i];
  }
  if(!end) break;
  p=end+1;
 }
 q[n++]=0;q[n++]=0;q[n++]=1;q[n++]=0;q[n++]=1;
 int fd=socket(family,SOCK_DGRAM|SOCK_CLOEXEC,0);if(fd<0) return -1;
 int result=-1;
 if(!connect(fd,(struct sockaddr *)&ns,sl)&&send(fd,q,n,0)==(ssize_t)n) {
  struct pollfd po={fd,POLLIN,0};
  if(poll(&po,1,2500)>0) {
   ssize_t z=recv(fd,ans,sizeof ans,0);
   if(z>=12&&ans[0]==q[0]&&ans[1]==q[1]&&(ans[2]&0x80)&&!(ans[3]&15)) {
    size_t at=12;
    unsigned questions=(ans[4]<<8)|ans[5],answers=(ans[6]<<8)|ans[7];
    for(unsigned i=0;i<questions&&at<(size_t)z;i++) {
     while(at<(size_t)z&&ans[at]) {
      if((ans[at]&0xc0)==0xc0) {at+=2;goto question_end;}
      size_t l=ans[at++];if(l>63||at+l>(size_t)z) goto done_dns;at+=l;
     }
     at++;
question_end: at+=4;
    }
    for(unsigned i=0;i<answers&&at+12<=(size_t)z;i++) {
     if((ans[at]&0xc0)==0xc0) at+=2;
     else {
      while(at<(size_t)z&&ans[at]) {
       size_t l=ans[at++];if(l>63||at+l>(size_t)z) goto done_dns;at+=l;
      } at++;
     }
     if(at+10>(size_t)z) break;
     unsigned type=(ans[at]<<8)|ans[at+1],cls=(ans[at+2]<<8)|ans[at+3];
     unsigned len=(ans[at+8]<<8)|ans[at+9];at+=10;
     if(at+len>(size_t)z) break;
     if(type==1&&cls==1&&len==4) {
      memset(out,0,sizeof *out);v4->sin_family=AF_INET;memcpy(&v4->sin_addr,ans+at,4);
      result=0;break;
     }
     at+=len;
    }
   }
  }
 }
done_dns: close(fd);return result;
}
static int rp_connect(const char *host,int port) {
 struct sockaddr_storage ss;
 if(rp_dns(host,&ss)) return -1;
 struct sockaddr_in *s=(struct sockaddr_in *)&ss;s->sin_port=htons((uint16_t)port);
 int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);if(fd<0) return -1;
 int r=connect(fd,(struct sockaddr *)s,sizeof *s);
 if(r<0&&errno==EINPROGRESS) {
  struct pollfd p={fd,POLLOUT,0};r=poll(&p,1,3000);
  int e=0;socklen_t n=sizeof e;
  if(r<=0||getsockopt(fd,SOL_SOCKET,SO_ERROR,&e,&n)||e) r=-1;else r=0;
 }
 close(fd);return r;
}
