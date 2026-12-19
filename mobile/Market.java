package tw.eric.musepocket;

import android.app.AlertDialog;
import android.widget.TextView;
import org.json.*;
import java.net.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.time.LocalDate;
import java.util.Locale;
import javax.net.ssl.HttpsURLConnection;

// A user-initiated request only. No watch identity, location, account or credentials.
final class Market {
 private static JSONArray fetch(String url) throws Exception {
  HttpsURLConnection c=(HttpsURLConnection)new URL(url).openConnection();
  c.setConnectTimeout(10000);c.setReadTimeout(12000);c.setInstanceFollowRedirects(false);
  try{
   if(c.getResponseCode()!=200)throw new IOException();
   try(InputStream in=c.getInputStream();ByteArrayOutputStream bytes=new ByteArrayOutputStream()){
    byte[] b=new byte[4096];int count;
    while((count=in.read(b))!=-1){
     if(bytes.size()+count>98304)throw new IOException();
     bytes.write(b,0,count);
    }
    return new JSONArray(new String(bytes.toByteArray(),StandardCharsets.UTF_8));
   }
  }finally{c.disconnect();}
 }
 static LocalDate date(String s){
  if(!s.matches("[0-9]{7,8}"))throw new IllegalArgumentException();
  int x=Integer.parseInt(s)+(s.length()==7?19110000:0);
  if(x<20000101||x>=21000101)throw new IllegalArgumentException();
  return LocalDate.of(x/10000,x/100%100,x%100);
 }
 static String index(JSONArray list)throws Exception{
  for(int i=0;i<list.length();i++){
   JSONObject o=list.getJSONObject(i);
   if(!"發行量加權股價指數".equals(o.optString("指數")))continue;
   double price=o.getDouble("收盤指數"),move=Math.abs(o.getDouble("漲跌點數")),pct=Math.abs(o.getDouble("漲跌百分比"));
   String sign=o.optString("漲跌");
   if(!(price>0&&price<1e7&&move<1e7&&pct<1e7)||(!sign.equals("+")&&!sign.equals("-")&&(move!=0||pct!=0)))break;
   int dir=sign.equals("-")?-1:1;
   return String.format(Locale.US,"台股加權指數　%s\n%,.2f　%+.2f  (%+.2f%%)",date(o.getString("日期")),price,dir*move,dir*pct);
  }
  throw new IOException();
 }
 static String rates(JSONArray list)throws Exception{
  LocalDate latest=null;String text=null;
  for(int i=0;i<list.length();i++){
   try{
    JSONObject o=list.getJSONObject(i);
    LocalDate day=date(o.getString("Date"));
    double usd=o.getDouble("USD/NTD"),cny=o.getDouble("RMB/NTD"),yen=o.getDouble("USD/JPY");
    if(!(usd>0&&usd<1000&&cny>0&&cny<1000&&yen>1&&yen<10000)||(latest!=null&&day.isBefore(latest)))continue;
    latest=day;
    text=String.format(Locale.US,"每 1 單位兌台幣　%s\n美元  USD　%.3f\n日圓  JPY　%.5f\n人民幣 CNY　%.5f",day,usd,usd/yen,cny);
   }catch(JSONException|IllegalArgumentException ignored){}
  }
  if(text==null)throw new IOException();
  return text;
 }
 static void show(Main ui){
  TextView label=new TextView(ui);label.setTextSize(16);label.setLineSpacing(ui.dp(4),1);
  label.setTextColor(Main.white);label.setPadding(ui.dp(22),ui.dp(12),ui.dp(18),ui.dp(10));
  label.setText("正在取得證交所與期交所資料…");
  AlertDialog dialog=new AlertDialog.Builder(ui).setTitle("大盤與匯率").setView(label).setPositiveButton("完成",null).create();
  dialog.show();
  new Thread(()->{
   String tw="加權指數暫時無法更新",fx="匯率暫時無法更新";
   try{tw=index(fetch("https://openapi.twse.com.tw/v1/exchangeReport/MI_INDEX"));}catch(Exception ignored){}
   try{fx=rates(fetch("https://openapi.taifex.com.tw/v1/DailyForeignExchangeRates"));}catch(Exception ignored){}
   String report=tw+"\n\n"+fx+"\n\n證交所收盤指數與期交所每日參考匯率。日圓由美元交叉換算，實際交易請以銀行報價為準。";
   ui.runOnUiThread(()->{if(!ui.isDestroyed()&&dialog.isShowing())label.setText(report);});
  },"MarketSnapshot").start();
 }
}
