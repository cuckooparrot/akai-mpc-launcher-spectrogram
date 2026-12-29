// Spectrogram app v2: browse WAVs on MPC drives, tap to analyse+show.
// Runs while MPC is stopped (launcher script restarts it after).
// touch.txt: touch mapping mode 0..3 if taps land in the wrong place.
// by CuckooParrot & Musey
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <math.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <linux/fb.h>
#include <poll.h>
#include <time.h>
#include "font.h"
#include "logo.h"
#include "frame.h"
#include "about_art.h"

static char base_dir[1024]=".";
static unsigned char*mem; static int touchmode=0; // mem = 1280x800 BGRA frame for overlay add-in
static void flush_frame(void){
  FILE*f=fopen("/tmp/spectro-frame.raw.tmp","wb");
  if(!f) return;
  fwrite(mem,1,1280*800*4,f); fclose(f);
  rename("/tmp/spectro-frame.raw.tmp","/tmp/spectro-frame.raw");
  f=fopen("/tmp/spectro-overlay.on","w"); if(f)fclose(f);
}
static FILE*applog=NULL;
static void put_ui(int ux,int uy,unsigned char r,unsigned char g,unsigned char b){
  if(ux<0||ux>=1280||uy<0||uy>=800) return;
  unsigned char*p=mem+((size_t)uy*1280+ux)*4;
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
static void colour(float t,unsigned char*r,unsigned char*g,unsigned char*b){
  static const float stops[5][3]={{0,0,4},{87,16,110},{188,55,84},{249,142,9},{252,255,164}};
  if(t<0)t=0; if(t>1)t=1; float x=t*4; int i=(int)x; if(i>3)i=3; float f=x-i;
  *r=stops[i][0]+(stops[i+1][0]-stops[i][0])*f;
  *g=stops[i][1]+(stops[i+1][1]-stops[i][1])*f;
  *b=stops[i][2]+(stops[i+1][2]-stops[i][2])*f;
}
// ---- WAV + FFT (from spectro.c) ----
typedef struct{ float*data; long frames; int channels; int rate; } Wav;
static uint16_t rd16(const unsigned char*p){ return p[0]|(p[1]<<8); }
static uint32_t rd32(const unsigned char*p){ return p[0]|(p[1]<<8)|(p[2]<<16)|((uint32_t)p[3]<<24); }
static int load_wav(const char*path,Wav*w){
  FILE*f=fopen(path,"rb"); if(!f) return -1;
  fseek(f,0,SEEK_END); long size=ftell(f); fseek(f,0,SEEK_SET);
  if(size<44||size>512L*1024*1024){fclose(f);return -1;}
  unsigned char*buf=malloc(size); if(fread(buf,1,size,f)!=(size_t)size){} fclose(f);
  if(memcmp(buf,"RIFF",4)||memcmp(buf+8,"WAVE",4)){free(buf);return -1;}
  int fmt=0,channels=0,rate=0,bits=0; const unsigned char*data=NULL; uint32_t dlen=0;
  long pos=12;
  while(pos+8<=size){
    uint32_t clen=rd32(buf+pos+4);
    if(!memcmp(buf+pos,"fmt ",4)){ fmt=rd16(buf+pos+8); channels=rd16(buf+pos+10); rate=rd32(buf+pos+12); bits=rd16(buf+pos+22); }
    else if(!memcmp(buf+pos,"data",4)){ data=buf+pos+8; dlen=clen; }
    pos+=8+clen+(clen&1);
  }
  if(!data||!channels||!rate){free(buf);return -1;}
  int bytes=bits/8; if(bytes<1)bytes=2;
  long frames=dlen/(bytes*channels);
  w->data=malloc(sizeof(float)*frames); w->frames=frames; w->channels=channels; w->rate=rate;
  for(long i=0;i<frames;i++){
    float best=0;
    for(int c=0;c<channels;c++){
      const unsigned char*p=data+(i*channels+c)*bytes; float v=0;
      if(fmt==3&&bits==32) memcpy(&v,p,4);
      else if(bits==16) v=(int16_t)rd16(p)/32768.0f;
      else if(bits==24){ int32_t s=p[0]|(p[1]<<8)|(p[2]<<16); if(s&0x800000)s-=0x1000000; v=s/8388608.0f; }
      else if(bits==32) v=(int32_t)rd32(p)/2147483648.0f;
      else if(bits==8) v=(p[0]-128)/128.0f;
      if(fabsf(v)>fabsf(best))best=v;
    }
    w->data[i]=best;
  }
  free(buf); return 0;
}
#define FFTN 2048
static void fft(float*re,float*im,int n){
  for(int i=1,j=0;i<n;i++){ int bit=n>>1; for(;j&bit;bit>>=1)j^=bit; j^=bit;
    if(i<j){ float t=re[i];re[i]=re[j];re[j]=t; t=im[i];im[i]=im[j];im[j]=t; } }
  for(int len=2;len<=n;len<<=1){
    double ang=-2*M_PI/len;
    for(int i=0;i<n;i+=len) for(int k=0;k<len/2;k++){
      float wr=cosf(ang*k),wi=sinf(ang*k); int a=i+k,b=i+k+len/2;
      float tr=re[b]*wr-im[b]*wi, ti=re[b]*wi+im[b]*wr;
      re[b]=re[a]-tr; im[b]=im[a]-ti; re[a]+=tr; im[a]+=ti;
    }
  }
}
static int analyse_cancelled=0;
static void (*analyse_progress)(int pct)=NULL;
static int tap_pending(void); // defined with touch code
static float*analyse_grid(const char*path,int*outW,int*outH,double*outDur){
  Wav w; if(load_wav(path,&w)) return NULL;
  long hop=w.frames/1174; if(hop<16)hop=16; if(hop>1024)hop=(w.frames-FFTN)/1173+1; // ~screen-width columns even for short files
  long ncols=(w.frames>FFTN)?(w.frames-FFTN)/hop+1:1;
  int W=ncols>1200?1200:(int)ncols; if(W<64)W=64;
  int H=512;
  float*grid=malloc(sizeof(float)*W*H);
  for(int i=0;i<W*H;i++)grid[i]=-120;
  float re[FFTN],im[FFTN];
  static float win[FFTN]; static int win_ready=0;
  if(!win_ready){ for(int i=0;i<FFTN;i++) win[i]=0.5f-0.5f*cosf(2*M_PI*i/(FFTN-1)); win_ready=1; }
  int rowbin[512];
  for(int y=0;y<H;y++){
    double frac=(double)(H-1-y)/(H-1);
    double freq=20.0*pow(1000.0,frac);
    int bin=(int)(freq*FFTN/w.rate); if(bin<1)bin=1; if(bin>=FFTN/2)bin=FFTN/2-1;
    rowbin[y]=bin;
  }
  analyse_cancelled=0;
  for(long c=0;c<ncols;c++){
    if((c&31)==0){
      if(analyse_progress) analyse_progress((int)(c*100/ncols));
      if(tap_pending()){ analyse_cancelled=1; free(grid); free(w.data); return NULL; }
    }
    long start=c*hop;
    for(int i=0;i<FFTN;i++){ long idx=start+i; float v=idx<w.frames?w.data[idx]:0;
      re[i]=v*win[i]; im[i]=0; }
    fft(re,im,FFTN);
    int x=(int)(c*(long)W/ncols); if(x>=W)x=W-1;
    for(int y=0;y<H;y++){
      int bin=rowbin[y];
      float mag=sqrtf(re[bin]*re[bin]+im[bin]*im[bin])/(FFTN/4);
      float db=20*log10f(mag+1e-12f);
      if(db>grid[y*W+x])grid[y*W+x]=db;
    }
  }
  *outW=W;*outH=H;*outDur=(double)w.frames/w.rate;
  free(w.data);
  return grid;
}
// ---- file list ----
#define MAXFILES 4000
static char*files[MAXFILES]; static long fmtime[MAXFILES]; static int nfiles=0;
static long scan_last_ms=0;
static void draw_frame(void); static void pill(int,int,int,int,unsigned char,unsigned char,unsigned char);
static void psy_plate(void);
static void fit(char*,size_t,const char*,int,int);
static void scan_progress(const char*dir){
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
  long ms=ts.tv_sec*1000+ts.tv_nsec/1000000;
  if(ms-scan_last_ms<250) return; scan_last_ms=ms;
  psy_plate();
  text(140,220,"SCANNING WAV FILES...",3,160,40,140);
  char buf[128]; snprintf(buf,sizeof buf,"%d found",nfiles);
  text(140,300,buf,3,40,16,40);
  char d[64]; fit(d,sizeof d,dir,62,20);
  text(140,380,d,2,90,40,90);
  text(140,560,"CuckooParrot & Musey",2,90,40,90);
  pill(40,706,1200,88,40,16,40);
  flush_frame();
}
static void scan(const char*dir,int depth){
  if(depth>7||nfiles>=MAXFILES) return;
  scan_progress(dir);
  for(int pass=0;pass<2;pass++){
  DIR*d=opendir(dir); if(!d)return;
  struct dirent*e;
  while((e=readdir(d))&&nfiles<MAXFILES){
    if(e->d_name[0]=='.') continue;
    char path[1400]; snprintf(path,sizeof path,"%s/%s",dir,e->d_name);
    struct stat st; if(stat(path,&st)) continue;
    if(pass==0&&!S_ISDIR(st.st_mode)){
      size_t len=strlen(e->d_name);
      if(len>4&&!strcasecmp(e->d_name+len-4,".wav")){
        files[nfiles]=strdup(path); fmtime[nfiles]=st.st_mtime; nfiles++;
      }
    } else if(pass==1&&S_ISDIR(st.st_mode)) scan(path,depth+1);
  }
  closedir(d); }
}
static int cmpidx(const void*a,const void*b){
  int ia=*(const int*)a, ib=*(const int*)b;
  if(fmtime[ia]!=fmtime[ib]) return fmtime[ia]<fmtime[ib]?1:-1; // newest first
  return strcasecmp(files[ia],files[ib]);
}
// ---- touch ----
struct input_event{ long sec; long usec; unsigned short type; unsigned short code; int value; };
struct absinfo{ int value; int minimum; int maximum; int fuzz; int flat; int resolution; };
static int touchfd=-1, absxmax=800, absymax=1280;
static void touch_init(void){
  touchfd=open("/dev/input/event0",O_RDONLY|O_NONBLOCK);
  if(touchfd>=0){
    struct absinfo ai;
    if(ioctl(touchfd,0x80184540,&ai)==0&&ai.maximum>0) absxmax=ai.maximum; // EVIOCGABS(0)
    if(ioctl(touchfd,0x80184541,&ai)==0&&ai.maximum>0) absymax=ai.maximum; // EVIOCGABS(1)
  }
  if(applog){fprintf(applog,"touch abs max %d %d mode %d\n",absxmax,absymax,touchmode);fflush(applog);}
}
static int tap_pending(void){
  if(touchfd<0) return 0;
  struct pollfd pfd={touchfd,POLLIN,0};
  if(poll(&pfd,1,0)<=0) return 0;
  struct input_event ev; int down=0;
  while(read(touchfd,&ev,sizeof ev)==(ssize_t)sizeof ev)
    if(ev.type==1&&ev.code==0x14a&&ev.value) down=1;
  return down;
}
static void (*press_cb)(int x,int y)=NULL;
// current screen: 0 list, 1 confirm, 2 keyboard, 3 spectro, 4 about, 5 no buttons
static int ui_screen=0;
static unsigned char*press_back=NULL; static int lit=0,lit_x=0,lit_y=0;
static long now_ms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
  return ts.tv_sec*1000L+ts.tv_nsec/1000000; }
