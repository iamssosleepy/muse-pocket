package tw.eric.musepocket;

import java.net.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.function.Consumer;

// No IP, port or URL supplied by the peer. SDK terminates TLS on the watch.
final class PhoneRelay {
 static final String[] DEST={"api.muse.ai","hatch.metaaivm.com","generativelanguage.googleapis.com","api.open-meteo.com","hatch-api.meta.ai","openapi.twse.com.tw","openapi.taifex.com.tw"};
 static final int BLOCK=232;
 final Consumer<Runnable> main;
 final Consumer<byte[]> send;
 final Consumer<Boolean> priority;
 // Diagnostic events are local and deliberately omit URLs, exception text and payloads.
 Consumer<String> trace=line->{};
 // One in-memory summary per recent Muse connection. Never retain content or exception text.
 private volatile Milestones recent;
 static final class Milestones {
  volatile long dns=-1,tcp=-1,server=-1,ble=-1;
  volatile boolean ended;
  void note(String event,long ms){
   switch(event){
    case "dns-ready":dns=ms;break;
    case "tcp-ready":tcp=ms;break;
    case "tcp-first-read":server=ms;break;
    case "ble-first":ble=ms;break;
    case "closed":ended=true;break;
   }
  }
  String time(long ms){return ms>=0?ms+" ms":ended?"未完成":"等待中";}
  String details(){
   return "\n\n最近一次 Muse 中繼（累計）\nDNS "+time(dns)+"　TCP "+time(tcp)+
    "\n首批回傳 "+time(server)+"\n送回終端 "+time(ble);
  }
 }
 void forget(){recent=null;}
 String diagnostics(){Milestones m=recent;return m==null?"":m.details();}
 final Pipe[] pipes=new Pipe[3];
 final ExecutorService pool=Executors.newFixedThreadPool(6);
 final Semaphore pending=new Semaphore(20);
 volatile boolean enabled;
 boolean fast;
 PhoneRelay(Consumer<Runnable> main, Consumer<byte[]> send,Consumer<Boolean> priority){this.main=main;this.send=send;this.priority=priority;}
 static byte[] pack(int type,int slot,int id,int seq,byte[] data,int len){
  byte[] a=new byte[8+len];a[0]=(byte)0xe3;a[1]=0x50;a[2]=(byte)type;a[3]=(byte)slot;
  a[4]=(byte)id;a[5]=(byte)(id>>8);a[6]=(byte)seq;a[7]=(byte)(seq>>8);
  if(len>0)System.arraycopy(data,0,a,8,len);return a;
 }
 static int word(byte[] a,int index){return (a[index]&255)|((a[index+1]&255)<<8);}
 void start(){enabled=true;send.accept(pack('H',1,1,0,null,0));}
 void done(byte[] data){if(data!=null&&data[2]=='D')pending.release();}
 void delivered(byte[] data){
  if(data==null||data.length<8||data[2]!='D'||word(data,6)!=0)return;
  int index=data[3]&255;
  Pipe p=index<pipes.length?pipes[index]:null;
  if(p!=null&&p.id==word(data,4))p.note("ble-first");
 }
 boolean muse(){for(Pipe p:pipes)if(p!=null&&p.target==1&&p.up)return true;return false;}
 void speed(boolean now){if(now!=fast){fast=now;priority.accept(now);}}
 void remove(Pipe p,boolean signal){
  if(p==null||p!=pipes[p.slot])return;
  pipes[p.slot]=null;p.close();
  if(signal&&enabled)send.accept(pack('C',p.slot,p.id,0,null,0));
  for(Pipe q:pipes)if(q!=null)return;
  speed(false);
 }
 void clear(){enabled=false;for(Pipe p:pipes)remove(p,false);}
 void shutdown(){clear();pool.shutdownNow();}
 void receive(byte[] a){
  if(!enabled||a==null||a.length<8||a.length>240||(a[0]&255)!=227||a[1]!=80)return;
  int slot=a[3]&255,id=word(a,4),seq=word(a,6);
  if(slot>=pipes.length||id==0)return;
  Pipe p=pipes[slot];
  if(a[2]=='O'&&seq<DEST.length&&a.length==8){
    remove(p,false);p=new Pipe(slot,id,seq);pipes[slot]=p;speed(true);pool.execute(p::run);
  }else if(p!=null&&p.id==id){
    if(a[2]=='C')remove(p,false);
    else if(a[2]=='D'){
      if(a.length==8||seq!=(p.expected++&65535)||!p.out.offer(a)){
       p.note("ble-flow-error");remove(p,true);
      }
    }
  }
 }
 final class Pipe {
  final int slot,id,target;
  int expected;
  volatile boolean active=true,up;
  final Socket socket=new Socket();
  final BlockingQueue<byte[]> out=new ArrayBlockingQueue<>(16);
  final long start=System.nanoTime();
  volatile long sent,received;
  final Milestones metrics;
  void note(String event){
   if(metrics!=null)metrics.note(event,(System.nanoTime()-start)/1000000);
   trace.accept("slot="+slot+" job="+id+" event="+event+" ms="+
       (System.nanoTime()-start)/1000000+" out="+sent+" in="+received);
  }
  Pipe(int s,int i,int t){slot=s;id=i;target=t;
   metrics=t==1?new Milestones():null;
   if(metrics!=null)recent=metrics;
   note("ble-open");}
  void close(){active=false;note("closed");try{socket.close();}catch(IOException ignored){}out.clear();out.offer(new byte[0]);}
  void post(byte[] a){
   main.accept(()->{if(active&&pipes[slot]==this)send.accept(a);else done(a);});
  }
  void write(){
   try{
    OutputStream output=socket.getOutputStream();
    while(active){
     byte[] b=out.take();if(b.length<9)break;
     output.write(b,8,b.length-8);
     sent+=b.length-8;
     if(sent==b.length-8)note("tcp-first-write");
     post(pack('K',slot,id,word(b,6)+1,null,0));
    }
   }catch(Exception e){
    if(active)note("write-"+e.getClass().getSimpleName());
   }finally{main.accept(()->remove(this,true));}
  }
  void run(){
   try{
    if(!active)return;
    socket.setTcpNoDelay(true);
    InetSocketAddress address=new InetSocketAddress(DEST[target],443);
    if(!active)return;
    if(address.isUnresolved()){note("dns-failed");return;}
    note("dns-ready");
    socket.connect(address,9500);
    if(!active)return;
    up=true;note("tcp-ready");pool.execute(this::write);
    InputStream input=socket.getInputStream();
    int seq=0;byte[] b=new byte[BLOCK];
    while(active){
     int n=input.read(b);
     if(n<0){if(active)note("tcp-eof");break;}
     if(n==0)continue;
     received+=n;
     if(received==n)note("tcp-first-read");
     if(!pending.tryAcquire(15,TimeUnit.SECONDS)){note("ble-backpressure");break;}
     post(pack('D',slot,id,seq++,b,n));
    }
   }catch(Exception e){
    if(active)note((up?"read-":"connect-")+e.getClass().getSimpleName());
   }finally{main.accept(()->remove(this,true));}
  }
 }
}
