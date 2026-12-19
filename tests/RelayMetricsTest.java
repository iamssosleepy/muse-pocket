package tw.eric.musepocket;

import java.util.ArrayList;

// Exercise the phone->terminal callback without opening network connections.
public final class RelayMetricsTest {
 public static void main(String[] args){
  ArrayList<String> events=new ArrayList<>();
  PhoneRelay relay=new PhoneRelay(Runnable::run, packet->{}, fast->{});
  relay.trace=events::add;
  relay.start();
  PhoneRelay.Pipe pipe=relay.new Pipe(0,31,1);
  relay.pipes[0]=pipe;
  byte[] sample="sample-not-in-logs".getBytes();
  relay.delivered(PhoneRelay.pack('D',0,30,0,sample,sample.length));
  relay.delivered(PhoneRelay.pack('D',0,31,1,sample,sample.length));
  relay.delivered(PhoneRelay.pack('K',0,31,0,null,0));
  if(events.size()!=1)throw new AssertionError(events);
  relay.delivered(PhoneRelay.pack('D',0,31,0,sample,sample.length));
  if(events.size()!=2||!events.get(1).contains("ble-first"))throw new AssertionError(events);
  relay.receive(PhoneRelay.pack('D',0,31,3,sample,sample.length));
  if(events.size()!=4||pipe.active||!events.get(2).contains("ble-flow-error"))throw new AssertionError(events);
  for(String e:events)if(e.contains("sample")||e.contains("muse.ai"))throw new AssertionError(e);
  relay.shutdown();
  System.out.println("PASS stale callbacks, packet sequence, session close, payload exclusion");
 }
}
