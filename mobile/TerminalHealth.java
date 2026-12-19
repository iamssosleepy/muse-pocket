package tw.eric.musepocket;

final class TerminalHealth {
 private static final String[] STATES={"尚未設定","離線","待機","連線中","已連線","連線失敗"};
 final int flags,state,battery,unread,weather,items;
 private TerminalHealth(byte[] a){
  flags=a[4]&255;state=a[5]&255;battery=a[6]&255;
  unread=a[7]&255;weather=a[8]&255;items=a[9]&255;
 }
 static TerminalHealth parse(byte[] a){
  if(a==null||a.length!=10||(a[0]&255)!=227||a[1]!=80||a[2]!='S'||a[3]!=1)return null;
  TerminalHealth t=new TerminalHealth(a);
  if(t.state>=STATES.length||t.battery>100&&t.battery!=255||t.unread>6||t.items>6||t.weather>2)return null;
  return t;
 }
 boolean has(int mask){return (flags&mask)!=0;}
 boolean canRetry(){return state==5&&(has(32)||has(128));}
 String route(){
  if(state==4)return has(64)?"手機中繼":"Wi-Fi 直連";
  return has(128)?"手機中繼待命":has(32)?"Wi-Fi 可用":"等待網路";
 }
 String power(){return (battery==255?"電量未知":battery+"%")+(has(1)?" · USB":has(16)?" · 省電":"");}
 String brief(){return "Muse "+STATES[state]+" · "+route()+"\n"+power()+" · "+unread+" 則未讀";}
 String details(){
  String forecast=has(4)?weather==2?"上次預報，更新失敗":"七天預報":weather==2?"下載失敗":"等待預報";
  return "Muse　"+STATES[state]+"\n網路　"+route()+"\n電源　"+power()+(has(8)?" · 熄屏":"")+
    "\n天氣　"+(has(2)?"手機定位":"淡水預設")+" · "+forecast+"\n行程　"+items+" 筆　　未讀　"+unread+" 則"+
    (state==2?"\n\n終端閒置後會暫停 Muse 連線，喚醒即可重連。":state==5?"\n\n點「重試連線」後，請手動開啟與終端配對的 Muse 或分身，保持前景約一分鐘。":"");
 }
}
