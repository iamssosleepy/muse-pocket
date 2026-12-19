package tw.eric.musepocket;

import android.app.AlertDialog;
import android.bluetooth.*;
import android.bluetooth.le.*;
import android.content.SharedPreferences;
import android.widget.*;
import java.util.*;

final class TerminalPicker extends ScanCallback {
 private final Main ui;
 private final ArrayAdapter<String> rows;
 private final List<BluetoothDevice> devices=new ArrayList<>();
 private final Set<String> seen=new HashSet<>();
 private final Runnable deadline=()->finish("搜尋結束");
 private AlertDialog dialog;
 private BluetoothLeScanner scanner;
 TerminalPicker(Main main){
  ui=main;
  rows=new ArrayAdapter<>(ui,android.R.layout.simple_list_item_1);
 }
 private void add(BluetoothDevice device,String name,boolean paired){
  if(!TerminalPolicy.compatible(name)||!seen.add(device.getAddress()))return;
  devices.add(device);
  rows.add(name+(paired?"　已配對":"　附近"));
 }
 void show(){
  dialog=new AlertDialog.Builder(ui).setTitle("搜尋終端中…")
    .setAdapter(rows,(d,index)->choose(devices.get(index)))
    .setNeutralButton("重搜",(d,w)->ui.h.post(ui::choose))
    .setNegativeButton("取消",null).create();
  dialog.setOnDismissListener(d->stop());
  dialog.show();
  try{
   BluetoothAdapter adapter=ui.getSystemService(BluetoothManager.class).getAdapter();
   if(adapter==null||!adapter.isEnabled()){finish("請先開啟藍牙");return;}
   for(BluetoothDevice d:adapter.getBondedDevices())add(d,d.getName(),true);
   scanner=adapter.getBluetoothLeScanner();
   scanner.startScan(this);
   ui.h.postDelayed(deadline,12000);
  }catch(RuntimeException e){finish("無法搜尋，請檢查附近裝置權限");}
 }
 @Override public void onScanResult(int type,ScanResult result){
  if(scanner==null||result.getScanRecord()==null)return;
  add(result.getDevice(),result.getScanRecord().getDeviceName(),false);
 }
 @Override public void onScanFailed(int error){if(scanner!=null)finish("搜尋失敗，請稍後再試");}
 void stop(){
  ui.h.removeCallbacks(deadline);
  BluetoothLeScanner old=scanner;scanner=null;
  if(old!=null)try{old.stopScan(this);}catch(RuntimeException ignored){}
 }
 void dismiss(){if(dialog!=null)dialog.dismiss();stop();}
 private void finish(String reason){
  stop();
  dialog.setTitle(!reason.equals("搜尋結束")?reason:devices.isEmpty()?"找不到終端，請亮屏並靠近手機":"選擇終端");
 }
 private void choose(BluetoothDevice device){
  String address=device.getAddress();
  String name=rows.getItem(devices.indexOf(device)).split("　")[0];
  if(address.equals(ui.prefs.getString("terminal",""))){ui.start();return;}
  new AlertDialog.Builder(ui).setTitle("連接 "+name+"？")
    .setMessage("請核對終端名稱與配對碼。更換終端會停止原本的同步，並關閉定位、行程及通知分享。原本的藍牙配對會保留。")
    .setNegativeButton("取消",null).setPositiveButton("連接",(d,w)->{
     if(Bridge.active!=null)Bridge.active.detach();
     SharedPreferences.Editor edit=ui.prefs.edit().putString("terminal",address).putString("label",name);
     for(String key:TerminalPolicy.PRIVATE){
      edit.putBoolean(key,false);
      ui.controls.get(key).setChecked(false);
     }
     edit.apply();
     ui.start();
    }).show();
 }
}
