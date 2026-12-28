// Spectro overlay add-in: hooks MPC's DRM page flips and paints over
// the frame MPC just presented, while /tmp/spectro-overlay.on exists.
// MPC keeps running. by CuckooParrot & Musey
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <limits.h>
#include <sys/uio.h>
#include <pthread.h>
#include <sys/syscall.h>

#define DRM_PAGE_FLIP 0xC01864B0UL
#define DRM_ATOMIC    0xC03864BCUL
#define DRM_SETCRTC   0xC06864A2UL
#define DRM_GETFB2    0xC06464CEUL
#define DRM_MAP_DUMB  0xC01064B3UL
#define DRM_OBJ_GETPROPS 0xC02864B9UL
#define DRM_GETPROPERTY  0xC04064AAUL

static int (*real_ioctl)(int, unsigned long, ...) = NULL;
static int active = 0;
static unsigned long flips = 0;


// --- MIDI read probe: log bytes MPC reads from internal MIDI ---
static ssize_t (*real_read)(int,void*,size_t)=NULL;
static int midi_fd_cache[64];
static int fd_is_midi(int fd){
  if(fd<0||fd>=64) return 0;
  if(midi_fd_cache[fd]) return midi_fd_cache[fd]>0;
  char path[64],target[256];
  snprintf(path,sizeof path,"/proc/self/fd/%d",fd);
  ssize_t n=readlink(path,target,sizeof target-1);
  if(n<=0){ midi_fd_cache[fd]=-1; return 0; }
  target[n]=0;
  midi_fd_cache[fd]=strstr(target,"midiC0")?1:-1;
  return midi_fd_cache[fd]>0;
}
ssize_t read(int fd,void*buf,size_t count){
  if(!real_read) real_read=dlsym(RTLD_NEXT,"read");
  ssize_t n=real_read(fd,buf,count);
  if(n>0 && active){
    static int fd_logged[64];
    if(fd>=0&&fd<64&&!fd_logged[fd]){
      struct stat st2;
      if(stat("/tmp/midi-probe.on",&st2)==0){
        fd_logged[fd]=1;
        char path[64],target[256]; snprintf(path,sizeof path,"/proc/self/fd/%d",fd);
        ssize_t tn=readlink(path,target,sizeof target-1); if(tn<0)tn=0; target[tn]=0;
        int lf=open("/tmp/midi-read.log",O_WRONLY|O_CREAT|O_APPEND,0644);
        if(lf>=0){ char line[384]; int o=snprintf(line,sizeof line,"read fd%d -> %s (%zd bytes)\n",fd,target,n); if(write(lf,line,o)<0){} close(lf); }
      }
    }
  }
  if(n>0 && active && fd_is_midi(fd)){
    struct stat st;
    if(stat("/tmp/midi-probe.on",&st)==0){
      int lf=open("/tmp/midi-read.log",O_WRONLY|O_CREAT|O_APPEND,0644);
      if(lf>=0){
        char line[512]; int o=snprintf(line,sizeof line,"midi %zd:",n);
        unsigned char*b=buf;
        for(int i=0;i<n&&o<500;i++) o+=snprintf(line+o,sizeof line-o," %02x",b[i]);
        line[o++]='\n';
        if(write(lf,line,o)<0){}
        close(lf);
      }
    }
  }
  return n;
}


