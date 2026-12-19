package tw.eric.musepocket;
import android.app.Notification;
import android.service.notification.*;
public class Notices extends NotificationListenerService {
 String last="";long when;
 public void onNotificationPosted(StatusBarNotification s){
  if(s==null||!getSharedPreferences("settings",0).getBoolean("notify",false)||!Bridge.connected())return;
  Notification n=s.getNotification();if(n==null||n.visibility==Notification.VISIBILITY_SECRET||(n.flags&Notification.FLAG_GROUP_SUMMARY)!=0)return;
  String name;
  switch(s.getPackageName()){
   case "jp.naver.line.android":name="LINE";break;
   case "com.whatsapp":case "com.whatsapp.w4b":name="WhatsApp";break;
   case "org.telegram.messenger":name="Telegram";break;
   case "org.thoughtcrime.securesms":name="Signal";break;
   case "com.google.android.apps.messaging":case "com.android.mms":case "com.samsung.android.messaging":name="簡訊";break;
   default:if(!Notification.CATEGORY_CALL.equals(n.category))return;name="來電";
  }
  if(Notification.CATEGORY_CALL.equals(n.category))name+=" 電話";
  String line=name;
  if(getSharedPreferences("settings",0).getBoolean("detail",false)){
   CharSequence a=n.extras.getCharSequence(Notification.EXTRA_TITLE),b=n.extras.getCharSequence(Notification.EXTRA_TEXT);
   line+=(a==null?"":" · "+a)+(b==null?"":"  "+b);
  }
  long now=android.os.SystemClock.elapsedRealtime();String key=s.getKey()+line.hashCode();
  if(key.equals(last)&&now-when<15000)return;
  when=now;last=key;Bridge.notice(line);
 }
}
