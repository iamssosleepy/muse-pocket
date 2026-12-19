"""Host regression for Muse Pocket's 24 kHz to 16 kHz playback path."""
import base64,io,math,struct,subprocess,sys,tempfile,wave,ctypes as c
from pathlib import Path
src=Path(sys.argv[1]).read_text()
crypto=Path(sys.argv[2]).resolve()
code=r"""
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "mbedtls/base64.h"
static unsigned head, tail, seq=1;
static int64_t now;
static int64_t esp_timer_get_time(void){return now;}
static void enter(void){}
static void leave(void){}
static int16_t audio[800000];
static void send_pcm(unsigned gen, const int16_t *src, int n){
    if(gen==seq){memcpy(audio+head,src,n*2);head+=n;}
}
"""+src[src.index('static unsigned u32le'):src.index('static bool cloud_play')]+r"""
int test(unsigned char *raw, int n, int chunk, int speed, int *first, int *early, int cancel){
    unsigned char buf[1048577];early_pcm_t e={0};
    head=tail=0;seq=1;*first=0;
    for(int start=0;start<n;start+=chunk){
        int end=start+chunk<n?start+chunk:n;
        memcpy(buf+start,raw+start,end-start);
        now=(int64_t)end*1000000/speed;
        if(cancel && start>=cancel)seq=2;
        preview_pcm(&e,buf,end,1);
        if(e.sent && !*first)*first=end;
        if(head-tail>32768)return -2;
    }
    *early=head;
    if(cancel)return head;
    size_t full=google_pcm(buf,n);
    if(!full || full<e.sent)return -1;
    send_pcm(1,(int16_t*)buf+e.sent,full-e.sent);
    return head==full && !memcmp(audio,buf,head*2)?(int)head:-3;
}
"""
with tempfile.TemporaryDirectory() as folder:
 d=Path(folder);(d/'test.c').write_text(code)
 subprocess.run(['cc','-shared','-fPIC','-O2','-Iinclude','-Iutilities','-Icore','-I../include','-Idrivers/builtin/include','utilities/base64.c',str(d/'test.c'),'-o',str(d/'test.so')],cwd=crypto,check=True)
 lib=c.CDLL(str(d/'test.so'))
 def run(data,chunk=4096,speed=150000,cancel=0):
  first=c.c_int();early=c.c_int()
  n=lib.test(data,len(data),chunk,speed,c.byref(first),c.byref(early),cancel)
  return n,first.value,early.value
 for samples in [6000,12001,24000,82800,96001,350000]:
  f=io.BytesIO()
  with wave.open(f,'wb') as w:
   w.setparams((1,2,24000,0,'NONE','NONE'))
   w.writeframes(b''.join(struct.pack('<h',int(32000*math.sin(i*.12))) for i in range(samples)))
  data=b'{"data":"'+base64.b64encode(f.getvalue())+b'"}'
  for chunk in [509,1024,4096,6151]:
   n,start,early=run(data,chunk)
   assert n==samples//3*2,(samples,chunk,n)
   if samples>=24000:assert start>0 and early>0
  if samples==82800:
   print('bytes',len(data),'first fast',run(data),'first slow',run(data,speed=8000))
   assert run(data,speed=8000)[1]>run(data)[1]
   assert run(data,cancel=1024)[0]==0
   assert run(data,cancel=40960)[0]==run(data[:40960],cancel=40960)[0]
   assert run(data[:64000])[0]==-1
   assert run(data.replace(b'UklG',b'!!!!'))[0]==-1
 print('PASS 24 byte-identical PCM comparisons plus slow link, cancel, truncation and malformed input')