static ssize_t (*real_readv)(int,const struct iovec*,int)=NULL;
ssize_t readv(int fd,const struct iovec*iov,int iovcnt){
  if(!real_readv) real_readv=dlsym(RTLD_NEXT,"readv");
  ssize_t n=real_readv(fd,iov,iovcnt);
  if(n>0 && active){
    static int fd_logged[64];
    if(fd>=0&&fd<64&&!fd_logged[fd]){
      struct stat st2;
      if(stat("/tmp/midi-probe.on",&st2)==0){
        fd_logged[fd]=1;
        char path[64],target[256]; snprintf(path,sizeof path,"/proc/self/fd/%d",fd);
        ssize_t tn=readlink(path,target,sizeof target-1); if(tn<0)tn=0; target[tn]=0;
        int lf=open("/tmp/midi-read.log",O_WRONLY|O_CREAT|O_APPEND,0644);
        if(lf>=0){ char line[384]; int o=snprintf(line,sizeof line,"read fd%d -> %s (%zd bytes)\n",fd,target,n); if(write(lf,line,o)<0){} close(lf); }
      }
    }
  }
  if(n>0 && active && fd_is_midi(fd)){
    struct stat st;
    if(stat("/tmp/midi-probe.on",&st)==0 && iovcnt>0){
      int lf=open("/tmp/midi-read.log",O_WRONLY|O_CREAT|O_APPEND,0644);
      if(lf>=0){
        char line[512]; int o=snprintf(line,sizeof line,"midi-readv %zd:",n);
        unsigned char*b=iov[0].iov_base;
        long m=n<(long)iov[0].iov_len?n:(long)iov[0].iov_len;
        for(int i=0;i<m&&o<500;i++) o+=snprintf(line+o,sizeof line-o," %02x",b[i]);
        line[o++]='\n'; if(write(lf,line,o)<0){} close(lf);
      }
    }
  }
  return n;
}


// --- ALSA hooks: MPC may read controller MIDI via libasound ---
static void probe_log_bytes(const char*tag,const unsigned char*b,long n){
  struct stat st; if(stat("/tmp/midi-probe.on",&st)!=0) return;
  int lf=open("/tmp/midi-read.log",O_WRONLY|O_CREAT|O_APPEND,0644); if(lf<0)return;
  char line[512]; int o=snprintf(line,sizeof line,"%s %ld:",tag,n);
  for(int i=0;i<n&&o<500;i++) o+=snprintf(line+o,sizeof line-o," %02x",b[i]);
  line[o++]='\n'; if(write(lf,line,o)<0){} close(lf);
}
static ssize_t (*real_snd_rawmidi_read)(void*,void*,size_t)=NULL;
ssize_t snd_rawmidi_read(void*rmidi,void*buffer,size_t size){
  if(!real_snd_rawmidi_read) real_snd_rawmidi_read=dlsym(RTLD_NEXT,"snd_rawmidi_read");
  if(!real_snd_rawmidi_read) return -1;
  ssize_t n=real_snd_rawmidi_read(rmidi,buffer,size);
  if(n>0&&active){
    probe_log_bytes("snd_rawmidi_read",buffer,n);
    struct stat ost;
    if(n==3&&stat("/tmp/spectro-overlay.on",&ost)==0){
      unsigned char*b=buffer; int code=0;
      if(b[0]==0xb0&&b[1]==0x64) code=b[2]<=0x40?1:2;
      else if(b[0]==0x90&&b[1]==0x6f) code=b[2]?3:4;
      else if(b[0]==0x90&&b[1]==0x36&&b[2]) code=5;
      else if(b[0]==0x90&&b[1]==0x37&&b[2]) code=6;
      else if(b[0]==0x90&&b[1]==0x31) code=b[2]?7:8;
      else if(b[0]==0x90&&b[1]==0x32) code=b[2]?9:10; // BROWSE (debug save with SHIFT)
      else if(b[0]==0x90&&b[1]>=0x23&&b[1]<=0x26&&b[2]) code=11+(b[1]-0x23); // PAD BANK A-D (notes 35-38): dB range stages
      if(code){
        int lf=open("/tmp/spectro-keys",O_WRONLY|O_CREAT|O_APPEND,0644);
        if(lf>=0){ char line[8]; int o=snprintf(line,sizeof line,"%d\n",code); if(write(lf,line,o)<0){} close(lf); }
        b[0]=0xfe; return 1; // active sensing: harmless, swallows the key
      }
    }
  }
  return n;
}
static int (*real_snd_seq_event_input)(void*,void**)=NULL;
int snd_seq_event_input(void*seq,void**ev){
  if(!real_snd_seq_event_input) real_snd_seq_event_input=dlsym(RTLD_NEXT,"snd_seq_event_input");
  if(!real_snd_seq_event_input) return -1;
  int r=real_snd_seq_event_input(seq,ev);
  if(r>=0&&active&&ev&&*ev) probe_log_bytes("snd_seq_event",*ev,28);
  return r;
}

static void alog(const char *m){
  FILE *f = fopen("/tmp/spectro-overlay.log","a");
  if(f){ fprintf(f,"%s\n",m); fclose(f); }
}

