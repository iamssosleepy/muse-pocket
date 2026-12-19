package tw.eric.musepocket;
import android.app.*;
import android.bluetooth.*;
import android.bluetooth.le.*;
import android.os.*;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.provider.CalendarContract;
import android.database.Cursor;
import android.location.*;
import static android.Manifest.permission.*;
import java.util.*;
import java.time.*;
import java.time.format.DateTimeFormatter;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;

public class Bridge extends Service {
 private RemoteKeys keys;
 static volatile Bridge active;
 static volatile String status="尚未連線";
 static final UUID SVC=UUID.fromString("4d757365-0001-4000-8000-6a6f6c6c7900"), CMD=UUID.fromString("4d757365-0002-4000-8000-6a6f6c6c7900");
 final Handler h=new Handler(Looper.getMainLooper());
 final ExecutorService io=Executors.newSingleThreadExecutor();
 final ArrayDeque<byte[]> frames=new ArrayDeque<>();
 byte[] inFlight;
 static final UUID STATUS=UUID.fromString("4d757365-0003-4000-8000-6a6f6c6c7900"),CCC=UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");
 final Runnable normalSpeed=()->speed(false);
 void speed(boolean fast){
   try{if(gatt!=null&&ready)gatt.requestConnectionPriority(fast?BluetoothGatt.CONNECTION_PRIORITY_HIGH:BluetoothGatt.CONNECTION_PRIORITY_BALANCED);}catch(Exception ignored){}
 }
 long boostedUntil;
 void boost(){
  long t=SystemClock.elapsedRealtime();
  if(t+5000<boostedUntil)return;
  if(t>=boostedUntil)speed(true);
  h.removeCallbacks(normalSpeed);boostedUntil=t+12000;h.postDelayed(normalSpeed,12000);
 }
 final PhoneRelay relay=new PhoneRelay(h::post,a->{frames.add(a);pump();},fast->{if(fast)boost();else{speed(false);boostedUntil=0;h.removeCallbacks(normalSpeed);}});
 static String network(){Bridge b=active;return b==null||!b.ready?"":!b.relay.enabled?"僅藍牙同步":b.relay.muse()?"手機網路中繼中":"手機中繼待命";}
 final ArrayDeque<String> messages=new ArrayDeque<>();
 SharedPreferences prefs;
 BluetoothAdapter adapter; BluetoothGatt gatt;
 BluetoothGattCharacteristic cmd;
 BluetoothLeScanner scanner;
 LocationManager lm;
 volatile boolean ready;
 boolean sending,closed,locActive;
 boolean awaitForeground;
 int mtu=23,calendarGeneration;
 String lastLocation;
 String district="",lookupCell="";
 long resolvedAt;
 int lookupGeneration;
 final ExecutorService geocoding=Executors.newSingleThreadExecutor();
 TerminalHealth health;
 long lastSync,healthAt,retryAt;
 boolean listening,waitingForPeer;
 final BroadcastReceiver bluetoothState=new BroadcastReceiver(){
  @Override public void onReceive(Context c,Intent intent){
   if(closed||prefs.getBoolean("paused",true)||!BluetoothAdapter.ACTION_STATE_CHANGED.equals(intent.getAction()))return;
   try{
    int actual=adapter.getState();
    if(actual==BluetoothAdapter.STATE_OFF||actual==BluetoothAdapter.STATE_TURNING_OFF){
     drop();h.removeCallbacks(reconnect);report("等待手機藍牙開啟");
    }else if(actual==BluetoothAdapter.STATE_ON&&gatt==null&&scanner==null){
     h.removeCallbacks(reconnect);delays.reset();connect();
    }
   }catch(SecurityException ignored){}
  }
 };
 String retryInfo(){
  if(waitingForPeer)return "終端回到附近時會自動連線，也可以點重新連線。";
  long seconds=(retryAt-SystemClock.uptimeMillis()+999)/1000;
  return seconds>0?"約 "+seconds+" 秒後自動重連，也可立即重試。":"請確認兩端藍牙已開啟，並將終端靠近手機。";
 }
 char pendingKind;
 String locationReport(){
  if(!prefs.getBoolean("loc",false))return "已關閉";
  if(!allow(ACCESS_COARSE_LOCATION))return "缺少大致位置權限";
  if(!lm.isLocationEnabled())return "手機定位已關閉";
  if(awaitForeground)return "請解鎖後開啟 App";
  if(!locActive)return "等待啟動";
  if(lastLocation==null||SystemClock.elapsedRealtime()-locationTime>=5400000L)return "等待新位置";
  return (district.isEmpty()?"已取得位置":district)+" · "+age(locationTime);
 }
 static String age(long t){
  if(t==0)return "尚未收到";
  long seconds=Math.max(0,(SystemClock.elapsedRealtime()-t)/1000);
  return seconds<60?"剛剛":seconds<3600?seconds/60+" 分鐘前":seconds/3600+" 小時前";
 }
 static boolean connected(){return active!=null&&active.ready;}
 static void notice(String line){Bridge b=active;if(b!=null)b.h.post(()->{if(b.ready&&b.prefs.getBoolean("notify",false))b.enqueue("N"+line);});}
 static boolean example(){if(!connected())return false;Bridge b=active;if(b==null)return false;b.h.post(()->b.enqueue("NMuse   •   OK"));return true;}
 static void change(String id){Bridge b=active;if(b!=null)b.h.post(()->{
   if(id.equals("loc")){b.stopLocation();b.enqueue("D");}
   if(id.equals("cal")){b.calendarGeneration++;b.enqueue("C0");}
   if(id.equals("notify")||id.equals("detail")){b.enqueue("Xn");b.sync();}
 });}
 boolean allow(String p){return checkSelfPermission(p)==0;}
 public IBinder onBind(Intent i){return null;}
 public void onCreate(){
  super.onCreate();
  relay.trace=line->android.util.Log.i("PocketRelay",line);
  keys=new RemoteKeys(this,h,this::enqueue);active=this;prefs=getSharedPreferences("settings",0);
  adapter=getSystemService(BluetoothManager.class).getAdapter();lm=getSystemService(LocationManager.class);
  if(adapter!=null)try{
   IntentFilter filter=new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED);
   if(Build.VERSION.SDK_INT>=33)registerReceiver(bluetoothState,filter,Context.RECEIVER_EXPORTED);
   else registerReceiver(bluetoothState,filter);
   listening=true;
  }catch(RuntimeException ignored){}
  getSystemService(NotificationManager.class).createNotificationChannel(new NotificationChannel("bridge","裝置同步",NotificationManager.IMPORTANCE_LOW));
 }
 Notification ongoing(){
  PendingIntent intent=PendingIntent.getActivity(this,0,new Intent(this,Main.class),PendingIntent.FLAG_IMMUTABLE);
  return new Notification.Builder(this,"bridge").setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
   .setContentTitle("Muse Pocket").setContentText(status).setContentIntent(intent).setOngoing(true).build();
 }
 void report(String s){android.util.Log.i("PocketLink",s);status=s;getSystemService(NotificationManager.class).notify(18,ongoing());}
 public int onStartCommand(Intent i,int flags,int id){
  int type=ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
  if(prefs.getBoolean("paused",true)||!prefs.contains("terminal")){stopSelf();return START_NOT_STICKY;}
  if(i!=null&&"resume".equals(i.getAction())&&locActive)return START_STICKY;
  awaitForeground=(i==null||"resume".equals(i.getAction()))&&prefs.getBoolean("loc",false)&&allow(ACCESS_COARSE_LOCATION);
  boolean loc=!awaitForeground&&prefs.getBoolean("loc",false)&&allow(ACCESS_COARSE_LOCATION)&&lm.isLocationEnabled();
  if(loc)type|=ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION;
  try{startForeground(18,ongoing(),type);}catch(Exception ex){android.util.Log.w("PocketLink",ex.getClass().getSimpleName());status="同步啟動失敗，請確認權限";stopSelf();return START_NOT_STICKY;}
  stopLocation();
  if(loc)try{
    String provider=lm.isProviderEnabled(LocationManager.NETWORK_PROVIDER)?LocationManager.NETWORK_PROVIDER:LocationManager.FUSED_PROVIDER;
    lm.requestLocationUpdates(provider,900000L,1000f,listener,Looper.getMainLooper());
    locActive=true;Location last=lm.getLastKnownLocation(provider);if(last!=null)position(last);
  }catch(Exception ignored){}
  if(waitingForPeer&&i!=null&&!"resume".equals(i.getAction()))drop();
  if(ready&&!relay.enabled){drop();delays.reset();connect();}
  else if(ready)sync();else if(gatt==null){delays.reset();h.removeCallbacks(reconnect);stopScan();connect();}
  return START_STICKY;
 }
 final LocationListener listener=location->position(location);
 long locationTime;
 void position(Location l){
  if(!prefs.getBoolean("loc",false)||!allow(ACCESS_COARSE_LOCATION))return;
  long age=(SystemClock.elapsedRealtimeNanos()-l.getElapsedRealtimeNanos())/1000000L;
  if(age>5400000L||age<0)return;
  long fix=SystemClock.elapsedRealtime()-age;
  if(lastLocation!=null&&fix<locationTime)return;
  lastLocation="L"+(Math.round(l.getLatitude()*20)*5)+","+(Math.round(l.getLongitude()*20)*5);
  locationTime=fix;
  double lat=Math.round(l.getLatitude()*100)/100.0,lon=Math.round(l.getLongitude()*100)/100.0;
  String cell=lat+","+lon;
  if(!cell.equals(lookupCell)||SystemClock.elapsedRealtime()-resolvedAt>=3600000L){
   if(!cell.equals(lookupCell))district="";
   lookupCell=cell;resolvedAt=SystemClock.elapsedRealtime();
   int gen=++lookupGeneration;
   geocoding.execute(()->resolve(lat,lon,gen));
  }
  if(ready)enqueue(PlaceName.frame(lastLocation,district));
 }
 @SuppressWarnings("deprecation")
 void resolve(double lat,double lon,int gen){
  String result="";
  try{
   if(Geocoder.isPresent()&&allow(ACCESS_COARSE_LOCATION)&&prefs.getBoolean("loc",false)){
    Geocoder g=new Geocoder(this,Locale.TAIWAN);
    List<Address> rows=g.getFromLocation(lat,lon,3);
    if(rows!=null)for(Address a:rows){
     result=PlaceName.choose(a.getSubLocality(),a.getLocality(),a.getSubAdminArea(),a.getAdminArea());
     if(!result.isEmpty())break;
    }
   }
  }catch(Exception ignored){}
  String name=result;
  h.post(()->{
   if(closed||gen!=lookupGeneration||!locActive||lastLocation==null||!prefs.getBoolean("loc",false)||
      !lm.isLocationEnabled()||!allow(ACCESS_COARSE_LOCATION)||SystemClock.elapsedRealtime()-locationTime>=5400000L)return;
   if(name.isEmpty()){resolvedAt-=2700000L;return;}
   district=name;
   if(ready)enqueue(PlaceName.frame(lastLocation,district));
  });
 }
 void stopLocation(){try{lm.removeUpdates(listener);}catch(Exception ignored){}locActive=false;lastLocation=null;lookupGeneration++;lookupCell=district="";messages.removeIf(m->m.startsWith("L"));}
 final Runnable periodic=()->sync();
 void sync(){
  if(closed||!ready)return;
  h.removeCallbacks(periodic);h.postDelayed(periodic,900000);
  ZonedDateTime z=ZonedDateTime.now();
  enqueue("R"+prefs.getInt("retention",60));
  enqueue("T"+z.toEpochSecond()+","+z.getOffset().getTotalSeconds()/60);
  if(locActive&&lm.isLocationEnabled()&&lastLocation!=null&&allow(ACCESS_COARSE_LOCATION)&&SystemClock.elapsedRealtime()-locationTime<5400000L)enqueue(PlaceName.frame(lastLocation,district));
  else if(!awaitForeground)enqueue("D");
  int gen=++calendarGeneration;
  if(!allow(READ_CALENDAR)||!prefs.getBoolean("cal",false)){enqueue("C0");return;}
  io.execute(()->{
    LocalDate date=z.toLocalDate();ZoneId zone=z.getZone();long start=date.atStartOfDay(zone).toInstant().toEpochMilli(),end=date.plusDays(1).atStartOfDay(zone).toInstant().toEpochMilli();
    ArrayList<String> entries=new ArrayList<>();
    android.net.Uri.Builder u=CalendarContract.Instances.CONTENT_URI.buildUpon();
    ContentUris.appendId(u,start);ContentUris.appendId(u,end);
    try(Cursor c=getContentResolver().query(u.build(),new String[]{"begin","end","allDay","title"},"visible=1 AND (eventStatus IS NULL OR eventStatus!=2)",null,"begin ASC")){
     if(c==null)return;
     while(c.moveToNext()&&entries.size()<6){
       long a=c.getLong(0),b=c.getLong(1);
       boolean all=c.getInt(2)!=0;
       if(!all&&(b<=System.currentTimeMillis()||a>=end))continue;
       if(all){long day=date.atStartOfDay(ZoneOffset.UTC).toInstant().toEpochMilli();if(a>day||b<=day)continue;}
       String tm=all?"全天":a<start?"進行中":Instant.ofEpochMilli(a).atZone(zone).format(DateTimeFormatter.ofPattern("HH:mm"));
       entries.add("E"+tm+"  "+(c.isNull(3)?"行程":c.getString(3)));
     }
    }catch(Exception ex){h.post(()->{if(gen==calendarGeneration)report("行事曆無法讀取，請確認權限");});return;}
    h.post(()->{if(gen==calendarGeneration&&ready&&allow(READ_CALENDAR)&&prefs.getBoolean("cal",false)){
      enqueue("C"+date.format(DateTimeFormatter.BASIC_ISO_DATE));for(String e:entries)enqueue(e);
    }});
  });
 }
 void enqueue(String text){
  if(!ready||messages.size()>=28)return;
  String s=text.replaceAll("[\\p{Cntrl}\\p{Zl}\\p{Zp}]"," ").trim();
  if(s.length()>240)s=s.substring(0,240);
  messages.add(s);pump();
 }
 boolean canRetry(){return ready&&!closed&&health!=null&&health.canRetry();}
 long probeUntil;
 final Runnable probe=()->{
  if(!canRetry())return;
  probeUntil=SystemClock.elapsedRealtime()+4000;
  pump();
 };
 void retryMuse(){
  cancelProbe();
  if(!canRetry())return;
  h.postDelayed(probe,8000);
  h.postDelayed(probe,30000);
  h.postDelayed(probe,60000);
 }
 void cancelProbe(){h.removeCallbacks(probe);probeUntil=0;}
 void pump(){
  if(!ready||sending)return;
  boolean check=probeUntil>SystemClock.elapsedRealtime()&&canRetry();
  if(!check&&messages.isEmpty()&&frames.isEmpty())return;
  byte[] data;
  inFlight=messages.isEmpty()||frames.isEmpty()||frames.peek()[2]!='D'?frames.poll():null;
  if(inFlight!=null){data=inFlight;}
  else if(check){
   probeUntil=0;
   pendingKind='!';
   data="hatch.test".getBytes(StandardCharsets.US_ASCII);
  }else{
  String m=messages.removeFirst();pendingKind=m.charAt(0);int limit=Math.min(186,mtu-11);
  while(m.getBytes(StandardCharsets.UTF_8).length>limit)m=m.substring(0,m.offsetByCodePoints(m.length(),-1));
  data=("pocket="+m).getBytes(StandardCharsets.UTF_8);}
  try{
   sending=true;
   boolean sent;
   int kind=BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT;
   if(inFlight!=null&&inFlight[2]=='D'){
    boost();
    if((PhoneRelay.word(inFlight,6)&7)!=7)kind=BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE;
   }
   if(Build.VERSION.SDK_INT>=33)sent=gatt.writeCharacteristic(cmd,data,kind)==BluetoothStatusCodes.SUCCESS;
   else{cmd.setWriteType(kind);cmd.setValue(data);sent=gatt.writeCharacteristic(cmd);}
   if(!sent){retry("寫入失敗");return;}
   h.postDelayed(timeout,18000);
  }catch(Exception e){retry("藍牙傳送中斷");}
 }
 void stopScan(){
  if(scanner!=null)try{scanner.stopScan(scan);}catch(Exception ignored){}
  scanner=null;h.removeCallbacks(timeout);
 }
 final Runnable timeout=()->{
  if(gatt!=null&&!waitingForPeer&&cmd==null&&waitForPeer(gatt.getDevice()))return;
  retry("等待連線逾時");
 };
 // Register with Android immediately, before the CPU can sleep through a delayed retry.
 boolean waitForPeer(BluetoothDevice peer){
  if(closed||waitingForPeer||!allow(BLUETOOTH_CONNECT)||!allow(BLUETOOTH_SCAN))return false;
  try{
   if(!TerminalPolicy.mayWait(prefs.getString("terminal",""),peer.getAddress(),
      peer.getBondState()==BluetoothDevice.BOND_BONDED,prefs.getBoolean("paused",true),adapter.isEnabled()))return false;
   drop();h.removeCallbacks(reconnect);
   waitingForPeer=true;
   gatt=peer.connectGatt(this,true,cb,BluetoothDevice.TRANSPORT_LE);
   if(gatt==null){waitingForPeer=false;return false;}
   report("等待終端回到附近");
   h.postDelayed(timeout,300000L);
   return true;
  }catch(RuntimeException failure){return false;}
 }
 final RetryDelay delays=new RetryDelay();
 final Runnable reconnect=()->connect();
 void retry(String reason){
  if(closed)return;
  drop();h.removeCallbacks(reconnect);
  int seconds=delays.next();
  report(reason+" · "+(seconds<60?seconds+" 秒":seconds/60+" 分鐘")+"後重試");
  retryAt=SystemClock.uptimeMillis()+seconds*1000L;
  h.postDelayed(reconnect,seconds*1000L);
 }
 void drop(){
  cancelProbe();
  waitingForPeer=false;retryAt=0;keys.stop();
  ready=false;health=null;lastSync=healthAt=0;pendingKind=0;relay.clear();relay.done(inFlight);inFlight=null;
  for(byte[] a:frames)relay.done(a);frames.clear();h.removeCallbacks(normalSpeed);
  sending=false;cmd=null;messages.clear();mtu=23;calendarGeneration++;
  stopScan();h.removeCallbacks(periodic);
  BluetoothGatt old=gatt;gatt=null;if(old!=null)try{old.close();}catch(Exception ignored){}
 }
 void detach(){
  h.removeCallbacks(reconnect);
  drop();stopLocation();relay.forget();
 }
 void connect(){
  if(closed||scanner!=null||gatt!=null||prefs.getBoolean("paused",true))return;
  retryAt=0;
  if(adapter==null){report("此裝置不支援藍牙");return;}
  if(!allow(BLUETOOTH_CONNECT)||!allow(BLUETOOTH_SCAN)){report("請先允許附近裝置權限");return;}
  try{
    if(!adapter.isEnabled()){if(listening)report("等待手機藍牙開啟");else retry("請打開手機藍牙");return;}
    String address=prefs.getString("terminal","");
    if(!BluetoothAdapter.checkBluetoothAddress(address)){status="請選擇終端";stopSelf();return;}
    report("正在搜尋終端");
    for(BluetoothDevice d:adapter.getBondedDevices())if(TerminalPolicy.matches(address,d.getAddress())){attach(d);return;}
    scanner=adapter.getBluetoothLeScanner();
    scanner.startScan(Collections.singletonList(new ScanFilter.Builder().setDeviceAddress(address).build()),new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),scan);
    h.postDelayed(timeout,20000);
  }catch(Exception e){retry("無法搜尋裝置");}
 }
 final ScanCallback scan=new ScanCallback(){
  public void onScanResult(int type,ScanResult r){h.post(()->{if(scanner!=null&&!closed&&TerminalPolicy.matches(prefs.getString("terminal",""),r.getDevice().getAddress()))attach(r.getDevice());});}
  public void onScanFailed(int e){h.post(()->{if(scanner!=null)retry("藍牙掃描失敗");});}
 };
 void attach(BluetoothDevice d){
  stopScan();
  try{report("正在連接終端");gatt=d.connectGatt(this,false,cb,BluetoothDevice.TRANSPORT_LE);h.postDelayed(timeout,25000);}
  catch(Exception ex){retry("無法連線");}
 }
 void secured(BluetoothGatt g){
  if(g!=gatt)return;
  try{
   if(g.getDevice().getBondState()!=BluetoothDevice.BOND_BONDED){h.postDelayed(()->secured(g),800);return;}
   h.removeCallbacks(timeout);h.postDelayed(timeout,15000);
   if(!g.discoverServices())retry("無法探索服務");
  }catch(Exception ex){retry("請確認藍牙配對");}
 }
 final BluetoothGattCallback cb=new BluetoothGattCallback(){
  public void onConnectionStateChange(BluetoothGatt g,int code,int state){h.post(()->{
    if(g!=gatt)return;
    if(code!=0||state==BluetoothProfile.STATE_DISCONNECTED){
     if(!waitForPeer(g.getDevice()))retry("已中斷");
     return;
    }
    if(state!=BluetoothProfile.STATE_CONNECTED)return;
    waitingForPeer=false;
    try{
     if(g.getDevice().getBondState()==BluetoothDevice.BOND_NONE){
      report("請在手機輸入終端的配對碼");
      if(!g.getDevice().createBond()){retry("配對未完成");return;}
     }
     h.removeCallbacks(timeout);h.postDelayed(timeout,65000);secured(g);
    }catch(Exception ex){retry("配對失敗");}
  });}
  public void onServicesDiscovered(BluetoothGatt g,int code){h.post(()->{
    if(g!=gatt)return;
    try{
     BluetoothGattService svc=g.getService(SVC);cmd=svc==null?null:svc.getCharacteristic(CMD);
     if(code!=0||cmd==null){retry("找不到 Muse 服務");return;}
     if(!g.requestMtu(247))retry("無法協商封包大小");
    }catch(Exception ex){retry("無法讀取服務");}
  });}
  public void onMtuChanged(BluetoothGatt g,int val,int code){h.post(()->{
    if(g!=gatt||cmd==null||ready)return;
    if(code!=0||val<64){retry("藍牙封包太小");return;}
    mtu=val;
    try{
      BluetoothGattCharacteristic statusChar=cmd.getService().getCharacteristic(STATUS);
      BluetoothGattDescriptor d=statusChar==null?null:statusChar.getDescriptor(CCC);
      if(val>=243&&d!=null&&g.setCharacteristicNotification(statusChar,true)){
       byte[] enable=BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE;
       if(Build.VERSION.SDK_INT>=33){if(g.writeDescriptor(d,enable)==BluetoothStatusCodes.SUCCESS)return;}
       else{d.setValue(enable);if(g.writeDescriptor(d))return;}
      }
    }catch(Exception ignored){}
    begin(false);
  });}
  void begin(boolean linked){
    h.removeCallbacks(timeout);ready=true;report("藍牙已連接 · 正在同步");
    if(linked)relay.start();sync();
  }
  public void onDescriptorWrite(BluetoothGatt g,BluetoothGattDescriptor d,int code){h.post(()->{
    if(g==gatt&&!ready&&CCC.equals(d.getUuid()))begin(code==0);
  });}
  public void onCharacteristicChanged(BluetoothGatt g,BluetoothGattCharacteristic c){
    byte[] value=c.getValue();if(value!=null)onCharacteristicChanged(g,c,value.clone());
  }
  public void onCharacteristicChanged(BluetoothGatt g,BluetoothGattCharacteristic c,byte[] data){h.post(()->{
    if(g==gatt&&ready&&STATUS.equals(c.getUuid())){
      if(data.length==10&&data[2]=='S'){
        TerminalHealth next=TerminalHealth.parse(data);
        if(next!=null){
          if(!next.canRetry()){
           probeUntil=0;
           if(next.state!=3)cancelProbe();
          }
          health=next;healthAt=SystemClock.elapsedRealtime();
          android.util.Log.i("PocketHealth","state="+next.state+" wifi="+next.has(32)+" viaPhone="+next.has(64)+" mobileWeather="+next.has(2)+" forecast="+next.weather);
        }
      }else if(data.length==8&&data[2]=='K')keys.receive(data);
      else relay.receive(data);
    }
  });}
  public void onCharacteristicWrite(BluetoothGatt g,BluetoothGattCharacteristic c,int code){h.post(()->{
    if(g!=gatt||!sending)return;h.removeCallbacks(timeout);sending=false;
    if(code!=0){retry("終端未接受資料 ("+code+")");return;}
    delays.reset();
    boolean ordinary=inFlight==null;relay.delivered(inFlight);relay.done(inFlight);inFlight=null;
    if(ordinary&&pendingKind=='T')lastSync=SystemClock.elapsedRealtime();
    boolean synced=ordinary&&pendingKind!='K'&&pendingKind!='!';pendingKind=0;
    if(synced&&messages.isEmpty())report("送達終端   "+LocalTime.now().format(DateTimeFormatter.ofPattern("HH:mm")));
    if(!frames.isEmpty()||!ordinary)h.post(Bridge.this::pump);else h.postDelayed(Bridge.this::pump,130);
  });}
 };
 public void onDestroy(){
  if(listening){unregisterReceiver(bluetoothState);listening=false;}
  closed=true;active=null;drop();relay.shutdown();stopLocation();io.shutdownNow();geocoding.shutdownNow();h.removeCallbacksAndMessages(null);if(!status.startsWith("同步啟動失敗"))status="已停止同步";super.onDestroy();
 }
}
