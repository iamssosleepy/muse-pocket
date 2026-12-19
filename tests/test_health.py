"""Verify the real status encoder with a stub NimBLE transport."""
from pathlib import Path
import subprocess
import tempfile

src = Path("esp32/components/muse/muse_ble.c").read_text()
def code(start, end):
    i = src.index(start)
    return src[i:src.index(end,i)]
program = """
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#define BLE_HS_CONN_HANDLE_NONE 65535
static atomic_uint observerEpoch,radioEpoch,s_conn_gen;
static atomic_bool relayChat,refreshHealth;
static int s_secure,s_conn=1,s_status_handle=2,notifications,fail;
struct os_mbuf {uint8_t bytes[10];};
static struct os_mbuf buf;
static int muse_wifi_connected(void){return 1;}
static int phone_route(void){return 0;}
static struct os_mbuf *ble_hs_mbuf_from_flat(uint8_t *data,int n){
 assert(n==10);memcpy(buf.bytes,data,n);return &buf;
}
static int ble_gatts_notify_custom(int c,int ch,struct os_mbuf *b){
 assert(c==s_conn&&ch==2&&b==&buf);
 if(fail)return 1;
 notifications++;return 0;
}
"""
program += code("bool phone_path(void){","bool phone_route(void){")
program += code("bool pocket_observing(void){","/* The connection a write")
program += """
static void emit(int power){pocket_health(7,4,power,6,1,3);}
int main(void){
 s_conn_gen=radioEpoch=1;
 emit(78);assert(!notifications);
 s_secure=1;emit(78);assert(!notifications);
 observerEpoch=1;s_secure=0;emit(78);assert(!notifications);
 s_secure=1;relayChat=1;emit(78);assert(notifications==1);
 uint8_t expected[]={227,80,83,1,103,4,78,6,1,3};
 assert(!memcmp(buf.bytes,expected,sizeof(expected)));
 for(int n=0;n<7200;n++)emit(78);
 assert(notifications==1);
 fail=1;emit(77);assert(notifications==1);
 fail=0;emit(77);assert(notifications==2);
 s_conn_gen=2;emit(76);assert(notifications==2);
 radioEpoch=2;emit(76);assert(notifications==2);
 observerEpoch=2;emit(77);assert(notifications==3);
 refreshHealth=1;emit(77);emit(77);assert(notifications==4);
 return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    binary = Path(directory)/"test"
    subprocess.run(["cc","-std=c11","-x","c","-","-o",binary],input=program,text=True,check=True)
    subprocess.run([binary],check=True)
print("PASS BLE opt-in, security state, generation, changed data, retry and deduplication")
