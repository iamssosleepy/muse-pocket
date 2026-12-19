"""Host-test the deployed C paths. Only synthetic audio, mock storage and local JSON."""
import subprocess, tempfile,sys
from pathlib import Path
sdk=Path(sys.argv[1]).resolve()
source=Path(sys.argv[2]).resolve() if len(sys.argv)>2 else Path('esp32/components/muse').resolve()
lib=sdk/'components/muse'
jsonlib=sdk/'managed_components/espressif__cjson/cJSON'
def section(name,first,last):
 s=(source/name).read_text()
 return s[s.index(first):s.index(last,s.index(first))]
def run(body,*files,args=()):
 with tempfile.TemporaryDirectory() as d:
  target=Path(d)/'run'
  subprocess.run(['cc','-std=c11','-I',lib,'-I',jsonlib,*files,'-x','c','-','-o',target,'-lm','-lz'],input=body,text=True,check=True)
  subprocess.run([target,*args],check=True)
common='''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <math.h>
'''
market=section('muse_home.c','// Public daily reference','// End of portable market')
run(common+'#include "cJSON.h"\n'+market+r'''
static bool parse(pk_market *m,const char *s,int fx){
 cJSON *rows=cJSON_Parse(s);bool ok=market_parse(m,rows,fx);cJSON_Delete(rows);return ok;
}
int main(int argc,char **argv){
 pk_market m={0};
 assert(!parse(&m,"<html>",0));
 assert(!parse(&m,"[]",1));
 assert(!market_date("20230229")&&market_date("1130229")==20240229);
 assert(parse(&m,"[{\"日期\":\"1151218\",\"指數\":\"發行量加權股價指數\",\"收盤指數\":\"100\",\"漲跌\":\"-\",\"漲跌點數\":\"2\",\"漲跌百分比\":\"1.96\"}]",0));
 assert(m.day==20261218&&m.points==-2&&m.pct<0);
 assert(parse(&m,"[{\"Date\":\"20260102\",\"USD/NTD\":\"32\",\"USD/JPY\":\"160\",\"RMB/NTD\":\"4.5\"},{\"Date\":\"20260101\",\"USD/NTD\":\"31\",\"USD/JPY\":\"150\",\"RMB/NTD\":\"4.6\"}]",1));
 assert(m.jpy==0.2&&m.usd==32&&m.cny==4.5);
 assert(!parse(&m,"[{\"Date\":\"20260103\",\"USD/NTD\":\"32\",\"USD/JPY\":\"0\",\"RMB/NTD\":\"4.5\"}]",1)&&m.fxday==20260102);
 if(argc==3){
   m=(pk_market){0};
   for(int i=1;i<3;i++){
    FILE *f=fopen(argv[i],"rb");assert(f);char data[98305]={0};assert(fread(data,1,98304,f)>0);fclose(f);
    assert(parse(&m,data,i==2));
   }
   printf("API %d %.2f %.2f %.2f / %d %.3f %.5f %.5f\n",m.day,m.index,m.points,m.pct,m.fxday,m.usd,m.jpy,m.cny);
 }
 puts("PASS market signs, dates, cross rate, malformed input, stale and zero guards");
}
''',jsonlib/'cJSON.c',args=sys.argv[3:])
memo=section('muse_voice.c','#define MEMO_SLOT','static void voice_task(void *arg)')
memo=memo.replace('ulTaskNotifyTake(pdTRUE,portMAX_DELAY);','if(!pending)return;pending=false;')
run(common+r'''
#include "muse_adpcm.h"
#include <zlib.h>
#define esp_crc32_le crc32
#define MUSE_AUDIO_CHUNK 320
#define ESP_OK 0
#define MUSE_MODE_IDLE 0
#define muse_state_mode(x) 0
#define muse_state_asleep() 0
#define muse_state_poke()
#define xQueueReceive(a,b,c) 0
#define pdTRUE 1
#define pdPASS 1
#define xTaskNotifyGive(t) (pending=true)
#define xTaskCreateWithCaps(a,b,c,d,e,f,g) (memo_writer=1)
#define heap_caps_malloc(n,c) malloc(n)
#define claim_audio(x)
#define muse_wakeword_set_playback(x)
#define muse_audio_write_end()
#define pre_reset()
typedef int TaskHandle_t,muse_input_event_t;
typedef struct {int address,size,encrypted;} esp_partition_t;
static esp_partition_t part={0xe30000,0x1d0000,0};
#define esp_partition_find_first(a,b,c) (&part)
static bool pending;
static uint8_t flash[0x1d0000];
static int16_t s_chunk[320];
static int played,reads;
static int esp_partition_read(const esp_partition_t*p,int off,void*d,int n){
 assert(off>=0&&off+n<=p->size);memcpy(d,flash+off,n);return 0;
}
static int esp_partition_write(const esp_partition_t*p,int off,void*d,int n){
 assert(off>=0&&off+n<=p->size);
 for(int i=0;i<n;i++)assert(flash[off+i]==255);
 memcpy(flash+off,d,n);return 0;
}
static int esp_partition_erase_range(const esp_partition_t*p,int off,int n){
 assert(off>=0&&off+n<=p->size);memset(flash+off,255,n);return 0;
}
static int muse_audio_read(int16_t *d,int n){
 for(int i=0;i<n;i++)d[i]=9000*sin(i*6.28318530718/40);
 reads++;return 0;
}
static int muse_audio_write(int16_t *d,int n){
 int peak=0;for(int i=0;i<n;i++)if(d[i]>peak)peak=d[i];
 assert(peak>5000);played++;return 0;
}
'''+memo+r'''
void act(int i,int op){pocket_memo_action(i,op);memo_storage_worker(NULL);}
int main(void){
 memset(flash,255,sizeof flash);flash[MEMO_SLOT+1024]=3;
 act(0,1);assert(memo_loaded&&memo_length[0]==0&&memo_length[1]==-1);
 act(1,7);assert(!memo_state&&!reads);
 act(0,7);assert(memo_state==2&&!reads);memo_run();memo_storage_worker(NULL);
 assert(memo_length[0]==3000&&reads==3000&&!memo_state);
 memo_loaded=false;act(0,1);assert(memo_length[0]==3000);
 act(0,7);assert(!memo_state);
 act(0,4);assert(memo_state==5);memo_run();assert(played==3000&&!memo_state);
 flash[4097]^=1;act(0,4);assert(memo_error&&!memo_state);
 act(0,6);assert(!memo_length[0]&&memo_empty(&part,0)&&flash[MEMO_SLOT+1024]==3);
 act(2,7);pocket_memo_action(2,0);memo_run();assert(!memo_state&&!memo_length[2]);
 puts("PASS synthetic 60s ADPCM record, save, rescan, play, corruption, no overwrite, delete, stop");
}
''',lib/'muse_adpcm.c')
