package tw.eric.musepocket;

import java.util.*;

public final class TerminalTest {
 static void check(boolean condition){if(!condition)throw new AssertionError();}
 public static void main(String[] args){
  check(TerminalPolicy.compatible("MuseGadget-123AbC"));
  for(String n:new String[]{null,"","MuseGadget-12345","MuseGadget-12345G","MuseGadget-1234567","wrong-123456","MuseGadget-123456\n"})
   check(!TerminalPolicy.compatible(n));
  check(!TerminalPolicy.matches(null,null)&&!TerminalPolicy.matches("",""));
  check(!TerminalPolicy.matches("A","B")&&TerminalPolicy.matches("A","A"));
  for(int bits=0;bits<16;bits++){
   boolean mayWait=TerminalPolicy.mayWait("A",(bits&1)>0?"A":"B",(bits&2)>0,(bits&4)>0,(bits&8)>0);
   check(mayWait==(bits==11));
  }
  check(Set.of(TerminalPolicy.PRIVATE).equals(Set.of("loc","notify","cal","detail")));
  ArrayList<byte[]> packets=new ArrayList<>();
  PhoneRelay relay=new PhoneRelay(Runnable::run,packets::add,b->{});
  relay.start();
  check(Arrays.equals(packets.get(0),new byte[]{(byte)227,80,72,1,1,0,0,0}));
  relay.shutdown();
  byte[] frame={(byte)227,80,'S',1,103,4,78,6,1,3};
  TerminalHealth t=TerminalHealth.parse(frame);
  check(t.route().contains("手機")&&t.brief().contains("78%")&&t.details().contains("手機定位"));
  frame[4]=32;check(TerminalHealth.parse(frame).route().contains("直連"));
  frame[4]=(byte)128;frame[5]=2;frame[6]=(byte)255;
  t=TerminalHealth.parse(frame);
  check(t.brief().contains("待機")&&!t.brief().contains("已連線")&&t.brief().contains("電量未知"));
  for(int n=0;n<20;n++)if(n!=10)check(TerminalHealth.parse(Arrays.copyOf(frame,n))==null);
  for(int i:new int[]{0,1,2,3,5,6,7,8,9}){
   byte[] bad=frame.clone();bad[i]=(byte)254;check(TerminalHealth.parse(bad)==null);
  }
  for(int i=0;i<=255;i++)for(int state=0;state<6;state++){
   frame[4]=(byte)i;frame[5]=(byte)state;
   t=TerminalHealth.parse(frame);
   check(t.details().contains("已連線")==(state==4));
   check(t.canRetry()==(state==5&&(i&160)!=0));
  }
  System.out.println("PASS device selection, handshake, 1536 status combinations, malformed input");
 }
}