static void press_release(void){ if(lit){ memcpy(mem,press_back,1280*800*4); lit=0; flush_frame(); } }
// orange background, everything else dark: labels stay readable
static void light(int x,int y,int w,int h){
  if(lit&&lit_x==x&&lit_y==y) return; // same target: no redraw
  press_release();
  if(!press_back) press_back=malloc(1280*800*4);
  if(!press_back) return;
  memcpy(press_back,mem,1280*800*4); lit=1; lit_x=x; lit_y=y;
  unsigned char bg[3]; memcpy(bg,mem+((size_t)(y+1)*1280+x+1)*4,3);
  for(int j=y;j<y+h&&j<800;j++) for(int i=x;i<x+w&&i<1280;i++){
    if(ui_screen==3||ui_screen==0||ui_screen==4){ unsigned char*p=mem+((size_t)j*1280+i)*4;
      put_ui(i,j,(p[2]+255)/2,(p[1]+190)/2,p[0]/3); }
    else if(!memcmp(mem+((size_t)j*1280+i)*4,bg,3)) put_ui(i,j,240,142,9);
    else put_ui(i,j,24,32,24);
  }
  flush_frame();
}
// UTF-8 char -> one '?', long strings keep head + ".." + tail
static void fit(char*out,size_t outsz,const char*src,int max,int head){
  char t[1200]; int n=0;
  for(const unsigned char*p=(const unsigned char*)src;*p&&n<1199;p++){
    if((*p&0xC0)==0x80) continue;
    t[n++]=*p<127?(char)*p:'?';
  }
  t[n]=0;
  if(n<=max){ snprintf(out,outsz,"%s",t); return; }
  snprintf(out,outsz,"%.*s..%s",head,t,t+n-(max-2-head));
}
static void button(int x,int y,int w,int h,const char*s,unsigned char r,unsigned char g,unsigned char b){
  rect(x,y,w,h,r,g,b);
  text(x+(w-(int)strlen(s)*24)/2,y+(h-48)/2,s,3,24,32,24);
}
// spectrogram frame layout (artwork crop 1536x870 -> 1280x800)
#define SX0 176
#define SY0 160
#define SX1 1208
#define SY1 667
#define BTN_Y 716
#define BTN_H 72
static const int BTN_X[5]={154,371,579,788,1050};
static const int BTN_W[5]={184,179,175,229,167};
static unsigned char*frame_bgra=NULL;
static void draw_frame(void){
  if(!frame_bgra){ frame_bgra=malloc(1280*800*4); if(!frame_bgra){rect(0,0,1280,800,176,190,168);return;}
    for(int i=0;i<1280*800;i++){ unsigned v=FRAME565[i];
      frame_bgra[i*4]=((v&31)<<3)|((v&31)>>2);
      frame_bgra[i*4+1]=(((v>>5)&63)<<2)|(((v>>5)&63)>>4);
      frame_bgra[i*4+2]=(((v>>11)&31)<<3)|(((v>>11)&31)>>2);
      frame_bgra[i*4+3]=255; } }
  memcpy(mem,frame_bgra,1280*800*4);
}
static void pill(int x,int y,int w,int h,unsigned char r,unsigned char g,unsigned char b){
  int rad=h/2;
  for(int j=0;j<h;j++) for(int i=0;i<w;i++){
    int cx=i<rad?rad:(i>=w-rad?w-rad-1:i), cy=rad;
    int dx=i-cx, dy=j-cy;
    if((i<rad||i>=w-rad)&&dx*dx+dy*dy>rad*rad) continue;
    put_ui(x+i,y+j,r,g,b);
  }
  // dark outline top/bottom
  for(int i=rad;i<w-rad;i++){ put_ui(x+i,y,40,16,40); put_ui(x+i,y+1,40,16,40);
    put_ui(x+i,y+h-1,40,16,40); put_ui(x+i,y+h-2,40,16,40); }
}
static void frame_button(int idx,const char*label,unsigned char r,unsigned char g,unsigned char b){
  int x=BTN_X[idx],w=BTN_W[idx];
  pill(x-10,BTN_Y-8,w+20,BTN_H+16,40,16,40); // clean plate larger than baked button
  pill(x,BTN_Y,w,BTN_H,r,g,b);
  int scale=(int)strlen(label)*24<=w-16?3:2;
  text(x+(w-(int)strlen(label)*8*scale)/2,BTN_Y+(BTN_H-16*scale)/2,label,scale,40,16,40);
}
static void psy_button(int x,int y,int w,int h,const char*label,unsigned char r,unsigned char g,unsigned char b){
  pill(x-8,y-6,w+16,h+12,40,16,40); // clean plate: no baked label/button remnants at edges
  pill(x,y,w,h,r,g,b);
  int scale=(int)strlen(label)*16<=w-16?2:2;
  text(x+(w-(int)strlen(label)*8*scale)/2,y+(h-16*scale)/2,label,scale,40,16,40);
}
// Cover the whole bottom strip (y>=712) so no baked-in spectrogram
// buttons (RANGE/ZOOM/PLAY/BACK) peek out between this screen's own
// buttons. Wavy psychedelic bands keep the frame feel without text.
static void cover_bottom_strip(void){
  static const unsigned char pal[6][3]={
    {214,40,140},{249,120,40},{255,183,71},{190,60,140},{120,40,160},{240,70,130}};
  for(int y=712;y<800;y++) for(int x=0;x<1280;x++){
    int band=(int)((y-712+16*sin(x*0.008))/15);
    const unsigned char*c=pal[((band%6)+6)%6];
    put_ui(x,y,c[0],c[1],c[2]);
  }
  rect(0,712,1280,4,40,16,40);
}
static void psy_plate(void){ // frame + cream plate covering every baked label
  draw_frame();
  rect(56,134,1168,580,40,16,40);
  rect(64,142,1152,564,250,232,190);
  cover_bottom_strip();
}
static void map_touch(int ax,int ay,int*ux,int*uy){
  double nx=(double)ax/absxmax, ny=(double)ay/absymax;
  switch(touchmode){
    case 1: *ux=(int)(ny*1279); *uy=(int)(nx*799); break;
    case 2: *ux=(int)((1-ny)*1279); *uy=(int)((1-nx)*799); break;
    case 3: *ux=(int)(nx*1279); *uy=(int)(ny*799); break;
    default: *ux=(int)(1351-0.649*ay); *uy=(int)(ax*0.39);
             if(*ux<0)*ux=0; if(*ux>1279)*ux=1279; if(*uy<0)*uy=0; if(*uy>799)*uy=799; break;
  }
}
// returns 1 and UI coords on tap release, 0 on timeout
static long keys_off=0;
static int poll_key(void){
  FILE*f=fopen("/tmp/spectro-keys","r"); if(!f)return 0;
  fseek(f,keys_off,SEEK_SET); int code=0;
  if(fscanf(f,"%d",&code)==1){ keys_off=ftell(f); fclose(f); return code; }
  keys_off=ftell(f); fclose(f); return 0;
}
static long tap_duration_ms=0; // duration of last completed tap (PLAY long-press)
// Idle-close warning: in the last 30 s of a warned wait, show a countdown
// banner. Any touch/key then only cancels the close (input is consumed,
// not acted on) and restarts the full idle period.
static void draw_idle_banner(int sec){
  char msg[64]; snprintf(msg,sizeof msg,"No activity - closing in %ds.",sec);
  pill(180,320,920,150,40,16,40);
  pill(192,332,896,126,252,232,170);
  text(640-(int)strlen(msg)*12,352,msg,3,160,40,140);
  const char*sub="Touch or press a key to stay.";
  text(640-(int)strlen(sub)*8,412,sub,2,40,16,40);
}
static unsigned char*idle_back=NULL;
static void idle_restore(int*warned){
  if(*warned&&idle_back){ memcpy(mem,idle_back,1280*800*4); flush_frame(); }
  *warned=0;
}
static int wait_tap_warn(int timeout_ms,int*outx,int*outy,int warn){
  static int ax=-1,ay=-1,down=0; static long down_at=0; // persists across timeouts: long-press duration survives
  long deadline=now_ms()+timeout_ms;
  int warned=0,last_sec=-1,swallow=0;
  while(now_ms()<deadline){
    long now=now_ms();
    if(warn&&timeout_ms>30000&&deadline-now<=30000){
      int sec=(int)((deadline-now+999)/1000); if(sec<1)sec=1;
      if(sec!=last_sec){
        if(!warned){ if(!idle_back) idle_back=malloc(1280*800*4);
          if(idle_back) memcpy(idle_back,mem,1280*800*4); warned=1; }
        else if(idle_back) memcpy(mem,idle_back,1280*800*4);
        draw_idle_banner(sec);
        flush_frame(); last_sec=sec;
      }
    }
    int kc=poll_key();
    if(kc){
      if(warn&&deadline-now_ms()<=30000){ // warning input: cancel only
        idle_restore(&warned); last_sec=-1; deadline=now_ms()+timeout_ms; continue;
      }
      press_release(); *outx=-kc; *outy=-1; return 2;
    }
    long rem=deadline-now_ms(); if(rem>100)rem=100; if(rem<1)rem=1;
    struct pollfd pfd={touchfd,POLLIN,0};
    if(touchfd<0||poll(&pfd,1,(int)rem)<=0) continue;
    struct input_event ev;
    while(read(touchfd,&ev,sizeof ev)==(ssize_t)sizeof ev){
      if(ev.type==3&&ev.code==0) ax=ev.value;       // ABS_X
      else if(ev.type==3&&ev.code==1) ay=ev.value;  // ABS_Y
      else if(ev.type==1&&ev.code==0x14a){ // BTN_TOUCH
        if(ev.value&&!down){ down_at=now_ms();
          if(warn&&deadline-now_ms()<=30000){ swallow=1; idle_restore(&warned);
            last_sec=-1; deadline=now_ms()+timeout_ms; }
        }
        down=ev.value;
      }
      else if(ev.type==0&&down&&ax>=0&&ay>=0&&press_cb&&!swallow){ int ux,uy; map_touch(ax,ay,&ux,&uy); press_cb(ux,uy); }
      else if(ev.type==0&&!down&&ax>=0&&ay>=0){     // SYN after release
        if(swallow){ swallow=0; continue; } // warning tap consumed
        int ux,uy; map_touch(ax,ay,&ux,&uy);
        if(applog){fprintf(applog,"tap raw %d %d -> ui %d %d\n",ax,ay,ux,uy);fflush(applog);}
        tap_duration_ms=down_at?now_ms()-down_at:0;
        press_release(); *outx=ux;*outy=uy; return 1;
      }
    }
  }
  return 0;
}
static int wait_tap(int timeout_ms,int*outx,int*outy){
  return wait_tap_warn(timeout_ms,outx,outy,0);
}
static int wait_tap_idle(int timeout_ms,int*outx,int*outy){
  return wait_tap_warn(timeout_ms,outx,outy,1);
}

