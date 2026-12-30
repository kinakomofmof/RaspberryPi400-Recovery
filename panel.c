#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <dirent.h>
#include <limits.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <signal.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/fs.h>
#include "typeface.h"
#include "jp-font-map.h"
extern const unsigned char rp_jp_font[];

enum { W=960,H=540, RP_MAX_INPUT=32, MAX_FILES=256 };
static const uint32_t bg=0x0755a0, panel=0x1167b5, hover=0x2380ce,
 white=0xffffff, pale=0xbcdcf5, dark=0x063f79;
static uint32_t view_canvas[H][W], desktop_canvas[H][W];
static uint32_t (*canvas)[W]=view_canvas;
static struct fb_var_screeninfo vi;
static struct fb_fix_screeninfo fi;
static unsigned char *fb;
static size_t fbsize;
static int fbfd=-1, fds[RP_MAX_INPUT], nfds, mx=480,my=136;
static double pointer_x=480,pointer_y=136;
static const char *preview_path;
static int page, focus, modal, selected, offset, filecount, copying, storage_offset;
static int ui_ja;
static char cwd[PATH_MAX]="/", clip[PATH_MAX], notice[160];
static struct dirent **files;
enum { HOME, FILES, STORAGE, SYSTEM, RECOVERY, POWER, TERMINAL,
       MONITOR, LOGS, NETWORK, PARTITIONS, EDITOR, BACKUP, PAGE_COUNT };
enum { NONE, REBOOT, OFF, DELETE_FILE };