struct fb_cmd2 {
  uint32_t fb_id, width, height, pixel_format, flags;
  uint32_t handles[4], pitches[4], offsets[4];
  uint64_t modifier[4];
};
struct map_dumb { uint32_t handle, pad; uint64_t offset; };

static uint32_t cache_fb = 0;
static unsigned char *cache_mem = NULL;
static size_t cache_len = 0;
static uint32_t cache_pitch = 0, cache_w = 0, cache_h = 0;

static void paint_fb(int fd, uint32_t fb_id){
  if(!fb_id) return;
  if(fb_id != cache_fb){
    struct fb_cmd2 cmd; memset(&cmd,0,sizeof cmd); cmd.fb_id = fb_id;
    if(real_ioctl(fd, DRM_GETFB2, &cmd) != 0){ alog("GETFB2 failed"); return; }
    struct map_dumb md; memset(&md,0,sizeof md); md.handle = cmd.handles[0];
    if(real_ioctl(fd, DRM_MAP_DUMB, &md) != 0){ alog("MAP_DUMB failed"); return; }
    size_t len = (size_t)cmd.pitches[0] * cmd.height;
    unsigned char *mem = mmap(NULL, len, PROT_READ|PROT_WRITE, MAP_SHARED, fd, md.offset);
    if(mem == MAP_FAILED){ alog("mmap fb failed"); return; }
    if(cache_mem) munmap(cache_mem, cache_len);
    cache_mem = mem; cache_len = len; cache_fb = fb_id;
    cache_pitch = cmd.pitches[0]; cache_w = cmd.width; cache_h = cmd.height;
    char buf[128];
    snprintf(buf,sizeof buf,"mapped fb %u %ux%u pitch %u", fb_id, cmd.width, cmd.height, cmd.pitches[0]);
    alog(buf);
  }
  // frame file from app (1280x800 BGRA, UI space) if present
  {
    static unsigned char *frame=NULL; static long frame_mtime=0; static long frame_ino=0;
    struct stat fst;
    if(stat("/tmp/spectro-frame.raw",&fst)==0 && fst.st_size==1280*800*4){
      if(!frame) frame=malloc(1280*800*4);
      if(fst.st_mtime!=frame_mtime || (long)fst.st_ino!=frame_ino){
        FILE *ff=fopen("/tmp/spectro-frame.raw","rb");
        if(ff){ if(fread(frame,1,1280*800*4,ff)==1280*800*4){ frame_mtime=fst.st_mtime; frame_ino=(long)fst.st_ino; } fclose(ff); }
      }
      if(frame_mtime){
        for(int uy=0; uy<800; uy++) for(int ux=0; ux<1280; ux++){
          int fx=uy, fy=1279-ux;
          if(fx>=(int)cache_w || fy>=(int)cache_h) continue;
          unsigned char *src=frame+((size_t)uy*1280+ux)*4;
          unsigned char *dst=cache_mem+(size_t)fy*cache_pitch+fx*4;
          dst[0]=src[0]; dst[1]=src[1]; dst[2]=src[2]; dst[3]=255;
        }
        return;
      }
    }
  }
  // UI space 1280x800 rotated into portrait scanout: fx=uy, fy=1279-ux
  for(int uy=0; uy<800; uy++) for(int ux=0; ux<1280; ux++){
    int border = (ux<24||ux>=1256||uy<24||uy>=776);
    int diag = (abs(ux*800/1280-uy)<8)||(abs((1279-ux)*800/1280-uy)<8);
    int box = (ux>540&&ux<740&&uy>300&&uy<500);
    if(!border && !diag && !box) continue;
    unsigned char r = border?220:(box?40:240);
    unsigned char g = border?40:(box?200:200);
    unsigned char b = border?40:(box?80:40);
    int fx = uy, fy = 1279-ux;
    if(fx >= (int)cache_w || fy >= (int)cache_h) continue;
    unsigned char *p = cache_mem + (size_t)fy*cache_pitch + fx*4;
    p[0]=b; p[1]=g; p[2]=r; p[3]=255;
  }
}

