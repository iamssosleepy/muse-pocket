package tw.eric.musepocket;
import android.content.*;
import static android.Manifest.permission.*;
public final class Resume extends BroadcastReceiver {
 @Override public void onReceive(Context context,Intent action){
  if(!Intent.ACTION_MY_PACKAGE_REPLACED.equals(action.getAction()))return;
  SharedPreferences p=context.getSharedPreferences("settings",0);
  if(!p.contains("terminal")||p.getBoolean("paused",true)||context.checkSelfPermission(BLUETOOTH_CONNECT)!=0||context.checkSelfPermission(BLUETOOTH_SCAN)!=0)return;
  // Resume a previously requested device connection only. Foreground-only location waits for the activity.
  try{context.startForegroundService(new Intent(context,Bridge.class).setAction("resume"));}
  catch(RuntimeException ignored){}
 }
}