static void wait_back(void){ // spectro view: tap or jog push (short or long) returns; consume down+up pair
  while(1){ int x,y; int r=wait_tap(300000,&x,&y);
    if(!r) return;
    if(x>=0) return; // tap
    if(-x==4) return; // push up
    if(-x==5||-x==6) return; // +/-
    // jog rotate / shift / push down: keep waiting
  }
}
// ---- filter view (folder + search) ----
static int view[MAXFILES]; static int nview=0;
static char filter_folder[1024]=""; static char filter_text[64]="";
static int contains_ci(const char*hay,const char*needle){
  if(!*needle) return 1;
  size_t nl=strlen(needle);
  for(const char*p=hay;*p;p++) if(!strncasecmp(p,needle,nl)) return 1;
  return 0;
}
static void rebuild_view(void){
  nview=0;
  for(int i=0;i<nfiles;i++){
    if(filter_folder[0]){
      size_t fl=strlen(filter_folder);
      if(strncmp(files[i],filter_folder,fl)||files[i][fl]!='/') continue;
      if(strchr(files[i]+fl+1,'/')) continue; // direct children only
    }
    const char*name=strrchr(files[i],'/'); name=name?name+1:files[i];
    if(!contains_ci(name,filter_text)) continue;
    view[nview++]=i;
  }
}
static int wait_tap(int timeout_ms,int*outx,int*outy);
// folder picker: dig hierarchy, SELECT filters to folder's direct WAVs
static void folder_picker(void){
  char cur[1024]="/media";
  if(filter_folder[0]) snprintf(cur,sizeof cur,"%s",filter_folder);
  int page=0;
  while(1){
    // immediate subdirs of cur containing WAVs below, with recursive counts
    static char*subs[1024]; static int counts[1024]; int ns=0, direct=0;
    size_t cl=strlen(cur);
    for(int i=0;i<nfiles;i++){
      if(strncmp(files[i],cur,cl)||files[i][cl]!='/') continue;
      const char*rest=files[i]+cl+1;
      const char*slash=strchr(rest,'/');
      if(!slash){ direct++; continue; }
      char sub[1024]; snprintf(sub,sizeof sub,"%.*s",(int)(slash-files[i]),files[i]);
      int j; for(j=0;j<ns;j++) if(!strcmp(subs[j],sub)) break;
      if(j==ns&&ns<1024){ subs[ns]=strdup(sub); counts[ns]=0; ns++; }
      if(j<ns) counts[j]++;
    }
    for(int i=0;i<ns;i++) for(int j=i+1;j<ns;j++)
      if(strcasecmp(subs[i],subs[j])>0){char*t=subs[i];subs[i]=subs[j];subs[j]=t;int c=counts[i];counts[i]=counts[j];counts[j]=c;}
    int per=9, maxpage=ns?(ns-1)/per:0; if(page>maxpage)page=maxpage;
    rect(0,0,1280,800,176,190,168);
    char hdr[80]; snprintf(hdr,sizeof hdr,"%s",cur);
    text(16,14,hdr,3,24,32,24);
    for(int i=0;i<per;i++){
      int idx=page*per+i; if(idx>=ns)break;
      int y=64+i*72;
      if(i%2) rect(0,y,1280,72,164,178,156);
      const char*name=strrchr(subs[idx],'/'); name=name?name+1:subs[idx];
      char line[80]; snprintf(line,sizeof line,"%s >",name);
      text(24,y+6,line,3,24,32,24);
      char cnt[64]; snprintf(cnt,sizeof cnt,"%d WAV",counts[idx]);
      text(24,y+40,cnt,3,70,84,70);
    }
    if(ns==0) text(24,80,"(no subfolders)",3,70,84,70);
    rect(0,716,240,84,140,158,134);   text(60,748,"< PREV",3,24,32,24);
    rect(260,716,240,84,140,158,134); text(330,748,"NEXT >",3,24,32,24);
    rect(520,716,240,84,128,146,122); text(600,748,"UP",3,24,32,24);
    rect(780,716,240,84,90,140,90);
    char sel[64]; snprintf(sel,sizeof sel,"FILES (%d)",direct);
    text(800,748,sel,3,24,32,24);
    rect(1040,716,240,84,128,146,122); text(1100,748,"BACK",3,24,32,24);
    flush_frame();
    int x,y; int got=wait_tap(300000,&x,&y);
    int action=0; // 1=dig 2=up 3=select 4=back
    char dig[1024]="";
    if(!got) action=4;
    else if(y>=716){
      if(x<240){ if(page>0)page--; }
      else if(x<500){ if(page<maxpage)page++; }
      else if(x<760) action=2;
      else if(x<1020) action=3;
      else action=4;
    }else if(y>=64){
      int idx=page*per+(y-64)/72;
      if(idx<ns){ snprintf(dig,sizeof dig,"%s",subs[idx]); action=1; }
    }
    for(int i=0;i<ns;i++) free(subs[i]);
    if(action==1){ snprintf(cur,sizeof cur,"%s",dig); page=0;
      snprintf(filter_folder,sizeof filter_folder,"%s",cur); }
    else if(action==2){
      if(strcmp(cur,"/media")){
        char*slash=strrchr(cur,'/'); if(slash&&slash!=cur)*slash=0;
        if(strlen(cur)<6) snprintf(cur,sizeof cur,"/media");
        page=0;
        if(!strcmp(cur,"/media")) filter_folder[0]=0;
        else snprintf(filter_folder,sizeof filter_folder,"%s",cur);
      }
    }
    else if(action==3){
      if(!strcmp(cur,"/media")) filter_folder[0]=0;
      else snprintf(filter_folder,sizeof filter_folder,"%s",cur);
      break;
    }
    else if(action==4) break;
  }
}
// search keyboard
static const char*kb_rows[]={"1234567890","qwertyuiop","asdfghjkl-","zxcvbnm_."};
static void search_keyboard(void){
  ui_screen=2;
  while(1){
    rebuild_view();
    rect(0,0,1280,800,176,190,168);
    text(16,26,"Search",3,24,32,24);
    char q[80],buf[96];
    fit(q,sizeof q,filter_text,32,0);
    snprintf(buf,sizeof buf,"%s_",q); text(200,26,buf,3,24,32,24);
    if(nview) snprintf(buf,sizeof buf,"%d files",nview); else snprintf(buf,sizeof buf,"no match");
    text(1264-(int)strlen(buf)*24,26,buf,3,70,84,70);
    for(int r=0;r<4;r++){
      int n=strlen(kb_rows[r]); int kw=1280/n;
      for(int i=0;i<n;i++){ char k[2]={kb_rows[r][i],0}; button(i*kw+4,100+r*142,kw-8,134,k,140,158,134); }
    }
    button(0,676,310,120,"CLEAR",128,146,122);
    button(320,676,310,120,"SPACE",128,146,122);
    button(640,676,310,120,"DEL",128,146,122);
    button(960,676,320,120,"DONE",90,140,90);
    flush_frame();
    int x,ty; if(!wait_tap(300000,&x,&ty)) break;
    size_t len=strlen(filter_text);
    if(ty>=672){
      if(x<315) filter_text[0]=0;
      else if(x<635){ if(len<60){filter_text[len]=' ';filter_text[len+1]=0;} }
      else if(x<955){ if(len)filter_text[len-1]=0; }
      else break;
    }else if(ty>=100){
      int r=(ty-100)/142; if(r>3)continue;
      int n=strlen(kb_rows[r]); int i=x/(1280/n); if(i>=n)i=n-1;
      if(len<60){ filter_text[len]=kb_rows[r][i]; filter_text[len+1]=0; }
    }
  }
  rebuild_view();
}
static int sel=0;
// unified browser: folders and files in one list
static char cur_dir[1024]="/media";
#define MAXENT 8192
static char ent_name[MAXENT][256]; static char ent_path[MAXENT][1024];
static int ent_dir[MAXENT]; static int ent_count[MAXENT]; static int nent=0;
static int cmpent(const void*a,const void*b){ return strcasecmp(ent_name[*(const int*)a],ent_name[*(const int*)b]); }
static void rebuild_entries(void){
  nent=0;
  if(filter_text[0]){ // search results: files only
    for(int i=0;i<nview&&nent<MAXENT;i++){ int idx=view[i];
      const char*nm=strrchr(files[idx],'/'); nm=nm?nm+1:files[idx];
      snprintf(ent_name[nent],256,"%s",nm); snprintf(ent_path[nent],1024,"%s",files[idx]);
      ent_dir[nent]=0; ent_count[nent]=0; nent++; }
    return;
  }
  size_t cl=strlen(cur_dir);
  if(strcmp(cur_dir,"/media")){
    snprintf(ent_name[nent],256,".. (up)"); snprintf(ent_path[nent],1024,"%s",cur_dir);
    ent_dir[nent]=2; ent_count[nent]=0; nent++;
  }
  int dir_start=nent;
  for(int i=0;i<nfiles;i++){
    if(strncmp(files[i],cur_dir,cl)||files[i][cl]!='/') continue;
    const char*rest=files[i]+cl+1; const char*slash=strchr(rest,'/');
    if(!slash) continue;
    char sub[256]; size_t sl=slash-rest; if(sl>255)sl=255; memcpy(sub,rest,sl); sub[sl]=0;
    int found=-1;
    for(int j=dir_start;j<nent;j++) if(!strcmp(ent_name[j],sub)){found=j;break;}
    if(found>=0) ent_count[found]++;
    else if(nent<MAXENT){
      snprintf(ent_name[nent],256,"%s",sub);
      snprintf(ent_path[nent],1024,"%s/%s",cur_dir,sub);
      ent_dir[nent]=1; ent_count[nent]=1; nent++;
    }
  }
  // sort folder entries by name (keep .. first)
  int nd=nent-dir_start;
  if(nd>1){ int*ord=malloc(sizeof(int)*nd); for(int i=0;i<nd;i++)ord[i]=dir_start+i;
    qsort(ord,nd,sizeof(int),cmpent);
    static char tn[MAXENT][256]; static char tp[MAXENT][1024]; static int tc[MAXENT];
    for(int i=0;i<nd;i++){ memcpy(tn[i],ent_name[ord[i]],256); memcpy(tp[i],ent_path[ord[i]],1024); tc[i]=ent_count[ord[i]]; }
    for(int i=0;i<nd;i++){ memcpy(ent_name[dir_start+i],tn[i],256); memcpy(ent_path[dir_start+i],tp[i],1024); ent_count[dir_start+i]=tc[i]; }
    free(ord); }
  for(int i=0;i<nfiles&&nent<MAXENT;i++){
    if(strncmp(files[i],cur_dir,cl)||files[i][cl]!='/') continue;
    const char*rest=files[i]+cl+1; if(strchr(rest,'/')) continue;
    snprintf(ent_name[nent],256,"%s",rest); snprintf(ent_path[nent],1024,"%s",files[i]);
    ent_dir[nent]=0; ent_count[nent]=0; nent++;
  }
}
static void browser_up(void){
  if(filter_text[0]){ filter_text[0]=0; rebuild_view(); rebuild_entries(); sel=0; return; }
  if(!strcmp(cur_dir,"/media")) return;
  char*sl=strrchr(cur_dir,'/'); if(sl&&sl!=cur_dir)*sl=0; else snprintf(cur_dir,sizeof cur_dir,"/media");
  if(strlen(cur_dir)<6) snprintf(cur_dir,sizeof cur_dir,"/media");
  rebuild_entries(); sel=0;
}
#define LIST_PER 8
#define LIST_X 100
#define LIST_Y 140
#define LIST_W 1080
#define ROW_Y 248
#define ROW_H 54
static void draw_list(int page){
  ui_screen=0;
  psy_plate();
  psy_button(120,148,180,52,"UP",255,183,71);
  psy_button(320,148,240,52,"SEARCH",255,138,174);
  psy_button(980,148,180,52,"ABOUT",127,216,190);
  int per=LIST_PER, pages=nent?(nent+per-1)/per:1;
  int ndir=0; for(int i=0;i<nent;i++) if(ent_dir[i]==1)ndir++;
  char info[64];
  if(filter_text[0]) snprintf(info,sizeof info,"%d matches",nent);
  else snprintf(info,sizeof info,"%d folders  %d files",ndir,nent-ndir-(nent&&ent_dir[0]==2?1:0));
  text(960-(int)strlen(info)*16,158,info,2,90,40,90);
  char raw[1100],hdr[80];
  if(filter_text[0]) snprintf(raw,sizeof raw,"search \"%s\" (UP clears)",filter_text);
  else snprintf(raw,sizeof raw,"%s",cur_dir);
  fit(hdr,sizeof hdr,raw,62,filter_text[0]?10:9);
  text(124,212,hdr,2,40,16,40);
  rect(124,240,1032,3,190,60,140);
  if(!nent){
    text(360,380,filter_text[0]?"No files match.":"No WAV files found.",3,40,16,40);
    text(300,460,filter_text[0]?"Tap SEARCH to edit, UP to clear.":"Tap EXIT to go back to MPC.",2,90,40,90);
  }
  for(int i=0;i<per;i++){
    int vi=page*per+i; if(vi>=nent)break;
    int y=ROW_Y+i*ROW_H, on=(vi==sel);
    // every row is a pill: folder teal tint, file zebra, selected magenta
    if(on) pill(108,y+3,1056,48,214,40,140);
    else if(ent_dir[vi]==1) pill(108,y+3,1056,48,196,236,216);
    else if(ent_dir[vi]==2) pill(108,y+3,1056,48,255,224,178);
    else if(i%2) pill(108,y+3,1056,48,255,214,196);
    else pill(108,y+3,1056,48,255,246,222);
    unsigned char r=on?255:40,g=on?240:16,b=on?210:40;
    int max=58; char cnt[24]="",line[72];
    if(ent_dir[vi]==1){ // folder glyph
      rect(140,y+18,16,6,r,g,b); rect(140,y+23,36,20,r,g,b);
      snprintf(cnt,sizeof cnt,"%d WAV >",ent_count[vi]);
      text(1148-(int)strlen(cnt)*16,y+11,cnt,2,r,g,b);
      max-=(int)strlen(cnt)+1;
    }else if(ent_dir[vi]==2){ // up arrow
      rect(154,y+14,6,28,r,g,b); rect(146,y+20,22,5,r,g,b); rect(150,y+15,14,5,r,g,b);
    }else{ // file: little waveform bars
      static const int bh[4]={14,30,20,34};
      for(int k=0;k<4;k++) rect(140+k*10,y+42-bh[k],6,bh[k],r,g,b);
    }
    if(ent_dir[vi]==2) snprintf(line,sizeof line,".. (up)");
    else fit(line,sizeof line,ent_name[vi],max,max/2);
    text(192,y+11,line,2,r,g,b);
  }
  if(pages>1){ // scrollbar
    rect(1176,ROW_Y,10,per*ROW_H,230,200,170);
    int th=per*ROW_H/pages; if(th<36)th=36;
    int ty=ROW_Y+(per*ROW_H-th)*page/(pages-1);
    pill(1173,ty,16,th,190,60,140);
  }
  int last=nent?(nent-1)/per:0;
  psy_button(BTN_X[0],BTN_Y,BTN_W[0],BTN_H,"< PREV",page>0?255:214,page>0?183:196,page>0?71:186);
  psy_button(BTN_X[1],BTN_Y,BTN_W[1],BTN_H,"NEXT >",page<last?255:214,page<last?138:196,page<last?174:186);
  char range[48];
  if(nent) snprintf(range,sizeof range,"%d-%d / %d  (%d/%d)",page*per+1,
    page*per+per<nent?page*per+per:nent,nent,page+1,pages);
  else snprintf(range,sizeof range,"0 items");
  psy_button(BTN_X[2],BTN_Y,BTN_W[2]+BTN_W[3]+54,BTN_H,range,250,232,190);
  psy_button(BTN_X[4],BTN_Y,BTN_W[4],BTN_H,"EXIT",255,90,80);
  flush_frame();
}
static int cur_page=0;
static void press_highlight(int x,int y){
  if(ui_screen==0){
    if(y>=148&&y<200){
      if(x>=120&&x<300) light(120,152,180,50);
      else if(x>=320&&x<560) light(320,152,240,50);
      else if(x>=980&&x<1160) light(980,152,180,50);
    }else if(y>=BTN_Y&&y<BTN_Y+BTN_H){
      if(x>=BTN_X[0]&&x<BTN_X[0]+BTN_W[0]) light(BTN_X[0],BTN_Y,BTN_W[0],BTN_H);
      else if(x>=BTN_X[1]&&x<BTN_X[1]+BTN_W[1]) light(BTN_X[1],BTN_Y,BTN_W[1],BTN_H);
      else if(x>=BTN_X[4]&&x<BTN_X[4]+BTN_W[4]) light(BTN_X[4],BTN_Y,BTN_W[4],BTN_H);
    }else if(y>=ROW_Y&&y<ROW_Y+LIST_PER*ROW_H){
      int row=(y-ROW_Y)/ROW_H; if(cur_page*LIST_PER+row<nent) light(108,ROW_Y+row*ROW_H+3,1056,48);
    }
  }else if(ui_screen==1){
    if(y>=640&&y<760){ if(x>=16&&x<616) light(16,640,600,120); else if(x>=664&&x<1264) light(664,640,600,120); }
  }else if(ui_screen==2){
    if(y>=672){
      if(x<315) light(0,676,310,120); else if(x<635) light(320,676,310,120);
      else if(x<955) light(640,676,310,120); else light(960,676,320,120);
    }else if(y>=100){
      int r=(y-100)/142; if(r>3)return;
      int n=strlen(kb_rows[r]); int kw=1280/n; int i=x/kw; if(i>=n)i=n-1;
      light(i*kw+4,100+r*142,kw-8,134);
    }
  }else if(ui_screen==3){
    if(y>=BTN_Y&&y<BTN_Y+BTN_H){
      for(int i=0;i<5;i++) if(x>=BTN_X[i]&&x<BTN_X[i]+BTN_W[i]) light(BTN_X[i],BTN_Y,BTN_W[i],BTN_H);
    }
  }else if(ui_screen==4){
    if(y>=BTN_Y&&y<BTN_Y+BTN_H){ if(x>=154&&x<484) light(154,BTN_Y,330,BTN_H); else if(x>=950&&x<1217) light(950,BTN_Y,267,BTN_H); }
  }
}
static const char*analysing_name="";
static time_t analyse_start=0;
static int last_pct=-1;
static void progress_ui(int pct){
  if(pct==last_pct) return; last_pct=pct;
  ui_screen=5;
  psy_plate();
  text(140,190,"ANALYSING...",3,160,40,140);
  char nm[64]; fit(nm,sizeof nm,analysing_name,62,26);
  text(140,262,nm,2,40,16,40);
  char pc[16]; snprintf(pc,sizeof pc,"%d%%",pct);
  text(1140-(int)strlen(pc)*24,190,pc,3,40,16,40);
  // rainbow progress pill
  pill(132,352,1016,56,40,16,40);
  pill(140,360,1000,40,255,246,222);
  int fw=1000*pct/100;
  for(int x=0;x<fw;x++){
    float t=(float)x/1000; unsigned char r,g,b; colour(0.15f+0.85f*t,&r,&g,&b);
    rect(140+x,360,1,40,r,g,b);
  }
  if(fw>40){ pill(140,360,40,40,87,16,110); } // round the left cap back in
  char buf[96];
  long el=(long)(time(NULL)-analyse_start);
  if(pct>2) snprintf(buf,sizeof buf,"about %ld sec left",el*(100-pct)/pct);
  else snprintf(buf,sizeof buf,"warming up the flowers...");
  text(140,440,buf,2,90,40,90);
  for(int i=0;i<48;i++){ // groovy waveform bars while waiting
    int bh=18+(int)(34*fabs(sin(i*0.55+pct*0.12)));
    unsigned char r,g,b; colour(0.2f+0.75f*i/47,&r,&g,&b);
    pill(150+i*20,600-bh,12,bh,r,g,b);
  }
  pill(40,706,1200,88,40,16,40); // cover baked buttons: not tappable here
  pill(420,716,440,68,255,183,71);
  text(640-22*8,734,"TAP ANYWHERE TO CANCEL",2,40,16,40);
  flush_frame();
}