struct atomic_arg {
  uint32_t flags, count_objs;
  uint64_t objs_ptr, count_props_ptr, props_ptr, prop_values_ptr, reserved, user_data;
};
struct obj_props {
  uint64_t props_ptr, prop_values_ptr;
  uint32_t count_props, obj_type, obj_id;
};
struct get_property {
  uint64_t values_ptr, enum_blob_ptr;
  uint32_t prop_id, flags;
  char name[32];
  uint32_t count_values, count_enum_blobs;
};
static uint32_t fb_id_prop = 0;
static void learn_fb_prop(int fd, uint32_t obj_id){
  if(fb_id_prop) return;
  struct obj_props op; memset(&op,0,sizeof op); op.obj_id = obj_id;
  if(real_ioctl(fd, DRM_OBJ_GETPROPS, &op)!=0) return;
  uint32_t *props = malloc(sizeof(uint32_t)*(op.count_props?op.count_props:1));
  uint64_t *vals = malloc(sizeof(uint64_t)*(op.count_props?op.count_props:1));
  op.props_ptr = (uint64_t)(uintptr_t)props;
  op.prop_values_ptr = (uint64_t)(uintptr_t)vals;
  if(real_ioctl(fd, DRM_OBJ_GETPROPS, &op)==0){
    for(uint32_t i=0;i<op.count_props;i++){
      struct get_property gp; memset(&gp,0,sizeof gp); gp.prop_id = props[i];
      if(real_ioctl(fd, DRM_GETPROPERTY, &gp)==0 && strcmp(gp.name,"FB_ID")==0){
        fb_id_prop = props[i];
        char buf[96]; snprintf(buf,sizeof buf,"FB_ID prop %u on obj %u", fb_id_prop, obj_id);
        alog(buf);
        break;
      }
    }
  }
  free(props); free(vals);
}
static uint32_t atomic_fb_id(int fd, void *arg){
  static int dumped=0;
  if(!dumped){
    dumped=1;
    struct atomic_arg *a0=arg;
    char buf[256];
    snprintf(buf,sizeof buf,"atomic flags=%x objs=%u ptrs=%llx %llx %llx %llx",
      a0->flags,a0->count_objs,
      (unsigned long long)a0->objs_ptr,(unsigned long long)a0->count_props_ptr,
      (unsigned long long)a0->props_ptr,(unsigned long long)a0->prop_values_ptr);
    alog(buf);
    uint32_t *objs=(uint32_t*)(uintptr_t)a0->objs_ptr;
    uint32_t *counts=(uint32_t*)(uintptr_t)a0->count_props_ptr;
    uint32_t *props=(uint32_t*)(uintptr_t)a0->props_ptr;
    uint64_t *vals=(uint64_t*)(uintptr_t)a0->prop_values_ptr;
    uint32_t idx=0;
    for(uint32_t o=0;o<a0->count_objs && o<8;o++){
      snprintf(buf,sizeof buf," obj %u count %u",objs[o],counts[o]); alog(buf);
      for(uint32_t i=0;i<counts[o] && i<16;i++,idx++){
        struct get_property gp; memset(&gp,0,sizeof gp); gp.prop_id=props[idx];
        int r=real_ioctl(fd,DRM_GETPROPERTY,&gp);
        snprintf(buf,sizeof buf,"  prop %u (%s r=%d) = %llu",props[idx],r==0?gp.name:"?",r,(unsigned long long)vals[idx]);
        alog(buf);
      }
      idx += counts[o]>16 ? counts[o]-16 : 0;
    }
  }
  struct atomic_arg *a = arg;
  uint32_t *objs = (uint32_t*)(uintptr_t)a->objs_ptr;
  uint32_t *counts = (uint32_t*)(uintptr_t)a->count_props_ptr;
  uint32_t *props = (uint32_t*)(uintptr_t)a->props_ptr;
  uint64_t *vals = (uint64_t*)(uintptr_t)a->prop_values_ptr;
  uint32_t idx = 0;
  for(uint32_t o=0;o<a->count_objs;o++){
    if(!fb_id_prop){
      uint32_t j=idx;
      for(uint32_t i=0;i<counts[o];i++,j++){
        struct get_property gp; memset(&gp,0,sizeof gp); gp.prop_id=props[j];
        if(real_ioctl(fd,DRM_GETPROPERTY,&gp)==0 && strcmp(gp.name,"FB_ID")==0){
          fb_id_prop=props[j]; alog("learned FB_ID prop from commit"); break;
        }
      }
    }
    for(uint32_t i=0;i<counts[o];i++,idx++){
      if(fb_id_prop && props[idx]==fb_id_prop && vals[idx])
        return (uint32_t)vals[idx];
    }
  }
  return 0;
}

