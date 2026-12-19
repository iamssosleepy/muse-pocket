package tw.eric.musepocket;
import android.app.*;
import android.os.*;
import android.content.*;
import android.graphics.*;
import android.graphics.drawable.*;
import android.view.*;
import android.widget.*;
import android.provider.Settings;
import static android.Manifest.permission.*;
public class Main extends Activity {
 LinearLayout body;TextView state,info; SharedPreferences prefs; Handler h=new Handler(Looper.getMainLooper());
 boolean ok(String p){return checkSelfPermission(p)==0;}
 int dp(int n){return Math.round(n*getResources().getDisplayMetrics().density);}
 void box(View v,int c,int r){GradientDrawable g=new GradientDrawable();g.setColor(c);g.setCornerRadius(dp(r));v.setBackground(g);}

 static final int bg=0xff0c0916,card=0xff1a1530,violet=0xffb697ff,mint=0xff6ff0bf,white=0xfff2efff;
 ImageView access,signal;LinearLayout group;Dial dial;
 LinearLayout strip(LinearLayout parent,int height,int gap){
  LinearLayout l=new LinearLayout(this);l.setGravity(Gravity.CENTER);
  LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(-1,dp(height));p.topMargin=dp(gap);parent.addView(l,p);return l;
 }
 ImageView icon(LinearLayout p,int res,String hint,int color,int width,int height,int size,View.OnClickListener action){
  ImageView v=new ImageView(this);v.setImageResource(res);v.setColorFilter(color);v.setContentDescription(hint);v.setTooltipText(hint);
  int pad=dp((height-size)/2);v.setPadding(0,pad,0,pad);
  p.addView(v,new LinearLayout.LayoutParams(dp(width),dp(height)));
  if(action!=null){v.setOnClickListener(action);v.setBackground(new RippleDrawable(android.content.res.ColorStateList.valueOf(0x33ffffff),null,null));}
  return v;
 }
 class Dial extends View{
  Paint p=new Paint(3);Dial(){super(Main.this);setContentDescription("手機時間與藍牙連線狀態");}
  void label(Canvas c,String t,int y,int size,int color){
   p.setTextSize(size);p.setColor(color);p.setTextAlign(Paint.Align.CENTER);p.setStyle(Paint.Style.FILL);c.drawText(t,0,y,p);
  }
  protected void onDraw(Canvas c){
   float r=getHeight()/2f;c.translate(getWidth()/2f,r);c.scale(r/100,r/100);
   p.setColor(card);c.drawCircle(0,0,99,p);
   p.setStrokeWidth(3);p.setStrokeCap(Paint.Cap.ROUND);p.setStyle(Paint.Style.STROKE);
   p.setColor(0xff403361);c.drawCircle(0,0,94,p);p.setColor(Bridge.connected()?mint:violet);
   java.time.LocalTime t=java.time.LocalTime.now();
   c.drawArc(-94,-94,94,94,-90,6*(t.getSecond()+1),false,p);
   p.setTypeface(Typeface.create("sans-serif-medium",0));
   label(c,java.time.LocalDate.now().format(java.time.format.DateTimeFormatter.ofPattern("EEE  MM/dd",java.util.Locale.ENGLISH)),-36,14,violet);
   label(c,t.format(java.time.format.DateTimeFormatter.ofPattern("HH:mm")),16,49,white);
   for(int i=0;i<4;i++){p.setColor(controls.get(new String[]{"loc","cal","notify","detail"}[i]).isChecked()?mint:0xff76659d);c.drawCircle(-21+i*14,48,3,p);}
  }
 }
 TextView title(LinearLayout p,String label,int size,int color,boolean bold){
  TextView v=new TextView(this);v.setText(label);v.setTextSize(size);v.setTextColor(color);v.setIncludeFontPadding(false);
  if(bold)v.setTypeface(Typeface.create("sans-serif-medium",0),Typeface.BOLD);
  p.addView(v);return v;
 }
 LinearLayout stack(LinearLayout p){
  LinearLayout l=new LinearLayout(this);l.setOrientation(LinearLayout.VERTICAL);l.setGravity(Gravity.CENTER_VERTICAL);p.addView(l,new LinearLayout.LayoutParams(0,-2,1));return l;
 }
 Button action(LinearLayout p,String name,int color,int fg,float weight,View.OnClickListener tap){
  Button v=new Button(this);v.setText(name);v.setTextSize(16);v.setAllCaps(false);v.setTextColor(fg);v.setPadding(dp(3),0,dp(3),0);
  v.setOnClickListener(tap);v.setStateListAnimator(null);
  GradientDrawable shape=new GradientDrawable();shape.setColor(color);shape.setCornerRadius(dp(23));
  v.setBackground(new RippleDrawable(android.content.res.ColorStateList.valueOf(0x44ffffff),shape,null));
  LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,dp(50),weight);lp.setMargins(dp(3),0,dp(3),0);p.addView(v,lp);return v;
 }
 Button connect,test,stop,swap;TextView ttl;TextView auth;boolean autoTried;
 void option(String id,String name,String permission,int image,String hint){
  LinearLayout l=strip(group,74,0);l.getLayoutParams().height=-2;l.setMinimumHeight(dp(72));l.setPadding(dp(4),dp(8),dp(15),dp(8));
  icon(l,image,name,violet,48,48,25,null);
  LinearLayout words=stack(l);title(words,name,17,white,true);TextView desc=title(words,hint,13,0xffc1b8d8,false);desc.setPadding(0,dp(3),dp(4),0);
  Switch s=new Switch(this);s.setContentDescription(name);s.setTooltipText(name);l.setTooltipText(name);
  s.setGravity(Gravity.CENTER_VERTICAL|Gravity.END);s.setSwitchMinWidth(dp(48));s.setShowText(false);
  int[][] states={{android.R.attr.state_checked},{}};
  s.setTrackTintList(new android.content.res.ColorStateList(states,new int[]{mint,0xff584d71}));
  s.setThumbTintList(android.content.res.ColorStateList.valueOf(white));
  l.addView(s,new LinearLayout.LayoutParams(-2,dp(48)));l.setOnClickListener(v->s.toggle());
  s.setChecked(prefs.getBoolean(id,false)&&(permission==null||ok(permission)));
  s.setOnCheckedChangeListener((v,on)->{
   if(on&&!prefs.contains("terminal")){v.setChecked(false);notice("請先選擇終端");return;}
   if(on&&permission!=null&&!ok(permission)){requestPermissions(new String[]{permission},id.equals("loc")?11:12);}
   prefs.edit().putBoolean(id,on).apply();
   if(!on)Bridge.change(id);
   if(on&&id.equals("detail")&&!controls.get("notify").isChecked()){v.setChecked(false);notice("請先開啟通訊通知");return;}
   if(!on&&id.equals("notify"))controls.get("detail").setChecked(false);
   if(Bridge.connected()&&(!on||permission==null||ok(permission)))start();

  });
  controls.put(id,s);
 }
 java.util.Map<String,Switch> controls=new java.util.HashMap<>();
 @Override public void onRequestPermissionsResult(int req,String[] names,int[] grants){
  super.onRequestPermissionsResult(req,names,grants);
  if(req==10){if(ok(BLUETOOTH_CONNECT)&&ok(BLUETOOTH_SCAN))start();else notice("需要附近裝置權限");}
  else if(req==11||req==12){boolean ok=grants.length>0&&grants[0]==0;controls.get(req==11?"loc":"cal").setChecked(ok);if(ok&&Bridge.connected())start();}
 }
 LinearLayout recovery;
 void recoverMuse(){
  Bridge b=Bridge.active;
  if(b==null||!b.canRetry())return;
  b.retryMuse();
  notice("請切到配對時使用的 Muse 或分身。一分鐘內最多重試三次，連上就停止。");
 }
 void notice(String msg){Toast.makeText(this,msg,Toast.LENGTH_LONG).show();}
 void retention(){
  int[] choices={15,30,60};
  int current=prefs.getInt("retention",60);
  new AlertDialog.Builder(this).setTitle("通知保留時間")
    .setSingleChoiceItems(new String[]{"15 分鐘","30 分鐘","60 分鐘"},current==15?0:current==30?1:2,null)
    .setNegativeButton("取消",null).setPositiveButton("套用",(dialog,w)->{
     int index=((AlertDialog)dialog).getListView().getCheckedItemPosition();
     int minutes=choices[index];
     prefs.edit().putInt("retention",minutes).apply();
     ttl.setText(minutes+" 分鐘");
     if(Bridge.connected())Bridge.active.enqueue("R"+minutes);
     else notice("下次連線時套用");
    }).show();
 }
 void diagnose(){
  Bridge b=Bridge.active;
  String text;
  if(!ok(BLUETOOTH_CONNECT)||!ok(BLUETOOTH_SCAN))text="請允許附近裝置，再搜尋終端。";
  else if(!prefs.contains("terminal"))text="尚未選擇終端。請讓終端亮屏並靠近手機，再點搜尋終端。";
  else if(b==null||!b.ready)text=Bridge.status+"\n\n請確認兩端藍牙已開，手機和終端彼此靠近，再點連接終端。";
  else text="藍牙　已連線\n時間送達　"+Bridge.age(b.lastSync)+"\n手機定位　"+b.locationReport()+"\n\n"+
     (b.health==null?Bridge.network()+"\n尚無終端回報。需搭配 1.7 以上韌體。":
     b.health.details()+"\n\n狀態回報　"+Bridge.age(b.healthAt)+"，有變化才更新。");
  if(b!=null)text+=b.relay.diagnostics();
  new AlertDialog.Builder(this).setTitle("連線診斷").setMessage(text).setPositiveButton("完成",null)
    .setNeutralButton("重新查看",(d,w)->diagnose()).show();
 }
 TerminalPicker picker;
 TextView label;
 boolean selecting;
 void choose(){
  if(isFinishing()||isDestroyed())return;
  if(!ok(BLUETOOTH_CONNECT)||!ok(BLUETOOTH_SCAN)){selecting=true;start();return;}
  selecting=false;
  if(picker!=null)picker.dismiss();
  picker=new TerminalPicker(this);picker.show();
 }
 @Override protected void onStop(){if(picker!=null)picker.dismiss();super.onStop();}
 void start(){
  if(!ok(BLUETOOTH_CONNECT)||!ok(BLUETOOTH_SCAN)){
   requestPermissions(Build.VERSION.SDK_INT>=33?new String[]{BLUETOOTH_CONNECT,BLUETOOTH_SCAN,POST_NOTIFICATIONS}:new String[]{BLUETOOTH_CONNECT,BLUETOOTH_SCAN},10);return;
  }
  if(selecting||!prefs.contains("terminal")){choose();return;}
  prefs.edit().putBoolean("paused",false).apply();state.setText("準備連線…");try{startForegroundService(new Intent(this,Bridge.class));}catch(Exception ex){notice("無法啟動，請確認藍牙與權限");}
 }
 final Runnable update=new Runnable(){public void run(){

  boolean enabled=getSystemService(NotificationManager.class).isNotificationListenerAccessGranted(new ComponentName(Main.this,Notices.class));
  access.setColorFilter(enabled?mint:violet);signal.setColorFilter(Bridge.connected()?mint:violet);
  signal.setTooltipText(Bridge.status);signal.setContentDescription(Bridge.status);
  boolean live=Bridge.connected(),busy=Bridge.active!=null&&!live;
  boolean granted=ok(BLUETOOTH_CONNECT)&&ok(BLUETOOTH_SCAN);
  boolean chosen=prefs.contains("terminal");
  swap.setVisibility(chosen?View.VISIBLE:View.GONE);
  label.setText(prefs.getString("label","尚未指定終端"));
  state.setText(chosen?Bridge.status:"選擇你的終端");state.setTextColor(live?mint:violet);
  recovery.setVisibility(live&&Bridge.active.canRetry()?View.VISIBLE:View.GONE);
  info.setText(!chosen?"讓終端亮屏並靠近手機，再選擇名稱。首次配對需核對六位數字。":live?(Bridge.active.health!=null?Bridge.active.health.brief():Bridge.network()+(Bridge.active.relay.enabled?" · 等待終端回報":" · 點重新連線恢復中繼")):!granted?"請允許附近裝置。若已授權，請確認開啟的是主設定檔的 App。":Bridge.status.contains("配對碼")?"點開手機的藍牙配對通知，輸入終端顯示的六位數字。":busy?Bridge.active.retryInfo():"請保持終端亮屏。按下連接後，依提示輸入終端顯示的配對碼。");
  auth.setText(enabled?"已允許":"前往設定");
  connect.setText(!chosen?"搜尋終端":live?(Bridge.active.relay.enabled?"立即同步":"重新連線"):busy?"重新連線":"連接終端");
  test.setEnabled(live);test.setAlpha(live?1f:.62f);stop.setEnabled(live||busy);stop.setAlpha(live||busy?1f:.62f);
  if(!autoTried&&hasWindowFocus()&&!getSystemService(KeyguardManager.class).isDeviceLocked()){
    autoTried=true;if(chosen&&granted&&((!live&&!busy)||(Bridge.active!=null&&Bridge.active.awaitForeground))&&!prefs.getBoolean("paused",false))start();
  }
  dial.invalidate();
  h.postDelayed(this,1000);
 }};
 @Override protected void onResume(){super.onResume();h.post(update);}
 @Override protected void onPause(){h.removeCallbacks(update);super.onPause();}
 public void onCreate(Bundle b){
  super.onCreate(b);prefs=getSharedPreferences("settings",0);

  ScrollView scroll=new ScrollView(this);scroll.setBackgroundColor(bg);scroll.setFillViewport(true);
  FrameLayout outer=new FrameLayout(this);scroll.addView(outer);
  body=new LinearLayout(this);body.setOrientation(LinearLayout.VERTICAL);body.setPadding(dp(18),dp(8),dp(18),dp(30));
  int width=Math.min(getResources().getDisplayMetrics().widthPixels,dp(560));
  outer.addView(body,new FrameLayout.LayoutParams(width,-2,Gravity.TOP|Gravity.CENTER_HORIZONTAL));
  scroll.setOnApplyWindowInsetsListener((v,i)->{Insets a=i.getInsets(WindowInsets.Type.systemBars());v.setPadding(a.left,a.top,a.right,a.bottom);return i;});
  LinearLayout top=strip(body,54,0);
  TextView logo=new TextView(this);logo.setText("Muse Pocket");logo.setTextColor(white);logo.setTextSize(30);logo.setLetterSpacing(-.035f);logo.setTypeface(Typeface.DEFAULT_BOLD);
  top.addView(logo,new LinearLayout.LayoutParams(0,-2,1));
  signal=icon(top,R.drawable.p_bt,"連線狀態",violet,48,48,24,v->notice(Bridge.status));

  icon(top,R.drawable.p_info,"操作說明",violet,48,48,24,v->new AlertDialog.Builder(this).setTitle("如何同步終端").setMessage("① 打開藍牙，讓終端亮屏並靠近手機。首次連接請允許附近裝置，並在手機輸入終端顯示的配對碼。\n\n② 點測試卡片，點終端主畫面左側的鈴鐺查看。\n\n③ 選擇下方需要的功能。時間、位置與行程約每 15 分鐘更新。通知只轉送連線後的新訊息。\n\n終端拔線後亮度上限 60%，閒置約 15 秒熄屏。手機斷線後會逐步延長重試間隔，最長 5 分鐘，也可以點「重新連線」。\n\n終端有 Wi-Fi 時直接連線，離線時透過手機轉送加密連線，可能使用行動數據。支援 Muse、Gemini 和 Open-Meteo。終端只暫存通知和行程，附近的人可能看到內容。若有兩份 App，請使用主設定檔的版本。").setPositiveButton("知道了",null).show());
  LinearLayout hero=strip(body,126,9);hero.getLayoutParams().height=-2;hero.setMinimumHeight(dp(126));
  dial=new Dial();hero.addView(dial,new LinearLayout.LayoutParams(dp(111),dp(111)));
  LinearLayout words=stack(hero);words.setPadding(dp(16),dp(8),0,dp(8));
  label=title(words,"",13,0xffbdb1d7,false);state=title(words,"尚未連線",20,violet,true);state.setPadding(0,dp(4),0,dp(4));
  info=title(words,"",14,0xffddd6ef,false);
  LinearLayout actions=strip(body,54,13);
  connect=action(actions,"連接終端",violet,bg,1.35f,v->start());
  test=action(actions,"測試卡片",card,white,1.15f,v->{if(Bridge.example())notice("測試卡片已排入傳送");else notice("請先連接終端");});
  stop=action(actions,"停止",card,0xffffacbd,.75f,v->{prefs.edit().putBoolean("paused",true).apply();stopService(new Intent(this,Bridge.class));});
  recovery=strip(body,48,10);
  recovery.setVisibility(View.GONE);
  action(recovery,"重試連線",card,mint,1f,v->recoverMuse());
  LinearLayout tools=strip(body,48,10);
  swap=action(tools,"更換終端",card,violet,1f,v->choose());
  action(tools,"連線診斷",card,mint,1f,v->diagnose());
  LinearLayout daily=strip(body,50,10);
  action(daily,"大盤與匯率",card,mint,1f,v->Market.show(this));
  action(daily,"語音備忘錄",card,violet,1f,v->new AlertDialog.Builder(this)
   .setTitle("終端上的語音備忘錄")
   .setMessage("點終端主畫面的四格圖示，再點右下角麥克風。\n\n用右箭頭選 1–3 號位置。點紅色圓鈕開始，點方鈕停止並保存，每段最長 60 秒。\n\n有錄音時點播放。刪除請點垃圾桶，再於 3 秒內點勾確認。錄音只留在終端，不會傳給手機或 Muse。")
   .setPositiveButton("完成",null).show());
  title(body,"同步到終端",20,white,true).setPadding(dp(6),dp(24),0,0);
  group=strip(body,288,12);group.getLayoutParams().height=-2;group.setOrientation(LinearLayout.VERTICAL);box(group,card,24);
  option("loc","天氣跟隨手機",ACCESS_COARSE_LOCATION,R.drawable.p_cloud,"使用大致位置，未取得時顯示淡水");
  option("cal","今日行程",READ_CALENDAR,R.drawable.p_cal,"顯示今天尚未結束的六筆行程");
  option("notify","通訊通知",null,R.drawable.p_bell,"顯示 LINE、簡訊和來電等來源");
  option("detail","顯示訊息內容",null,R.drawable.p_detail,"在終端上顯示標題與摘要");
  LinearLayout keep=strip(body,62,12);box(keep,card,23);
  icon(keep,R.drawable.p_bell,"保留時間",violet,54,48,24,null);
  title(stack(keep),"通知保留時間",17,white,true);
  ttl=title(keep,prefs.getInt("retention",60)+" 分鐘",14,violet,false);
  icon(keep,R.drawable.p_next,"調整保留時間",white,42,48,18,null);
  keep.setOnClickListener(v->retention());
  title(body,"最多六張卡片，各自到期。縮短時間會清除已過期的卡片，手機通知不受影響。",14,0xffbcb1d4,false).setPadding(dp(8),dp(10),dp(8),0);
  LinearLayout settings=strip(body,62,14);box(settings,card,23);
  access=icon(settings,R.drawable.p_key,"通知存取權",violet,54,48,24,null);
  title(stack(settings),"通知存取權",17,white,true);
  auth=title(settings,"前往設定",14,violet,false);
  icon(settings,R.drawable.p_next,"開啟通知存取權",white,42,48,18,null);
  settings.setOnClickListener(v->startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS)));
  title(body,"轉送通知需另外允許讀取手機通知。若只想看天氣與行程，可以保持關閉。",14,0xffbcb1d4,false).setPadding(dp(8),dp(12),dp(8),0);
  title(body,"時鐘與手機遙控",18,white,true).setPadding(dp(8),dp(20),dp(8),0);
  title(body,"點終端主畫面的四格圖示。時鐘下方依序是上一首、播放或暫停、下一首、尋找手機。先在手機開啟播放器。尋找提示音最多 6 秒，再點即停，使用目前的媒體音量與輸出裝置。",14,0xffbcb1d4,false).setPadding(dp(8),dp(8),dp(8),0);
  title(body,"接上 USB 後，頭像閒置約 12 秒會顯示低亮度時鐘。點下箭頭離開，最長顯示 5 分鐘。",14,0xffbcb1d4,false).setPadding(dp(8),dp(8),dp(8),dp(20));
  setContentView(scroll);
 }
}