// PNG save (stored zlib blocks, no libpng needed)
static uint32_t crc_table[256]; static int crc_ready=0;
static uint32_t crc32_of(const unsigned char*buf,size_t len){
  if(!crc_ready){ for(int n=0;n<256;n++){uint32_t c=n; for(int k=0;k<8;k++) c=c&1?0xEDB88320u^(c>>1):c>>1; crc_table[n]=c;} crc_ready=1; }
  uint32_t c=0xFFFFFFFFu; for(size_t i=0;i<len;i++) c=crc_table[(c^buf[i])&0xFF]^(c>>8); return c^0xFFFFFFFFu;
}
static void put32be(FILE*f,uint32_t v){ unsigned char b[4]={(v>>24)&255,(v>>16)&255,(v>>8)&255,v&255}; fwrite(b,1,4,f); }
static void png_chunk(FILE*f,const char*type,const unsigned char*data,size_t len){
  put32be(f,(uint32_t)len); fwrite(type,1,4,f); if(len) fwrite(data,1,len,f);
  unsigned char*tmp=malloc(len+4); memcpy(tmp,type,4); if(len) memcpy(tmp+4,data,len);
  put32be(f,crc32_of(tmp,len+4)); free(tmp);
}
static int save_frame_png(const char*wavpath,char*out,size_t outsz){
  // <dir>/<stem>-spectrogram.png, numbered if it exists
  char outdir[1100]; snprintf(outdir,sizeof outdir,"%s/outbox",base_dir);
  mkdir(outdir,0777);
  const char*bn=strrchr(wavpath,'/'); bn=bn?bn+1:wavpath;
  char stem[1100]; snprintf(stem,sizeof stem,"%s/%s",outdir,bn);
  char*dot=strrchr(stem,'.'); if(dot&&dot>strrchr(stem,'/')) *dot=0;
  for(int n=0;n<100;n++){
    if(n==0) snprintf(out,outsz,"%s-spectrogram.png",stem);
    else snprintf(out,outsz,"%s-spectrogram-%d.png",stem,n+1);
    struct stat st; if(stat(out,&st)!=0) break;
  }
  int w=1280,h=800;
  FILE*f=fopen(out,"wb"); if(!f) return -1;
  unsigned char sig[8]={137,80,78,71,13,10,26,10}; fwrite(sig,1,8,f);
  unsigned char ihdr[13]={0,0,5,0,0,0,3,32,8,2,0,0,0};
  png_chunk(f,"IHDR",ihdr,13);
  size_t rawlen=(size_t)h*(1+(size_t)w*3);
  size_t nblocks=(rawlen+65534)/65535;
  unsigned char*z=malloc(2+rawlen+nblocks*5+4); size_t zp=0;
  z[zp++]=0x78; z[zp++]=0x01;
  size_t done=0; int row=0; size_t rowpos=0;
  uint32_t aa=1,ab=0;
  while(done<rawlen){
    size_t block=rawlen-done; if(block>65535)block=65535;
    int last=(done+block>=rawlen);
    z[zp++]=last?1:0; z[zp++]=block&255; z[zp++]=(block>>8)&255;
    z[zp++]=(~block)&255; z[zp++]=((~block)>>8)&255;
    for(size_t i=0;i<block;i++){
      unsigned char byte;
      if(rowpos==0) byte=0;
      else { size_t px=(rowpos-1)/3; int ch=(rowpos-1)%3;
             const unsigned char*p=mem+((size_t)row*1280+px)*4;
             byte=ch==0?p[2]:ch==1?p[1]:p[0]; }
      z[zp++]=byte; aa=(aa+byte)%65521; ab=(ab+aa)%65521;
      rowpos++; if(rowpos==(size_t)(1+w*3)){rowpos=0;row++;}
    }
    done+=block;
  }
  uint32_t adler=(ab<<16)|aa;
  z[zp++]=(adler>>24)&255;z[zp++]=(adler>>16)&255;z[zp++]=(adler>>8)&255;z[zp++]=adler&255;
  png_chunk(f,"IDAT",z,zp); free(z);
  png_chunk(f,"IEND",NULL,0);
  if(fclose(f)!=0) return -1;
  return 0;
}