int ioctl(int fd, unsigned long request, ...){
  va_list ap; va_start(ap, request);
  void *arg = va_arg(ap, void*);
  va_end(ap);
  if(!real_ioctl) real_ioctl = dlsym(RTLD_NEXT, "ioctl");
  if(request==DRM_ATOMIC || request==DRM_PAGE_FLIP){
    struct stat st;
    if(stat("/tmp/spectro-overlay.on",&st)==0){
      uint32_t fb_id = 0;
      if(request==DRM_PAGE_FLIP) fb_id = ((uint32_t*)arg)[1];
      else fb_id = atomic_fb_id(fd, arg);
      if(fb_id) paint_fb(fd, fb_id);
    }
  }
  int ret = real_ioctl(fd, request, arg);
  if(ret == 0 && (request==DRM_PAGE_FLIP || request==DRM_SETCRTC || request==DRM_ATOMIC)){
    flips++;
    if(flips<=3 || flips%300==0){
      char buf[96];
      snprintf(buf,sizeof buf,"flip %lu req %lx", flips, request);
      alog(buf);
    }
    (void)active;
  }
  return ret;
}

static void play_map_init(void);
__attribute__((constructor)) static void init(void){
  char exe[PATH_MAX];
  ssize_t n = readlink("/proc/self/exe", exe, sizeof exe-1);
  if(n<=0) return;
  exe[n]=0;
  const char *base = strrchr(exe,'/');
  base = base ? base+1 : exe;
  if(strcmp(base,"MPC")!=0) return;
  if(!real_ioctl) real_ioctl = dlsym(RTLD_NEXT, "ioctl");
  active=1; alog("addin init in MPC (ioctl+read hook)"); play_map_init();
}



// preview mix via shared memory, no alloc/IO in audio thread.
// Mixes into every snd_pcm_writei handle (main out, USB, ...), any
// frame count up to 4096, per-handle playback position and scratch.
#define PLAY_MAX (44100*30)
typedef struct{ char name[32]; uint64_t total_f; uint32_t min_f,max_f;
  int32_t fb,tid,peak_in,peak_add; uint32_t mixed,calls;
  int32_t fmt,chn; int32_t peak_ch[4]; } DiagSlot; // fmt -1=unknown
// Double-buffered preview (must match app.c): app renders into the
// inactive buffer and swaps `active`; we keep our position (rescaled if
// the segment length changed) and crossfade ~10 ms, so zoom/pan updates
// never restart playback. gen odd = playing. start_seq changes only on
// a fresh PLAY (position resets); swap_seq on every publish. loop wraps
// position modulo frames[active]. busy[b] counts readers of buffer b.
typedef struct{ uint32_t gen,start_seq,swap_seq,active,loop,frames[2],busy[2];
  uint32_t dbg_ch,dbg_calls,dbg_mixed;
  int16_t pcm[2][PLAY_MAX*2]; uint32_t target; DiagSlot d[8]; } PlayShm; // target: peak-reset generation
