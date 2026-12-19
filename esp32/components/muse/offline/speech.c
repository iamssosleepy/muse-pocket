// Local Mandarin PCM, 16 kHz. Only the synthesis copy is normalized.
#include "speech.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "esp_tts_voice_template.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
#include <string.h>
#include "simp.h"
#define N 32768
#define MAX_TEXT 16384
typedef struct {char pending[MAX_TEXT],current[MAX_TEXT];int16_t pcm[N];} storage_t;
static storage_t *mem;
static TaskHandle_t job;
static SemaphoreHandle_t lock;
static atomic_uint seq, generated, consumed, runs;
static unsigned head,tail;
static bool running;
static atomic_int ready;
static unsigned char *voice_data;
static esp_tts_handle_t engine;
static void enter(void){xSemaphoreTake(lock,portMAX_DELAY);}
static void leave(void){xSemaphoreGive(lock);}
extern bool pocket_read(const esp_partition_t*,size_t,void*,size_t);
static bool setup(void){
    if(engine)return true;
    const esp_partition_t *part=NULL;
    if(esp_partition_register_external(NULL,0x1c00000,0x300000,"xiaole",ESP_PARTITION_TYPE_DATA,0x53,&part)!=ESP_OK)return false;
    voice_data=heap_caps_malloc(2938039,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!voice_data){ready=-2;return false;}
    for(size_t i=0;i<2938039;i+=8192){
        size_t n=2938039-i;if(n>8192)n=8192;
        if(!pocket_read(part,i,voice_data+i,n)){ready=-3;return false;}
        if(i%65536==0)vTaskDelay(1);
    }
    if(memcmp(voice_data,"xiaole_20220719",15)){ready=-4;return false;}
    esp_tts_voice_t *v=esp_tts_voice_set_init(&esp_tts_voice_template,voice_data);
    if(!v)return false;
    engine=esp_tts_create(v);
    return engine!=NULL;
}
static unsigned code(const unsigned char **s){
    unsigned c=*(*s)++; if(c<128)return c;
    int n=(c>=240)?3:(c>=224)?2:1;
    c&=127>>(n+1);
    while(n--){unsigned d=**s;if((d&192)!=128)return 0;(*s)++;c=(c<<6)|(d&63);}
    return c;
}
static void put(char **b,unsigned c){
    if(c<128){*(*b)++=c;return;}
    *(*b)++=224|(c>>12);*(*b)++=128|((c>>6)&63);*(*b)++=128|(c&63);
}
static void send_pcm(unsigned generation,const int16_t *src,int n){
    while(n>0 && generation==seq){
        enter();
        if(generation!=seq){leave();break;}
        unsigned k=N-(head-tail); if(k>(unsigned)n)k=n;
        if(k>512)k=512;
        for(unsigned i=0;i<k;i++)mem->pcm[head++%N]=*src++;
        generated+=k;
        leave();n-=k;
        if(!k)vTaskDelay(pdMS_TO_TICKS(10)+1);
    }
}
#undef N
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
static atomic_int cloud_last, cloud_ok, cloud_kind;
static int64_t retry_after;
static bool use_cloud;
static void wipe_buf(void *p,size_t n){volatile unsigned char *b=p;while(n--)*b++=0;}
// Called exclusively from the physical USB console. Never echo the command.
void tw_install(const char *p){
    nvs_handle_t h;bool ok=false;
    size_t n=strlen(p);
    if(n>=22 && n<320 && (p[0]=='g'||p[0]=='x') && p[1]==':' &&
       strspn(p+2,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.")==n-2 &&
       nvs_open("tw_speech",NVS_READWRITE,&h)==ESP_OK){
        ok=nvs_set_str(h,"api",p)==ESP_OK && nvs_commit(h)==ESP_OK;
        nvs_close(h);
    }
    printf("@cloud provision=%d\n",ok);fflush(stdout);
}
void tw_report(void){
    printf("@cloud kind=%d status=%d played=%d\n",(int)cloud_kind,(int)cloud_last,(int)cloud_ok);fflush(stdout);
}
static unsigned u32le(const unsigned char *p){
    return p[0]|(p[1]<<8)|(p[2]<<16)|((unsigned)p[3]<<24);
}
static size_t google_pcm(unsigned char *buf,size_t n){
    buf[n]=0; char *p=strstr((char*)buf,"\"data\"");
    if(!p || !(p=strchr(p+6,':')))return 0;
    ++p;p+=strspn(p," \t\n\r");
    if(*p++!='"')return 0;
    char *end=strchr(p,'"');size_t len=0;
    if(!end || mbedtls_base64_decode(buf,n,&len,(unsigned char*)p,end-p) || len<44 ||
        memcmp(buf,"RIFF",4) || memcmp(buf+8,"WAVE",4))return 0;
    bool fmt=false;
    for(size_t j=12;j+8<=len;){
        size_t z=u32le(buf+j+4);
        if(z>len-j-8)return 0;
        if(!memcmp(buf+j,"fmt ",4)&&z>=16)
            fmt=u32le(buf+j+8)==65537 && u32le(buf+j+12)==24000 && u32le(buf+j+20)==1048578;
        if(fmt&&!memcmp(buf+j,"data",4)){
            int16_t *src=(int16_t*)(buf+j+8),*out=(int16_t*)buf;
            size_t samples=0;
            for(size_t i=0;i+2<z/2;i+=3){
                int a=src[i],b=src[i+1],c=src[i+2];
                out[samples++]=(3*a+b)/4;out[samples++]=(b+3*c)/4;
            }
            return samples;
        }
        j+=8+z+(z&1);
    }
    return 0;
}
static bool cloud_play(const char *text,unsigned gen){
    char cred[328]={0},auth[340]={0};size_t size=sizeof(cred);
    cloud_last=0;
    if(esp_timer_get_time()<retry_after){cloud_last=429;return false;}
    if(!pocket_read(NULL,0,cred,size)||strlen(cred)<21){wipe_buf(cred,sizeof(cred));return false;}
    bool x=cred[0]=='x';cloud_kind=x?2:1;
    char *q=NULL,*post=NULL;unsigned char *buf=NULL;
    esp_http_client_handle_t client=NULL;
    size_t used=0,samples=0,n=strlen(text);
    const size_t cap=1024*1024;
    if(n>1200)goto finish;
    q=malloc(2*n+1);post=malloc(2*n+540);
    buf=heap_caps_malloc(cap+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!q||!post||!buf){cloud_last=-2;goto finish;}
    char *b=q;
    for(const unsigned char *a=(const unsigned char*)text;*a;a++){
        if(*a=='"'||*a=='\\')*b++='\\';
        *b++=*a<32?' ':*a;
    }
    *b=0;
    int m=snprintf(post,2*n+540,x?
      "{\"text\":\"%s\",\"voice_id\":\"eve\",\"language\":\"zh\",\"output_format\":{\"codec\":\"pcm\",\"sample_rate\":16000}}":
      "{\"model\":\"gemini-3.8-flash-lite-tts\",\"store\":false,\"input\":[{\"type\":\"user_input\",\"content\":[{\"type\":\"text\",\"text\":\"%s\",\"annotations\":[{\"type\":\"speech_metadata\",\"style\":\"Warm natural Taiwanese Mandarin, casual and conversational, with gentle pauses.\"}]}]}],\"response_format\":{\"type\":\"audio\"},\"generation_config\":{\"speech_config\":[{\"voice\":\"Kore\"}]}}",q);
    if(m<=0 || (size_t)m>=2*n+540 || gen!=seq)goto finish;
    esp_http_client_config_t cfg={
       .url=x?"https://api.grok.com/v1/tts":"https://generativelanguage.googleapis.com/v1beta/interactions",
       .method=HTTP_METHOD_POST,.timeout_ms=9000,.buffer_size=4096,.buffer_size_tx=4096,
       .crt_bundle_attach=esp_crt_bundle_attach,.disable_auto_redirect=true};
    client=esp_http_client_init(&cfg);
    cloud_last=-1;
    snprintf(auth,sizeof(auth),"%s%s",x?"Bearer ":"",cred+2);
    if(!client||esp_http_client_set_header(client,x?"Authorization":"x-goog-api-key",auth)!=ESP_OK ||
       esp_http_client_set_header(client,"Content-Type","application/json")!=ESP_OK ||
       esp_http_client_open(client,m)!=ESP_OK || gen!=seq ||
       esp_http_client_write(client,post,m)!=m)goto finish;
    int64_t length=esp_http_client_fetch_headers(client);
    int status=esp_http_client_get_status_code(client);cloud_last=status;
    if(status==429)retry_after=esp_timer_get_time()+60000000LL;
    if(status!=200 || length>(int64_t)cap)goto finish;
    int64_t deadline=esp_timer_get_time()+12000000LL;
    while(gen==seq && used<cap && esp_timer_get_time()<deadline){
        size_t room=cap-used;
        int got=esp_http_client_read(client,(char*)buf+used,room>4096?4096:room);
        if(got<=0)break;
        used+=got;
        if(esp_http_client_is_complete_data_received(client))break;
    }
    if(gen==seq && esp_http_client_is_complete_data_received(client)){
        samples=x?used/2:google_pcm(buf,used);
        if(samples<800)samples=0;
        if(x && used && (buf[0]=='{' && buf[1]=='"'))samples=0;
    }
    if(!samples)cloud_last=-3;
finish:
    if(client)esp_http_client_cleanup(client);
    wipe_buf(cred,sizeof(cred));wipe_buf(auth,sizeof(auth));
    if(q){wipe_buf(q,2*n+1);free(q);}
    if(post){wipe_buf(post,2*n+540);free(post);}
    if(samples && gen==seq){cloud_ok++;send_pcm(gen,(int16_t*)buf,samples);}
    if(buf){wipe_buf(buf,used);free(buf);}
    return samples>0;
}

#define N 32768
static void worker(void *arg){
    if(setup())ready=1;else if(!ready)ready=-1;
    for(;;){
        ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
        enter();unsigned generation=seq;
        if(!running){leave();continue;}
        memcpy(mem->current,mem->pending,MAX_TEXT);bool online=use_cloud;leave();
        const unsigned char *s=(const unsigned char*)mem->current;
        if(online && generation==seq && cloud_play((const char*)s,generation))s=(const unsigned char*)"";
        while(ready==1 && *s && generation==seq){
            char chunk[260],*b=chunk;
            while(*s && b-chunk<210){
                unsigned c=code(&s);
                if(c>=0x4e00&&c<=0x9fff)put(&b,simp[c-0x4e00]?simp[c-0x4e00]:c);
                else if(c>='0'&&c<='9')put(&b,c);
                else if((c>='A'&&c<='Z')||(c>='a'&&c<='z'))put(&b,c);
                else if(c==0x3002||c==0xff01||c==0xff1f||c=='!'||c=='?'||c=='\n'||c==0xff0c||c==','){
                    if(b!=chunk)break;
                }else if(b!=chunk && b[-1]!=' ')put(&b,' ');
            }
            *b=0;
            if(b==chunk)continue;
            esp_tts_stream_reset(engine);
            if(esp_tts_parse_chinese(engine,chunk)){
                while(generation==seq){
                    int n=0;short *samples=esp_tts_stream_play(engine,&n,3);
                    if(!samples||n<=0)break;
                    send_pcm(generation,samples,n);
                }
                static const int16_t gap[1200]={0};
                if(generated)send_pcm(generation,gap,1200);
            }
            vTaskDelay(1);
        }
        enter();
        memset(mem->current,0,MAX_TEXT);
        if(generation==seq){running=false;memset(mem->pending,0,MAX_TEXT);}
        leave();
    }
}
bool tw_begin(const char *text,bool online){
    if(!text||!*text||ready<0)return false;
    if(!job){
        if(!mem)mem=heap_caps_calloc(1,sizeof(storage_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!lock)lock=xSemaphoreCreateMutex();
        if(!mem||!lock||xTaskCreateWithCaps(worker,"mandarin",16384,NULL,4,&job,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)!=pdPASS)return false;
    }
    enter();use_cloud=online;++seq;++runs;head=tail=0;generated=consumed=0;
    strlcpy(mem->pending,text,MAX_TEXT);running=true;leave();
    xTaskNotifyGive(job);return true;
}
bool tw_start(const char *text){return tw_begin(text,true);}
void tw_stop(void){
    if(!job)return;
    enter();++seq;running=false;head=tail=0;memset(mem->pending,0,MAX_TEXT);leave();
}
int tw_read(int16_t *out,size_t count){
    if(!job)return -1;
    enter();size_t n=head-tail;if(n>count)n=count;
    for(size_t i=0;i<n;i++)out[i]=mem->pcm[tail++%N];
    consumed+=n;bool end=!running&&!n;leave();
    return end?-1:(int)n;
}
extern int eric_font_ready(void);
extern unsigned tw_glyphs(void);
void tw_status(void){
    printf("@tw ready=%d runs=%u generated=%u consumed=%u font=%d reads=%u\n",(int)ready,(unsigned)runs,(unsigned)generated,(unsigned)consumed,eric_font_ready(),tw_glyphs());fflush(stdout);
}
