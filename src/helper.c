// Install/uninstall helper: paints /dev/fb0 while MPC app is stopped.
// usage: helper msg "line1" "line2"     paint message, exit
//        helper confirm "title" "line"  CANCEL / OK buttons, exit 0=OK 1=cancel
// by CuckooParrot & Musey
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <poll.h>
#include <time.h>
#include "font.h"
static unsigned char*mem; static int stride=3200;
static void put_ui(int ux,int uy,unsigned char r,unsigned char g,unsigned char b){
  if(ux<0||ux>=1280||uy<0||uy>=800) return;
  int fx=uy, fy=1279-ux;
  unsigned char*p=mem+(size_t)fy*stride+fx*4;
  p[0]=b;p[1]=g;p[2]=r;p[3]=255;
}
static void rect(int x,int y,int w,int h,unsigned char r,unsigned char g,unsigned char b){
  for(int j=y;j<y+h;j++) for(int i=x;i<x+w;i++) put_ui(i,j,r,g,b);
}
static void text(int x,int y,const char*s,int scale,unsigned char r,unsigned char g,unsigned char b){
  int pitch=scale;
  for(;*s;s++,x+=8*pitch){
    unsigned char c=*s; if(c<32||c>126)c='?';
    for(int row=0;row<16;row++) for(int col=0;col<8;col++)
      if(FONT[c-32][row]&(1<<(7-col)))
        for(int dy=0;dy<scale;dy++) for(int dx=0;dx<scale;dx++)
          put_ui(x+col*pitch+dx,y+row*pitch+dy,r,g,b);
  }
}
struct input_event{ long sec,usec; unsigned short type,code; int value; };
int main(int argc,char**argv){
  int fd=open("/dev/fb0",O_RDWR); if(fd<0) return 2;
  struct fb_var_screeninfo v;
  if(ioctl(fd,FBIOGET_VSCREENINFO,&v)==0){ v.yoffset=0; ioctl(fd,FBIOPUT_VSCREENINFO,&v); }
  mem=mmap(NULL,(size_t)stride*1280,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
  if(mem==MAP_FAILED) return 2;
  const char*mode=argc>1?argv[1]:"msg";
  const char*l1=argc>2?argv[2]:"";
  const char*l2=argc>3?argv[3]:"";
  rect(0,0,1280,800,16,16,20);
  text(16,14,"Spectrogram",3,240,240,240);
  text(780,14,"CuckooParrot & Musey",3,150,150,160);
  text(16,280,l1,3,240,240,240);
  text(16,340,l2,3,190,190,200);
  if(strcmp(mode,"confirm")!=0){ msync(mem,(size_t)stride*1280,MS_SYNC); return 0; }
  rect(16,640,600,120,52,52,64);  text(220,684,"CANCEL",3,240,240,240);
  rect(664,640,600,120,36,90,44); text(900,684,"OK",3,240,240,240);
  msync(mem,(size_t)stride*1280,MS_SYNC);
  int tfd=open("/dev/input/event0",O_RDONLY|O_NONBLOCK);
  if(tfd<0) return 1;
  usleep(700000); char buf[4096]; while(read(tfd,buf,sizeof buf)>0){}
  int ax=-1,ay=-1,down=0; time_t start=time(NULL);
  while(time(NULL)-start<120){
    struct pollfd pfd={tfd,POLLIN,0};
    if(poll(&pfd,1,500)<=0) continue;
    struct input_event ev;
    while(read(tfd,&ev,sizeof ev)==(ssize_t)sizeof ev){
      if(ev.type==3&&ev.code==0) ax=ev.value;
      else if(ev.type==3&&ev.code==1) ay=ev.value;
      else if(ev.type==1&&ev.code==0x14a) down=ev.value;
      else if(ev.type==0&&down&&ax>=0&&ay>=0){
        int ux=(int)(1351-0.649*ay), uy=(int)(ax*0.39);
        if(uy>=640){ rect(ux<640?16:664,640,600,120,240,142,9); msync(mem,(size_t)stride*1280,MS_SYNC); }
      }
      else if(ev.type==0&&!down&&ax>=0&&ay>=0){
        int ux=(int)(1351-0.649*ay), uy=(int)(ax*0.39);
        if(uy>=640) return ux>=640?0:1;
      }
    }
  }
  return 1; // timeout = cancel
}