static PlayShm*play_map=NULL;
static long (*real_writei)(void*,const void*,unsigned long)=NULL;
static long (*real_frames_to_bytes)(void*,long)=NULL;
// Per-handle format recorded in snd_pcm_hw_params (outside audio path).
// fmt: ALSA snd_pcm_format_t (2=S16_LE, 6=S24_LE, 10=S32_LE), -1=unknown.
static void*fmt_handles[16]={0};
static volatile int fmt_val[16]={-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1}; static volatile unsigned fmt_chn[16];
static int fmt_lookup(void*pcm,int*fmt,unsigned*chn){
  for(int k=0;k<16;k++) if(fmt_handles[k]==pcm){
    *fmt=__atomic_load_n(&fmt_val[k],__ATOMIC_SEQ_CST);
    *chn=fmt_chn[k]; return 1; }
  return 0;
}
int snd_pcm_hw_params(void*h,void*params){
  static int (*real)(void*,void*)=NULL;
  static int (*get_fmt)(const void*,int*)=NULL;
  static int (*get_chn)(const void*,unsigned*)=NULL;
  if(!real){ real=dlsym(RTLD_NEXT,"snd_pcm_hw_params");
    get_fmt=dlsym(RTLD_NEXT,"snd_pcm_hw_params_get_format");
    get_chn=dlsym(RTLD_NEXT,"snd_pcm_hw_params_get_channels"); }
  if(!real) return -1;
  int r=real(h,params);
  if(r==0&&get_fmt&&get_chn){
    int f=-1; unsigned c=0; get_fmt(params,&f); get_chn(params,&c);
    int slot=-1;
    for(int k=0;k<16;k++){ if(fmt_handles[k]==h){slot=k;break;}
      if(!fmt_handles[k]){fmt_handles[k]=h;slot=k;break;} }
    if(slot>=0){ fmt_chn[slot]=c;
      __atomic_store_n(&fmt_val[slot],f,__ATOMIC_SEQ_CST); }
  }
  return r;
}
static void fmt_record(void*h,int f,unsigned c){
  int slot=-1;
  for(int k=0;k<16;k++){ if(fmt_handles[k]==h){slot=k;break;}
    if(!fmt_handles[k]){fmt_handles[k]=h;slot=k;break;} }
  if(slot>=0){ fmt_chn[slot]=c;
    __atomic_store_n(&fmt_val[slot],f,__ATOMIC_SEQ_CST); }
}
// Some streams are configured via set_params, whose internal hw_params
// call may not pass through our hook; record format/channels here too.
int snd_pcm_set_params(void*h,int format,int access,unsigned channels,
                       unsigned rate,int soft_resample,unsigned latency){
  static int (*real)(void*,int,int,unsigned,unsigned,int,unsigned)=NULL;
  if(!real) real=dlsym(RTLD_NEXT,"snd_pcm_set_params");
  if(!real) return -1;
  int r=real(h,format,access,channels,rate,soft_resample,latency);
  if(r==0) fmt_record(h,format,channels);
  return r;
}
// Slot table shared by writei (audio thread) and close hook.
static void*handles[8]={0};
static uint32_t poss[8]={0}, seen_start[8]={0}, seen_swap[8]={0}, seen_peak_reset[8]={0};
static uint32_t cur_buf[8]={0}, cur_len[8]={0}; // buffer/length poss refers to
static uint32_t fade_from[8]={0}, fade_len[8]={0}, fade_pos[8]={0};
static uint32_t fade_done[8]={0}, fade_total[8]={0}; // ~10 ms crossfade on swap
int snd_pcm_close(void*pcm){
  static int (*real)(void*)=NULL;
  if(!real) real=dlsym(RTLD_NEXT,"snd_pcm_close");
  for(int k=0;k<8;k++) if(handles[k]==pcm){
    handles[k]=0; poss[k]=0; seen_start[k]=0; seen_swap[k]=0; seen_peak_reset[k]=0;
    cur_buf[k]=0; cur_len[k]=0; fade_total[k]=0; fade_done[k]=0; }
  for(int k=0;k<16;k++) if(fmt_handles[k]==pcm){
    fmt_handles[k]=0; __atomic_store_n(&fmt_val[k],-1,__ATOMIC_SEQ_CST); fmt_chn[k]=0; }
  return real?real(pcm):-1;
}
long snd_pcm_writei(void*pcm,const void*buffer,unsigned long frames){
  if(!real_writei) real_writei=dlsym(RTLD_NEXT,"snd_pcm_writei");
  if(!real_writei) return -1;
  static int32_t scratch[8][4096*32];
  const void*buf=buffer; int mixed=0, slot=-1;
  uint32_t adv_len=0; int adv_loop=0; // for position advance after write
  if(play_map&&buffer&&frames>0&&frames<=4096){
    // Overflow (all 8 slots taken): pass through unmixed, never share pos.
    int is_new=0;
    for(int k=0;k<8;k++){ if(handles[k]==pcm){slot=k;break;}
      if(!handles[k]){handles[k]=pcm;slot=k;is_new=1;break;} }
    if(slot>=0){
      if(!real_frames_to_bytes) real_frames_to_bytes=dlsym(RTLD_NEXT,"snd_pcm_frames_to_bytes");
      long fb=real_frames_to_bytes?real_frames_to_bytes(pcm,1):8;
      int ch=(int)(fb/4); if(ch<2)ch=2; if(ch>32)ch=32;
      // Format gate: if hw_params was seen, mix only S32_LE with >=2ch
      // (fb alone cannot tell 2ch S32 from 4ch S16). If format is
      // unknown (stream opened before add-in loaded), fall back to the
      // fb-based behaviour above so working playback is not broken.
      int fmt=-1; unsigned chn=0;
      fmt_lookup(pcm,&fmt,&chn);
      { // diag for ABOUT screen: name/fmt/ch/peaks (no IO, bounded scan)
        DiagSlot*ds=&play_map->d[slot];
        if(is_new){ memset(ds,0,sizeof *ds); ds->fmt=-1;
          static const char*(*pcm_name)(void*)=NULL;
          if(!pcm_name) pcm_name=dlsym(RTLD_NEXT,"snd_pcm_name");
          const char*nm=pcm_name?pcm_name(pcm):NULL;
          if(nm){ int i=0; for(;i<31&&nm[i];i++)ds->name[i]=nm[i]; ds->name[i]=0; }
        }
        { uint32_t reset_gen=__atomic_load_n(&play_map->target,__ATOMIC_SEQ_CST);
          if(is_new) seen_peak_reset[slot]=reset_gen;
          else if(reset_gen!=seen_peak_reset[slot]){
            seen_peak_reset[slot]=reset_gen;
            ds->peak_ch[0]=ds->peak_ch[1]=ds->peak_ch[2]=ds->peak_ch[3]=0;
          } }
        ds->fb=(int32_t)fb; ds->fmt=fmt; ds->chn=(int32_t)chn;
        ds->total_f+=frames; ds->calls++;
        if(!ds->min_f||frames<ds->min_f)ds->min_f=(uint32_t)frames;
        if(frames>ds->max_f)ds->max_f=(uint32_t)frames;
        if(fmt==-1||fmt==10){ // peak per channel, raw S32 words, capped scan
          const int32_t*w=(const int32_t*)buffer;
          unsigned long nf=frames; if(nf*(unsigned long)ch>8192)nf=8192/ch;
          for(unsigned long i=0;i<nf;i++)for(int c=0;c<ch&&c<4;c++){
            int64_t v=w[i*ch+c]; if(v<0)v=-v;
            if(v>ds->peak_ch[c])ds->peak_ch[c]=(int32_t)v;
          }
        }
      }
      if(fmt!=-1){
        if(fmt!=10||chn<2) slot=-2; // known non-S32: pass through
        else { ch=(int)chn; if(ch>32)ch=32; }
      }
      if(slot>=0){
      uint32_t g=__atomic_load_n(&play_map->gen,__ATOMIC_SEQ_CST);
      if(!(g&1)){
        poss[slot]=0; fade_total[slot]=0; fade_done[slot]=0;
        seen_start[slot]=__atomic_load_n(&play_map->start_seq,__ATOMIC_SEQ_CST);
        seen_swap[slot]=__atomic_load_n(&play_map->swap_seq,__ATOMIC_SEQ_CST);
      }else{
        uint32_t ss=__atomic_load_n(&play_map->start_seq,__ATOMIC_SEQ_CST);
        uint32_t sw=__atomic_load_n(&play_map->swap_seq,__ATOMIC_SEQ_CST);
        int act=(int)(__atomic_load_n(&play_map->active,__ATOMIC_SEQ_CST)&1u);
        uint32_t len=play_map->frames[act]; if(len>PLAY_MAX)len=PLAY_MAX;
        int loop=__atomic_load_n(&play_map->loop,__ATOMIC_SEQ_CST)!=0;
        if(is_new||ss!=seen_start[slot]){ // fresh PLAY: start from 0
          seen_start[slot]=ss; seen_swap[slot]=sw;
          poss[slot]=0; fade_total[slot]=0; fade_done[slot]=0;
          cur_buf[slot]=(uint32_t)act; cur_len[slot]=len;
        }else if(sw!=seen_swap[slot]){ // seamless update: keep position
          fade_from[slot]=cur_buf[slot]; fade_len[slot]=cur_len[slot];
          fade_pos[slot]=poss[slot]; fade_done[slot]=0; fade_total[slot]=441;
          if(cur_len[slot]&&len)
            poss[slot]=(uint32_t)((uint64_t)poss[slot]*len/cur_len[slot]);
          if(len&&poss[slot]>=len) poss[slot]=loop?poss[slot]%len:len;
          cur_buf[slot]=(uint32_t)act; cur_len[slot]=len; seen_swap[slot]=sw;
        }else{ cur_buf[slot]=(uint32_t)act; cur_len[slot]=len; }
        uint32_t pos=poss[slot];
        if(len&&(loop||pos<len)){
          int fading=fade_done[slot]<fade_total[slot];
          __atomic_add_fetch(&play_map->busy[act],1,__ATOMIC_SEQ_CST);
          if(fading&&fade_from[slot]!=(uint32_t)act)
            __atomic_add_fetch(&play_map->busy[fade_from[slot]],1,__ATOMIC_SEQ_CST);
          int32_t*sc=scratch[slot];
          memcpy(sc,buffer,frames*ch*4);
          for(unsigned long i=0;i<frames;i++){
            uint32_t idx;
            if(loop) idx=(pos+(uint32_t)i)%len;
            else{ if(pos+i>=len) break; idx=pos+(uint32_t)i; }
            for(int c=0;c<2;c++){
              int32_t smp=play_map->pcm[act][idx*2+c];
              if(fading){
                uint32_t fi=fade_done[slot]+(uint32_t)i;
                if(fi<fade_total[slot]){
                  int32_t os=0; uint32_t fl=fade_len[slot];
                  if(fl){
                    if(loop) os=play_map->pcm[fade_from[slot]][((fade_pos[slot]+(uint32_t)i)%fl)*2+c];
                    else if(fade_pos[slot]+i<fl)
                      os=play_map->pcm[fade_from[slot]][(fade_pos[slot]+(uint32_t)i)*2+c];
                  }
                  double t=(double)(fi+1)/fade_total[slot];
                  smp=(int32_t)(os*(1.0-t)+smp*t);
                }
              }
              // Preview mix gain: segment is peak-normalised to -3 dBFS
              // in the app; x16384 puts that peak at about -15 dBFS in
              // the S32 stream, leaving headroom for the MPC mix itself
              // (was x4096, about -28 dBFS: too quiet).
              int64_t v=(int64_t)sc[i*ch+c]+(int64_t)smp*16384;
              sc[i*ch+c]=v>INT32_MAX?INT32_MAX:v<INT32_MIN?INT32_MIN:(int32_t)v;
            }
          }
          buf=sc; mixed=1; adv_len=len; adv_loop=loop;
          if(fading&&fade_from[slot]!=(uint32_t)act)
            __atomic_sub_fetch(&play_map->busy[fade_from[slot]],1,__ATOMIC_SEQ_CST);
          __atomic_sub_fetch(&play_map->busy[act],1,__ATOMIC_SEQ_CST);
        }
      }
      }
    }
  }
  long r=real_writei(pcm,buf,frames);
  if(mixed&&r>0&&slot>=0){
    if(adv_loop&&adv_len) poss[slot]=(poss[slot]+(uint32_t)r)%adv_len;
    else poss[slot]+=(uint32_t)r;
    if(fade_total[slot]){
      fade_pos[slot]+=(uint32_t)r; fade_done[slot]+=(uint32_t)r;
      if(fade_done[slot]>=fade_total[slot]){ fade_total[slot]=0; fade_done[slot]=0; }
    }
  }
  return r;
}
static void play_map_init(void){
  int fd=open("/tmp/spectro-play.shm",O_CREAT|O_RDWR,0666);
  if(fd<0)return;
  if(ftruncate(fd,sizeof(PlayShm))==0){
    void*m=mmap(NULL,sizeof(PlayShm),PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(m!=MAP_FAILED){ play_map=m; memset(play_map->d,0,sizeof play_map->d);
      for(int k=0;k<8;k++)play_map->d[k].fmt=-1;
      play_map->target=0; play_map->gen=0; play_map->start_seq=0;
      play_map->swap_seq=0; play_map->active=0; play_map->loop=0;
      play_map->frames[0]=play_map->frames[1]=0;
      play_map->busy[0]=play_map->busy[1]=0; }
  }
  close(fd);
}