static void rect(int x,int y,int w,int h,uint32_t c) {
 int x1=x<0?0:x,y1=y<0?0:y,x2=x+w>W?W:x+w,y2=y+h>H?H:y+h;
 for(int j=y1;j<y2;j++) for(int i=x1;i<x2;i++) canvas[j][i]=c;
}
static uint32_t blend(uint32_t under,uint32_t over,int alpha);
static uint32_t utf8_next(const char **s) {
 const unsigned char *p=(const unsigned char *)*s;
 uint32_t c=*p++;
 if(c<128) {*s=(const char *)p;return c;}
 int n=c>=0xf0?3:c>=0xe0?2:c>=0xc2?1:0;
 if(!n) {*s=(const char *)p;return 0xfffd;}
 c&=(1u<<(6-n))-1;
 for(int i=0;i<n;i++) {
  if((*p&0xc0)!=0x80) {*s=(const char *)p;return 0xfffd;}
  c=(c<<6)|(*p++&63);
 }
 *s=(const char *)p;return c;
}
static int jp_draw(int x,int y,uint32_t cp,int size,uint32_t fg) {
 size_t lo=0,hi=sizeof jp_codes/sizeof jp_codes[0];
 while(lo<hi) {
  size_t mid=lo+(hi-lo)/2;
  if(jp_codes[mid]<cp) lo=mid+1;else hi=mid;
 }
 if(lo>=sizeof jp_codes/sizeof jp_codes[0]||jp_codes[lo]!=cp) return 0;
 const unsigned char *g=rp_jp_font+lo*24*24;
 for(int dy=0;dy<size;dy++) for(int dx=0;dx<size;dx++) {
  int px=x+dx,py=y+dy;
  if(px<0||px>=W||py<0||py>=H) continue;
  int a=g[(dy*24/size)*24+dx*24/size];
  if(a) canvas[py][px]=blend(canvas[py][px],fg,a);
 }
 return 1;
}
static const char *translate(const char *s) {
 static const struct {const char *en,*ja;} words[]={
  {"Choose an option","オプションを選択"},{"File browser","ファイル一覧"},
  {"Storage information","ストレージ情報"},{"System information","システム情報"},
  {"Recovery options","回復オプション"},{"Power options","電源オプション"},
  {"Terminal","端末"},{"Files","ファイル"},{"Storage","ストレージ"},
  {"System","システム"},{"Recovery","回復"},{"Power","電源"},{"Terminal","端末"},
  {"Browse and manage files","ファイルの閲覧と操作"},
  {"Volumes and mount information","ボリュームとマウント情報"},
  {"Hardware and kernel information","ハードウェアとカーネル情報"},
  {"Open recovery workspace","回復用の画面を開く"},{"Restart or shut down","再起動または電源を切る"},
  {"Open an ash window","ash の端末を開く"},{"BACK","戻る"},{"Close","閉じる"},
  {"Restart","再起動"},{"Shut down","電源を切る"},{"Restart the device","本体を再起動"},
  {"Power off the device","本体の電源を切る"},{"Open terminal","端末を開く"},
  {"Confirm","確認"},{"Cancel","キャンセル"},{"Restart device?","再起動しますか？"},
  {"Shut down device?","電源を切りますか？"},{"Delete selected file?","選択したファイルを削除しますか？"},
  {"UP","上へ"},{"COPY","コピー"},{"MOVE","移動"},{"PASTE","貼付"},{"DELETE","削除"},
  {"KERNEL","カーネル"},{"ARCHITECTURE","アーキテクチャ"},
  {"Open an ash terminal inside RecoveryPanel.","RecoveryPanel 内で ash 端末を開きます。"},
  {"Closing the terminal returns to this screen.","端末を閉じるとこの画面に戻ります。"},
  {"Raspberry Pi 400  /  Recovery environment","Raspberry Pi 400  /  回復環境"},
  {"ARROWS / TAB  SELECT     ENTER  OPEN","矢印 / Tab  選択     Enter  開く"},
  {"ESC  BACK","Esc  戻る"},{"NO BLOCK FILESYSTEMS MOUNTED","マウント済みのブロック機器はありません"}
  ,{"System monitor","システムモニター"},{"Log viewer","ログビューア"},
  {"Network diagnostics","ネットワーク診断"},{"Partition manager","パーティション管理"},
  {"Text editor","テキストエディタ"},{"File rescue","ファイル救出"},
  {"More tools  >","その他のツール  >"},{"<  Previous","<  前へ"},
  {"CPU and memory usage","CPU とメモリの使用状況"},{"Browse system logs","システムログを閲覧"},
  {"Interfaces and connectivity","接続とインターフェース"},
  {"Inspect block devices","ブロック機器を確認"},{"Edit UTF-8 text","UTF-8 テキストを編集"},
  {"Copy files to safe storage","ファイルを別の場所へコピー"}
 };
 if(ui_ja) for(size_t i=0;i<sizeof words/sizeof words[0];i++)
  if(!strcmp(s,words[i].en)) return words[i].ja;
 return s;
}
static void label(int x,int y,const char *s,int scale,uint32_t color,int limit) {
 s=translate(s);
 static int left[95],right[95],initialized;
 if(!initialized) {
  for(int c=0;c<95;c++) {
   left[c]=64;right[c]=-1;
   for(int r=0;r<64;r++) for(int b=0;b<64;b++) if(typeface[c][r][b]>4) {
    if(b<left[c]) left[c]=b;
    if(b>right[c]) right[c]=b;
   }
  }
  initialized=1;
 }
 /* The source is 44px Noto Sans. Resample with area supersampling. */
 double factor=7.5*scale/44.0;
 for(int n=0;*s&&n<limit;n++) {
  uint32_t ch=utf8_next(&s);
  if(ch>126) {
   int size=8*scale;
   if(jp_draw(x,y, ch,size,color)) {x+=size+1;continue;}
  }
  if(ch<32||ch>126) ch='?';
  int c=(int)ch-32;
  if(ch==' '||right[c]<left[c]) {x+=(int)(12*factor+0.5);continue;}
  int width=(int)((right[c]-left[c]+1)*factor+0.999);
  for(int r=0;r<9*scale;r++) for(int b=0;b<width;b++) {
   int a=0,px=x+b,py=y+r;
   for(int sy=0;sy<4;sy++) for(int sx=0;sx<4;sx++) {
    int gy=(int)(48.0+(r+(sy+0.5)/4.0-7*scale)/factor);
    int gx=(int)(left[c]+(b+(sx+0.5)/4.0)/factor);
    if(gy>=0&&gy<64&&gx>=0&&gx<64) a+=typeface[c][gy][gx];
   }
   a=(a+8)/16;
   if(!a||px<0||px>=W||py<0||py>=H) continue;
   uint32_t old=canvas[py][px],v=0;
   for(int shift=0;shift<=16;shift+=8) {
    unsigned f=(color>>shift)&255, z=(old>>shift)&255;
    v|=((f*a+z*(255-a)+127)/255)<<shift;
   }
   canvas[py][px]=v;
  }
  x+=width+(int)(2.5*factor+0.75);
 }
}
static uint32_t blend(uint32_t under,uint32_t over,int alpha);
static void back(void);
static void click(void);
static void wm_close(void);
static void wm_open(int id);
static void wm_terminal_done(void);
#include "terminal.h"
#include "tools.h"
static uint32_t channel(unsigned v,struct fb_bitfield b) {
 if(!b.length) return 0;
 return ((v*((1u<<b.length)-1)+127)/255)<<b.offset;
}
static uint32_t pixel(uint32_t c) {
 return channel((c>>16)&255,vi.red)|channel((c>>8)&255,vi.green)|
 channel(c&255,vi.blue)|(vi.transp.length?((1u<<vi.transp.length)-1)<<vi.transp.offset:0);
}
/* Pointer polygon in logical UI coordinates. The outline stays visible on
   both light and dark backgrounds. It is composited only when presenting. */