// PNG export is business-like: plain LCD layout, no psychedelic frame/buttons.
// Renders into a scratch buffer (mem swapped), saves, restores screen buffer.
static int save_plain_png(const char*path,const float*grid,int W,int H,double dur,
    const char*name,int zoom,int range_db,double start,double span,
    double fstart,double fspan,char*out,size_t outsz){
  unsigned char*scratch=malloc(1280*800*4); if(!scratch) return -1;
  unsigned char*screen=mem; mem=scratch;
  rect(0,0,1280,800,176,190,168);
  char tn[96]; fit(tn,sizeof tn,name,52,26);
  text(8,6,tn,2,24,32,24);
  char st[96]; snprintf(st,sizeof st,"zoom x%d range -%ddB",zoom,range_db);
  text(1272-(int)strlen(st)*16,6,st,2,24,32,24);
  const int X0=64,Y0=44,X1=1264,Y1=756;
  for(int uy=Y0;uy<Y1;uy++) for(int ux=X0;ux<X1;ux++){
    int gx=(int)((start+span*(ux-X0)/(X1-X0))*W);
    double fr=fstart+fspan*(1.0-(double)(uy-Y0)/(Y1-Y0));
    int gy=(int)((1.0-fr)*H);
    if(gx>=W)gx=W-1; if(gx<0)gx=0; if(gy>=H)gy=H-1; if(gy<0)gy=0;
    unsigned char r,g,b; colour((grid[gy*W+gx]+range_db)/range_db,&r,&g,&b);
    put_ui(ux,uy,r,g,b);
  }
  static const double fl[]={100,1000,10000,20,20000,50,200,500,2000,5000,30,300,3000,70,700,7000,150,1500,15000};
  int used[19],nu=0;
  for(int i=0;i<19;i++){
    double frac=log10(fl[i]/20.0)/3.0;
    if(frac<fstart||frac>fstart+fspan) continue;
    int y=Y1-1-(int)((frac-fstart)/fspan*(Y1-Y0-1));
    rect(X0-6,y,6,2,24,32,24);
    int k; for(k=0;k<nu;k++) if(abs(used[k]-y)<36) break;
    if(k<nu) continue;
    used[nu++]=y;
    char fb[16]; if(fl[i]>=1000) snprintf(fb,sizeof fb,"%gk",fl[i]/1000);
    else snprintf(fb,sizeof fb,"%g",fl[i]);
    int ly=y-16; if(ly<Y0+4)ly=Y0+4; if(ly>Y1-36)ly=Y1-36;
    text(58-(int)strlen(fb)*16,ly,fb,2,24,32,24);
  }
  for(int i=0;i<=4;i++){
    int x=X0+(X1-X0)*i/4;
    char buf[32]; snprintf(buf,sizeof buf,"%.2fs",dur*(start+span*i/4));
    rect(x<X1?x:X1-2,Y1,2,4,24,32,24);
    int tw=(int)strlen(buf)*16, tx=x-(i?tw/2:0);
    if(tx<0)tx=0; if(tx+tw>1276)tx=1276-tw;
    text(tx,Y1+6,buf,2,24,32,24);
  }
  int rc=save_frame_png(path,out,outsz);
  mem=screen; free(scratch);
  return rc;
}

