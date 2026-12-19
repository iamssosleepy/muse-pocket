package tw.eric.musepocket;
import java.nio.charset.StandardCharsets;

final class PlaceName {
 static String choose(String sub,String city,String county,String region){
  String[] names={sub,city,county,region};
  for(String s:names){
   String candidate=clean(s);
   if(candidate.matches(".+[區鄉鎮]"))return candidate;
  }
  for(String s:new String[]{city,county,region,sub}){
   String candidate=clean(s);
   if(!candidate.isEmpty())return candidate;
  }
  return "";
 }
 static String clean(String s){
  if(s==null)return "";
  s=s.trim().replaceAll("\\s+"," ");
  if(!s.matches("[\\p{L}\\p{M} .’'·-]+")||s.matches(".*[村里路街巷弄號]$"))return "";
  if(s.matches("^[一-龥]{2,3}[市縣].+[區鄉鎮]$"))s=s.replaceFirst("^[一-龥]{2,3}?[市縣]","");
  return s.getBytes(StandardCharsets.UTF_8).length<=39?s:"";
 }
 static String frame(String coords,String name){
  return name.isEmpty()?coords:coords+","+name;
 }
}
