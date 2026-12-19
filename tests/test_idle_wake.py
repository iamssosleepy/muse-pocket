"""Run the firmware reconnect decision paths with a fake clock and mock gateway."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "esp32"
app = (root / "main/app.c").read_text()
chat = (root / "components/muse/muse_chat_session.cpp").read_text()
gate = app[app.index("static void request_vm_wake("):app.index("// ---- BLE callbacks")]
connect = chat[chat.index("static bool ensure_connected(void)\n{"):chat.index("/* ---- Resampling ---- */")]
awake = chat[chat.index("    case CMD_WAKE:"):chat.index("        break;",chat.index("    case CMD_WAKE:"))]
code = r"""
#include <cassert>
#include <cstdint>
#include <cstring>
#include <atomic>
using namespace std;
#define ESP_LOGE(...)
#define ESP_LOGW(...)
#define strlcpy(d,s,n) strncpy(d,s,n)
#define VM_WAKE_INTERVAL_US 30000000LL
#define AUTO_RETRY_MIN_US 5000000LL
static int64_t clock_us, s_vm_wake_due_us, s_auto_next_us, s_auto_backoff_us;
static unsigned s_vm_wake_for_setup, pocket_pair_gen=3;
static atomic<unsigned> s_setup_gen{3}, s_vm_wake_vm{0};
static atomic<bool> s_vm_wake_pending{false};
static char pocket_wake_id[128];
static int jobs, status_code, manual_token, forgotten;
static bool idle_closed, paired_target=true, s_connected, s_vm_direct;
struct vm_wake_hold_t {int64_t due_us;};
static vm_wake_hold_t s_vm_wake_holds[1];
static vm_wake_hold_t *vm_wake_hold(unsigned,int64_t){return s_vm_wake_holds;}
static unsigned vm_wake_hash(const char*){return 1;}
static int64_t now_us(){return clock_us;}
static int64_t esp_timer_get_time(){return clock_us;}
static int64_t jittered_us(int64_t t){return t;}
#define helper_task_create(...) (++jobs,1)
#define pdPASS 1
static constexpr bool kNoNet=false;
static bool muse_chat_configured(){return true;}
static bool phone_or_wifi(){return true;}
static bool connection_answers(){return true;}
static bool resolve_vm(char*,size_t){return true;}
static bool connect_once(char*,size_t,int *status){*status=status_code;return *status==101;}
static int muse_settings_device_token_len(){return manual_token;}
static void disconnect(const char*){}
static void forget_vm(){++forgotten;}
static struct {const char* vm_id;} s_vm={"paired"};
#define muse_chat_report(...)
#define muse_chat_report_vm(...)
""" + gate + connect + """
enum {CMD_WAKE};
static void screen_on(){switch(CMD_WAKE){
""" + awake + """
break;}}
int main(){
    s_auto_next_us=INT64_MAX;
    idle_closed=true;
    screen_on();
    assert(!idle_closed && s_auto_next_us==0);
    s_auto_next_us=123;
    screen_on();
    assert(s_auto_next_us==123);
    for(int status : {400,401,403,404,429,500,501,505}){
        status_code=status;assert(!ensure_connected());assert(!jobs);
    }
    assert(forgotten==4);
    for(int status : {502,503,504}){
        status_code=status;int before=jobs;
        manual_token=1;assert(!ensure_connected());assert(jobs==before);
        manual_token=0;paired_target=false;assert(!ensure_connected());assert(jobs==before);
        paired_target=true;pocket_pair_gen=2;assert(!ensure_connected());assert(jobs==before);
        pocket_pair_gen=3;s_auto_next_us=INT64_MAX;
        assert(!ensure_connected());assert(jobs==before+1);
        assert(!strcmp(pocket_wake_id,"paired"));
        assert(s_auto_next_us==clock_us+AUTO_RETRY_MIN_US);
        assert(!ensure_connected());assert(jobs==before+1);
        s_vm_wake_pending=false;
        clock_us+=20000000;assert(!ensure_connected());assert(jobs==before+1);
        clock_us+=11000000;
    }
    status_code=101;assert(ensure_connected());assert(jobs==3);
}
"""
with tempfile.TemporaryDirectory() as folder:
    f = Path(folder) / "test.cpp"
    f.write_text(code.replace("#include <cassert>", "#include <cassert>\n#include <initializer_list>"))
    exe = f.with_suffix("")
    subprocess.run(["c++", "-std=c++17", str(f), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS idle wake, gateway responses, pairing generation, manual token, cooldown and concurrency")