static int playing=0; static long playing_until=0; static int loop_mode=0; // PLAY long-press
static long play_started_ms=0, play_dur_ms=0, last_swap_ms=0;
// Window the playing segment was rendered for, so a zoom/pan while
// playing re-renders with the new window (seamless swap, see below).
static double play_win[4]; static int play_win_valid=0;
#define PLAY_MAX (44100*30)
typedef struct{ char name[32]; uint64_t total_f; uint32_t min_f,max_f;
  int32_t fb,tid,peak_in,peak_add; uint32_t mixed,calls;
  int32_t fmt,chn; int32_t peak_ch[4]; } DiagSlot; // fmt -1=unknown
// Double-buffered preview: the app renders into the inactive buffer and
// swaps `active`; the add-in keeps its position (rescaled if the segment
// length changed) and crossfades ~10 ms, so zoom/pan updates never
// restart playback. gen odd = playing. start_seq changes only on a fresh
// PLAY (position resets); swap_seq on every publish. loop wraps the
// add-in position modulo frames[active]. busy[b] counts add-in readers
// of buffer b (active + crossfade source); the app waits for it to drain
// before writing that buffer.
typedef struct{ uint32_t gen,start_seq,swap_seq,active,loop,frames[2],busy[2];
  uint32_t dbg_ch,dbg_calls,dbg_mixed;
  int16_t pcm[2][PLAY_MAX*2]; uint32_t target; DiagSlot d[8]; } PlayShm; // target: peak-reset generation
