"""Compile the actual Pocket notification handlers against a fake monotonic clock."""
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1] if len(sys.argv)>1 else "esp32/components/muse/muse_home.c").read_text()

def segment(start, end):
    pos = source.index(start)
    return source[pos:source.index(end, pos)]

body = r"""
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#define xSemaphoreTake(a,b) ((void)0)
#define xSemaphoreGive(a) ((void)0)
#undef strlcpy
#define strlcpy(d,s,n) snprintf(d,n,"%s",s)
static int pklock=1,remote_ack;
static int64_t now,nextFetch;
static int64_t pktime(void){return now;}
"""
body += segment('typedef struct {int dd,mm','static lv_obj_t *inboxBtn')
body += segment('static int unread_count(', 'static SemaphoreHandle_t pklock;')
body += segment('static void set_place(', 'extern bool pocket_eco(void);')
body += r"""
int main(void){
 pocket store={0};pk=&store;
 pocket_in("Nfirst");now=3599;pocket_in("Nsecond");
 assert(pk->notes==2&&unread_count(pk->unread)==2);
 expire_notes(++now);
 assert(pk->notes==1&&pk->unread==1&&!pk->note[1][0]&&!strcmp(pk->note[0],"second"));
 for(int i=0;i<7;i++){now++;pocket_in("Nmore");}
 assert(pk->notes==6&&pk->unread==63&&pk->notetime[5]==3602);
 pk->unread&=~2u;
 now=4501;pocket_in("R15");assert(pk->notes==6);
 now++;expire_notes(now);assert(pk->notes==5&&pk->unread==29);
 now+=5;expire_notes(now);assert(pk->notes==0&&pk->unread==0);
 pocket_in("R30");pocket_in("R0");pocket_in("N30");
 now+=1799;expire_notes(now);assert(pk->notes==1);
 now++;expire_notes(now);assert(pk->notes==0);
 pocket_in("L2517,12144,淡水區");assert(pk->mobile&&!strcmp(pk->district,"淡水區"));
 pk->updated=123;
 pocket_in("L2517,12144,Shinjuku");assert(!strcmp(pk->district,"Shinjuku")&&pk->updated==123);
 pocket_in("L100,200,\xe6\xb7");assert(!pk->district[0]&&!pk->updated);
 pocket_in("L100,200,Taipei");pocket_in("D");assert(!pk->mobile&&!pk->district[0]);
 pocket_in("L100,200");assert(!pk->district[0]);
 pocket_in("L100,200");pocket_in("C20261219");pocket_in("Eevent");
 pocket_in("Nmessage");pocket_in("Xn");
 assert(!pk->notes&&pk->mobile&&pk->items==1&&pk->lat==100);
 pocket_in("X");assert(!pk->mobile&&!pk->items);
 puts("PASS per-card expiry, unread masking, six-card cap, selective clearing");
}
"""
with tempfile.TemporaryDirectory() as folder:
    dest = Path(folder)/"test"
    subprocess.run(["cc","-std=c11","-Werror","-x","c","-","-o",dest],input=body,text=True,check=True)
    subprocess.run([dest],check=True)
