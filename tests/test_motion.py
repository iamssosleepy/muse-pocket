"""Exercise the actual LVGL frame calculations with a deterministic clock."""
from pathlib import Path
import subprocess
import tempfile

def part(name, start, stop):
    s = Path('esp32/components/muse/' + name + '.c').read_text()
    a = s.index(start)
    return s[a:s.index(stop, a)]

code = """
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <math.h>
#include <stdlib.h>
typedef struct { int hidden,w,h,x,y,alpha,color; } lv_obj_t;
typedef struct { int mode,working;float level; } muse_pose_t;
enum { MUSE_MODE_IDLE,MUSE_MODE_THINKING,MUSE_MODE_LISTENING,MUSE_MODE_SPEAKING };
static uint32_t tick;
static lv_obj_t canvas,*s_canvas=&canvas;
#define lv_tick_get() tick
#define muse_state_make_happy() ((void)0)
#define lv_obj_has_flag(o,f) ((o)->hidden)
#define lv_obj_add_flag(o,f) ((o)->hidden=1)
#define lv_obj_remove_flag(o,f) ((o)->hidden=0)
#define lv_obj_set_size(o,a,b) ((o)->w=a,(o)->h=b)
#define lv_obj_align(o,f,a,b) ((o)->x=a,(o)->y=b)
#define lv_obj_set_style_bg_color(o,c,s) ((o)->color=c)
#define lv_color_hex(c) (c)
#define lv_obj_set_style_bg_opa(o,a,s) ((o)->alpha=a)
"""
code += part('muse_home','static bool brief_due','static void pkupdate')
code += part('muse_ui','static lv_obj_t *motes','static void motion_build')
code += part('muse_ui','static void motion_frame','static void on_canvas_clicked')
code += """
int main(void){
    for(int h=0;h<24;h++){
        assert(brief_due(true,h,20261220,20261219)==(h>=6&&h<11));
        assert(!brief_due(false,h,20261220,0));
        assert(!brief_due(true,h,20261220,20261220));
    }
    lv_obj_t objs[7]={0};
    for(int i=0;i<7;i++)motes[i]=&objs[i];
    muse_pose_t p={0};
    tick=UINT32_MAX-100;
    pocket_react();motion_frame(&p);
    assert(!double_tap&&objs[3].alpha==255);
    tick+=200;pocket_react();motion_frame(&p);
    assert(double_tap&&pocket_reactions()==2&&objs[3].w==9);
    tick+=900;motion_frame(&p);
    for(int i=0;i<7;i++)assert(objs[i].hidden);
    p.mode=MUSE_MODE_THINKING;tick+=50;motion_frame(&p);
    for(int i=0;i<7;i++)assert(objs[i].hidden==(i<2||i>4));
    p.mode=MUSE_MODE_LISTENING;p.level=0;tick+=50;motion_frame(&p);
    int h=objs[3].h,c=objs[3].color;
    p.mode=MUSE_MODE_SPEAKING;p.level=1;tick+=50;motion_frame(&p);
    assert(objs[3].h>h&&objs[3].color!=c);
    canvas.hidden=1;motion_frame(&p);
    for(int i=0;i<7;i++)assert(objs[i].hidden);
}
"""
with tempfile.TemporaryDirectory() as d:
    exe = Path(d)/'motion'
    subprocess.run(['cc','-std=c11','-x','c','-','-o',exe,'-lm'], input=code,text=True,check=True)
    subprocess.run([exe],check=True)
print('PASS morning window, daily limit, double tap, clock rollover, voice, thinking and hide')