// RBJ biquad, Q=1/sqrt(2); one per edge = 12 dB/oct band limit (gentle)
typedef struct{ double b0,b1,b2,a1,a2,x1,x2,y1,y2; } Biquad;
static void biquad_init(Biquad*q,int highpass,double fc){
  if(fc<10)fc=10; if(fc>20000)fc=20000;
  double w0=2*M_PI*fc/44100.0, cw=cos(w0), alpha=sin(w0)/(2*0.70710678), a0=1+alpha;
  if(highpass){ q->b0=(1+cw)/2/a0; q->b1=-(1+cw)/a0; q->b2=q->b0; }
  else{ q->b0=(1-cw)/2/a0; q->b1=(1-cw)/a0; q->b2=q->b0; }
  q->a1=-2*cw/a0; q->a2=(1-alpha)/a0; q->x1=q->x2=q->y1=q->y2=0;
}
static double biquad_run(Biquad*q,double x){
  double y=q->b0*x+q->b1*q->x1+q->b2*q->x2-q->a1*q->y1-q->a2*q->y2;
  q->x2=q->x1; q->x1=x; q->y2=q->y1; q->y1=y; return y;
}
// Play only the visible window: t_start/t_span are fractions of the file,
// f_low/f_high the visible log-frequency band (Hz). Full view = plain preview.
// Renders the given window and publishes it into the inactive shm
// buffer, then swaps. restart=1 (fresh PLAY): add-in position resets.
// restart=0 (zoom/pan while playing): position is preserved (rescaled)
// and crossfaded by the add-in, so playback never jumps back to the
// start. Rendering happens before touching shm, so a failed update
// leaves the current playback untouched.
static void play_wav(const char*path,double t_start,double t_span,double f_low,double f_high,int restart){
  Wav w; if(load_wav(path,&w)){ if(restart){playing=0;playing_until=0;} return; }
  if(t_start<0)t_start=0; if(t_span<=0||t_start+t_span>1)t_span=1-t_start;
  double seg_frames=t_span*w.frames;
  long out=(long)(seg_frames*44100.0/w.rate);
  if(out>PLAY_MAX)out=PLAY_MAX;
  if(out<1)out=1;
  int use_hp=f_low>20.5, use_lp=f_high<19900.0;
  Biquad hp,lp;
  if(use_hp) biquad_init(&hp,1,f_low);
  if(use_lp) biquad_init(&lp,0,f_high);
  // Warm the filters on up to 0.25 s before the window (discarded), so a
  // zoomed-in low band does not start with filter-settling mush.
  long pre=0;
  if(use_hp||use_lp){
    pre=(long)(t_start*w.frames*44100.0/w.rate);
    if(pre>44100/4)pre=44100/4;
  }
  long fade=44100*5/1000; if(fade>out/2)fade=out/2;
  double*buf=malloc(sizeof(double)*out); if(!buf){free(w.data); if(restart){playing=0;playing_until=0;} return;}
  double orig_peak=0,filt_peak=0;
  for(long i=-pre;i<out;i++){
    double p=(t_start*w.frames)+(double)i*w.rate/44100.0;
    long j=(long)p; double fr=p-j;
    if(j<0){j=0;fr=0;} if(j>=w.frames)j=w.frames-1;
    float av=w.data[j], bv=j+1<w.frames?w.data[j+1]:av;
    double v=av+(bv-av)*fr;
    if(i>=0&&fabs(v)>orig_peak)orig_peak=fabs(v);
    if(use_hp) v=biquad_run(&hp,v);
    if(use_lp) v=biquad_run(&lp,v);
    if(i<0) continue;
    buf[i]=v; if(fabs(v)>filt_peak)filt_peak=fabs(v);
  }
  // Makeup: restore filtered peak toward original segment peak, max +12 dB.
  double gain=1.0;
  if((use_hp||use_lp)&&filt_peak>1e-9&&orig_peak>filt_peak){
    gain=orig_peak/filt_peak; if(gain>3.98)gain=3.98;
  }
  // Peak-normalise the rendered segment to about -3 dBFS so quiet
  // samples/bands preview at a useful level. Boost is capped at
  // +18 dB (x8) so near-silent segments do not explode; hot segments
  // are pulled down to the same ceiling instead of clipping.
  double rendered_peak=filt_peak*gain;
  if(rendered_peak>1e-9){
    double norm=0.708/rendered_peak;
    if(norm>8.0)norm=8.0;
    gain*=norm;
  }
  int16_t*seg=malloc(sizeof(int16_t)*out*2);
  if(!seg){ free(buf); free(w.data); if(restart){playing=0;playing_until=0;} return; }
  for(long i=0;i<out;i++){
    double v=buf[i]*gain;
    if(fade>0&&i<fade) v*=(double)i/fade;
    if(fade>0&&i>=out-fade) v*=(double)(out-1-i)/fade;
    if(v>1)v=1; if(v<-1)v=-1;
    short sv=(short)(v*32767); seg[i*2]=sv; seg[i*2+1]=sv;
  }
  free(buf);
  free(w.data);
  int fd=open("/tmp/spectro-play.shm",O_CREAT|O_RDWR,0666);
  if(fd<0){ free(seg); if(restart){playing=0;playing_until=0;} return; }
  if(ftruncate(fd,sizeof(PlayShm))!=0){close(fd);free(seg); if(restart){playing=0;playing_until=0;} return;}
  PlayShm*m=mmap(NULL,sizeof(PlayShm),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
  close(fd);
  if(m==MAP_FAILED){ free(seg); if(restart){playing=0;playing_until=0;} return; }
  int nxt=1-(__atomic_load_n(&m->active,__ATOMIC_SEQ_CST)&1u);
  // The buffer we are about to write was active until the last swap; a
  // stream may not have noticed that swap yet (so busy[nxt] is still 0)
  // or may still be crossfading from it. Give it a grace period, then
  // wait for its readers to drain.
  if(playing&&last_swap_ms){ long wait=20-(now_ms()-last_swap_ms);
    if(wait>0) usleep((useconds_t)wait*1000); }
  for(int i=0;i<200&&__atomic_load_n(&m->busy[nxt],__ATOMIC_SEQ_CST);i++) usleep(5000);
  if(__atomic_load_n(&m->busy[nxt],__ATOMIC_SEQ_CST)){
    munmap(m,sizeof(PlayShm)); free(seg);
    if(restart){playing=0;playing_until=0;} return; } // keep old playback
  memcpy(m->pcm[nxt],seg,sizeof(int16_t)*out*2);
  free(seg);
  m->frames[nxt]=(unsigned)out;
  __atomic_store_n(&m->loop,loop_mode?1u:0u,__ATOMIC_SEQ_CST);
  __atomic_store_n(&m->active,(unsigned)nxt,__ATOMIC_SEQ_CST);
  __atomic_add_fetch(&m->swap_seq,1,__ATOMIC_SEQ_CST);
  if(restart) __atomic_add_fetch(&m->start_seq,1,__ATOMIC_SEQ_CST);
  unsigned g=__atomic_load_n(&m->gen,__ATOMIC_SEQ_CST);
  if(!(g&1u)) __atomic_store_n(&m->gen,g+1,__ATOMIC_SEQ_CST); // odd = playing
  last_swap_ms=now_ms();
  play_win[0]=t_start; play_win[1]=t_span; play_win[2]=f_low; play_win[3]=f_high;
  play_win_valid=1;
  long dur_ms=out*1000/44100; if(dur_ms<30)dur_ms=30;
  long now=now_ms();
  if(restart||!playing){ play_started_ms=now; play_dur_ms=dur_ms; }
  else{ // preserve playback fraction across the update
    double frac=play_dur_ms>0?(double)(now-play_started_ms)/play_dur_ms:0;
    if(loop_mode) frac=frac-(long)frac;
    if(frac<0)frac=0; if(frac>1)frac=1;
    play_dur_ms=dur_ms; play_started_ms=now-(long)(frac*dur_ms);
  }
  playing=1;
  playing_until=loop_mode?0:play_started_ms+play_dur_ms; // loop: no expiry
  munmap(m,sizeof(PlayShm));
}
static void stop_playback(void){ // screen transitions: halt preview, reset PLAY state
  playing=0; playing_until=0; play_win_valid=0; loop_mode=0;
  int fd=open("/tmp/spectro-play.shm",O_RDWR); if(fd<0)return;
  if(ftruncate(fd,sizeof(PlayShm))!=0){close(fd);return;}
  PlayShm*m=mmap(NULL,sizeof(PlayShm),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
  close(fd); if(m==MAP_FAILED)return;
  unsigned g=__atomic_load_n(&m->gen,__ATOMIC_SEQ_CST);
  if(g&1u) __atomic_store_n(&m->gen,g+1,__ATOMIC_SEQ_CST); // even gen = stopped
  __atomic_store_n(&m->loop,0,__ATOMIC_SEQ_CST);
  munmap(m,sizeof(PlayShm));
}
static void draw_spectro(const char*path){
  stop_playback(); // opening a file: no preview carries over
  const char*nm=strrchr(path,'/'); analysing_name=nm?nm+1:path;
  analyse_progress=progress_ui;
  analyse_start=time(NULL); last_pct=-1;
  progress_ui(0);
  int W,H; double dur;
  float*grid=analyse_grid(path,&W,&H,&dur);
  analyse_progress=NULL;
  if(!grid){ psy_plate();
    char en[64]; fit(en,sizeof en,analysing_name,62,26); text(140,220,en,2,40,16,40);
    text(140,320,analyse_cancelled?"Cancelled.":"Could not read this WAV.",3,160,40,140);
    text(140,420,"Tap to go back.",2,90,40,90);
    pill(40,706,1200,88,40,16,40);
    flush_frame(); wait_back(); stop_playback(); return; }
  const char*name=strrchr(path,'/'); name=name?name+1:path;
  static const int ranges[]={60,75,90,105};
  int ri=2, zoom=1; long last_active=now_ms(); double centre=0.5, centre_f=0.5; int shift=0; char saved[1100]=""; long saved_at=0;
  ui_screen=3;
  while(1){
    lit=0; // full redraw: stale press back-buffer must never be restored over it
    draw_frame();
    const int X0=SX0,Y0=SY0,X1=SX1,Y1=SY1;
    double span=1.0/zoom, start=centre-span/2;
    if(start<0)start=0; if(start+span>1)start=1-span; centre=start+span/2;
    double fspan=1.0/zoom, fstart=centre_f-fspan/2;
    if(fstart<0)fstart=0; if(fstart+fspan>1)fstart=1-fspan; centre_f=fstart+fspan/2;
    if(playing){ // live filter: view moved -> re-render new window, keep looping
      double flo=20.0*pow(10.0,3*fstart), fhi=20.0*pow(10.0,3*(fstart+fspan));
      if(!play_win_valid||fabs(play_win[0]-start)>1e-9||fabs(play_win[1]-span)>1e-9||
         fabs(play_win[2]-flo)>0.01||fabs(play_win[3]-fhi)>0.01)
        play_wav(path,start,span,flo,fhi,0); // seamless swap, position kept
      else if(!loop_mode&&now_ms()>=playing_until) stop_playback();
    }
    // clean plates larger than every baked label: freq panel + plot surround + time strip
    rect(64,142,1160,540,252,232,170);
    pill(84,660,1148,54,252,232,170);
    rect(112,660,1092,54,252,232,170);
    for(int uy=Y0;uy<Y1;uy++) for(int ux=X0;ux<X1;ux++){
      int gx=(int)((start+span*(ux-X0)/(X1-X0))*W); double fr=fstart+fspan*(1.0-(double)(uy-Y0)/(Y1-Y0)); int gy=(int)((1.0-fr)*H);
      if(gx>=W)gx=W-1; if(gx<0)gx=0; if(gy>=H)gy=H-1;
      unsigned char r,g,b; colour((grid[gy*W+gx]+ranges[ri])/ranges[ri],&r,&g,&b);
      put_ui(ux,uy,r,g,b);
    }
    char st[96];
    snprintf(st,sizeof st,"zoom x%d -%ddB",zoom,ranges[ri]);
    int sx=1264-(int)strlen(st)*16;
    pill(sx-10,6,(int)strlen(st)*16+20,40,252,232,170);
    text(sx,10,st,2,40,16,40);
    char tn[96]; fit(tn,sizeof tn,name,26,12);
    pill(6,6,(int)strlen(tn)*16+20,40,252,232,170);
    text(16,10,tn,2,40,16,40);
    // decades first, then the rest only where they do not overlap
    static const double fl[]={100,1000,10000,20,20000,50,200,500,2000,5000,30,300,3000,70,700,7000,150,1500,15000};
    rect(70,Y0-8,104,Y1-Y0+16,252,232,170);
    int used[19],nu=0;
    for(int i=0;i<19;i++){
      double frac=log10(fl[i]/20.0)/3.0;
      if(frac<fstart||frac>fstart+fspan) continue;
      int y=Y1-1-(int)((frac-fstart)/fspan*(Y1-Y0-1));
      rect(X0-6,y,6,2,40,16,40);
      int k; for(k=0;k<nu;k++) if(abs(used[k]-y)<36) break;
      if(k<nu) continue;
      used[nu++]=y;
      char fb[16]; if(fl[i]>=1000) snprintf(fb,sizeof fb,"%gk",fl[i]/1000); else snprintf(fb,sizeof fb,"%g",fl[i]);
      int ly=y-16; if(ly<Y0+4)ly=Y0+4; if(ly>Y1-36)ly=Y1-36; text(164-(int)strlen(fb)*16,ly,fb,2,40,16,40);
    }
    for(int i=0;i<=4;i++){
      int x=X0+(X1-X0)*i/4;
      char buf[32]; snprintf(buf,sizeof buf,"%.2fs",dur*(start+span*i/4));
      rect(x<X1?x:X1-2,Y1,2,4,40,16,40);
      int tw=(int)strlen(buf)*16, tx=x-(i?tw/2:0); if(tx+tw>1276)tx=1276-tw;
      pill(tx-24,Y1+2,tw+48,40,255,214,196);
      text(tx,Y1+6,buf,2,40,16,40);
    }
    if(saved[0]){ pill(190,340,900,120,252,232,170);
      text(230,380,saved,3,40,16,40); }
    frame_button(0,"RANGE BANK",244,150,160);
    frame_button(1,"ZOOM OUT",244,150,160);
    frame_button(2,"ZOOM IN",244,150,160);
    frame_button(3,playing?(loop_mode?"LOOP":"STOP"):"PLAY",249,180,40);
    frame_button(4,"BACK",240,70,130);
    { long rem_idle=300000-(now_ms()-last_active); // loop playback does not reset idle
      if(rem_idle<=30000){ int sec=(int)((rem_idle+999)/1000); if(sec<1)sec=1;
        draw_idle_banner(sec); } }
    flush_frame();
    int x,y,r;
  again:
    if(playing&&!loop_mode&&now_ms()>=playing_until){ stop_playback(); continue; } // once: auto STOP->PLAY
    { int tmo=2000;
      long to_warn=270000-(now_ms()-last_active);
      if(to_warn<=2000) tmo=1000; // 1 s ticks so the countdown moves each second
      if(playing&&!loop_mode){ long rem=playing_until-now_ms()+50; if(rem<50)rem=50; if(rem<tmo)tmo=(int)rem; }
      r=wait_tap(tmo,&x,&y); }
    if(r==2&&(x==-7||x==-8||x==-3)){ if(x==-7)shift=1; else if(x==-8)shift=0;
      last_active=now_ms(); goto again; } // SHIFT/push-down count as activity (cancel warning)
    if(!r){ if(playing&&!loop_mode&&now_ms()>=playing_until){ stop_playback(); continue; }
      if(now_ms()-last_active>=300000) break; // 5 min idle (warned for last 30 s)
      if(saved[0]){ saved[0]=0; continue; } continue; }
    if(now_ms()-last_active>=270000){ // warning input: cancel only, do not act
      if(x==-7)shift=1; else if(x==-8)shift=0;
      last_active=now_ms(); continue; }
    last_active=now_ms();
    if(saved[0]){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
      long now=ts.tv_sec*1000+ts.tv_nsec/1000000;
      if(now-saved_at<1500){ if(x==-7)shift=1; else if(x==-8)shift=0; continue; } // keep message, but track SHIFT
      saved[0]=0; }
    if(x>=0){ // tap
      if(y>=BTN_Y&&y<BTN_Y+BTN_H&&x>=BTN_X[0]&&x<BTN_X[4]+BTN_W[4]){
        if(x<BTN_X[1]) ri=(ri+1)%4;
        else if(x<BTN_X[2]){ if(zoom>1)zoom/=2; }
        else if(x<BTN_X[3]){ if(zoom<16)zoom*=2; }
        else if(x<BTN_X[4]){ if(playing) stop_playback(); // tap (any length) stops
          else { loop_mode=tap_duration_ms>=600; // long-press PLAY = loop
            play_wav(path,start,span,20.0*pow(10.0,3*fstart),20.0*pow(10.0,3*(fstart+fspan)),1); } }
        else break;
      }else if(x>=SX0&&x<SX1&&y>=SY0&&y<SY1){ // tap centre: zoom in there
        centre=start+span*(x-SX0)/(double)(SX1-SX0); centre_f=fstart+fspan*(1.0-(double)(y-SY0)/(SY1-SY0)); if(zoom<16)zoom*=2;
      }else{ flush_frame(); goto again; } // margins: ignore
    }else{
      int kc=-x;
      if(kc==7)shift=1; else if(kc==8)shift=0;
      else if(kc==1){ if(shift){ if(zoom<16)zoom*=2; } else centre+=span/10; }
      else if(kc==2){ if(shift){ if(zoom>1)zoom/=2; } else centre-=span/10; }
      else if(kc==5){ if(shift) ri=(ri+1)%4; else centre_f+=fspan/4; } // + freq up, SHIFT+ RANGE
      else if(kc==6){ if(shift) ri=(ri+3)%4; else centre_f-=fspan/4; } // - freq down, SHIFT- RANGE
      else if(kc>=11&&kc<=14) ri=kc-11; // PAD BANK A-D: -60/-75/-90/-105 dB direct
      else if(kc==4) break; // jog push up: back
      else if(kc==9&&shift){ char out[1100]; // SHIFT+BROWSE: save PNG (debug)
          if(save_plain_png(path,grid,W,H,dur,name,zoom,ranges[ri],start,span,fstart,fspan,out,sizeof out)==0){
            const char*bn=strrchr(out,'/'); snprintf(saved,sizeof saved,"PNG saved in the Outbox directory"); (void)out;
          } else snprintf(saved,sizeof saved,"save failed");
          { struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
            saved_at=ts.tv_sec*1000+ts.tv_nsec/1000000; }
        }
    }
  }
  stop_playback(); // BACK / jog push / idle: back to list stops preview
  free(grid);
}
static int about_screen(void){
  ui_screen=4;
  // Rumble-style ABOUT: Shu-supplied artwork left, info column right
  for(int y=0;y<800;y++) for(int x=0;x<800;x++){
    unsigned v=ABOUT565[(y*640/800)*640+(x*640/800)];
    put_ui(x,y,((v>>11)&31)*255/31,((v>>5)&63)*255/63,(v&31)*255/31);
  }
  rect(800,0,480,800,250,232,190);
  rect(800,0,8,800,40,16,40);
  // CuckooParrot logo, larger (154x151 -> 231x226), centred in column
  for(int j=0;j<226;j++) for(int i=0;i<231;i++){
    const unsigned char*px=&LOGO[((j*151/226)*154+(i*154/231))*4];
    if(px[3]>128) put_ui(924+i,36+j,px[0],px[1],px[2]);
  }
  text(908,282,"Spectrogram",3,40,16,40);
  text(972,340,"Version 3.24.3",2,160,40,140);
  text(856,388,"by CuckooParrot & Musey",2,40,16,40);
  text(920,428,"cuckooparrot.com",2,160,40,140);
  text(872,484,"A WAV spectrogram",2,40,16,40);
  text(904,520,"browser for MPC.",2,40,16,40);
  text(840,568,"Opens over the MPC screen;",2,90,40,90);
  text(920,604,"MPC keeps running.",2,90,40,90);
  text(856,648,"Font: EmuTOS 8x16",2,90,40,90);
  psy_button(154,BTN_Y,330,BTN_H,"UNINSTALL",255,183,71);
  psy_button(950,BTN_Y,267,BTN_H,"BACK",127,216,190);
  flush_frame();
  int x,y; if(wait_tap(300000,&x,&y)&&x>=154&&x<484&&y>=BTN_Y&&y<BTN_Y+BTN_H) return 1;
  return 0;
}
static int uninstall_confirm(void){ // returns 1 if confirmed
  ui_screen=1;
  rect(0,0,1280,800,190,176,160);
  text(16,14,"Spectrogram",3,24,32,24);
  text(16,280,"Uninstall Spectrogram?",3,24,32,24);
  text(16,340,"MPC restarts once. Unsaved work is lost.",3,24,32,24);
  button(16,640,600,120,"CANCEL",128,146,122);
  button(664,640,600,120,"UNINSTALL",150,90,80);
  flush_frame();
  int cx,cy;
  if(wait_tap(60000,&cx,&cy)&&cx>=664&&cx<1264&&cy>=640&&cy<760){ // button only
    FILE*f=fopen("/tmp/spectro-uninstall","w"); if(f)fclose(f);
    return 1;
  }
  return 0;
}
int main(int argc,char**argv){
  const char*base=argc>1?argv[1]:"."; snprintf(base_dir,sizeof base_dir,"%s",base);
  char path[1200];
  snprintf(path,sizeof path,"%s/app.log",base); applog=fopen(path,"a");
  FILE*rf;  snprintf(path,sizeof path,"%s/touch.txt",base);
  rf=fopen(path,"r"); if(rf){ if(fscanf(rf,"%d",&touchmode)!=1)touchmode=0; fclose(rf); }
  mem=calloc(1280*800,4);
  psy_plate();
  text(140,300,"SCANNING WAV FILES...",3,160,40,140);
  text(140,380,"CuckooParrot & Musey",2,90,40,90);
  pill(40,706,1200,88,40,16,40);
  flush_frame();
  // scan MPC drives
  DIR*d=opendir("/media");
  if(d){ struct dirent*e; while((e=readdir(d))){
    if(e->d_name[0]=='.')continue;
    if(!strcmp(e->d_name,"acvs-content"))continue; // factory expansions: slow, rarely the target
    char root[512]; snprintf(root,sizeof root,"/media/%s",e->d_name);
    struct stat st; if(!stat(root,&st)&&!S_ISDIR(st.st_mode)){
      size_t len=strlen(e->d_name);
      if(len>4&&!strcasecmp(e->d_name+len-4,".wav")&&nfiles<MAXFILES){
        files[nfiles]=strdup(root); fmtime[nfiles]=st.st_mtime; nfiles++;
      }
    } else scan(root,0);
  } closedir(d); }
  { int*order=malloc(sizeof(int)*nfiles);
    for(int i=0;i<nfiles;i++)order[i]=i;
    qsort(order,nfiles,sizeof(int),cmpidx);
    char**sorted=malloc(sizeof(char*)*nfiles);
    for(int i=0;i<nfiles;i++)sorted[i]=files[order[i]];
    memcpy(files,sorted,sizeof(char*)*nfiles); free(order); free(sorted); }
  if(applog){fprintf(applog,"found %d wav\n",nfiles);fflush(applog);}
  touch_init(); unlink("/tmp/spectro-keys"); keys_off=0;
  if(touchfd>=0) ioctl(touchfd,0x40044590,1); // EVIOCGRAB: taps stay in app
  usleep(700000);
  char buf[4096]; if(touchfd>=0) while(read(touchfd,buf,sizeof buf)>0){}
  rebuild_view(); rebuild_entries();
  int page=0, per=LIST_PER;
  int maxpage=nent?(nent-1)/per:0;
  press_cb=press_highlight;
  cur_page=page; draw_list(page);
  while(1){
    int x,y;
    if(!wait_tap_idle(300000,&x,&y)) break; // 5 min idle -> back to MPC (30 s warning)
    if(x<0){ // physical key: 1 jog+ 2 jog- 3 push dn 4 push up 5 plus 6 minus 7 shift dn 8 shift up
      static int shift=0; static long long push_at=0;
      int kc=-x, step=shift?10:1;
      if(kc==7)shift=1; else if(kc==8)shift=0;
      else if(kc==1){ sel+=step; if(sel>=nent)sel=nent?nent-1:0; }
      else if(kc==2){ sel-=step; if(sel<0)sel=0; }
      else if(kc==5){ sel+=LIST_PER; if(sel>=nent)sel=nent?nent-1:0; }
      else if(kc==6){ sel-=LIST_PER; if(sel<0)sel=0; }
      else if(kc==3){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); push_at=ts.tv_sec*1000LL+ts.tv_nsec/1000000; }
      else if(kc==4){
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
        if(push_at&&ts.tv_sec*1000LL+ts.tv_nsec/1000000-push_at>=700){
          browser_up();
        }else if(sel<nent){
          if(ent_dir[sel]==2) browser_up();
          else if(ent_dir[sel]==1){ snprintf(cur_dir,sizeof cur_dir,"%s",ent_path[sel]); rebuild_entries(); sel=0; }
          else { draw_spectro(ent_path[sel]);  }
        }
      }
      page=nent?sel/per:0; maxpage=nent?(nent-1)/per:0; cur_page=page; draw_list(page);
      continue;
    }
    if(y>=148&&y<200){
      if(x>=980&&x<1160){ if(about_screen()&&uninstall_confirm()) break; }
      else if(x>=120&&x<300) browser_up();
      else if(x>=320&&x<560) search_keyboard();
      else { draw_list(page); continue; }
      rebuild_view(); rebuild_entries(); page=0; sel=0; maxpage=nent?(nent-1)/per:0;
      cur_page=page; draw_list(page);
    }else if(y>=BTN_Y&&y<BTN_Y+BTN_H){
      if(x>=BTN_X[0]&&x<BTN_X[0]+BTN_W[0]){ if(page>0){ page--; sel=page*per; } }
      else if(x>=BTN_X[1]&&x<BTN_X[1]+BTN_W[1]){ if(page<maxpage){ page++; sel=page*per; } }
      else if(x>=BTN_X[4]&&x<BTN_X[4]+BTN_W[4]) break;
      else { draw_list(page); continue; }
      cur_page=page; draw_list(page);
    }else if(y>=ROW_Y&&y<ROW_Y+LIST_PER*ROW_H&&page*per+(y-ROW_Y)/ROW_H<nent){
      int vi=page*per+(y-ROW_Y)/ROW_H;
      sel=vi;
      if(ent_dir[vi]==2){ browser_up(); page=0; }
      else if(ent_dir[vi]==1){ snprintf(cur_dir,sizeof cur_dir,"%s",ent_path[vi]); rebuild_entries(); sel=0; page=0; }
      else draw_spectro(ent_path[vi]);
      maxpage=nent?(nent-1)/per:0; cur_page=page;
      draw_list(page);
    }else draw_list(page);
  }
  stop_playback(); // EXIT / idle / uninstall
  unlink("/tmp/spectro-overlay.on");
  unlink("/tmp/spectro-frame.raw");
  if(touchfd>=0) ioctl(touchfd,0x40044590,0);
  if(applog)fclose(applog);
  return 0;
}
