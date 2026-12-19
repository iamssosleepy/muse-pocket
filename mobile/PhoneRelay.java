package tw.eric.musepocket;

import java.net.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.function.Consumer;

// No IP, port or URL supplied by the peer. SDK terminates TLS on the watch.
final class PhoneRelay {
 static final String[] DEST={"api.muse.ai","hatch.metaaivm.com","generativelanguage.googleapis.com","api.open-meteo.com","hatch-api.meta.ai"};
 static final int BLOCK=232;
 final Consumer<Runnable> main;
 final Consumer<byte[]> send;
 final Consumer<Boolean> priority;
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
 void start(){enabled=true;send.accept(pack('H',0,1,0,null,0));}
 void done(byte[] data){if(data!=null&&data[2]=='D')pending.release();}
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
      if(a.length==8||seq!=(p.expected++&65535)||!p.out.offer(a))remove(p,true);
    }
  }
 }
 final class Pipe {
  final int slot,id,target;
  int expected;
  volatile boolean active=true,up;
  final Socket socket=new Socket();
  final BlockingQueue<byte[]> out=new ArrayBlockingQueue<>(16);
  Pipe(int s,int i,int t){slot=s;id=i;target=t;}
  void close(){active=false;try{socket.close();}catch(IOException ignored){}out.clear();out.offer(new byte[0]);}
  void post(byte[] a){
   main.accept(()->{if(active&&pipes[slot]==this)send.accept(a);else done(a);});
  }
  void write(){
   try{
    OutputStream output=socket.getOutputStream();
    while(active){
     byte[] b=out.take();if(b.length<9)break;
     output.write(b,8,b.length-8);
     post(pack('K',slot,id,word(b,6)+1,null,0));
    }
   }catch(Exception ignored){}finally{main.accept(()->remove(this,true));}
  }
  void run(){
   try{
    if(!active)return;
    socket.setTcpNoDelay(true);
    socket.connect(new InetSocketAddress(DEST[target],443),9500);
    if(!active)return;
    up=true;pool.execute(this::write);
    InputStream input=socket.getInputStream();
    int seq=0;byte[] b=new byte[BLOCK];
    while(active){
     int n=input.read(b);if(n<0)break;if(n==0)continue;
     if(!pending.tryAcquire(15,TimeUnit.SECONDS))break;
     post(pack('D',slot,id,seq++,b,n));
    }
   }catch(Exception ignored){}finally{main.accept(()->remove(this,true));}
  }
 }
}
