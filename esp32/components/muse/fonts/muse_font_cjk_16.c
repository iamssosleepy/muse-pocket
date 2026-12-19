// Local 1.75C typeface: 24 px Noto Sans TC, SIL OFL. Unscaled 4-bit coverage.
#include "lvgl.h"
#include "esp_partition.h"
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
static const esp_partition_t *part;
static TaskHandle_t job;
static SemaphoreHandle_t gate,done;
static unsigned request;
static int result;
static unsigned reads;
typedef struct {unsigned id;uint8_t bytes[288];} tile;
static tile *cache;
#include "nvs.h"
static const esp_partition_t *audioPart;
static void *audioDst;
static size_t audioOffset,audioBytes;
static void reader(void *arg){
    for(;;){
        ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
        if(audioDst){
            if(audioPart)result=esp_partition_read(audioPart,audioOffset,audioDst,audioBytes);
            else{
                nvs_handle_t h;
                result=nvs_open("tw_speech",NVS_READONLY,&h);
                if(result==ESP_OK){
                    result=nvs_get_str(h,"api",audioDst,&audioBytes);
                    nvs_close(h);
                }
            }
            xSemaphoreGive(done);continue;
        }
        tile *e=&cache[request%256];
        e->id=0;
        result=esp_partition_read(part,request?32+(request-1)*288:0,e->bytes,288);
        if(!result)e->id=request;
        ++reads;
        xSemaphoreGive(done);
    }
}
static bool load(unsigned id){
    request=id;xTaskNotifyGive(job);xSemaphoreTake(done,portMAX_DELAY);return result==0;
}
static bool tried,ok;
int eric_font_ready(void){
    if(!tried){
        tried=true;
        gate=xSemaphoreCreateMutex();done=xSemaphoreCreateBinary();
        cache=heap_caps_calloc(256,sizeof(tile),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(gate&&done&&cache&&esp_partition_register_external(NULL,0x1400000,0x800000,"tc24",ESP_PARTITION_TYPE_DATA,0x52,&part)==ESP_OK &&
          xTaskCreate(reader,"font24",4096,NULL,8,&job)==pdPASS && load(0)&&!memcmp(cache[0].bytes,"ETC24V01",8))ok=true;
        printf("@tc24 ready=%d result=%d\n",ok,result);
    }
    return ok;
}
unsigned tw_glyphs(void){return reads;}
static bool info(const lv_font_t *font,lv_font_glyph_dsc_t *d,uint32_t u,uint32_t next) {
    (void)font; (void)next;
    uint32_t idx;
    if(u>=0x3000&&u<0x3200) idx=u-0x3000;
    else if(u>=0x3400&&u<0xa000) idx=u-0x3400+512;
    else if(u>=0xff00&&u<0xfff0) idx=u-0xff00+28160;
    else if(u>=0x2000&&u<0x2100) idx=u-0x2000+28400;
    else return false;
    if(!eric_font_ready())return false;
    d->gid.index=idx+1; d->box_w=d->box_h=d->adv_w=24;
    d->ofs_x=0; d->ofs_y=-3; d->stride=12; d->format=LV_FONT_GLYPH_FORMAT_A4;
    d->is_placeholder=0; return true;
}
static const void *paint(lv_font_glyph_dsc_t *d,lv_draw_buf_t *buf) {
    if(!ok||!d->gid.index||d->gid.index>28656)return NULL;
    if(!buf||d->req_raw_bitmap)return NULL;
    unsigned id=d->gid.index;
    xSemaphoreTake(gate,portMAX_DELAY);
    tile *e=&cache[id%256];
    if(e->id!=id&&!load(id)){xSemaphoreGive(gate);return NULL;}
    const uint8_t *p=e->bytes;
    for(int y=0;y<24;y++){
        uint8_t *dst=buf->data+y*buf->header.stride;
        for(int x=0;x<12;x++){uint8_t a=*p++; *dst++=(a>>4)*17; *dst++=(a&15)*17;}
    }
    xSemaphoreGive(gate);return buf;
}
const lv_font_t muse_font_cjk_16={.get_glyph_dsc=info,.get_glyph_bitmap=paint,.line_height=30,.base_line=6,.static_bitmap=0};

bool pocket_read(const esp_partition_t *source,size_t off,void *dst,size_t bytes){
 if(!dst||!eric_font_ready()||!job)return false;
 xSemaphoreTake(gate,portMAX_DELAY);
 audioPart=source;audioDst=dst;audioBytes=bytes;audioOffset=off;
 xTaskNotifyGive(job);xSemaphoreTake(done,portMAX_DELAY);
 bool success=result==ESP_OK;audioDst=NULL;audioPart=NULL;
 xSemaphoreGive(gate);return success;
}
