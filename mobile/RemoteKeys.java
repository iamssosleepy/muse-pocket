package tw.eric.musepocket;

import android.content.Context;
import android.media.AudioManager;
import android.media.ToneGenerator;
import android.os.Handler;
import android.os.SystemClock;
import android.view.KeyEvent;
import java.util.function.Consumer;

/** Only accepts four fixed commands from the current companion GATT connection. */
final class RemoteKeys {
 private final AudioManager audio;
 private final Handler handler;
 private final Consumer<String> reply;
 private ToneGenerator tone;
 private long last;
 private int count;
 private final Runnable chirp = new Runnable() {
  public void run() {
   if(tone==null)return;
   if(count++>=6){stop();reply.accept("K0");return;}
   try{
    if(!tone.startTone(ToneGenerator.TONE_PROP_BEEP2,420))throw new IllegalStateException();
    handler.postDelayed(this,1000);
   } catch(RuntimeException failure){stop();reply.accept("K9");}
  }
 };
 RemoteKeys(Context c,Handler h,Consumer<String> ack){
  audio=c.getSystemService(AudioManager.class);handler=h;reply=ack;
 }
 void stop(){
  handler.removeCallbacks(chirp);
  if(tone!=null){tone.stopTone();tone.release();tone=null;}
 }
 void receive(byte[] packet){
  if(packet.length!=8||(packet[0]&255)!=227||packet[1]!=80||packet[2]!='K'
     ||packet[4]!=1||packet[5]!=0||packet[6]!=0||packet[7]!=0)return;
  int key=packet[3];
  if(key<1||key>4)return;
  long now=SystemClock.elapsedRealtime();
  if(now-last<300)return;
  last=now;
  try{
   if(key==4){
    if(tone!=null){stop();reply.accept("K0");return;}
    if(audio.getStreamVolume(AudioManager.STREAM_MUSIC)==0||audio.isStreamMute(AudioManager.STREAM_MUSIC)){
     reply.accept("K9");return;
    }
    tone=new ToneGenerator(AudioManager.STREAM_MUSIC,65);
    count=0;chirp.run();
    if(tone==null)return;
   }else{
    int code=key==1?KeyEvent.KEYCODE_MEDIA_PREVIOUS:key==2?KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE:KeyEvent.KEYCODE_MEDIA_NEXT;
    long t=SystemClock.uptimeMillis();
    audio.dispatchMediaKeyEvent(new KeyEvent(t,t,KeyEvent.ACTION_DOWN,code,0));
    audio.dispatchMediaKeyEvent(new KeyEvent(t,SystemClock.uptimeMillis(),KeyEvent.ACTION_UP,code,0));
   }
   reply.accept("K"+key);
  }catch(RuntimeException failure){if(key==4)stop();reply.accept("K9");}
 }
}