static int pointer_inside(double x,double y) {
 static const double p[][2]={{0,0},{0,19},{5,14},{8,22},{12,20},
                             {9,13},{16,13},{0,0}};
 int inside=0;
 for(int i=0,j=6;i<7;j=i++) {
  if((p[i][1]>y)!=(p[j][1]>y) &&
     x<(p[j][0]-p[i][0])*(y-p[i][1])/(p[j][1]-p[i][1])+p[i][0])
   inside=!inside;
 }
 return inside;
}
static uint32_t blend(uint32_t under,uint32_t over,int alpha) {
 uint32_t out=0;
 for(int s=0;s<=16;s+=8)
  out|=((((under>>s)&255)*(255-alpha)+((over>>s)&255)*alpha+127)/255)<<s;
 return out;
}
static uint32_t cursor_pixel(uint32_t base,double x,double y) {
 if(x < -1 || y < -1 || x > 19 || y > 25) return base;
 int fill=0,edge=0;
 for(int j=0;j<4;j++) for(int i=0;i<4;i++) {
  double u=x+(i+0.5)/4.0-0.5,v=y+(j+0.5)/4.0-0.5;
  if(pointer_inside(u,v)) {
   fill++;
   if(pointer_inside(u-1.2,v)&&pointer_inside(u+1.2,v)&&
      pointer_inside(u,v-1.2)&&pointer_inside(u,v+1.2)) edge++;
  }
 }
 return blend(blend(base,0x172638,fill*255/16),white,edge*255/16);
}
static int display_open(void) {
 for(int n=0;n<2;n++) {
  char path[32]; snprintf(path,sizeof path,"/dev/fb%d",n);
  int fd=open(path,O_RDWR|O_CLOEXEC);
  if(fd<0) continue;
  if(ioctl(fd,FBIOGET_FSCREENINFO,&fi)||ioctl(fd,FBIOGET_VSCREENINFO,&vi) ||
     fi.type!=FB_TYPE_PACKED_PIXELS || fi.visual!=FB_VISUAL_TRUECOLOR ||
     (vi.bits_per_pixel!=16&&vi.bits_per_pixel!=32) ||
     !vi.xres||!vi.yres||vi.red.length>8||vi.green.length>8||
     vi.blue.length>8||vi.transp.length>8||vi.red.msb_right||
     vi.green.msb_right||vi.blue.msb_right||vi.transp.msb_right ||
     ((uint64_t)vi.xoffset+vi.xres)*(vi.bits_per_pixel/8)>fi.line_length ||
     ((uint64_t)vi.yoffset+vi.yres)*fi.line_length>fi.smem_len) {
   close(fd); continue;
  }
  fbsize=fi.smem_len;
  fb=mmap(NULL,fbsize,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
  if(fb==MAP_FAILED) {fb=NULL;close(fd);continue;}
  fbfd=fd; return 0;
 }
 return -1;
}
static void present_region(int x0,int y0,int x1,int y1) {
 if(x0<0) x0=0;
 if(y0<0) y0=0;
 if(x1>W) x1=W;
 if(y1>H) y1=H;
 if(x0>=x1||y0>=y1) return;
 unsigned sx0=(unsigned)((uint64_t)x0*vi.xres/W);
 unsigned sy0=(unsigned)((uint64_t)y0*vi.yres/H);
 unsigned sx1=(unsigned)(((uint64_t)x1*vi.xres+W-1)/W);
 unsigned sy1=(unsigned)(((uint64_t)y1*vi.yres+H-1)/H);
 uint32_t last=UINT32_MAX,v=0;
 for(unsigned y=sy0;y<sy1;y++) {
  unsigned char *row=fb+(y+vi.yoffset)*fi.line_length+vi.xoffset*(vi.bits_per_pixel/8);
  unsigned ly=(unsigned)((uint64_t)y*H/vi.yres);
  for(unsigned x=sx0;x<sx1;x++) {
   unsigned lx=(unsigned)((uint64_t)x*W/vi.xres);
   uint32_t c=canvas[ly][lx];
   if((int)lx>=mx-2&&(int)lx<=mx+21&&(int)ly>=my-2&&(int)ly<=my+27)
    c=cursor_pixel(c,(double)x*W/vi.xres-mx,(double)y*H/vi.yres-my);
   if(c!=last) {last=c;v=pixel(c);}
   if(vi.bits_per_pixel==16) {uint16_t q=(uint16_t)v; memcpy(row+2*x,&q,2);}
   else memcpy(row+4*x,&v,4);
  }
 }
}
static void present(void) {
 if(preview_path) {
  FILE *out=fopen(preview_path,"wb");
  if(!out) {perror("preview");return;}
  fprintf(out,"P6\n%d %d\n255\n",W,H);
  for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
   uint32_t c=cursor_pixel(canvas[y][x],x-mx,y-my);
   unsigned char rgb[3]={(c>>16)&255,(c>>8)&255,c&255};
   fwrite(rgb,1,3,out);
  }
  fclose(out);return;
 }
 present_region(0,0,W,H);
}
static void clear_files(void) {
 if(files) {for(int i=0;i<filecount;i++) free(files[i]);free(files);}
 files=NULL;filecount=0;
}
static void load_files(void) {
 clear_files();
 struct dirent **list=NULL;
 int n=scandir(cwd,&list,NULL,alphasort);
 if(n<0) {snprintf(notice,sizeof notice,"CANNOT OPEN DIRECTORY");return;}
 files=list;filecount=n;
 if(selected>=n) selected=n?n-1:0;
 offset=selected>9?selected-9:0;
}
static int fullpath(char *out,size_t size,const char *name) {
 int n=snprintf(out,size,"%s%s%s",cwd,strcmp(cwd,"/")?"/":"",name);
 return n>=0&&(size_t)n<size;
}
static int regular_selected(char *out) {
 struct stat st;
 return selected<filecount && fullpath(out,PATH_MAX,files[selected]->d_name) &&
        !lstat(out,&st)&&S_ISREG(st.st_mode);
}
static void icon(int x,int y,int type) {
 if(type==0) {rect(x,y+5,31,22,white);rect(x,y,14,6,white);rect(x+3,y+9,25,15,panel);}
 if(type==1) {rect(x,y,30,27,white);rect(x+3,y+3,24,16,panel);rect(x+12,y+21,6,7,panel);}
 if(type==2) {rect(x,y+2,30,24,white);rect(x+3,y+5,24,8,panel);rect(x+3,y+16,24,7,panel);}
 if(type==3) {rect(x,y,30,27,white);rect(x+3,y+3,24,21,panel);label(x+7,y+8,">",2,white,1);}
 if(type==4) {rect(x+12,y,6,17,white);rect(x+3,y+7,5,15,white);rect(x+22,y+7,5,15,white);rect(x+7,y+20,16,5,white);}
}
static void tile(int i,int x,int y,const char *title,const char *sub,int id) {
 int active=focus==i || (mx>=x&&mx<x+410&&my>=y&&my<y+78);
 rect(x,y,410,78,active?hover:panel);
 icon(x+18,y+24,id);
 label(x+65,y+16,title,3,white,24);
 label(x+65,y+47,sub,2,pale,40);
}
static const int home_pages[]={FILES,SYSTEM,RECOVERY,POWER};
static const int recovery_pages[]={TERMINAL,LOGS,NETWORK,PARTITIONS,EDITOR,BACKUP};
static void footer(const char *s) {
 rect(40,490,880,1,pale);
 label(40,507,s,2,pale,65);
}
static void draw_view(void) {
 rect(0,0,W,H,bg);
 if(page>=MONITOR) {tool_draw(page);return;}
 const char *titles[]={"Choose an option","File browser","Storage information",
                       "System information","Recovery options","Power options","Terminal"};
 label(40,61,titles[page],5,white,29);
 if(page==HOME) {
  label(40,116,"Raspberry Pi 400  /  Recovery environment",2,pale,65);
  const char *names[]={"Files","System","Recovery","Power"};
  const char *subs[]={"Browse and manage files","Hardware and kernel information",
   "Open recovery workspace","Restart or shut down"};
  const int icons[]={0,1,3,4};
  for(int i=0;i<4;i++) tile(i,40+(i%2)*450,151+(i/2)*94,names[i],subs[i],icons[i]);
  footer(notice[0]?notice:"ARROWS / TAB  SELECT     ENTER  OPEN");
 } else if(page==FILES) {
  label(40,112,cwd,2,pale,70);
  const char *actions[]={"UP","COPY","MOVE","PASTE","DELETE","BACK"};
  for(int i=0;i<6;i++) {
   rect(40+i*146,138,136,29,panel);
   label(49+i*146,146,actions[i],2,white,9);
  }
  for(int i=0;i<10&&i+offset<filecount;i++) {
   int n=i+offset; struct stat st; char path[PATH_MAX];
   int dir=fullpath(path,sizeof path,files[n]->d_name)&&!lstat(path,&st)&&S_ISDIR(st.st_mode);
   rect(40,177+i*30,880,28,n==selected?hover:panel);
   label(49,184+i*30,dir?"DIR":"FILE",2,pale,4);
   label(120,184+i*30,files[n]->d_name,2,white,65);
  }
  footer(notice[0]?notice:"ENTER  OPEN     ARROWS  SELECT     ESC  BACK");
 } else if(page==SYSTEM) {
  struct utsname u;
  if(!uname(&u)) {
   label(40,150,"KERNEL",2,pale,20);label(40,177,u.release,3,white,45);
   label(40,227,"ARCHITECTURE",2,pale,20);label(40,254,u.machine,3,white,45);
  }
  FILE *f=fopen("/proc/meminfo","r"); char line[160];
  if(f) {int y=310;while(fgets(line,sizeof line,f)&&y<390) {
   if(!strncmp(line,"MemTotal:",9)||!strncmp(line,"MemAvailable:",13)) {
    line[strcspn(line,"\n")]=0;label(40,y,line,2,white,60);y+=30;
   }
  } fclose(f);}
  rect(40,410,360,60,focus==0?hover:panel);
  label(58,427,"System monitor",3,white,24);
  footer("ESC  BACK");
 } else if(page==STORAGE) {
  struct dirent **blocks=NULL;
  int count=scandir("/sys/class/block",&blocks,NULL,alphasort), y=136, seen=0;
  if(count>0) {
   if(storage_offset>=count) storage_offset=count-1;
   for(int i=0;i<count;i++) {
    const char *name=blocks[i]->d_name;
    char path[PATH_MAX],mountpoint[180]="Unmounted",line[512],dev[180],mnt[180];
    unsigned long long sectors=0;
    int n=snprintf(path,sizeof path,"/sys/class/block/%s/size",name);
    FILE *f=n>0&&(size_t)n<sizeof path?fopen(path,"r"):NULL;
    if(f) {if(fscanf(f,"%llu",&sectors)!=1) sectors=0;fclose(f);}
    if(sectors && seen++>=storage_offset && y<460) {
     f=fopen("/proc/mounts","r");
     if(f) {while(fgets(line,sizeof line,f)) {
      if(sscanf(line,"%179s %179s",dev,mnt)==2 &&
         !strncmp(dev,"/dev/",5)&&!strcmp(dev+5,name)) {
       snprintf(mountpoint,sizeof mountpoint,"%s",mnt);break;
      }
     } fclose(f);}
     char info[420];
     snprintf(info,sizeof info,"%.80s  %llu MB  %s",name,sectors*512/1000000,mountpoint);
     label(40,y,info,2,white,90);y+=32;
    }
    free(blocks[i]);
   }
   free(blocks);
  }
  if(seen>0&&storage_offset>=seen) {storage_offset=seen-1;draw_view();return;}
  if(y==136) label(40,y,"NO BLOCK DEVICES FOUND",2,pale,50);
  footer("ARROWS  SCROLL     ESC  BACK");
 } else if(page==RECOVERY) {
  const char *names[]={"Terminal","Log viewer","Network diagnostics","Partition manager","Text editor","File rescue"};
  const char *subs[]={"Open an ash window","Browse system logs","Interfaces and connectivity",
   "Inspect block devices","Edit UTF-8 text","Copy files to safe storage"};
  const int icons[]={3,3,1,2,3,0};
  for(int i=0;i<6;i++) tile(i,40+(i%2)*450,151+(i/2)*94,names[i],subs[i],icons[i]);
  footer(notice[0]?notice:"ARROWS / TAB  SELECT     ENTER  OPEN");
 } else if(page==TERMINAL) {
  term_render();
  footer("CTRL + SPACE  JAPANESE     CTRL + SHIFT + ESC  CLOSE");
 } else {
  tile(0,40,160,"Restart","Restart the device",4);
  tile(1,490,160,"Shut down","Power off the device",4);
  if(notice[0]) label(40,270,notice,2,pale,65);
  footer("ARROWS  SELECT     ENTER  CONTINUE     ESC  BACK");
 }
 if(modal) {
  rect(190,175,580,190,dark);
  label(220,202,modal==REBOOT?"Restart device?":modal==OFF?"Shut down device?":"Delete selected file?",3,white,30);
  rect(220,255,220,48,panel);
  rect(455,255,220,48,panel);
  label(238,269,"Confirm",2,white,20);
  label(473,269,"Cancel",2,white,20);
 }
}
#include "windows.h"
static void paste_file(void) {
 char dest[PATH_MAX];
 const char *base=strrchr(clip,'/');
 if(!clip[0]||!base||!fullpath(dest,sizeof dest,base+1)) {
  snprintf(notice,sizeof notice,"NOTHING TO PASTE");return;
 }
 if(!strcmp(clip,dest)) {snprintf(notice,sizeof notice,"SAME LOCATION");return;}
 if(copying==2) {
  if(syscall(SYS_renameat2,AT_FDCWD,clip,AT_FDCWD,dest,RENAME_NOREPLACE))
   snprintf(notice,sizeof notice,"MOVE FAILED");
  else {clip[0]=0;snprintf(notice,sizeof notice,"MOVE COMPLETE");}
  load_files();return;
 }
 int in=open(clip,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
 struct stat st;
 if(in<0||fstat(in,&st)||!S_ISREG(st.st_mode)) {
  if(in>=0) close(in);
  snprintf(notice,sizeof notice,"CANNOT READ SOURCE");return;
 }
 int out=open(dest,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,st.st_mode&0777);
 if(out<0) {close(in);snprintf(notice,sizeof notice,"DESTINATION EXISTS OR CANNOT OPEN");return;}
 char buf[65536]; ssize_t n; int failed=0;
 while((n=read(in,buf,sizeof buf))>0) {
  ssize_t pos=0;
  while(pos<n) {
   ssize_t w=write(out,buf+pos,(size_t)(n-pos));
   if(w<0&&errno==EINTR) continue;
   if(w<=0) {failed=1;break;}
   pos+=w;
  }
  if(failed) break;
 }
 if(n<0) failed=1;
 if(close(out)) failed=1;
 close(in);
 if(failed) {unlink(dest);snprintf(notice,sizeof notice,"COPY FAILED");}
 else snprintf(notice,sizeof notice,"COPY COMPLETE");
 load_files();
}
static void file_action(int action) {
 char path[PATH_MAX];
 notice[0]=0;
 if(action==0) {
  if(strcmp(cwd,"/")) {
   char *slash=strrchr(cwd,'/');
   if(slash==cwd) cwd[1]=0; else if(slash) *slash=0;
  }
  selected=0;load_files();
 } else if(action==1||action==2) {
  if(regular_selected(path)) {
   strcpy(clip,path);copying=action;
   snprintf(notice,sizeof notice,action==1?"FILE COPIED TO CLIPBOARD":"FILE MARKED FOR MOVE");
  } else snprintf(notice,sizeof notice,"SELECT A REGULAR FILE");
 } else if(action==3) paste_file();
 else if(action==4) {
  if(regular_selected(path)) modal=DELETE_FILE;
  else snprintf(notice,sizeof notice,"SELECT A REGULAR FILE");
 } else if(action==5) back();
}
static void open_target(int target) {
 if(target==TERMINAL&&!wins[TERMINAL].open&&term_start()!=0) {
  snprintf(notice,sizeof notice,"CANNOT START TERMINAL");return;
 }
 int fresh=!wins[target].open;
 wm_open(target);notice[0]=0;
 if(fresh&&target==STORAGE) storage_offset=0;
 if(fresh&&target==FILES) {selected=0;load_files();}
}
static void activate(void) {
 if(modal) return;
 if(page==HOME) {
  if(focus>=0&&focus<4) open_target(home_pages[focus]);
 } else if(page==FILES && selected<filecount) {
  char path[PATH_MAX];struct stat st;
  const char *name=files[selected]->d_name;
  if(!strcmp(name,".")) return;
  if(!strcmp(name,"..")) {file_action(0);return;}
  if(fullpath(path,sizeof path,name)&&!lstat(path,&st)&&S_ISDIR(st.st_mode)) {
   strcpy(cwd,path);selected=0;notice[0]=0;load_files();
  } else snprintf(notice,sizeof notice,"USE COPY MOVE OR DELETE");
 } else if(page==POWER) modal=focus==0?REBOOT:OFF;
 else if(page==RECOVERY&&focus>=0&&focus<6) open_target(recovery_pages[focus]);
 else if(page==SYSTEM) open_target(MONITOR);
}
static void confirm(void) {
 int action=modal;modal=NONE;
 if(action==REBOOT||action==OFF) {
  sync();
  if(reboot(action==REBOOT?RB_AUTOBOOT:RB_POWER_OFF)<0)
   snprintf(notice,sizeof notice,"POWER OPERATION FAILED");
 } else if(action==DELETE_FILE) {
  char path[PATH_MAX];
  if(regular_selected(path)&&!unlink(path)) snprintf(notice,sizeof notice,"FILE DELETED");
  else snprintf(notice,sizeof notice,"DELETE FAILED");
  load_files();
 }
}
static void back(void) {
 if(modal) {modal=NONE;return;}
 wm_close();
}
static void step(int delta) {
 if(modal) return;
 if(page==FILES && filecount) {
  selected+=delta;
  if(selected<0) selected=0;
  if(selected>=filecount) selected=filecount-1;
  if(selected<offset) offset=selected;
  if(selected>=offset+10) offset=selected-9;
 } else if(page==HOME||page==RECOVERY||page==POWER) {
  int count=page==HOME?4:page==RECOVERY?6:2;
  focus=(focus+delta+count)%count;
 } else if(page==STORAGE) {
  storage_offset+=delta;
  if(storage_offset<0) storage_offset=0;
 }
}
static void click(void) {
 if(modal) {
  if(my>=255&&my<303&&mx>=220&&mx<440) confirm();
  else if(my>=255&&my<303&&mx>=455&&mx<675) back();
  return;
 }
 if(page>=MONITOR) {tool_click(page);return;}
 if(page==TERMINAL) {
  term_button(1);
  return;
 }
 if(page==HOME||page==RECOVERY) {
  int row=my>=151?(my-151)/94:-1;
  if(row>=0&&row<(page==HOME?2:3)&&(my-151)%94<78) {
   if(mx>=40&&mx<450) {focus=row*2;activate();}
   else if(mx>=490&&mx<900) {focus=row*2+1;activate();}
  }
 } else if(page==SYSTEM&&my>=410&&my<470&&mx>=40&&mx<400) {
  activate();
 } else if(page==POWER && my>=160&&my<238 && mx>=40&&mx<900) {
  focus=mx>=490;activate();
 } else if(page==FILES) {
  if(my>=138&&my<167&&mx>=40&&mx<916) {
   int a=(mx-40)/146;if(a<6) file_action(a);
  } else if(my>=177&&my<477&&mx>=40&&mx<920) {
   int i=offset+(my-177)/30;
   if(i<filecount) {
    if(i==selected) activate();
    else selected=i;
   }
  }
 }
}
static void key(unsigned code) {
 if(code==KEY_F2) {ui_ja=!ui_ja;return;}
 if(code==KEY_ESC) {back();return;}
 if(code==KEY_ENTER||code==KEY_KPENTER) {if(modal) confirm();else activate();return;}
 if(code==KEY_TAB) {step(1);return;}
 if(code==KEY_UP) step(page==HOME||page==RECOVERY?-2:-1);
 if(code==KEY_DOWN) step(page==HOME||page==RECOVERY?2:1);
 if(code==KEY_LEFT) step(-1);
 if(code==KEY_RIGHT) step(1);
 if(page==FILES && !modal) {
  if(code==KEY_BACKSPACE) file_action(0);
  if(code==KEY_C) file_action(1);
  if(code==KEY_M) file_action(2);
  if(code==KEY_V) file_action(3);
  if(code==KEY_DELETE) file_action(4);
 }
}
static void discover(void) {
 glob_t g={0};
 if(glob("/dev/input/event*",0,NULL,&g)) {globfree(&g);return;}
 for(size_t i=0;i<g.gl_pathc&&nfds<RP_MAX_INPUT;i++) {
  struct stat st;
  if(stat(g.gl_pathv[i],&st)) continue;
  int exists=0;
  for(int j=0;j<nfds;j++) {
   struct stat old;
   if(!fstat(fds[j],&old)&&old.st_rdev==st.st_rdev) exists=1;
  }
  if(exists) continue;
  int fd=open(g.gl_pathv[i],O_RDONLY|O_NONBLOCK|O_CLOEXEC);
  if(fd>=0) fds[nfds++]=fd;
 }
 globfree(&g);
}
static int hovered(void) {
 if(page==HOME||page==RECOVERY) {
  for(int i=0;i<(page==HOME?4:6);i++) {
   int x=40+(i%2)*450,y=151+(i/2)*94;
   if(mx>=x&&mx<x+410&&my>=y&&my<y+78) return i;
  }
 } else if(page==POWER && my>=160&&my<238) {
  if(mx>=40&&mx<450) return 0;
  if(mx>=490&&mx<900) return 1;
 }
 return -1;
}
static void pointer_move(int code,int value) {
 if(code!=REL_X&&code!=REL_Y) return;
 /* Gentle acceleration with fractional accumulation for slow movement. */
 double magnitude=value<0?-(double)value:(double)value;
 double gain=1.0+(magnitude>4?(magnitude-4)/32.0:0);
 if(gain>1.8) gain=1.8;
 if(code==REL_X) pointer_x+=value*gain;
 else pointer_y+=value*gain;
 if(pointer_x<0) pointer_x=0;
 if(pointer_x>W-1) pointer_x=W-1;
 if(pointer_y<0) pointer_y=0;
 if(pointer_y>H-1) pointer_y=H-1;
 mx=(int)(pointer_x+0.5);my=(int)(pointer_y+0.5);
}
int main(int argc,char **argv) {
 if(argc==3&&!strcmp(argv[1],"--preview")) {
  preview_path=argv[2];render();return 0;
 }
 if(argc==3&&!strcmp(argv[1],"--preview-ja")) {
  ui_ja=1;preview_path=argv[2];render();return 0;
 }
 if(argc==3&&!strcmp(argv[1],"--preview-terminal")) {
  const unsigned char sample[]="RecoveryPanel terminal\r\n日本語表示の確認\r\n\033[32mroot@recovery\033[0m:/# ";
  vt=vterm_new(term_rows(),term_cols());
  if(!vt) return 1;
  vterm_set_utf8(vt,1);
  vs=vterm_obtain_screen(vt);vstate=vterm_obtain_state(vt);
  vterm_screen_set_callbacks(vs,&term_callbacks,NULL);
  vterm_screen_reset(vs,1);
  vterm_input_write(vt,(const char *)sample,sizeof sample-1);
  wm_open(TERMINAL);preview_path=argv[2];render();return 0;
 }
 if(display_open()) {
  fprintf(stderr,"RecoveryPanel: no supported framebuffer: %s\n",strerror(errno));
  return 1;
 }
 discover();
 render();
 while(page>=0) {
  int tool_dirty=rp_tick();
  struct pollfd p[RP_MAX_INPUT+1];
  for(int i=0;i<nfds;i++) {p[i].fd=fds[i];p[i].events=POLLIN;p[i].revents=0;}
  p[RP_MAX_INPUT].fd=termfd;p[RP_MAX_INPUT].events=POLLIN;p[RP_MAX_INPUT].revents=0;
  /* Keep the PTY at the end of the active poll array. */
  p[nfds]=p[RP_MAX_INPUT];
  int pty_index=nfds, polled_pty=termfd;
  int r=poll(p,nfds+1,100),dirty=tool_dirty;
  int oldx=mx,oldy=my,oldhover=wm_hover();
  if(r<0) {if(errno==EINTR) continue;break;}
  if(!r) {
   static uint64_t last_discover;
   uint64_t now=rp_now_ms();
   if(now-last_discover>=2000) {discover();last_discover=now;}
   if(dirty) render();
   continue;
  }
  for(int i=nfds-1;i>=0;i--) {
   if(p[i].revents&(POLLERR|POLLHUP|POLLNVAL)) {
    close(fds[i]);fds[i]=fds[--nfds];continue;
   }
   if(!(p[i].revents&POLLIN)) continue;
   struct input_event ev[32];ssize_t n;
   while((n=read(p[i].fd,ev,sizeof ev))>0) {
    for(size_t j=0;j<(size_t)n/sizeof ev[0]&&page>=0;j++) {
     if(ev[j].type==EV_REL) {
      pointer_move(ev[j].code,ev[j].value);
      if(wm_pointer_event(ev[j].code,ev[j].value)) dirty=1;
     } else if(ev[j].type==EV_KEY && ev[j].code==BTN_LEFT &&
               (ev[j].value==0||ev[j].value==1)) {
      wm_button(ev[j].value);dirty=1;
     } else if(ev[j].type==EV_KEY && exit_pending) {
      if(ev[j].value==1&&ev[j].code==KEY_ENTER) page=-1;
      if(ev[j].value==1&&ev[j].code==KEY_ESC) exit_pending=0;
      dirty=1;
     } else if(ev[j].type==EV_KEY && ev[j].code==KEY_F2 && ev[j].value==1) {
      ui_ja=!ui_ja;dirty=1;
     } else if(ev[j].type==EV_KEY && active_win>=MONITOR && ev[j].code<BTN_MISC) {
      tool_key(active_win,ev[j].code,ev[j].value);dirty=1;
     } else if(ev[j].type==EV_KEY && active_win==TERMINAL && ev[j].code<BTN_MISC) {
      if(ev[j].value==1||ev[j].value==2) dirty=1;
      if(ev[j].code==KEY_ESC&&ev[j].value==1&&term_ctrl&&term_shift) {
       back();dirty=1;
      } else term_key(ev[j].code,ev[j].value);
     } else if(ev[j].type==EV_KEY && ev[j].value==1) {
      if(active_win<0) {
       if(ev[j].code==KEY_F1||ev[j].code==KEY_ENTER) wm_open(HOME);
       else if(ev[j].code==KEY_F2) ui_ja=!ui_ja;
      } else if(ev[j].code<BTN_MISC) key(ev[j].code);
      dirty=1;
     }
    }
    if(page<0) break;
   }
  }
  if(termfd>=0&&termfd==polled_pty&&
     (p[pty_index].revents&(POLLIN|POLLHUP|POLLERR))) {
   if(term_read()) dirty=1;
  }
  if(page>=0) {
   if(dirty||oldhover!=wm_hover()) render();
   else if(oldx!=mx||oldy!=my) {
    present_region(oldx-2,oldy-2,oldx+22,oldy+28);
    present_region(mx-2,my-2,mx+22,my+28);
   }
  }
 }
 clear_files();
 term_stop();
 tool_shutdown();
 for(int i=0;i<nfds;i++) close(fds[i]);
 munmap(fb,fbsize);close(fbfd);
 return 0;
}
