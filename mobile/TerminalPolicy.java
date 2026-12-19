package tw.eric.musepocket;

final class TerminalPolicy {
 static final String[] PRIVATE={"detail","notify","cal","loc"};
 static boolean compatible(String name){
  return name!=null&&name.matches("MuseGadget-[0-9A-Fa-f]{6}");
 }
 static boolean mayWait(String selected,String address,boolean bonded,boolean paused,boolean enabled){
  return bonded&&!paused&&enabled&&matches(selected,address);
 }
 static boolean matches(String selected,String address){
  return selected!=null&&!selected.isEmpty()&&selected.equals(address);
 }
}
